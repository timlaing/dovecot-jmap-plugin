/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-filter.h"
#include <stdio.h>
#include "jmap-dispatch.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-request.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool jmap_filter_valid_field(const char *field, bool mailbox)
{
	static const char *const email_fields[] = {
		"from", "to", "subject", "body", "size", "receivedAt",
		"hasAttachment", "mailboxIds", "keywords",
		"inMailbox", "inMailboxOtherThan", NULL
	};
	static const char *const mailbox_fields[] = {
		"name", "role", "parentId", "isSubscribed", "totalEmails",
		"unreadEmails", "totalThreads", "unreadThreads", "sortOrder", NULL
	};
	const char *const *fields = mailbox ? mailbox_fields : email_fields;
	unsigned int i;

	for (i = 0; fields[i] != NULL; i++) {
		if (strcmp(fields[i], field) == 0)
			return TRUE;
	}
	return FALSE;
}

static enum jmap_compare_op jmap_filter_parse_op(const char *op)
{
	if (strcmp(op, "eq") == 0) return JMAP_CMP_EQ;
	if (strcmp(op, "ne") == 0) return JMAP_CMP_NE;
	if (strcmp(op, "gt") == 0) return JMAP_CMP_GT;
	if (strcmp(op, "ge") == 0) return JMAP_CMP_GE;
	if (strcmp(op, "lt") == 0) return JMAP_CMP_LT;
	if (strcmp(op, "le") == 0) return JMAP_CMP_LE;
	if (strcmp(op, "contains") == 0) return JMAP_CMP_CONTAINS;
	if (strcmp(op, "notContains") == 0) return JMAP_CMP_NOT_CONTAINS;
	return JMAP_CMP_EQ;
}

ARRAY_DEFINE_TYPE(jmap_filter_node_ptr, struct jmap_filter_node *);

bool jmap_filter_parse(const struct json_tree_node *filter, pool_t pool,
		       struct jmap_filter_node **root_r,
		       struct jmap_filter_context *ctx)
{
	struct jmap_filter_node *node;
	const struct json_tree_node *op_node, *conds, *child;
	const char *op, *field, *str;

	*root_r = NULL;
	if (filter == NULL || json_tree_node_is_null(filter))
		return TRUE;
	if (++ctx->depth > JMAP_FILTER_MAX_DEPTH) {
		ctx->error = "filter nesting exceeds limit";
		return FALSE;
	}
	if (!json_tree_node_is_object(filter)) {
		ctx->error = "filter must be an object";
		return FALSE;
	}
	conds = jmap_json_member(filter, "conditions");
	op_node = jmap_json_member(filter, "operator");
	if (conds != NULL) {
		op = jmap_json_str(op_node);
		if (op == NULL || conds == NULL ||
		    !json_tree_node_is_array(conds) ||
		    json_tree_node_get_child_count(conds) <
		    (strcasecmp(op, "not") == 0 ? 1U : 2U)) {
			ctx->error = "invalid FilterOperator";
			return FALSE;
		}
		enum jmap_filter_kind kind;
		if (strcasecmp(op, "and") == 0)
			kind = JMAP_FILTER_AND;
		else if (strcasecmp(op, "or") == 0)
			kind = JMAP_FILTER_OR;
		else if (strcasecmp(op, "not") == 0)
			kind = JMAP_FILTER_NOT;
		else {
			ctx->error = "unknown filter operator";
			return FALSE;
		}
		if (kind == JMAP_FILTER_NOT &&
		    json_tree_node_get_child_count(conds) != 1) {
			ctx->error = "NOT operator requires one condition";
			return FALSE;
		}
		if ((kind == JMAP_FILTER_AND || kind == JMAP_FILTER_OR) &&
		    json_tree_node_get_child_count(conds) < 2) {
			ctx->error = "invalid FilterOperator";
			return FALSE;
		}
		if (kind == JMAP_FILTER_NOT) {
			struct jmap_filter_node *sub = NULL;
			if (!jmap_filter_parse(json_tree_node_get_child(conds),
					       pool, &sub, ctx))
				return FALSE;
			node = p_new(pool, struct jmap_filter_node, 1);
			node->kind = JMAP_FILTER_NOT;
			node->left = sub;
		} else {
			struct jmap_filter_node *current = NULL;
			for (child = json_tree_node_get_child(conds); child != NULL;
			     child = json_tree_node_get_next(child)) {
				struct jmap_filter_node *sub = NULL;
				if (!jmap_filter_parse(child, pool, &sub, ctx))
					return FALSE;
				if (current == NULL)
					current = sub;
				else {
					struct jmap_filter_node *parent =
						p_new(pool, struct jmap_filter_node, 1);
					parent->kind = kind;
					parent->left = current;
					parent->right = sub;
					current = parent;
				}
			}
			node = current == NULL ? p_new(pool, struct jmap_filter_node, 1) : current;
			if (current == NULL)
				node->kind = kind;
		}
		--ctx->depth;
		*root_r = node;
		return TRUE;
	}
	if (++ctx->conditions > JMAP_FILTER_MAX_CONDITIONS) {
		ctx->error = "too many filter conditions";
		return FALSE;
	}
	{
		/* Parse all constraints in the object as a conjunction:
		   explicit field/operator/value, inMailbox (Id),
		   inMailboxOtherThan (Id[]) and RFC 8621 shorthand fields. */
		ARRAY_TYPE(jmap_filter_node_ptr) nodes;
		struct jmap_filter_node *const *np;
		struct jmap_filter_node *root;
		unsigned int count, i;
		bool recognized = json_tree_node_get_child_count(filter) == 0;

		t_array_init(&nodes, 4);
		for (child = json_tree_node_get_child(filter); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *key = json_tree_node_get_name(child);
			const char *val;
			struct jmap_filter_node *cond;

			if (strcmp(key, "field") == 0 ||
			    strcmp(key, "operator") == 0 ||
			    strcmp(key, "value") == 0)
				continue;
			static const char *const rfc_keys[] = {
				"inMailbox", "inMailboxOtherThan", "before", "after",
				"minSize", "maxSize", "hasKeyword", "notKeyword",
				"hasAttachment", "text", "from", "to", "cc", "bcc",
				"subject", "body", "header", "someInThreadHaveKeyword",
				"noneInThreadHaveKeyword", "and", "or", "not",
				"role", "name", "parentId", "hasAnyRole",
				"isSubscribed", "totalEmails", "unreadEmails",
				"totalThreads", "unreadThreads", "sortOrder", NULL
			};
			bool valid_key = FALSE;
			unsigned int k;

			for (k = 0; rfc_keys[k] != NULL; k++) {
				if (strcmp(key, rfc_keys[k]) == 0) {
					valid_key = TRUE;
					break;
				}
			}
			if (!valid_key) {
				ctx->error = "invalid FilterCondition";
				return FALSE;
			}
			cond = p_new(pool, struct jmap_filter_node, 1);
			cond->kind = JMAP_FILTER_CONDITION;
			cond->op = JMAP_CMP_EQ;
			p_array_init(&cond->values, pool, 2);
			cond->rfc_field = p_strdup(pool, key);
			if (strcmp(key, "and") == 0 || strcmp(key, "or") == 0 ||
			    strcmp(key, "not") == 0) {
				struct json_tree_node *item;
				if (!json_tree_node_is_array(child)) {
					ctx->error = "invalid FilterOperator";
					return FALSE;
				}
				cond->kind = strcmp(key, "and") == 0 ?
					JMAP_FILTER_AND :
					(strcmp(key, "or") == 0 ? JMAP_FILTER_OR :
					 JMAP_FILTER_NOT);
				{
					unsigned int n = json_tree_node_get_child_count(child);
					if (cond->kind == JMAP_FILTER_NOT && n != 1) {
						ctx->error = "NOT operator requires one condition";
						return FALSE;
					}
					if (cond->kind != JMAP_FILTER_NOT && n < 2) {
						ctx->error = "invalid FilterOperator";
						return FALSE;
					}
					if (cond->kind == JMAP_FILTER_NOT) {
						struct jmap_filter_node *sub = NULL;
						if (!jmap_filter_parse(json_tree_node_get_child(child),
								       pool, &sub, ctx))
							return FALSE;
						cond->left = sub;
					} else {
						struct jmap_filter_node *current = NULL;
						for (item = json_tree_node_get_child(child);
						     item != NULL;
						     item = json_tree_node_get_next(item)) {
							struct jmap_filter_node *sub = NULL;
							if (!jmap_filter_parse(item, pool,
									       &sub, ctx))
								return FALSE;
							if (current == NULL)
								current = sub;
							else {
								struct jmap_filter_node *parent =
									p_new(pool,
										struct jmap_filter_node, 1);
								parent->kind = cond->kind;
								parent->left = current;
								parent->right = sub;
								current = parent;
							}
						}
						cond->left = current->left;
						cond->right = current->right;
						cond->kind = current->kind;
					}
				}
			} else if (json_tree_node_is_array(child)) {
				struct json_tree_node *item;
				unsigned int idx = 0, n =
					json_tree_node_get_child_count(child);
				if (strcmp(key, "header") != 0 &&
				    strcmp(key, "inMailboxOtherThan") != 0) {
					ctx->error = "invalid FilterCondition";
					return FALSE;
				}
				if (n < 1 || n > 2) {
					ctx->error = "invalid FilterCondition";
					return FALSE;
				}
				for (item = json_tree_node_get_child(child);
				     item != NULL;
				     item = json_tree_node_get_next(item), idx++) {
					val = jmap_json_str(item);
					if (val == NULL ||
					    strlen(val) > JMAP_FILTER_MAX_STRING ||
					    strpbrk(val, "\r\n") != NULL) {
						ctx->error =
							"invalid FilterCondition";
						return FALSE;
					}
					if (idx == 0)
						cond->rfc_value = p_strdup(pool, val);
					else
						cond->rfc_value2 = p_strdup(pool, val);
					if (strcmp(key, "inMailboxOtherThan") == 0) {
						val = p_strdup(pool, val);
						array_append(&cond->values, &val, 1);
					}
				}
			} else {
				val = jmap_json_str(child);
				if (strcmp(key, "hasAttachment") == 0 ||
				    strcmp(key, "hasAnyRole") == 0 ||
				    strcmp(key, "isSubscribed") == 0) {
					if (!json_tree_node_is_boolean(child)) {
						ctx->error = "invalid FilterCondition";
						return FALSE;
					}
					cond->rfc_bool = json_tree_node_is_true(child);
					val = cond->rfc_bool ? "true" : "false";
				} else if (strcmp(key, "minSize") == 0 ||
					   strcmp(key, "maxSize") == 0) {
					if (!json_tree_node_is_number(child)) {
						ctx->error = "invalid FilterCondition";
						return FALSE;
					}
					val = json_node_as_str(json_tree_node_get(child));
				} else if (val == NULL &&
					   !(json_tree_node_is_null(child) &&
					     strcmp(key, "parentId") == 0)) {
					ctx->error = "invalid FilterCondition";
					return FALSE;
				}
				if (val != NULL &&
				    (strlen(val) > JMAP_FILTER_MAX_STRING ||
				     strpbrk(val, "\r\n") != NULL ||
				     ((strcmp(key, "before") == 0 ||
				       strcmp(key, "after") == 0) &&
				      (strlen(val) < 20 || val[4] != '-' ||
				       val[7] != '-' || val[10] != 'T')))) {
					ctx->error = "invalid FilterCondition";
					return FALSE;
				}
				cond->rfc_value = val == NULL ? NULL :
					p_strdup(pool, val);
				cond->value = cond->rfc_value;
				cond->rfc_bool = (val != NULL &&
					strcmp(val, "true") == 0);
			}
			array_append(&nodes, &cond, 1);
			recognized = TRUE;
		}
		if (jmap_json_member(filter, "field") != NULL) {
			field = jmap_json_str(jmap_json_member(filter,
				"field"));
			op = jmap_json_str(jmap_json_member(filter,
				"operator"));
			str = jmap_json_str(jmap_json_member(filter, "value"));
			if (field == NULL || op == NULL ||
			    (!jmap_filter_valid_field(field, FALSE) &&
			     !jmap_filter_valid_field(field, TRUE)) ||
			    str == NULL ||
			    strlen(str) > JMAP_FILTER_MAX_STRING ||
			    strpbrk(str, "\r\n") != NULL) {
				ctx->error = "invalid FilterCondition";
				return FALSE;
			}
			node = p_new(pool, struct jmap_filter_node, 1);
			node->kind = JMAP_FILTER_CONDITION;
			node->op = jmap_filter_parse_op(op);
			node->field = p_strdup(pool, field);
			node->value = p_strdup(pool, str);
			node->bool_value = (strcmp(str, "true") == 0);
			p_array_init(&node->values, pool, 2);
			if (strcmp(field, "inMailboxOtherThan") == 0)
				array_append(&node->values, &node->value, 1);
			array_append(&nodes, &node, 1);
		}
		np = array_get(&nodes, &count);
		if (count == 0) {
			if (!recognized) {
				ctx->error = "invalid FilterCondition";
				return FALSE;
			}
			/* RFC 8621 section 4.4.1: an empty FilterCondition matches
			   every email. */
			--ctx->depth;
			*root_r = p_new(pool, struct jmap_filter_node, 1);
			(*root_r)->kind = JMAP_FILTER_MATCH_ALL;
			return TRUE;
		}
		root = np[0];
		for (i = 1; i < count; i++) {
			node = p_new(pool, struct jmap_filter_node, 1);
			node->kind = JMAP_FILTER_AND;
			node->left = root;
			node->right = np[i];
			root = node;
		}
		--ctx->depth;
		*root_r = root;
		return TRUE;
	}
}

static int jmap_filter_num_cmp(enum jmap_compare_op op,
			       uintmax_t a, uintmax_t b)
{
	switch (op) {
	case JMAP_CMP_EQ: return a == b;
	case JMAP_CMP_NE: return a != b;
	case JMAP_CMP_GT: return a > b;
	case JMAP_CMP_GE: return a >= b;
	case JMAP_CMP_LT: return a < b;
	case JMAP_CMP_LE: return a <= b;
	default: return FALSE;
	}
}

static bool jmap_filter_str_cmp(enum jmap_compare_op op,
				const char *a, const char *b)
{
	int cmp;

	if (a == NULL)
		a = "";
	if (b == NULL)
		b = "";
	cmp = strcasecmp(a, b);
	switch (op) {
	case JMAP_CMP_EQ: return cmp == 0;
	case JMAP_CMP_NE: return cmp != 0;
	case JMAP_CMP_CONTAINS:
		return strcasestr(a, b) != NULL;
	case JMAP_CMP_NOT_CONTAINS:
		return strcasestr(a, b) == NULL;
	case JMAP_CMP_GT: return cmp > 0;
	case JMAP_CMP_GE: return cmp >= 0;
	case JMAP_CMP_LT: return cmp < 0;
	case JMAP_CMP_LE: return cmp <= 0;
	}
	return FALSE;
}

static time_t jmap_iso_to_epoch(const char *str)
{
	unsigned int y, m, d, h, min, sec;
	long long era, yoe, doy, doe, days;

	if (sscanf(str, "%4u-%2u-%2uT%2u:%2u:%2u",
		   &y, &m, &d, &h, &min, &sec) != 6 ||
	    m < 1 || m > 12 || d < 1 || d > 31 || h > 23 || min > 59 ||
	    sec > 60)
		return (time_t)-1;
	y -= m <= 2;
	era = (long long)y / 400;
	yoe = (long long)y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	days = era * 146097 + doe - 719468;
	return (time_t)(days * 86400 + h * 3600 + min * 60 + sec);
}

static bool jmap_contains_ci(const char *haystack, const char *needle)
{
	if (haystack == NULL || needle == NULL)
		return FALSE;
	return strcasestr(haystack, needle) != NULL;
}

static bool jmap_keyword_present(const struct jmap_email_record *email,
				 const char *keyword)
{
	const char *const *kw;
	unsigned int i, count = array_count(&email->keywords);

	kw = array_get(&email->keywords, &count);
	for (i = 0; i < count; i++) {
		if (strcmp(kw[i], keyword) == 0)
			return TRUE;
	}
	return FALSE;
}

static bool jmap_thread_has_keyword(
	const struct jmap_email_record *email, const char *keyword,
	const ARRAY_TYPE(jmap_email_record) *all_records, bool want_present)
{
	unsigned int i, count;

	if (all_records == NULL)
		return jmap_keyword_present(email, keyword) == want_present;
	count = array_count(all_records);
	for (i = 0; i < count; i++) {
		const struct jmap_email_record *rec = array_idx(all_records, i);
		if (strcmp(rec->thread_id, email->thread_id) == 0 &&
		    jmap_keyword_present(rec, keyword))
			return want_present;
	}
	return !want_present;
}

static bool jmap_filter_eval_rfc(const struct jmap_filter_node *node,
				 const struct jmap_email_record *email,
				 const struct jmap_mailbox_record *mailbox,
				 const ARRAY_TYPE(jmap_email_record) *all_records)
{
	const char *field = node->rfc_field;
	const char *val = node->rfc_value;
	unsigned int i, count;

	if (field == NULL)
		return FALSE;

	if (mailbox != NULL) {
		if (strcmp(field, "role") == 0)
			return mailbox->role != NULL &&
				strcasecmp(mailbox->role, val) == 0;
		if (strcmp(field, "name") == 0)
			return strcasecmp(mailbox->name, val) == 0;
		if (strcmp(field, "parentId") == 0) {
			if (val == NULL)
				return mailbox->parent_id == NULL;
			if (mailbox->parent_id == NULL)
				return FALSE;
			return strcmp(mailbox->parent_id, val) == 0;
		}
		if (strcmp(field, "hasAnyRole") == 0)
			return (mailbox->role != NULL) == node->rfc_bool;
		if (strcmp(field, "isSubscribed") == 0)
			return mailbox->is_subscribed == node->rfc_bool;
		return FALSE;
	}
	if (strcmp(field, "before") == 0 || strcmp(field, "after") == 0) {
		time_t t = jmap_iso_to_epoch(val == NULL ? "" : val);
		if (t == (time_t)-1)
			return FALSE;
		return strcmp(field, "before") == 0 ?
			email->received_at < t : email->received_at > t;
	}
	if (strcmp(field, "minSize") == 0)
		return email->size >= strtoumax(val, NULL, 10);
	if (strcmp(field, "maxSize") == 0)
		return email->size <= strtoumax(val, NULL, 10);
	if (strcmp(field, "hasKeyword") == 0)
		return jmap_keyword_present(email, val);
	if (strcmp(field, "notKeyword") == 0)
		return !jmap_keyword_present(email, val);
	if (strcmp(field, "hasAttachment") == 0)
		return email->has_attachment == node->rfc_bool;
	if (strcmp(field, "someInThreadHaveKeyword") == 0)
		return jmap_thread_has_keyword(email, val, all_records, TRUE);
	if (strcmp(field, "noneInThreadHaveKeyword") == 0)
		return jmap_thread_has_keyword(email, val, all_records, FALSE);
	if (strcmp(field, "text") == 0)
		return jmap_contains_ci(email->subject, val) ||
			jmap_contains_ci(email->from, val) ||
			jmap_contains_ci(email->to, val) ||
			jmap_contains_ci(email->body_value, val);
	if (strcmp(field, "from") == 0)
		return jmap_contains_ci(email->from, val);
	if (strcmp(field, "to") == 0)
		return jmap_contains_ci(email->to, val);
	if (strcmp(field, "cc") == 0)
		return jmap_contains_ci(email->cc, val);
	if (strcmp(field, "subject") == 0)
		return jmap_contains_ci(email->subject, val);
	if (strcmp(field, "body") == 0)
		return jmap_contains_ci(email->body_value, val);
	if (strcmp(field, "header") == 0) {
		const char *const *names = array_get(&email->header_names,
						     &count);
		const char *const *values = array_get(&email->header_values,
						      &count);
		bool found = FALSE;
		unsigned int i;

		for (i = 0; i < count; i++) {
			if (strcasecmp(names[i], val) != 0)
				continue;
			if (node->rfc_value2 != NULL &&
			    !jmap_contains_ci(values[i], node->rfc_value2))
				continue;
			found = TRUE;
			break;
		}
		return found;
	}
	if (strcmp(field, "inMailbox") == 0) {
		const char *const *ids = array_get(&email->mailbox_ids, &count);
		for (i = 0; i < count; i++) {
			if (strcmp(ids[i], val) == 0)
				return TRUE;
		}
		return FALSE;
	}
	if (strcmp(field, "inMailboxOtherThan") == 0) {
		const char *const *ids = array_get(&email->mailbox_ids, &count);
		for (i = 0; i < count; i++) {
			const char *const *excluded;
			unsigned int j, ecount = array_count(&node->values);
			bool in_set = FALSE;

			excluded = array_get(&node->values, &ecount);
			for (j = 0; j < ecount; j++) {
				if (strcmp(ids[i], excluded[j]) == 0) {
					in_set = TRUE;
					break;
				}
			}
			if (!in_set)
				return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

static bool jmap_filter_eval_cond(const struct jmap_filter_node *node,
				  const struct jmap_email_record *email,
				  const struct jmap_mailbox_record *mailbox,
				  const ARRAY_TYPE(jmap_mailbox_record) *mailboxes,
				  const ARRAY_TYPE(jmap_email_record) *all_records)
{
	const char *field = node->field;
	enum jmap_compare_op op = node->op;

	if (node->rfc_field != NULL)
		return (email != NULL || mailbox != NULL) &&
			jmap_filter_eval_rfc(node, email, mailbox, all_records);
	if (field == NULL)
		return FALSE;

	if (email != NULL) {
		if (strcmp(field, "inMailbox") == 0 ||
		    strcmp(field, "inMailboxOtherThan") == 0) {
			const char *const *ids;
			unsigned int i, count = array_count(&email->mailbox_ids);
			bool matches = FALSE;

			ids = array_get(&email->mailbox_ids, &count);
			if (strcmp(field, "inMailbox") == 0) {
				for (i = 0; i < count; i++) {
					if (strcmp(ids[i], node->value) == 0) {
						matches = TRUE;
						break;
					}
				}
			} else {
				for (i = 0; i < count && !matches; i++) {
					const char *const *excluded;
					unsigned int j, ecount =
						array_count(&node->values);
					bool in_set = FALSE;

					excluded = array_get(&node->values,
							     &ecount);
					for (j = 0; j < ecount; j++) {
						if (strcmp(ids[i],
							   excluded[j]) == 0) {
							in_set = TRUE;
							break;
						}
					}
					matches = !in_set;
				}
			}
			return op == JMAP_CMP_NE ? !matches : matches;
		}
		if (strcmp(field, "from") == 0)
			return jmap_filter_str_cmp(op, email->from, node->value);
		if (strcmp(field, "to") == 0)
			return jmap_filter_str_cmp(op, email->to, node->value);
		if (strcmp(field, "subject") == 0)
			return jmap_filter_str_cmp(op, email->subject, node->value);
		if (strcmp(field, "body") == 0)
			return jmap_filter_str_cmp(op, email->body_value,
						   node->value);
		if (strcmp(field, "size") == 0)
			return jmap_filter_num_cmp(op, email->size,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "receivedAt") == 0)
			return jmap_filter_num_cmp(op, (uintmax_t)email->received_at,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "hasAttachment") == 0)
			return email->has_attachment == node->bool_value;
		if (strcmp(field, "keywords") == 0) {
			const char *const *arr;
			unsigned int i, count = array_count(&email->keywords);
			arr = array_get(&email->keywords, &count);
			for (i = 0; i < count; i++) {
				if (strcmp(arr[i], node->value) == 0)
					return op != JMAP_CMP_NE;
			}
			return op == JMAP_CMP_NE;
		}
		if (strcmp(field, "mailboxIds") == 0 && mailboxes != NULL) {
			const char *const *ids;
			unsigned int i, count = array_count(&email->mailbox_ids);
			const struct jmap_mailbox_record *mbox;
			ids = array_get(&email->mailbox_ids, &count);
			for (i = 0; i < count; i++) {
				unsigned int j;
				for (j = 0; j < array_count(mailboxes); j++) {
					mbox = array_idx(mailboxes, j);
					if (strcmp(ids[i], mbox->id) == 0 &&
					    (strcmp(mbox->name, node->value) == 0 ||
					     strcmp(mbox->vname, node->value) == 0))
						return op != JMAP_CMP_NE;
				}
			}
			return op == JMAP_CMP_NE;
		}
	}
	if (mailbox != NULL) {
		if (strcmp(field, "name") == 0)
			return jmap_filter_str_cmp(op, mailbox->name, node->value);
		if (strcmp(field, "role") == 0)
			return jmap_filter_str_cmp(op, mailbox->role, node->value);
		if (strcmp(field, "parentId") == 0) {
			if (node->rfc_value == NULL)
				return mailbox->parent_id == NULL;
			if (mailbox->parent_id == NULL)
				return FALSE;
			return strcmp(mailbox->parent_id, node->rfc_value) == 0;
		}
		if (strcmp(field, "isSubscribed") == 0)
			return mailbox->is_subscribed == node->bool_value;
		if (strcmp(field, "totalEmails") == 0)
			return jmap_filter_num_cmp(op, mailbox->total_emails,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "unreadEmails") == 0)
			return jmap_filter_num_cmp(op, mailbox->unread_emails,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "totalThreads") == 0)
			return jmap_filter_num_cmp(op, mailbox->total_threads,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "unreadThreads") == 0)
			return jmap_filter_num_cmp(op, mailbox->unread_threads,
				strtoumax(node->value, NULL, 10));
		if (strcmp(field, "sortOrder") == 0)
			return jmap_filter_num_cmp(op, mailbox->sort_order,
				strtoumax(node->value, NULL, 10));
	}
	return FALSE;
}

static bool jmap_filter_eval(const struct jmap_filter_node *node,
			     const struct jmap_email_record *email,
			     const struct jmap_mailbox_record *mailbox,
			     const ARRAY_TYPE(jmap_mailbox_record) *mailboxes,
			     const ARRAY_TYPE(jmap_email_record) *all_records)
{
	bool left;

	if (node == NULL)
		return TRUE;
	switch (node->kind) {
	case JMAP_FILTER_CONDITION:
		return jmap_filter_eval_cond(node, email, mailbox, mailboxes,
					     all_records);
	case JMAP_FILTER_AND:
		left = jmap_filter_eval(node->left, email, mailbox, mailboxes,
					all_records);
		return left && jmap_filter_eval(node->right, email, mailbox,
						mailboxes, all_records);
	case JMAP_FILTER_OR:
		left = jmap_filter_eval(node->left, email, mailbox, mailboxes,
					all_records);
		return left || jmap_filter_eval(node->right, email, mailbox,
						mailboxes, all_records);
	case JMAP_FILTER_NOT:
		return !jmap_filter_eval(node->left, email, mailbox, mailboxes,
					 all_records);
	case JMAP_FILTER_MATCH_ALL:
		return TRUE;
	}
	return FALSE;
}

bool jmap_filter_eval_email(const struct jmap_filter_node *node,
			    const struct jmap_email_record *rec,
			    const ARRAY_TYPE(jmap_mailbox_record) *mailboxes)
{
	return jmap_filter_eval_email_all(node, rec, mailboxes, NULL);
}

bool jmap_filter_eval_email_all(const struct jmap_filter_node *node,
				const struct jmap_email_record *rec,
				const ARRAY_TYPE(jmap_mailbox_record) *mailboxes,
				const ARRAY_TYPE(jmap_email_record) *all_records)
{
	return jmap_filter_eval(node, rec, NULL, mailboxes, all_records);
}

bool jmap_filter_eval_mailbox(const struct jmap_filter_node *node,
			      const struct jmap_mailbox_record *rec)
{
	
	return jmap_filter_eval(node, NULL, rec, NULL, NULL);
}

#define JMAP_SNIPPET_MAX 256U

static const char *jmap_snippet(const char *str)
{
	size_t len;

	if (str == NULL)
		return "";
	len = strlen(str);
	return len > JMAP_SNIPPET_MAX ? t_strndup(str, JMAP_SNIPPET_MAX) : str;
}

void jmap_search_snippet_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	struct jmap_filter_context fctx;
	struct jmap_filter_node *filter = NULL;
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const char *error = NULL;
	struct json_tree_node *list, *not_found;
	const struct json_tree_node *email_ids =
		jmap_json_member(args, "emailIds");
	unsigned int i;

	(void)i;
	memset(&fctx, 0, sizeof(fctx));
	if (jmap_json_member(args, "filter") == NULL ||
	    !jmap_filter_parse(jmap_json_member(args, "filter"),
			       pool_datastack_create(), &filter, &fctx)) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_INVALID_REQUEST,
			fctx.error == NULL ? "Missing SearchSnippet filter" :
			fctx.error, call_id);
		return;
	}
	if (ctx->mail_user == NULL ||
	    jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    &records, &error) < 0 ||
	    jmap_mailbox_list(ctx->mail_user, pool_datastack_create(),
			      ctx->state_dir, ctx->account_id,
			      &mailboxes, &error) < 0) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	list = json_tree_node_add_array(response_args, "list");
	{
		ARRAY_TYPE(const_string) not_found_ids;
		t_array_init(&not_found_ids, 8);
		if (email_ids == NULL || json_tree_node_is_null(email_ids)) {
			for (unsigned int j = 0; j < array_count(&records); j++) {
				const struct jmap_email_record *rec = array_idx(&records, j);
				if (!jmap_filter_eval_email(filter, rec, &mailboxes))
					continue;
				{
					struct json_tree_node *item =
						json_tree_node_add_object(list, NULL);
					(void)json_tree_node_add_string(item, "emailId", rec->id);
					(void)json_tree_node_add_string(item, "subject",
						jmap_snippet(rec->subject));
					(void)json_tree_node_add_string(item, "preview",
						jmap_snippet(rec->body_value));
				}
			}
		} else if (json_tree_node_is_array(email_ids)) {
			struct json_tree_node *c;
			for (c = json_tree_node_get_child(email_ids); c != NULL;
			     c = json_tree_node_get_next(c)) {
				const char *eid = jmap_json_str(c);
				const struct jmap_email_record *rec = NULL;
				unsigned int j;
				if (eid == NULL)
					continue;
				for (j = 0; j < array_count(&records); j++) {
					const struct jmap_email_record *r =
						array_idx(&records, j);
					if (strcmp(r->id, eid) == 0) {
						rec = r;
						break;
					}
				}
				if (rec == NULL) {
					array_append(&not_found_ids, &eid, 1);
					continue;
				}
				{
					struct json_tree_node *item =
						json_tree_node_add_object(list, NULL);
					(void)json_tree_node_add_string(item, "emailId", rec->id);
					if (jmap_filter_eval_email(filter, rec, &mailboxes)) {
						(void)json_tree_node_add_string(item, "subject",
							jmap_snippet(rec->subject));
						(void)json_tree_node_add_string(item, "preview",
							jmap_snippet(rec->body_value));
					} else {
						(void)json_tree_node_add_null(item, "subject");
						(void)json_tree_node_add_null(item, "preview");
					}
				}
			}
		}
		if (array_count(&not_found_ids) == 0) {
			(void)json_tree_node_add_null(response_args, "notFound");
		} else {
			not_found = json_tree_node_add_array(response_args, "notFound");
			for (unsigned int k = 0; k < array_count(&not_found_ids); k++) {
				const char *nid = *array_idx(&not_found_ids, k);
				(void)json_tree_node_add_string(not_found, NULL, nid);
			}
		}
	}
}
