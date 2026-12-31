/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include <stdio.h>
#include "array.h"
#include "hex-binary.h"
#include "mail-storage.h"
#include "mailbox-list-iter.h"
#include "sha2.h"
#include "str.h"
#include "jmap-dispatch.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-mailbox.h"
#include <stdio.h>
#include "jmap-state.h"
#include "jmap-request.h"
#include "jmap-state.h"

#include <string.h>

ARRAY_DEFINE_TYPE(mailbox_info, struct mailbox_info);

const char *jmap_mailbox_role_from_special_use(const char *special_use)
{
	if (special_use == NULL)
		return NULL;
	if (strcmp(special_use, "\\Inbox") == 0 ||
	    strcmp(special_use, "\\INBOX") == 0)
		return "inbox";
	if (strcmp(special_use, "\\Sent") == 0)
		return "sent";
	if (strcmp(special_use, "\\Drafts") == 0)
		return "drafts";
	if (strcmp(special_use, "\\Trash") == 0)
		return "trash";
	if (strcmp(special_use, "\\Junk") == 0)
		return "junk";
	if (strcmp(special_use, "\\Archive") == 0)
		return "archive";
	return NULL;
}

const char *jmap_mailbox_id_from_guid(const guid_128_t guid)
{
	return t_strconcat("mb_", binary_to_hex(guid, sizeof(guid_128_t)), NULL);
}

static bool jmap_mb_want(const struct json_tree_node *properties,
			 const char *name)
{
	struct json_tree_node *child;

	if (properties == NULL || !json_tree_node_is_array(properties))
		return TRUE;
	for (child = json_tree_node_get_child(properties); child != NULL;
	     child = json_tree_node_get_next(child)) {
		const char *prop = jmap_json_str(child);
		if (prop != NULL && strcmp(prop, name) == 0)
			return TRUE;
	}
	return FALSE;
}

struct json_tree *
jmap_mailbox_serialize_filtered(const struct jmap_mailbox_record *rec,
				const struct json_tree_node *properties)
{
	struct json_tree_node *root, *rights;
	struct json_tree *tree;
	bool writable = !rec->readonly;

	if (!json_tree_create_object(&root))
		return NULL;
	tree = json_tree_node_get_tree(root);

	(void)json_tree_node_add_string(root, "id", rec->id);
	if (jmap_mb_want(properties, "name"))
		(void)json_tree_node_add_string(root, "name", rec->name);
	if (jmap_mb_want(properties, "parentId")) {
		if (rec->parent_id != NULL)
			(void)json_tree_node_add_string(root, "parentId",
							rec->parent_id);
		else
			(void)json_tree_node_add_null(root, "parentId");
	}
	if (jmap_mb_want(properties, "role")) {
		if (rec->role != NULL)
			(void)json_tree_node_add_string(root, "role", rec->role);
		else
			(void)json_tree_node_add_null(root, "role");
	}
	if (jmap_mb_want(properties, "unreadEmails"))
		(void)json_tree_node_add_number_int(root, "unreadEmails",
						    rec->unread_emails);
	if (jmap_mb_want(properties, "totalEmails"))
		(void)json_tree_node_add_number_int(root, "totalEmails",
						    rec->total_emails);
	if (jmap_mb_want(properties, "unreadThreads"))
		(void)json_tree_node_add_number_int(root, "unreadThreads",
						    rec->unread_threads);
	if (jmap_mb_want(properties, "totalThreads"))
		(void)json_tree_node_add_number_int(root, "totalThreads",
						    rec->total_threads);
	if (!jmap_mb_want(properties, "myRights"))
		return tree;
	rights = json_tree_node_add_object(root, "myRights");
	(void)json_tree_node_add_boolean(rights, "mayReadItems", TRUE);
	(void)json_tree_node_add_boolean(rights, "mayAddItems", writable);
	(void)json_tree_node_add_boolean(rights, "mayRemoveItems", writable);
	(void)json_tree_node_add_boolean(rights, "maySetSeen", writable);
	(void)json_tree_node_add_boolean(rights, "maySetKeywords", writable);
	(void)json_tree_node_add_boolean(rights, "mayCreateChild", writable);
	(void)json_tree_node_add_boolean(rights, "mayRename", writable);
	(void)json_tree_node_add_boolean(rights, "mayDelete", writable);
	(void)json_tree_node_add_boolean(rights, "maySubmit", writable);
	if (jmap_mb_want(properties, "isSubscribed"))
		(void)json_tree_node_add_boolean(root, "isSubscribed",
						 rec->is_subscribed);
	if (jmap_mb_want(properties, "sortOrder"))
		(void)json_tree_node_add_number_int(root, "sortOrder",
						    rec->sort_order);
	return tree;
}

struct json_tree *jmap_mailbox_serialize(const struct jmap_mailbox_record *rec)
{
	return jmap_mailbox_serialize_filtered(rec, NULL);
}

static const char *jmap_mailbox_id_file(const char *state_dir,
					const char *account_id)
{
	return t_strconcat(state_dir, "/jmap-mailbox-ids-",
			   jmap_state_account_hash(account_id), NULL);
}

const char *jmap_mailbox_load_id(const char *state_dir,
				 const char *account_id,
				 const char *vname)
{
	FILE *f;
	char line[512];
	const char *id = NULL;

	if (state_dir == NULL || account_id == NULL || vname == NULL)
		return NULL;
	f = fopen(jmap_mailbox_id_file(state_dir, account_id), "r");
	if (f == NULL)
		return NULL;
	while (fgets(line, sizeof(line), f) != NULL) {
		char v[256], i[128];

		if (sscanf(line, "%255s %127s", v, i) == 2 &&
		    strcmp(v, vname) == 0) {
			id = p_strdup(pool_datastack_create(), i);
			break;
		}
	}
	(void)fclose(f);
	return id;
}

void jmap_mailbox_store_id(const char *state_dir, const char *account_id,
			   const char *vname, const char *id)
{
	FILE *f, *in;
	char line[512];
	string_t *out = t_str_new(4096);

	if (state_dir == NULL || account_id == NULL || vname == NULL ||
	    id == NULL)
		return;
	in = fopen(jmap_mailbox_id_file(state_dir, account_id), "r");
	if (in != NULL) {
		while (fgets(line, sizeof(line), in) != NULL) {
			char v[256], i[128];

			if (sscanf(line, "%255s %127s", v, i) == 2 &&
			    strcmp(v, vname) == 0)
				continue;
			str_append(out, line);
		}
		(void)fclose(in);
	}
	str_printfa(out, "%s %s\n", vname, id);
	f = fopen(jmap_mailbox_id_file(state_dir, account_id), "w");
	if (f != NULL) {
		(void)fwrite(str_data(out), 1, str_len(out), f);
		(void)fclose(f);
	}
}

void jmap_mailbox_remove_id(const char *state_dir, const char *account_id,
			    const char *vname)
{
	FILE *f, *in;
	char line[512];
	string_t *out = t_str_new(4096);

	if (state_dir == NULL || account_id == NULL || vname == NULL)
		return;
	in = fopen(jmap_mailbox_id_file(state_dir, account_id), "r");
	if (in == NULL)
		return;
	while (fgets(line, sizeof(line), in) != NULL) {
		char v[256], i[128];

		if (sscanf(line, "%255s %127s", v, i) == 2 &&
		    strcmp(v, vname) == 0)
			continue;
		str_append(out, line);
	}
	(void)fclose(in);
	f = fopen(jmap_mailbox_id_file(state_dir, account_id), "w");
	if (f != NULL) {
		(void)fwrite(str_data(out), 1, str_len(out), f);
		(void)fclose(f);
	}
}

static const char *jmap_mailbox_basename(const char *vname, char sep)
{
	const char *p = strrchr(vname, sep);

	return p == NULL ? vname : p + 1;
}

static const char *jmap_mailbox_parent_vname(const char *vname, char sep)
{
	const char *p = strrchr(vname, sep);

	return p == NULL ? NULL : t_strndup(vname, (size_t)(p - vname));
}

static const char *jmap_mailbox_sort_file(const char *state_dir,
					  const char *account_id)
{
	return t_strconcat(state_dir, "/jmap-mailbox-sort-", 
			   jmap_state_account_hash(account_id), NULL);
}

static unsigned int jmap_mailbox_sort_load(const char *state_dir,
					  const char *account_id,
					  const char *id)
{
	FILE *f;

	if (state_dir == NULL || account_id == NULL || id == NULL)
		return 0;
	f = fopen(jmap_mailbox_sort_file(state_dir, account_id), "r");
	unsigned int val = 0;
	char line[256];

	if (f == NULL)
		return 0;
	while (fgets(line, sizeof(line), f) != NULL) {
		char mid[128];
		unsigned int v;

		if (sscanf(line, "%127s %u", mid, &v) == 2 &&
		    strcmp(mid, id) == 0) {
			val = v;
			break;
		}
	}
	(void)fclose(f);
	return val;
}

void jmap_mailbox_sort_store(const char *state_dir,
				    const char *account_id,
				    const char *id, unsigned int val)
{
	FILE *f;

	if (state_dir == NULL || account_id == NULL || id == NULL)
		return;
	char *buf = NULL;
	size_t len = 0;
	FILE *in;
	char line[256];
	string_t *out = t_str_new(4096);

	in = fopen(jmap_mailbox_sort_file(state_dir, account_id), "r");
	if (in != NULL) {
		while (fgets(line, sizeof(line), in) != NULL) {
			char mid[128];
			unsigned int v;

			if (sscanf(line, "%127s %u", mid, &v) == 2 &&
			    strcmp(mid, id) == 0)
				continue;
			str_append(out, line);
		}
		(void)fclose(in);
	}
	str_printfa(out, "%s %u\n", id, val);
	f = fopen(jmap_mailbox_sort_file(state_dir, account_id), "w");
	if (f != NULL) {
		(void)fwrite(str_data(out), 1, str_len(out), f);
		(void)fclose(f);
	}
	(void)buf;
	(void)len;
}

int jmap_mailbox_list(struct mail_user *user, pool_t pool,
		      const char *state_dir, const char *account_id,
		      ARRAY_TYPE(jmap_mailbox_record) *records_r,
		      const char **error_r)
{
	fprintf(stderr, "MB_LIST start\n");
	ARRAY_TYPE(const_string) patterns;
	ARRAY_TYPE(mailbox_info) infos;
	static const char *pattern = "*";
	struct mailbox_list_iterate_context *iter;
	const struct mailbox_info *info;
	ARRAY_TYPE(jmap_mailbox_record) collected;
	unsigned int i, count;

	t_array_init(&patterns, 2);
	array_append(&patterns, &pattern, 1);
	array_append_zero(&patterns);
	t_array_init(&infos, 16);
	iter = mailbox_list_iter_init_namespaces(user->namespaces,
		array_front(&patterns), MAIL_NAMESPACE_TYPE_PRIVATE,
		MAILBOX_LIST_ITER_NO_AUTO_BOXES | MAILBOX_LIST_ITER_RETURN_SUBSCRIBED |
		MAILBOX_LIST_ITER_RETURN_SPECIALUSE);
	fprintf(stderr, "MB_LIST init ok\n");
	while ((info = mailbox_list_iter_next(iter)) != NULL) {
		struct mailbox_info copy = *info;

		if ((info->flags & (MAILBOX_NOSELECT | MAILBOX_NONEXISTENT)) != 0)
			continue;
		copy.vname = p_strdup(pool, info->vname);
		copy.special_use = info->special_use == NULL ? NULL :
			p_strdup(pool, info->special_use);
		array_append(&infos, &copy, 1);
	}
	if (mailbox_list_iter_deinit(&iter) < 0) {
		*error_r = "Failed to list mailboxes";
		return -1;
	}

	count = array_count(&infos);
	p_array_init(&collected, pool, count + 1);
	for (i = 0; i < count; i++) {
		struct mailbox *box;
		struct mailbox_status status;
		struct mailbox_metadata metadata;
		struct jmap_mailbox_record *rec;
		string_t *state = t_str_new(128);
		char sep;

		info = array_idx(&infos, i);
		box = mailbox_alloc_for_user(user, info->vname, 0);
		if (mailbox_open(box) < 0 ||
		    mailbox_sync(box, MAILBOX_SYNC_FLAG_FULL_READ) < 0 ||
		    mailbox_get_status(box, STATUS_MESSAGES | STATUS_UNSEEN |
					   STATUS_UIDVALIDITY |
					   STATUS_HIGHESTMODSEQ, &status) < 0 ||
		    mailbox_get_metadata(box, MAILBOX_METADATA_GUID,
					 &metadata) < 0) {
			fprintf(stderr, "MB_LIST fail %s\n", info->vname);
			mailbox_free(&box);
			continue;
		}
		fprintf(stderr, "MB_LIST open ok %s parent_vname=%s\n",
			info->vname, info->vname);
		sep = mailbox_list_get_hierarchy_sep(info->ns->list);
		rec = array_append_space(&collected);
		{
			const char *stored = jmap_mailbox_load_id(state_dir,
				account_id, info->vname);
			if (stored != NULL)
				rec->id = p_strdup(pool, stored);
			else {
				rec->id = p_strdup(pool,
					jmap_mailbox_id_from_guid(metadata.guid));
				jmap_mailbox_store_id(state_dir, account_id,
					info->vname, rec->id);
			}
		}
		rec->name = p_strdup(pool, jmap_mailbox_basename(info->vname, sep));
		rec->vname = p_strdup(pool, info->vname);
		{
			const char *role = jmap_mailbox_role_from_special_use(
				info->special_use);
			if (role == NULL && strcasecmp(info->vname, "INBOX") == 0)
				role = "inbox";
			rec->role = p_strdup(pool, role);
		}
		rec->total_emails = status.messages;
		rec->unread_emails = status.unseen;
		/* Thread count is approximated 1:1 with messages for Maildir. */
		rec->total_threads = status.messages;
		rec->unread_threads = status.unseen;
		rec->is_subscribed = TRUE;
		rec->readonly = mailbox_is_readonly(box);
		rec->sep = sep;
		rec->sort_order = jmap_mailbox_sort_load(state_dir, account_id, rec->id);
		if (rec->sort_order == 0)
			rec->sort_order = i;
		str_printfa(state, "%u:%llu:%llu", status.uidvalidity,
			    (unsigned long long)status.highest_modseq,
			    (unsigned long long)status.messages);
		rec->state = p_strdup(pool, str_c(state));
		mailbox_free(&box);
	}

	/* Resolve parentId from the parent mailbox's GUID-derived ID. */
	count = array_count(&collected);
	for (i = 0; i < count; i++) {
		struct jmap_mailbox_record *rec = array_idx_modifiable(&collected, i);
		const char *parent_vname =
			jmap_mailbox_parent_vname(rec->vname, rec->sep);
		unsigned int j;

		if (parent_vname == NULL)
			continue;
		for (j = 0; j < count; j++) {
			const struct jmap_mailbox_record *cand =
				array_idx(&collected, j);
			if (strcmp(cand->vname, parent_vname) == 0) {
				rec->parent_id = cand->id;
				break;
			}
		}
	}

	*records_r = collected;
	return 0;
}

const char *jmap_mailbox_state(pool_t pool, const char *state_dir,
			       const char *account_id,
			       const ARRAY_TYPE(jmap_mailbox_record) *records,
			       ARRAY_TYPE(const_string) *ids_r)
{
	const struct jmap_mailbox_record *rec;
	ARRAY_TYPE(const_string) entries;
	unsigned int i, count = array_count(records);
	const char *state;

	t_array_init(&entries, count);
	p_array_init(ids_r, pool, count);
	for (i = 0; i < count; i++) {
		const char *entry, *id;
		rec = array_idx(records, i);
		entry = t_strdup_printf("%s:%s:%s:%s", rec->id, rec->name,
			rec->parent_id == NULL ? "" : rec->parent_id,
			rec->state);
		id = rec->id;
		array_append(&entries, &entry, 1);
		array_append(ids_r, &id, 1);
	}
	state = jmap_state_compute(pool, "mb",
		array_count(&entries) == 0 ? NULL : array_front(&entries),
		count);
	jmap_state_journal_put(state_dir, account_id, state,
		array_count(ids_r) == 0 ? NULL : array_front(ids_r),
		array_count(ids_r));
	return state;
}

void jmap_mailbox_get_handler(const struct jmap_dispatch_ctx *ctx,
			      const struct json_tree_node *args,
			      struct json_tree_node *response_args,
			      struct json_tree *tree ATTR_UNUSED,
			      struct json_tree_node *created_ids ATTR_UNUSED,
			      struct json_tree_node *method_responses ATTR_UNUSED,
			      const char *call_id ATTR_UNUSED)
{
	ARRAY_TYPE(jmap_mailbox_record) records;
	ARRAY_TYPE(const_string) requested_ids;
	const struct json_tree_node *ids_node;
	const struct json_tree_node *properties =
		jmap_json_member(args, "properties");
	const struct jmap_mailbox_record *rec;
	const char *error = NULL, *id;
	struct json_tree_node *list, *not_found;
	bool ids_all;
	unsigned int i, j;

	if (properties != NULL && !json_tree_node_is_null(properties)) {
		struct json_tree_node *child;
		if (!json_tree_node_is_array(properties)) {
			jmap_set_method_error(response_args,
				JMAP_ERROR_INVALID_REQUEST,
				"properties must be an array or null", call_id);
			return;
		}
		for (child = json_tree_node_get_child(properties); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (jmap_json_str(child) == NULL) {
				jmap_set_method_error(response_args,
					JMAP_ERROR_INVALID_REQUEST,
					"properties entries must be strings",
					call_id);
				return;
			}
		}
	}
	if (ctx->mail_user == NULL) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			"Storage unavailable", call_id);
		return;
	}
	if (jmap_mailbox_list(ctx->mail_user, pool_datastack_create(),
			      ctx->state_dir, ctx->account_id,
			      &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error, call_id);
		return;
	}
	{
		ARRAY_TYPE(const_string) ids;
		(void)json_tree_node_add_string(response_args, "state",
			jmap_mailbox_state(pool_datastack_create(), ctx->state_dir,
					   ctx->account_id, &records, &ids));
	}
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	t_array_init(&requested_ids, 16);
	ids_node = jmap_json_member(args, "ids");
	ids_all = ids_node == NULL || json_tree_node_is_null(ids_node);
	if (!ids_all) {
		struct json_tree_node *child;
		if (!json_tree_node_is_array(ids_node)) {
			jmap_set_method_error(response_args,
				JMAP_ERROR_INVALID_ARGUMENTS,
				"ids must be an array of Id", call_id);
			return;
		}
		for (child = json_tree_node_get_child(ids_node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			id = jmap_json_str(child);
			if (id == NULL) {
				jmap_set_method_error(response_args,
					JMAP_ERROR_INVALID_ARGUMENTS,
					"ids entries must be Id strings", call_id);
				return;
			}
			array_append(&requested_ids, &id, 1);
		}
	}
	for (i = 0; i < array_count(&records); i++) {
		bool wanted = ids_all;

		rec = array_idx(&records, i);
		for (j = 0; j < array_count(&requested_ids); j++) {
			const char *const *req = array_idx(&requested_ids, j);
			if (strcmp(*req, rec->id) == 0) {
				wanted = TRUE;
				break;
			}
		}
		if (!wanted)
			continue;
		{
			struct json_tree *mbox =
				jmap_mailbox_serialize_filtered(rec, properties);
			if (mbox != NULL) {
				(void)jmap_json_copy_node(list, NULL,
					json_tree_get_root(mbox));
				json_tree_unref(&mbox);
			}
		}
	}
	if (array_count(&requested_ids) > 0) {
		for (j = 0; j < array_count(&requested_ids); j++) {
			const char *const *req = array_idx(&requested_ids, j);
			bool found = FALSE;
			for (i = 0; i < array_count(&records); i++) {
				rec = array_idx(&records, i);
				if (strcmp(*req, rec->id) == 0) {
					found = TRUE;
					break;
				}
			}
			if (!found)
				(void)json_tree_node_add_string(not_found, NULL, *req);
		}
	}
}
