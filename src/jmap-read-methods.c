/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "str.h"
#include "jmap-email.h"
#include "jmap-errors.h"
#include "jmap-filter.h"
#include "jmap-json.h"
#include "jmap-mailbox.h"
#include "jmap-read-methods.h"
#include <stdio.h>
#include <stdio.h>
#include <stdio.h>
#include "jmap-request.h"
#include "jmap-state.h"

#include <stdlib.h>
#include <string.h>


static bool jmap_query_filter_valid(const struct json_tree_node *args,
				    pool_t pool, struct jmap_filter_node **root_r,
				    struct json_tree_node *response_args,
				    const char *call_id)
{
	struct jmap_filter_context fctx;
	memset(&fctx, 0, sizeof(fctx));
	if (!jmap_filter_parse(jmap_json_member(args, "filter"), pool,
			       root_r, &fctx)) {
		jmap_set_method_error(response_args, JMAP_ERROR_INVALID_REQUEST,
					   fctx.error, call_id);
		return FALSE;
	}
	return TRUE;
}

static const char *jmap_arg_str(const struct json_tree_node *args,
				const char *key)
{
	return jmap_json_str(jmap_json_member(args, key));
}

static bool jmap_arg_number(const struct json_tree_node *node, intmax_t *val_r)
{
	return jmap_json_intmax(node, val_r);
}

static unsigned int jmap_arg_uint(const struct json_tree_node *args,
				  const char *key, unsigned int def)
{
	const struct json_tree_node *node = jmap_json_member(args, key);
	intmax_t val;

	if (!jmap_arg_number(node, &val) || val < 0 || val > UINT_MAX)
		return def;
	return (unsigned int)val;
}

static int jmap_arg_int(const struct json_tree_node *args,
			const char *key, int def)
{
	const struct json_tree_node *node = jmap_json_member(args, key);
	intmax_t val;

	if (!jmap_arg_number(node, &val) ||
	    val < INT_MIN || val > INT_MAX)
		return def;
	return (int)val;
}

const char *jmap_email_state(pool_t pool, const char *state_dir,
				    const char *account_id,
				    const ARRAY_TYPE(jmap_email_record) *records,
				    ARRAY_TYPE(const_string) *ids_r)
{
	ARRAY_TYPE(const_string) entries;
	unsigned int count = array_count(records);
	const char *state;

	jmap_email_state_entries(pool, records, &entries);
	p_array_init(ids_r, pool, count);
	for (unsigned int i = 0; i < count; i++) {
		const char *id = ((const struct jmap_email_record *)
			array_idx(records, i))->id;
		array_append(ids_r, &id, 1);
	}
	state = jmap_state_compute(pool, "em",
		array_count(&entries) == 0 ? NULL : array_front(&entries),
		count);
	jmap_state_journal_put(state_dir, account_id, state,
		array_count(ids_r) == 0 ? NULL : array_front(ids_r),
		array_count(ids_r));
	return state;
}

static void jmap_changes_common(struct json_tree_node *responses ATTR_UNUSED,
				struct json_tree_node *response_args,
				const struct json_tree_node *args,
				const char *call_id, const char *new_state,
				ARRAY_TYPE(const_string) *current_ids,
				const char *state_dir, const char *account_id,
				unsigned int max_changes)
{
	const char *since = jmap_arg_str(args, "sinceState");
	ARRAY_TYPE(const_string) old_ids;
	bool has_more = FALSE;

	if (since == NULL || strcmp(since, new_state) == 0) {
		(void)json_tree_node_add_string(response_args, "oldState",
			since == NULL ? new_state : since);
		(void)json_tree_node_add_string(response_args, "newState", new_state);
		(void)json_tree_node_add_boolean(response_args,
			"hasMoreChanges", FALSE);
		(void)json_tree_node_add_array(response_args, "created");
		(void)json_tree_node_add_array(response_args, "updated");
		(void)json_tree_node_add_array(response_args, "destroyed");
		return;
	}
	if (jmap_state_journal_get(pool_datastack_create(), state_dir,
				   account_id, since, &old_ids) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
			"Cannot calculate changes from the given sinceState",
			call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "oldState", since);
	(void)json_tree_node_add_string(response_args, "newState", new_state);
	jmap_state_add_changes(response_args, &old_ids, current_ids,
			       max_changes, &has_more);
}

static bool jmap_add_pagination(struct json_tree_node *args,
				const char *const *ids, unsigned int count,
				const struct json_tree_node *query_args)
{
	int position = jmap_arg_int(query_args, "position", 0);
	int anchor_offset = jmap_arg_int(query_args, "anchorOffset", 0);
	unsigned int limit = jmap_arg_uint(query_args, "limit", 64);
	const char *anchor = jmap_arg_str(query_args, "anchor");
	struct json_tree_node *result;
	unsigned int start, end, i;

	if (anchor != NULL) {
		bool found = FALSE;
		for (i = 0; i < count; i++) {
			if (strcmp(ids[i], anchor) == 0) {
				intmax_t idx = (intmax_t)i + (intmax_t)anchor_offset;
				if (idx < 0)
					idx = 0;
				if (idx > INT_MAX)
					idx = INT_MAX;
				position = (int)idx;
				found = TRUE;
				break;
			}
		}
		if (!found)
			return FALSE;
	}
	result = json_tree_node_add_array(args, "ids");
	if (limit > JMAP_MAX_QUERY_LIMIT)
		limit = JMAP_MAX_QUERY_LIMIT;
	if (position < 0) {
		int from_end = count == 0 ? 0 : (int)count + position;
		start = from_end < 0 ? 0 : (unsigned int)from_end;
	} else {
		start = (unsigned int)position > count ? count :
			(unsigned int)position;
	}
	end = start + limit < count ? start + limit : count;
	for (i = start; i < end; i++)
		(void)json_tree_node_add_string(result, NULL, ids[i]);
	(void)json_tree_node_add_number_int(args, "position", start);
	(void)json_tree_node_add_number_int(args, "total", count);
	return TRUE;
}

static int jmap_str_cmp_rev(const char *const *a, const char *const *b)
{
	return -strcmp(*a, *b);
}

static void jmap_query_changes_add(struct json_tree_node *args,
				   const char *const *old_ids,
				   unsigned int old_count,
				   const char *const *new_ids,
				   unsigned int new_count,
				   unsigned int max_changes)
{
	struct json_tree_node *added =
		json_tree_node_add_array(args, "added");
	struct json_tree_node *removed =
		json_tree_node_add_array(args, "removed");
	unsigned int i, j, emitted = 0;

	for (i = 0; i < new_count; i++) {
		bool found = FALSE;
		for (j = 0; j < old_count; j++) {
			if (strcmp(old_ids[j], new_ids[i]) == 0) {
				found = TRUE;
				break;
			}
		}
		if (!found && emitted < max_changes) {
			struct json_tree_node *item =
				json_tree_node_add_object(added, NULL);
			(void)json_tree_node_add_string(item, "id", new_ids[i]);
			(void)json_tree_node_add_number_int(item, "index", i);
			emitted++;
		}
	}
	for (i = 0; i < old_count; i++) {
		bool found = FALSE;
		for (j = 0; j < new_count; j++) {
			if (strcmp(new_ids[j], old_ids[i]) == 0) {
				found = TRUE;
				break;
			}
		}
		if (!found && emitted < max_changes) {
			(void)json_tree_node_add_string(removed, NULL, old_ids[i]);
			emitted++;
		}
	}
	(void)json_tree_node_add_number_int(args, "total", new_count);
	(void)json_tree_node_add_boolean(args, "canCalculateChanges", TRUE);
}

void jmap_mailbox_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_mailbox_record) records;
	ARRAY_TYPE(const_string) ids;
	const char *error = NULL, *state;
	pool_t pool = pool_alloconly_create("mbc", 4096);

	if (ctx->mail_user == NULL ||
	    jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir,
			      ctx->account_id, &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	state = jmap_mailbox_state(pool, ctx->state_dir, ctx->account_id,
				   &records, &ids);

	jmap_changes_common(method_responses, response_args, args, call_id, state, &ids,
			    ctx->state_dir, ctx->account_id,
			    jmap_arg_uint(args, "maxChanges",
					  JMAP_MAX_CHANGES));
}

void jmap_mailbox_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_mailbox_record) records;
	ARRAY_TYPE(const_string) ids;
	const char *error = NULL, *state;
	unsigned int count;
	pool_t pool = pool_alloconly_create("mbq", 4096);


	if (ctx->mail_user == NULL ||
	    jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir,
			      ctx->account_id, &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	state = jmap_mailbox_state(pool, ctx->state_dir, ctx->account_id,
				   &records, &ids);
	count = array_count(&ids);
	{
		struct jmap_filter_node *filter = NULL;
		if (!jmap_query_filter_valid(args, pool, &filter,
					     response_args, call_id))
			return;
		fprintf(stderr, "MBQ filter parsed rfc_field=%s rfc_value=%s\n",
			filter == NULL || filter->rfc_field == NULL ? "(null)" :
			filter->rfc_field,
			filter == NULL || filter->rfc_value == NULL ? "(null)" :
			filter->rfc_value);
		if (filter != NULL) {
			ARRAY_TYPE(const_string) filtered;
			unsigned int i;
			p_array_init(&filtered, pool_datastack_create(), count);
			for (i = 0; i < count; i++) {
				const struct jmap_mailbox_record *r =
					array_idx(&records, i);
				fprintf(stderr, "MBQ eval %s parent=%s\n",
					r->id,
					r->parent_id == NULL ? "(null)" :
					r->parent_id);
				if (jmap_filter_eval_mailbox(filter, r)) {
					const char *id = r->id;
					fprintf(stderr, "MBQ match %s\n", id);
					array_append(&filtered, &id, 1);
				}
			}
			ids = filtered;
		}
	}
	count = array_count(&ids);
	fprintf(stderr, "MBQ before sort count=%u\n", count);
	{
		unsigned int i;
		const char **idp = array_get_modifiable(&ids, &count);
		const struct json_tree_node *sort =
			jmap_json_member(args, "sort");
		if (sort != NULL && json_tree_node_is_array(sort) &&
		    json_tree_node_get_child_count(sort) > 0 && count > 1) {
			/* bubble sort by sort criteria (small synthetic sets) */
			for (i = 0; i < count - 1; i++) {
				for (unsigned int j = i + 1; j < count; j++) {
					const struct jmap_mailbox_record *a = NULL, *b = NULL;
					unsigned int k;
					for (k = 0; k < array_count(&records); k++) {
						const struct jmap_mailbox_record *r =
							array_idx(&records, k);
						if (strcmp(r->id, idp[i]) == 0) a = r;
						if (strcmp(r->id, idp[j]) == 0) b = r;
					}
					if (a == NULL || b == NULL) continue;
					{
						struct json_tree_node *crit;
						int cmp = 0;
						for (crit = json_tree_node_get_child(sort);
						     crit != NULL && cmp == 0;
						     crit = json_tree_node_get_next(crit)) {
							const char *prop = jmap_arg_str(crit, "property");
							bool asc = json_tree_node_get_type(
								jmap_json_member(crit,
									"isAscending")) == JSON_TYPE_TRUE;
							if (prop == NULL) continue;
							if (strcmp(prop, "name") == 0)
								cmp = strcasecmp(a->name, b->name);
							else if (strcmp(prop, "sortOrder") == 0)
								cmp = a->sort_order < b->sort_order ? -1 :
									(a->sort_order > b->sort_order ? 1 : 0);
							if (cmp != 0 && !asc)
								cmp = -cmp;
						}
						if (cmp > 0) {
							const char *tmp = idp[i];
							idp[i] = idp[j];
							idp[j] = tmp;
						}
					}
				}
			}
		} else
			array_sort(&ids, jmap_str_cmp_rev);
	}
	jmap_state_journal_put_query(ctx->state_dir, ctx->account_id, state,
		count == 0 ? NULL : array_front(&ids), count);
	(void)json_tree_node_add_string(response_args, "state", state);
	(void)json_tree_node_add_string(response_args, "queryState", state);
	(void)json_tree_node_add_boolean(response_args,
		"canCalculateChanges", TRUE);
	if (!jmap_add_pagination(response_args,
		count == 0 ? NULL : array_front(&ids), count, args)) {
		jmap_set_method_error(response_args, JMAP_ERROR_ANCHOR_NOT_FOUND,
			"anchor not found in query results", call_id);
	}
}

void jmap_mailbox_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	const char *since = jmap_arg_str(args, "sinceQueryState");
	ARRAY_TYPE(jmap_mailbox_record) records;
	ARRAY_TYPE(const_string) ids, old_ids;
	const char *error = NULL, *state;
	unsigned int count;
	pool_t pool = pool_alloconly_create("mbqc", 4096);
	struct jmap_filter_node *filter = NULL;

	if (ctx->mail_user == NULL ||
	    jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir,
			      ctx->account_id, &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	state = jmap_mailbox_state(pool, ctx->state_dir, ctx->account_id,
				   &records, &ids);
	if (!jmap_query_filter_valid(args, pool, &filter, response_args, call_id))
		return;
	if (filter != NULL) {
		ARRAY_TYPE(const_string) filtered;
		unsigned int i;

		p_array_init(&filtered, pool, array_count(&ids));
		for (i = 0; i < array_count(&ids); i++) {
			const struct jmap_mailbox_record *r =
				array_idx(&records, i);
			if (jmap_filter_eval_mailbox(filter, r)) {
				const char *id = r->id;
				array_append(&filtered, &id, 1);
			}
		}
		ids = filtered;
	}
	{
		const struct json_tree_node *sort = jmap_json_member(args, "sort");
		unsigned int c = array_count(&ids);
		const char **idp = array_get_modifiable(&ids, &c);
		if (sort != NULL && json_tree_node_is_array(sort) &&
		    json_tree_node_get_child_count(sort) > 0 && c > 1) {
			unsigned int i, j;
			for (i = 0; i < c - 1; i++) {
				for (j = i + 1; j < c; j++) {
					const struct jmap_mailbox_record *a = NULL, *b = NULL;
					unsigned int k;
					for (k = 0; k < array_count(&records); k++) {
						const struct jmap_mailbox_record *r =
							array_idx(&records, k);
						if (strcmp(r->id, idp[i]) == 0) a = r;
						if (strcmp(r->id, idp[j]) == 0) b = r;
					}
					if (a == NULL || b == NULL) continue;
					{
						struct json_tree_node *crit;
						int cmp = 0;
						for (crit = json_tree_node_get_child(sort);
						     crit != NULL && cmp == 0;
						     crit = json_tree_node_get_next(crit)) {
							const char *prop = jmap_arg_str(crit, "property");
							bool asc = json_tree_node_get_type(
								jmap_json_member(crit,
									"isAscending")) == JSON_TYPE_TRUE;
							if (prop == NULL) continue;
							if (strcmp(prop, "name") == 0)
								cmp = strcasecmp(a->name, b->name);
							else if (strcmp(prop, "sortOrder") == 0)
								cmp = a->sort_order < b->sort_order ? -1 :
									(a->sort_order > b->sort_order ? 1 : 0);
							if (cmp != 0 && !asc)
								cmp = -cmp;
						}
						if (cmp > 0) {
							const char *tmp = idp[i];
							idp[i] = idp[j];
							idp[j] = tmp;
						}
					}
				}
			}
		} else
			array_sort(&ids, jmap_str_cmp_rev);
	}
	count = array_count(&ids);
	jmap_state_journal_put_query(ctx->state_dir, ctx->account_id, state,
		count == 0 ? NULL : array_front(&ids), count);
	if (since == NULL || strcmp(since, state) == 0) {
		(void)json_tree_node_add_string(response_args, "oldQueryState",
			since == NULL ? state : since);
		(void)json_tree_node_add_string(response_args, "newQueryState",
						state);
		(void)json_tree_node_add_array(response_args, "added");
		(void)json_tree_node_add_array(response_args, "removed");
		(void)json_tree_node_add_number_int(response_args, "total",
						    count);
		(void)json_tree_node_add_boolean(response_args,
			"canCalculateChanges", TRUE);
		return;
	}
	if (jmap_state_journal_get_query(pool_datastack_create(), ctx->state_dir,
					 ctx->account_id, since, &old_ids) < 0 &&
	    jmap_state_journal_get(pool_datastack_create(), ctx->state_dir,
				   ctx->account_id, since, &old_ids) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
			"Cannot calculate query changes from sinceQueryState",
			call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "oldQueryState", since);
	(void)json_tree_node_add_string(response_args, "newQueryState", state);
	jmap_query_changes_add(response_args,
		array_count(&old_ids) == 0 ? NULL : array_front(&old_ids),
		array_count(&old_ids),
		count == 0 ? NULL : array_front(&ids), count,
		jmap_arg_uint(args, "maxChanges", JMAP_MAX_QUERY_LIMIT));
}

void jmap_email_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(const_string) ids;
	const char *error = NULL, *state;

	if (ctx->mail_user == NULL ||
	    jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	state = jmap_email_state(pool_datastack_create(), ctx->state_dir,
				 ctx->account_id, &records, &ids);
	jmap_changes_common(method_responses, response_args, args, call_id, state, &ids,
			    ctx->state_dir, ctx->account_id,
			    jmap_arg_uint(args, "maxChanges", JMAP_MAX_CHANGES));
}

static struct jmap_email_sort_ctx {
	const struct jmap_email_record *records;
	unsigned int count;
	const struct json_tree_node *sort;
} jmap_email_sort_ctx;

static const struct jmap_email_record *
jmap_email_record_by_id(const char *id)
{
	unsigned int i;

	for (i = 0; i < jmap_email_sort_ctx.count; i++) {
		const struct jmap_email_record *rec =
			jmap_email_sort_ctx.records + i;
		if (strcmp(rec->id, id) == 0)
			return rec;
	}
	return NULL;
}

static bool jmap_has_keyword(const struct jmap_email_record *rec,
			     const char *kw)
{
	const char *const *keywords;
	unsigned int i, count = array_count(&rec->keywords);

	keywords = array_get(&rec->keywords, &count);
	for (i = 0; i < count; i++) {
		if (strcmp(keywords[i], kw) == 0)
			return TRUE;
	}
	return FALSE;
}

static int jmap_email_prop_cmp(const struct jmap_email_record *a,
			       const struct jmap_email_record *b,
			       const char *prop, const char *value)
{
	if (strcmp(prop, "receivedAt") == 0)
		return a->received_at < b->received_at ? -1 :
			(a->received_at > b->received_at ? 1 : 0);
	if (strcmp(prop, "sentAt") == 0)
		return a->sent_at < b->sent_at ? -1 :
			(a->sent_at > b->sent_at ? 1 : 0);
	if (strcmp(prop, "size") == 0)
		return a->size < b->size ? -1 : (a->size > b->size ? 1 : 0);
	if (strcmp(prop, "hasAttachment") == 0)
		return (int)a->has_attachment - (int)b->has_attachment;
	if (strcmp(prop, "hasKeyword") == 0 && value != NULL)
		return (int)jmap_has_keyword(a, value) -
			(int)jmap_has_keyword(b, value);
	if (strcmp(prop, "subject") == 0)
		return strcasecmp(a->subject == NULL ? "" : a->subject,
				  b->subject == NULL ? "" : b->subject);
	if (strcmp(prop, "from") == 0)
		return strcasecmp(a->from == NULL ? "" : a->from,
				  b->from == NULL ? "" : b->from);
	if (strcmp(prop, "to") == 0)
		return strcasecmp(a->to == NULL ? "" : a->to,
				  b->to == NULL ? "" : b->to);
	if (strcmp(prop, "id") == 0)
		return strcmp(a->id, b->id);
	return 0;
}

static int jmap_email_sort_cmp(const void *p1, const void *p2)
{
	const char *id1 = *(const char *const *)p1;
	const char *id2 = *(const char *const *)p2;
	const struct jmap_email_record *a = jmap_email_record_by_id(id1);
	const struct jmap_email_record *b = jmap_email_record_by_id(id2);
	struct json_tree_node *child;

	if (a == NULL || b == NULL || jmap_email_sort_ctx.sort == NULL)
		return -strcmp(id1, id2);
	for (child = json_tree_node_get_child(jmap_email_sort_ctx.sort);
	     child != NULL; child = json_tree_node_get_next(child)) {
		const char *prop = jmap_arg_str(child, "property");
		const char *value = jmap_arg_str(child, "keyword");
		if (value == NULL)
			value = jmap_arg_str(child, "value");
		bool ascending = json_tree_node_get_type(
			jmap_json_member(child, "isAscending")) == JSON_TYPE_TRUE;
		int cmp;

		if (prop == NULL)
			continue;
		cmp = jmap_email_prop_cmp(a, b, prop, value);
		if (cmp != 0)
			return ascending ? cmp : -cmp;
	}
	return -strcmp(id1, id2);
}

static void jmap_email_sort_ids(const struct jmap_email_record *records,
				unsigned int rec_count,
				const struct json_tree_node *sort,
				ARRAY_TYPE(const_string) *ids)
{
	unsigned int count = array_count(ids);

	if (sort == NULL || !json_tree_node_is_array(sort) ||
	    json_tree_node_get_child_count(sort) == 0 || count == 0) {
		array_sort(ids, jmap_str_cmp_rev);
		return;
	}
	memset(&jmap_email_sort_ctx, 0, sizeof(jmap_email_sort_ctx));
	jmap_email_sort_ctx.records = records;
	jmap_email_sort_ctx.count = rec_count;
	jmap_email_sort_ctx.sort = sort;
	qsort(array_get_modifiable(ids, &count), count, sizeof(const char *),
	      jmap_email_sort_cmp);
}

static const struct jmap_email_record *
jmap_email_record_find(const struct jmap_email_record *records,
		       unsigned int count, const char *id)
{
	for (unsigned int i = 0; i < count; i++) {
		const struct jmap_email_record *rec = records + i;
		if (strcmp(rec->id, id) == 0)
			return rec;
	}
	return NULL;
}

static void jmap_email_collapse_threads(
	const struct jmap_email_record *records, unsigned int rec_count,
	ARRAY_TYPE(const_string) *ids)
{
	ARRAY_TYPE(const_string) collapsed, seen;
	const char *const *arr;
	unsigned int count;

	arr = array_get(ids, &count);
	p_array_init(&collapsed, pool_datastack_create(), count);
	p_array_init(&seen, pool_datastack_create(), count);
	for (unsigned int i = 0; i < count; i++) {
		const struct jmap_email_record *rec =
			jmap_email_record_find(records, rec_count, arr[i]);
		const char *tid = rec == NULL || rec->thread_id == NULL ?
			arr[i] : rec->thread_id;
		bool found = FALSE;
		for (unsigned int j = 0; j < array_count(&seen); j++) {
			if (strcmp(*array_idx(&seen, j), tid) == 0) {
				found = TRUE;
				break;
			}
		}
		if (found)
			continue;
		array_append(&collapsed, &arr[i], 1);
		array_append(&seen, &tid, 1);
	}
	*ids = collapsed;
}

static bool jmap_email_query_ids(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	ARRAY_TYPE(jmap_email_record) *records_r,
	ARRAY_TYPE(const_string) *ids_r,
	const char **email_state_r, const char **query_state_r,
	struct json_tree_node *response_args, const char *call_id)
{
	const char *error = NULL, *state;
	unsigned int count;

	if (ctx->mail_user == NULL ||
	    jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    records_r, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return FALSE;
	}
	{
		ARRAY_TYPE(const_string) all_ids;
		p_array_init(&all_ids, pool_datastack_create(),
			     array_count(records_r));
		for (unsigned int i = 0; i < array_count(records_r); i++) {
			const char *id = ((const struct jmap_email_record *)
				array_idx(records_r, i))->id;
			array_append(&all_ids, &id, 1);
		}
		state = jmap_email_state(pool_datastack_create(), ctx->state_dir,
					 ctx->account_id, records_r, &all_ids);
		*ids_r = all_ids;
	}
	count = array_count(ids_r);
	{
		struct jmap_filter_node *filter = NULL;
		if (!jmap_query_filter_valid(args, pool_datastack_create(),
					     &filter, response_args, call_id))
			return FALSE;
		if (filter != NULL) {
			ARRAY_TYPE(jmap_mailbox_record) mailboxes;
			ARRAY_TYPE(const_string) filtered;
			if (jmap_mailbox_list(ctx->mail_user,
					      pool_datastack_create(),
					      ctx->state_dir, ctx->account_id,
					      &mailboxes, &error) < 0) {
				jmap_set_method_error(response_args,
					JMAP_ERROR_SERVER_ERROR, error, call_id);
				return FALSE;
			}
			p_array_init(&filtered, pool_datastack_create(), count);
			for (unsigned int i = 0; i < count; i++) {
				if (jmap_filter_eval_email_all(filter,
					array_idx(records_r, i), &mailboxes,
					records_r)) {
					const struct jmap_email_record *r =
						array_idx(records_r, i);
					const char *id = r->id;
					array_append(&filtered, &id, 1);
				}
			}
			*ids_r = filtered;
		}
	}
	{
		unsigned int rec_count;
		const struct jmap_email_record *recs =
			array_get(records_r, &rec_count);
		jmap_email_sort_ids(recs, rec_count,
			jmap_json_member(args, "sort"), ids_r);
		{
			const struct json_tree_node *collapse =
				jmap_json_member(args, "collapseThreads");
			if (collapse != NULL && json_tree_node_is_true(collapse))
				jmap_email_collapse_threads(recs, rec_count,
							    ids_r);
		}
	}
	*email_state_r = state;
	*query_state_r = state;
	return TRUE;
}

void jmap_email_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(const_string) ids;
	const char *state, *query_state;
	unsigned int count;

	if (!jmap_email_query_ids(ctx, args, &records, &ids,
				  &state, &query_state, response_args, call_id))
		return;
	count = array_count(&ids);
	jmap_state_journal_put_query(ctx->state_dir, ctx->account_id, query_state,
		count == 0 ? NULL : array_front(&ids), count);
	(void)json_tree_node_add_string(response_args, "state", state);
	(void)json_tree_node_add_string(response_args, "queryState",
					query_state);
	(void)json_tree_node_add_boolean(response_args,
		"canCalculateChanges", TRUE);
	if (!jmap_add_pagination(response_args,
		count == 0 ? NULL : array_front(&ids), count, args)) {
		jmap_set_method_error(response_args, JMAP_ERROR_ANCHOR_NOT_FOUND,
			"anchor not found in query results", call_id);
	}
}

void jmap_email_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	const char *since = jmap_arg_str(args, "sinceQueryState");
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(const_string) ids, old_ids;
	const char *email_state, *query_state;
	unsigned int count;

	if (!jmap_email_query_ids(ctx, args, &records, &ids,
				  &email_state, &query_state,
				  response_args, call_id))
		return;
	count = array_count(&ids);
	jmap_state_journal_put_query(ctx->state_dir, ctx->account_id, query_state,
		count == 0 ? NULL : array_front(&ids), count);
	if (since == NULL || strcmp(since, query_state) == 0) {
		(void)json_tree_node_add_string(response_args, "oldQueryState",
			since == NULL ? query_state : since);
		(void)json_tree_node_add_string(response_args, "newQueryState",
						query_state);
		(void)json_tree_node_add_array(response_args, "added");
		(void)json_tree_node_add_array(response_args, "removed");
		(void)json_tree_node_add_number_int(response_args, "total",
						    count);
		(void)json_tree_node_add_boolean(response_args,
			"canCalculateChanges", TRUE);
		return;
	}
	if (jmap_state_journal_get_query(pool_datastack_create(), ctx->state_dir,
					 ctx->account_id, since, &old_ids) < 0 &&
	    jmap_state_journal_get(pool_datastack_create(), ctx->state_dir,
				   ctx->account_id, since, &old_ids) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
			"Cannot calculate query changes from sinceQueryState",
			call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "oldQueryState", since);
	(void)json_tree_node_add_string(response_args, "newQueryState",
					query_state);
	jmap_query_changes_add(response_args,
		array_count(&old_ids) == 0 ? NULL : array_front(&old_ids),
		array_count(&old_ids),
		count == 0 ? NULL : array_front(&ids), count,
		jmap_arg_uint(args, "maxChanges", JMAP_MAX_QUERY_LIMIT));
}

void jmap_thread_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_email_record) records;
	const struct jmap_email_record *rec;
	const char *error = NULL;
	struct json_tree_node *list, *not_found;
	const struct json_tree_node *ids_node = jmap_json_member(args, "ids");
	unsigned int i;

	if (ctx->mail_user == NULL ||
	    jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	{
		ARRAY_TYPE(const_string) entries, tids;
		pool_t pool = pool_datastack_create();
		t_array_init(&entries, array_count(&records));
		p_array_init(&tids, pool, array_count(&records));
		for (unsigned int i = 0; i < array_count(&records); i++) {
			const struct jmap_email_record *r =
				array_idx(&records, i);
			const char *entry = t_strdup_printf("%s:%s",
				r->thread_id, r->id);
			const char *tid = r->thread_id;
			array_append(&entries, &entry, 1);
			array_append(&tids, &tid, 1);
		}
		{
			const char *thread_state = jmap_state_compute(pool, "th",
				array_count(&entries) == 0 ? NULL :
				array_front(&entries),
				array_count(&entries));
			jmap_state_journal_put(ctx->state_dir, ctx->account_id,
				thread_state,
				array_count(&tids) == 0 ? NULL :
				array_front(&tids),
				array_count(&tids));
			(void)json_tree_node_add_string(response_args, "state",
				thread_state);
		}
	}
	/* Collect unique thread ids requested. */
	{
		ARRAY_TYPE(const_string) requested;
		bool ids_all = ids_node == NULL || json_tree_node_is_null(ids_node);

		t_array_init(&requested, 16);
		if (!ids_all && json_tree_node_is_array(ids_node)) {
			struct json_tree_node *c;
			for (c = json_tree_node_get_child(ids_node); c != NULL;
			     c = json_tree_node_get_next(c)) {
				const char *tid = jmap_json_str(c);
				if (tid != NULL)
					array_append(&requested, &tid, 1);
			}
		}
		if (ids_all) {
			/* Return all unique threads. */
			ARRAY_TYPE(const_string) seen;
			t_array_init(&seen, 16);
			for (i = 0; i < array_count(&records); i++) {
				rec = array_idx(&records, i);
				bool already = FALSE;
				for (unsigned int s = 0; s < array_count(&seen); s++) {
					if (strcmp(*array_idx(&seen, s),
						   rec->thread_id) == 0) {
						already = TRUE;
						break;
					}
				}
				if (already)
					continue;
				{
					const char *tid = rec->thread_id;
					array_append(&seen, &tid, 1);
				}
				{
					struct json_tree_node *thread =
						json_tree_node_add_object(list, NULL);
					(void)json_tree_node_add_string(thread, "id",
						rec->thread_id);
					{
						struct json_tree_node *emails =
							json_tree_node_add_array(
								thread, "emailIds");
						/* add all emails in this thread */
						for (unsigned int j = 0;
						     j < array_count(&records);
						     j++) {
							const struct jmap_email_record *r2 =
								array_idx(&records, j);
							if (strcmp(r2->thread_id,
								rec->thread_id) == 0)
								(void)json_tree_node_add_string(
									emails, NULL, r2->id);
						}
					}
				}
			}
		} else {
			for (unsigned int r = 0; r < array_count(&requested); r++) {
				const char *tid = *array_idx(&requested, r);
				bool found = FALSE;
				for (i = 0; i < array_count(&records); i++) {
					rec = array_idx(&records, i);
					if (strcmp(rec->thread_id, tid) != 0)
						continue;
					if (!found) {
						struct json_tree_node *thread =
							json_tree_node_add_object(
								list, NULL);
						(void)json_tree_node_add_string(
							thread, "id", rec->thread_id);
						{
							struct json_tree_node *emails =
								json_tree_node_add_array(
									thread, "emailIds");
							for (unsigned int j = 0;
							     j < array_count(&records);
							     j++) {
								const struct jmap_email_record *r2 =
									array_idx(&records, j);
								if (strcmp(r2->thread_id,
									rec->thread_id) == 0)
									(void)json_tree_node_add_string(
										emails, NULL, r2->id);
							}
						}
						found = TRUE;
					}
				}
				if (!found)
					(void)json_tree_node_add_string(not_found, NULL, tid);
			}
		}
	}
}

void jmap_thread_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(const_string) entries, ids;
	const struct jmap_email_record *rec;
	const char *error = NULL, *state;
	unsigned int i, count;

	if (ctx->mail_user == NULL ||
	    jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error == NULL ? "Storage unavailable" : error, call_id);
		return;
	}
	count = array_count(&records);
	t_array_init(&entries, count);
	p_array_init(&ids, pool_datastack_create(), count);
	for (i = 0; i < count; i++) {
		const char *entry, *id;
		rec = array_idx(&records, i);
		entry = t_strdup_printf("%s:%s", rec->thread_id, rec->id);
		id = rec->thread_id;
		array_append(&entries, &entry, 1);
		array_append(&ids, &id, 1);
	}
	state = jmap_state_compute(pool_datastack_create(), "th",
		count == 0 ? NULL : array_front(&entries), count);
	jmap_state_journal_put(ctx->state_dir, ctx->account_id, state,
		count == 0 ? NULL : array_front(&ids), count);
	jmap_changes_common(method_responses, response_args, args, call_id, state, &ids,
			    ctx->state_dir, ctx->account_id,
			    jmap_arg_uint(args, "maxChanges", JMAP_MAX_CHANGES));
}
