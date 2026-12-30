/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-filter.h"
#include "jmap-dispatch.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-request.h"

#include <stdlib.h>
#include <string.h>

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
	if (filter == NULL)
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
		    (strcmp(op, "not") == 0 ? 1U : 2U)) {
			ctx->error = "invalid FilterOperator";
			return FALSE;
		}
		node = p_new(pool, struct jmap_filter_node, 1);
		if (strcmp(op, "and") == 0)
			node->kind = JMAP_FILTER_AND;
		else if (strcmp(op, "or") == 0)
			node->kind = JMAP_FILTER_OR;
		else if (strcmp(op, "not") == 0)
			node->kind = JMAP_FILTER_NOT;
		else {
			ctx->error = "unknown filter operator";
			return FALSE;
		}
		if (node->kind == JMAP_FILTER_NOT &&
		    json_tree_node_get_child_count(conds) != 1) {
			ctx->error = "NOT operator requires one condition";
			return FALSE;
		}
		for (child = json_tree_node_get_child(conds); child != NULL;
		     child = json_tree_node_get_next(child)) {
			struct jmap_filter_node *sub = NULL;
			if (!jmap_filter_parse(child, pool, &sub, ctx))
				return FALSE;
			if (node->left == NULL) {
				node->left = sub;
			} else if (node->kind == JMAP_FILTER_NOT ||
				   node->right != NULL) {
				ctx->error = "too many filter conditions";
				return FALSE;
			} else {
				node->right = sub;
			}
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
			cond = p_new(pool, struct jmap_filter_node, 1);
			cond->kind = JMAP_FILTER_CONDITION;
			cond->op = JMAP_CMP_EQ;
			p_array_init(&cond->values, pool, 2);
			if (strcmp(key, "inMailboxOtherThan") == 0 &&
			    json_tree_node_is_array(child)) {
				struct json_tree_node *item;
				cond->field = p_strdup(pool, key);
				for (item = json_tree_node_get_child(child);
				     item != NULL;
				     item = json_tree_node_get_next(item)) {
					val = jmap_json_str(item);
					if (val == NULL ||
					    strlen(val) > JMAP_FILTER_MAX_STRING ||
					    strpbrk(val, "\r\n") != NULL) {
						ctx->error =
							"invalid FilterCondition";
						return FALSE;
					}
					val = p_strdup(pool, val);
					array_append(&cond->values,
						     &val, 1);
				}
			} else if (strcmp(key, "inMailbox") == 0 ||
				   jmap_filter_valid_field(key, FALSE) ||
				   jmap_filter_valid_field(key, TRUE)) {
				val = jmap_json_str(child);
				if (val == NULL ||
				    strlen(val) > JMAP_FILTER_MAX_STRING ||
				    strpbrk(val, "\r\n") != NULL) {
					ctx->error = "invalid FilterCondition";
					return FALSE;
				}
				cond->field = p_strdup(pool, key);
				cond->value = p_strdup(pool, val);
				cond->bool_value = (strcmp(val, "true") == 0);
				if (strcmp(key, "inMailboxOtherThan") == 0)
					array_append(&cond->values,
						     &cond->value, 1);
			} else {
				ctx->error = "invalid FilterCondition";
				return FALSE;
			}
			array_append(&nodes, &cond, 1);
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
			ctx->error = "invalid FilterCondition";
			return FALSE;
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

static bool jmap_filter_eval_cond(const struct jmap_filter_node *node,
				  const struct jmap_email_record *email,
				  const struct jmap_mailbox_record *mailbox,
				  const ARRAY_TYPE(jmap_mailbox_record) *mailboxes)
{
	const char *field = node->field;
	enum jmap_compare_op op = node->op;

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
				/* At least one mailbox outside the exclusion set. */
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
			return jmap_filter_str_cmp(op, email->body_value, node->value);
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
		if (strcmp(field, "parentId") == 0)
			return jmap_filter_str_cmp(op, mailbox->parent_id, node->value);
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
			     const ARRAY_TYPE(jmap_mailbox_record) *mailboxes)
{
	bool left;

	if (node == NULL)
		return TRUE;
	switch (node->kind) {
	case JMAP_FILTER_CONDITION:
		return jmap_filter_eval_cond(node, email, mailbox, mailboxes);
	case JMAP_FILTER_AND:
		left = jmap_filter_eval(node->left, email, mailbox, mailboxes);
		return left && jmap_filter_eval(node->right, email, mailbox,
						mailboxes);
	case JMAP_FILTER_OR:
		left = jmap_filter_eval(node->left, email, mailbox, mailboxes);
		return left || jmap_filter_eval(node->right, email, mailbox,
						mailboxes);
	case JMAP_FILTER_NOT:
		return !jmap_filter_eval(node->left, email, mailbox, mailboxes);
	}
	return FALSE;
}

bool jmap_filter_eval_email(const struct jmap_filter_node *node,
			    const struct jmap_email_record *rec,
			    const ARRAY_TYPE(jmap_mailbox_record) *mailboxes)
{
	return jmap_filter_eval(node, rec, NULL, mailboxes);
}

bool jmap_filter_eval_mailbox(const struct jmap_filter_node *node,
			      const struct jmap_mailbox_record *rec)
{
	return jmap_filter_eval(node, NULL, rec, NULL);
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
	struct json_tree_node *list;
	unsigned int i;

	memset(&fctx, 0, sizeof(fctx));
	if (!jmap_filter_parse(jmap_json_member(args, "filter"),
			       pool_datastack_create(), &filter, &fctx) ||
	    filter == NULL) {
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
			      &mailboxes, &error) < 0) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	list = json_tree_node_add_array(response_args, "list");
	for (i = 0; i < array_count(&records); i++) {
		const struct jmap_email_record *rec = array_idx(&records, i);
		struct json_tree_node *item, *part;
		if (!jmap_filter_eval_email(filter, rec, &mailboxes))
			continue;
		item = json_tree_node_add_object(list, NULL);
		(void)json_tree_node_add_string(item, "emailId", rec->id);
		part = json_tree_node_add_object(
			json_tree_node_add_array(item, "subject"), NULL);
		(void)json_tree_node_add_number_int(part, "from", 0);
		(void)json_tree_node_add_string(part, "value",
			jmap_snippet(rec->subject));
		part = json_tree_node_add_object(
			json_tree_node_add_array(item, "body"), NULL);
		(void)json_tree_node_add_number_int(part, "from", 0);
		(void)json_tree_node_add_string(part, "value",
			jmap_snippet(rec->body_value));
	}
}
