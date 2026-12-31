/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "istream.h"
#include "mail-storage.h"
#include "mail-search.h"
#include "mail-search-build.h"
#include "str.h"
#include "jmap-blob.h"
#include "jmap-email.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-mailbox.h"
#include "jmap-read-methods.h"
#include "jmap-request.h"
#include "jmap-state.h"
#include "jmap-write-methods.h"

#include <stdlib.h>
#include <string.h>

#define JMAP_MAX_WRITE_OBJECTS 64U

/* Derive the same message GUID used by jmap_email_list() so created IDs match
   subsequent Email/get and Email/changes results. */
static const char *jmap_saved_email_guid(struct mail_user *user,
					 const char *vname, uint32_t uid,
					 const char *mbox_id, pool_t pool)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mail_search_args *sargs;
	struct mail_search_context *sctx;
	struct mailbox_transaction_context *t;
	struct mail *mail;
	const char *guid = NULL;

	if (mailbox_open(box) < 0 ||
	    mailbox_sync(box, MAILBOX_SYNC_FLAG_FULL_READ) < 0) {
		mailbox_free(&box);
		return NULL;
	}
	sargs = mail_search_build_init();
	mail_search_build_add_all(sargs);
	mail_search_args_init(sargs, box, FALSE, NULL);
	t = mailbox_transaction_begin(box, 0, __func__);
	sctx = mailbox_search_init(t, sargs, NULL, 0, NULL);
	while (mailbox_search_next(sctx, &mail)) {
		if (mail->uid != uid)
			continue;
		(void)mail_get_special(mail, MAIL_FETCH_GUID, &guid);
		break;
	}
	(void)mailbox_search_deinit(&sctx);
	mailbox_transaction_rollback(&t);
	mail_search_args_deinit(sargs);
	mail_search_args_unref(&sargs);
	mailbox_free(&box);
	if (guid == NULL || guid[0] == '\0')
		guid = t_strdup_printf("%s:%u", mbox_id, uid);
	return p_strdup(pool, guid);
}

static const char *jmap_arg_str(const struct json_tree_node *args,
				const char *key)
{
	return jmap_json_str(jmap_json_member(args, key));
}

static bool jmap_header_safe(const char *str)
{
	return str == NULL || strpbrk(str, "\r\n") == NULL;
}

static bool jmap_find_mailbox_vname(struct mail_user *user, pool_t pool,
				    const char *id, const char **vname_r,
				    const char **error_r)
{
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const struct jmap_mailbox_record *rec;
	unsigned int i;

	if (jmap_mailbox_list(user, pool, &mailboxes, error_r) < 0)
		return FALSE;
	for (i = 0; i < array_count(&mailboxes); i++) {
		rec = array_idx(&mailboxes, i);
		if (strcmp(rec->id, id) == 0) {
			*vname_r = p_strdup(pool, rec->vname);
			return TRUE;
		}
	}
	*vname_r = NULL;
	return TRUE;
}

static const char *jmap_source_mailbox_vname(pool_t pool,
	const ARRAY_TYPE(jmap_mailbox_record) *mailboxes,
	const struct json_tree_node *mailbox_ids)
{
	struct json_tree_node *member;

	if (mailbox_ids == NULL || !json_tree_node_is_object(mailbox_ids))
		return NULL;
	member = json_tree_node_get_child(mailbox_ids);
	if (member == NULL)
		return NULL;
	{
		const char *id = json_tree_node_get_name(member);
		const struct jmap_mailbox_record *rec;
		unsigned int i;
		for (i = 0; i < array_count(mailboxes); i++) {
			rec = array_idx(mailboxes, i);
			if (strcmp(rec->id, id) == 0)
				return p_strdup(pool, rec->vname);
		}
	}
	return NULL;
}

static int jmap_save_raw_message(struct mail_user *user, const char *vname,
				 const char *data, size_t size,
				 const char **error_r)
{
	struct mailbox *box;
	struct mailbox_transaction_context *t;
	struct mail_save_context *save_ctx;
	struct istream *input;
	int ret, status = -1;

	box = mailbox_alloc_for_user(user, vname, 0);
	if (mailbox_open(box) < 0) {
		*error_r = t_strdup_printf("Cannot open mailbox %s", vname);
		mailbox_free(&box);
		return -1;
	}
	input = i_stream_create_from_data(data, size);
	t = mailbox_transaction_begin(box, MAILBOX_TRANSACTION_FLAG_EXTERNAL,
				       __func__);
	save_ctx = mailbox_save_alloc(t);
	if (mailbox_save_begin(&save_ctx, input) == 0) {
		do {
			if (mailbox_save_continue(save_ctx) < 0) {
				mailbox_save_cancel(&save_ctx);
				break;
			}
			ret = i_stream_read(input);
		} while (ret > 0);
		if (ret == -1 && input->stream_errno == 0)
			status = mailbox_save_finish(&save_ctx);
	}
	i_stream_unref(&input);
	if (status < 0) {
		mailbox_transaction_rollback(&t);
		*error_r = "Failed to save message";
	} else if (mailbox_transaction_commit(&t) < 0) {
		status = -1;
		*error_r = "Failed to commit message";
	} else {
		(void)mailbox_sync(box, 0);
	}
	mailbox_free(&box);
	return status;
}

static const char *jmap_build_message(pool_t pool,
	const struct json_tree_node *args, size_t max_size)
{
	const char *subject = jmap_arg_str(args, "subject");
	const char *from = jmap_arg_str(args, "from");
	const char *to = jmap_arg_str(args, "to");
	const struct json_tree_node *body_values =
		jmap_json_member(args, "bodyValues");
	string_t *msg = t_str_new(512);
	const char *body = "";

	if (!jmap_header_safe(subject) || !jmap_header_safe(from) ||
	    !jmap_header_safe(to)) {
		return NULL;
	}
	if (body_values != NULL && json_tree_node_is_object(body_values)) {
		struct json_tree_node *part = json_tree_node_get_child(body_values);
		if (part != NULL) {
			const char *val = jmap_json_str(
				jmap_json_member(part, "value"));
			if (val != NULL)
				body = val;
		}
	}
	str_append(msg, "From: ");
	str_append(msg, from == NULL ? "synthetic@example.invalid" : from);
	str_append(msg, "\r\nTo: ");
	str_append(msg, to == NULL ? "alice@example.invalid" : to);
	str_append(msg, "\r\nSubject: ");
	str_append(msg, subject == NULL ? "(no subject)" : subject);
	{
		static unsigned int sequence = 0;
		str_printfa(msg,
			"\r\nMessage-ID: <jmap-%ld-%u-%u@example.invalid>\r\n"
			"Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n\r\n",
			(long)time(NULL), (unsigned int)getpid(), ++sequence);
	}
	str_append(msg, body);
	if (str_len(msg) > max_size)
		return NULL;
	return p_strdup(pool, str_c(msg));
}

static bool jmap_state_matches(struct mail_user *user, pool_t pool,
			       const char *kind, const char *if_in_state,
			       const char *state_dir, const char *account_id)
{
	ARRAY_TYPE(jmap_mailbox_record) mboxes;
	ARRAY_TYPE(jmap_email_record) emails;
	ARRAY_TYPE(const_string) ids;
	const char *error = NULL, *state;

	if (if_in_state == NULL)
		return TRUE;
	if (strcmp(kind, "mb") == 0) {
		if (jmap_mailbox_list(user, pool, &mboxes, &error) < 0)
			return FALSE;
		state = jmap_mailbox_state(pool, state_dir, account_id,
					   &mboxes, &ids);
	} else {
		ARRAY_TYPE(const_string) entries;
		unsigned int count;
		if (jmap_email_list(user, pool, &emails, &error) < 0)
			return FALSE;
		count = array_count(&emails);
		jmap_email_state_entries(pool, &emails, &entries);
		state = jmap_state_compute(pool, "em",
			count == 0 ? NULL : array_front(&entries), count);
	}
	return strcmp(state, if_in_state) == 0;
}

static void jmap_mailbox_set_add_new_state(
	const struct jmap_dispatch_ctx *ctx, pool_t pool,
	struct json_tree_node *response_args, const char *old_state);

void jmap_mailbox_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id)
{
	struct json_tree_node *created, *not_created,
		*updated, *not_updated, *destroyed, *not_destroyed;
	struct json_tree_node *node;
	const char *error = NULL, *if_in_state = jmap_arg_str(args, "ifInState");
	pool_t pool = pool_datastack_create();
	ARRAY_TYPE(jmap_mailbox_record) mb_records;
	ARRAY_TYPE(const_string) mb_ids;
	const char *old_state = NULL;

	if (ctx->mail_user == NULL ||
	    !jmap_state_matches(ctx->mail_user, pool, "mb", if_in_state,
				ctx->state_dir, ctx->account_id)) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_STATE_MISMATCH,
			"ifInState does not match", call_id);
		return;
	}
	if (jmap_mailbox_list(ctx->mail_user, pool, &mb_records, &error) == 0)
		old_state = jmap_mailbox_state(pool, ctx->state_dir,
					       ctx->account_id, &mb_records,
					       &mb_ids);
	(void)json_tree_node_add_string(response_args, "oldState",
		old_state == NULL ? "" : old_state);
	created = json_tree_node_add_object(response_args, "created");
	not_created = json_tree_node_add_object(response_args, "notCreated");
	updated = json_tree_node_add_array(response_args, "updated");
	not_updated = json_tree_node_add_object(response_args, "notUpdated");
	destroyed = json_tree_node_add_array(response_args, "destroyed");
	not_destroyed = json_tree_node_add_object(response_args, "notDestroyed");

	node = jmap_json_member(args, "create");
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *client_id = json_tree_node_get_name(child);
			const char *name = jmap_arg_str(child, "name");
			const char *parent_id = jmap_arg_str(child, "parentId");
			const char *vname = name;
			struct mailbox *box;
			struct mailbox_metadata metadata;

			if (name == NULL || name[0] == '\0' ||
			    strpbrk(name, "/.") != NULL || strlen(name) > 255) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid mailbox name");
				continue;
			}
			if (parent_id != NULL) {
				const char *parent_vname = NULL;
				if (!jmap_find_mailbox_vname(ctx->mail_user, pool,
							parent_id, &parent_vname, &error) ||
				    parent_vname == NULL) {
					jmap_add_object_error(not_created, client_id,
						JMAP_ERROR_NOT_FOUND,
						"Unknown parentId");
					continue;
				}
				vname = t_strconcat(parent_vname, ".", name, NULL);
			}
			{
				bool duplicate = FALSE;
				unsigned int mi;
				for (mi = 0; mi < array_count(&mb_records); mi++) {
					const struct jmap_mailbox_record *r =
						array_idx(&mb_records, mi);
					if (strcmp(r->vname, vname) == 0) {
						duplicate = TRUE;
						break;
					}
				}
				if (duplicate) {
					jmap_add_object_error(not_created,
						client_id,
						JMAP_ERROR_ALREADY_EXISTS,
						"Mailbox already exists");
					continue;
				}
			}
			box = mailbox_alloc_for_user(ctx->mail_user, vname, 0);
			if (mailbox_create(box, NULL, FALSE) < 0 ||
			    mailbox_open(box) < 0 ||
			    mailbox_get_metadata(box, MAILBOX_METADATA_GUID,
						 &metadata) < 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Cannot create mailbox");
				mailbox_free(&box);
				continue;
			}
			{
				const char *id = p_strdup(pool,
					jmap_mailbox_id_from_guid(metadata.guid));
				struct json_tree_node *obj =
					json_tree_node_add_object(created, client_id);
				(void)json_tree_node_add_string(obj, "id", id);
				(void)json_tree_node_add_string(obj, "name", name);
				(void)json_tree_node_add_string(created_ids,
					client_id, id);
			}
			mailbox_free(&box);
		}
	}
	node = jmap_json_member(args, "update");
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = json_tree_node_get_name(child);
			const char *name = jmap_arg_str(child, "name");
			const char *vname = NULL, *dest_vname = NULL;

			if (!jmap_find_mailbox_vname(ctx->mail_user, pool, id,
							&vname, &error) ||
			    vname == NULL || name == NULL ||
			    strpbrk(name, "/.") != NULL) {
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_NOT_FOUND,
					"Mailbox or target name not valid");
				continue;
			}
			{
				const char *dot = strrchr(vname, '.');
				dest_vname = dot == NULL ? name :
					t_strdup_printf("%.*s.%s",
						(int)(dot - vname), vname, name);
			}
			{
				struct mailbox *src =
					mailbox_alloc_for_user(ctx->mail_user,
							       vname, 0);
				struct mailbox *dst =
					mailbox_alloc_for_user(ctx->mail_user,
							       dest_vname, 0);
				if (mailbox_rename(src, dst) < 0) {
					jmap_add_object_error(not_updated, id,
						JMAP_ERROR_INVALID_REQUEST,
						"Cannot rename mailbox");
				} else {
					(void)json_tree_node_add_string(updated, NULL,
									id);
				}
				mailbox_free(&src);
				mailbox_free(&dst);
			}
		}
	}
	node = jmap_json_member(args, "destroy");
	if (node != NULL && json_tree_node_is_array(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = jmap_json_str(child);
			const char *vname = NULL;
			struct mailbox *box;

			if (id == NULL ||
			    !jmap_find_mailbox_vname(ctx->mail_user, pool, id,
							&vname, &error) ||
			    vname == NULL) {
				jmap_add_object_error(not_destroyed,
					id == NULL ? "" : id,
					JMAP_ERROR_NOT_FOUND, "Unknown mailbox");
				continue;
			}
			box = mailbox_alloc_for_user(ctx->mail_user, vname, 0);
			if (mailbox_delete(box) < 0) {
				jmap_add_object_error(not_destroyed, id,
					JMAP_ERROR_INVALID_REQUEST,
					"Cannot delete mailbox");
			} else {
				(void)json_tree_node_add_string(destroyed, NULL, id);
			}
			mailbox_free(&box);
		}
	}
	jmap_mailbox_set_add_new_state(ctx, pool, response_args, old_state);
	(void)call_id;
}

bool jmap_find_email(struct mail_user *user, pool_t pool,
			    const char *email_id, const char **vname_r,
			    uint32_t *uid_r)
{
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const struct jmap_mailbox_record *mbox;
	const char *error = NULL;
	unsigned int i;

	if (jmap_mailbox_list(user, pool, &mailboxes, &error) < 0)
		return FALSE;
	for (i = 0; i < array_count(&mailboxes); i++) {
		struct mailbox *box;
		struct mail_search_args *sargs;
		struct mailbox_transaction_context *t;
		struct mail_search_context *sctx;
		struct mail *mail;
		bool found = FALSE;

		mbox = array_idx(&mailboxes, i);
		box = mailbox_alloc_for_user(user, mbox->vname, 0);
		if (mailbox_open(box) < 0 ||
		    mailbox_sync(box, MAILBOX_SYNC_FLAG_FULL_READ) < 0) {
			mailbox_free(&box);
			continue;
		}
		sargs = mail_search_build_init();
		mail_search_build_add_all(sargs);
		mail_search_args_init(sargs, box, FALSE, NULL);
		t = mailbox_transaction_begin(box, 0, __func__);
		sctx = mailbox_search_init(t, sargs, NULL, 0, NULL);
		while (mailbox_search_next(sctx, &mail)) {
			const char *guid = NULL, *candidate;
			(void)mail_get_special(mail, MAIL_FETCH_GUID, &guid);
			if (guid == NULL || guid[0] == '\0')
				guid = t_strdup_printf("%s:%u", mbox->id,
						       mail->uid);
			candidate = jmap_email_id_from_guid(guid);
			if (strcmp(candidate, email_id) == 0) {
				*vname_r = p_strdup(pool, mbox->vname);
				*uid_r = mail->uid;
				found = TRUE;
				break;
			}
		}
		(void)mailbox_search_deinit(&sctx);
		(void)mailbox_transaction_commit(&t);
		mail_search_args_deinit(sargs);
		mail_search_args_unref(&sargs);
		mailbox_free(&box);
		if (found)
			return TRUE;
	}
	return FALSE;
}

int jmap_apply_email_flags(struct mail_user *user, pool_t pool ATTR_UNUSED,
				  const char *vname, uint32_t uid,
				  const char *const *keywords)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mailbox_transaction_context *t;
	struct mail *mail;
	struct mail_keywords *kw = NULL;
	int ret = -1;

	if (mailbox_open(box) < 0) {
		mailbox_free(&box);
		return -1;
	}
	t = mailbox_transaction_begin(box, 0, __func__);
	mail = mail_alloc(t, MAIL_FETCH_FLAGS, NULL);
	if (mail_set_uid(mail, uid) && keywords != NULL) {
		if (mailbox_keywords_create(box, keywords, &kw) == 0) {
			mail_update_keywords(mail, MODIFY_REPLACE, kw);
			mailbox_keywords_unref(&kw);
		}
		ret = 0;
	}
	mail_free(&mail);
	if (mailbox_transaction_commit(&t) < 0)
		ret = -1;
	if (ret == 0)
		(void)mailbox_sync(box, 0);
	mailbox_free(&box);
	return ret;
}

int jmap_expunge_email(struct mail_user *user,
			      const char *vname, uint32_t uid)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mailbox_transaction_context *t;
	struct mail *mail;
	int ret = -1;

	if (mailbox_open(box) < 0) {
		mailbox_free(&box);
		return -1;
	}
	t = mailbox_transaction_begin(box, 0, __func__);
	mail = mail_alloc(t, 0, NULL);
	if (mail_set_uid(mail, uid)) {
		mail_expunge(mail);
		ret = 0;
	}
	mail_free(&mail);
	if (mailbox_transaction_commit(&t) < 0)
		ret = -1;
	if (ret == 0)
		(void)mailbox_sync(box, MAILBOX_SYNC_FLAG_EXPUNGE);
	mailbox_free(&box);
	return ret;
}

static void jmap_mailbox_set_add_new_state(
	const struct jmap_dispatch_ctx *ctx, pool_t pool,
	struct json_tree_node *response_args, const char *old_state)
{
	ARRAY_TYPE(jmap_mailbox_record) records;
	ARRAY_TYPE(const_string) ids;
	const char *error = NULL;
	const char *state = old_state;

	if (jmap_mailbox_list(ctx->mail_user, pool, &records, &error) == 0)
		state = jmap_mailbox_state(pool, ctx->state_dir,
					   ctx->account_id, &records, &ids);
	(void)json_tree_node_add_string(response_args, "newState",
		state == NULL ? "" : state);
}

static void jmap_email_set_common(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, bool import_mode,
	struct json_tree_node *response_args,
	struct json_tree_node *created_ids, enum jmap_error_kind *error_r)
{
	struct json_tree_node *created, *not_created, *updated,
		*not_updated, *destroyed, *not_destroyed, *node;
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const char *error = NULL, *if_in_state = jmap_arg_str(args, "ifInState");
	const char *old_state = NULL;
	pool_t pool = pool_datastack_create();

	*error_r = JMAP_ERROR_INVALID_REQUEST;
	if (ctx->mail_user == NULL ||
	    !jmap_state_matches(ctx->mail_user, pool, "em", if_in_state,
				ctx->state_dir, ctx->account_id)) {
		*error_r = JMAP_ERROR_STATE_MISMATCH;
		return;
	}
	if (jmap_mailbox_list(ctx->mail_user, pool, &mailboxes, &error) < 0) {
		*error_r = JMAP_ERROR_SERVER_ERROR;
		return;
	}
	{
		ARRAY_TYPE(jmap_email_record) old_emails;
		ARRAY_TYPE(const_string) old_ids;
		if (jmap_email_list(ctx->mail_user, pool, &old_emails, &error) == 0)
			old_state = jmap_email_state(pool, ctx->state_dir,
						     ctx->account_id, &old_emails,
						     &old_ids);
	}
	(void)json_tree_node_add_string(response_args, "oldState",
		old_state == NULL ? "" : old_state);
	created = json_tree_node_add_object(response_args, "created");
	not_created = json_tree_node_add_object(response_args, "notCreated");
	updated = json_tree_node_add_array(response_args, "updated");
	not_updated = json_tree_node_add_object(response_args, "notUpdated");
	destroyed = json_tree_node_add_array(response_args, "destroyed");
	not_destroyed = json_tree_node_add_object(response_args, "notDestroyed");

	node = jmap_json_member(args, import_mode ? "emails" : "create");
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *client_id = json_tree_node_get_name(child);
			const char *vname = jmap_source_mailbox_vname(pool,
				&mailboxes, jmap_json_member(child, "mailboxIds"));
			const char *raw = NULL;
			char *uploaded = NULL;
			size_t raw_len = 0;
			struct mailbox *box;
			struct mailbox_metadata metadata;

			if (import_mode) {
				const char *blob_id = jmap_arg_str(child, "blobId");
				raw = jmap_arg_str(child, "raw");
				if (blob_id != NULL) {
					uploaded = jmap_blob_read_upload(
						ctx->state_dir, ctx->account_id,
						blob_id, &raw_len);
					raw = uploaded;
				}
				if (raw != NULL && uploaded == NULL)
					raw_len = strlen(raw);
			} else {
				raw = jmap_build_message(pool, child,
					(size_t)ctx->settings->jmap_max_request_size);
				if (raw != NULL)
					raw_len = strlen(raw);
			}

			if (vname == NULL) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Missing or unknown mailboxIds");
				continue;
			}
			if (raw == NULL || raw_len == 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid message payload");
				continue;
			}
			if (jmap_save_raw_message(ctx->mail_user, vname, raw,
						  raw_len, &error) < 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST, error);
				continue;
			}
			box = mailbox_alloc_for_user(ctx->mail_user, vname, 0);
			if (mailbox_open(box) < 0 ||
			    mailbox_get_metadata(box, MAILBOX_METADATA_GUID,
						 &metadata) < 0) {
				mailbox_free(&box);
				i_free(uploaded);
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_SERVER_ERROR,
					"Cannot read saved mailbox");
				continue;
			}
			{
				struct mailbox_status status;
				const char *guid, *id, *blob_id;
				struct json_tree_node *obj;
				if (mailbox_get_status(box, STATUS_UIDNEXT,
						       &status) < 0 ||
				    status.uidnext < 2)
					status.uidnext = 2;
				guid = jmap_saved_email_guid(ctx->mail_user,
					vname, status.uidnext - 1,
					jmap_mailbox_id_from_guid(
						metadata.guid), pool);
				id = jmap_email_id_from_guid(guid);
				blob_id = jmap_email_blob_id_from_guid(guid);
				obj = json_tree_node_add_object(created, client_id);
				(void)json_tree_node_add_string(obj, "id", id);
				(void)json_tree_node_add_string(obj, "blobId",
								blob_id);
				(void)json_tree_node_add_string(created_ids,
					client_id, id);
				{
				const struct json_tree_node *kw_node =
					jmap_json_member(child, "keywords");
				if (kw_node != NULL &&
				    json_tree_node_is_object(kw_node)) {
					ARRAY_TYPE(const_string) keywords;
					const struct json_tree_node *kw;
					const char *const *arr;

					t_array_init(&keywords, 8);
					for (kw = json_tree_node_get_child(kw_node);
					     kw != NULL;
					     kw = json_tree_node_get_next(kw)) {
						if (json_tree_node_is_true(kw)) {
							const char *name =
								json_tree_node_get_name(kw);
							array_append(&keywords, &name, 1);
						}
					}
					arr = array_count(&keywords) == 0 ? NULL :
						array_front(&keywords);
					(void)jmap_apply_email_flags(ctx->mail_user,
						pool, vname, status.uidnext - 1, arr);
				}
				}
			}
			mailbox_free(&box);
			i_free(uploaded);
		}
	}
	node = jmap_json_member(args, "update");
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = json_tree_node_get_name(child);
			const struct json_tree_node *kw_node =
				jmap_json_member(child, "keywords");
			const char *vname = NULL;
			uint32_t uid = 0;
			ARRAY_TYPE(const_string) keywords;
			const char *const *arr;
			unsigned int i, count;

			if (!jmap_find_email(ctx->mail_user, pool, id,
					     &vname, &uid) || kw_node == NULL ||
			    !json_tree_node_is_object(kw_node)) {
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_NOT_FOUND,
					"Unknown email or keywords");
				continue;
			}
			t_array_init(&keywords, 8);
			for (i = 0, count = json_tree_node_get_child_count(kw_node);
			     i < count; i++) {
				struct json_tree_node *m =
					json_tree_node_get_child(kw_node);
				unsigned int j;
				for (j = 0; j < i && m != NULL; j++)
					m = json_tree_node_get_next(m);
				if (m != NULL &&
				    json_tree_node_is_true(m)) {
					const char *kw = json_tree_node_get_name(m);
					array_append(&keywords, &kw, 1);
				}
			}
			arr = array_count(&keywords) == 0 ? NULL :
				array_front(&keywords);
			if (jmap_apply_email_flags(ctx->mail_user, pool, vname,
						   uid, arr) < 0)
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_SERVER_ERROR,
					"Failed to update keywords");
			else
				(void)json_tree_node_add_string(updated, NULL, id);
		}
	}
	node = jmap_json_member(args, "destroy");
	if (node != NULL && json_tree_node_is_array(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = jmap_json_str(child);
			const char *vname = NULL;
			uint32_t uid = 0;

			if (id == NULL ||
			    !jmap_find_email(ctx->mail_user, pool, id,
					     &vname, &uid)) {
				jmap_add_object_error(not_destroyed,
					id == NULL ? "" : id,
					JMAP_ERROR_NOT_FOUND, "Unknown email");
				continue;
			}
			if (jmap_expunge_email(ctx->mail_user, vname, uid) < 0)
				jmap_add_object_error(not_destroyed, id,
					JMAP_ERROR_SERVER_ERROR,
					"Failed to destroy email");
			else
				(void)json_tree_node_add_string(destroyed, NULL, id);
		}
	}
	{
		ARRAY_TYPE(jmap_email_record) new_emails;
		ARRAY_TYPE(const_string) new_ids;
		const char *new_state = old_state;
		if (jmap_email_list(ctx->mail_user, pool, &new_emails, &error) == 0)
			new_state = jmap_email_state(pool, ctx->state_dir,
						     ctx->account_id, &new_emails,
						     &new_ids);
		(void)json_tree_node_add_string(response_args, "newState",
			new_state == NULL ? "" : new_state);
	}
	*error_r = JMAP_ERROR_INVALID_REQUEST;
}

void jmap_email_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	enum jmap_error_kind kind = JMAP_ERROR_INVALID_REQUEST;

	jmap_email_set_common(ctx, args, FALSE, response_args, created_ids, &kind);
	if (kind != JMAP_ERROR_INVALID_REQUEST ||
	    json_tree_node_get_child_count(response_args) == 0) {
		jmap_set_method_error(response_args, kind,
			kind == JMAP_ERROR_STATE_MISMATCH ?
			"ifInState does not match" : "Invalid arguments",
			call_id);
	}
}

void jmap_email_import_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	enum jmap_error_kind kind = JMAP_ERROR_INVALID_REQUEST;

	jmap_email_set_common(ctx, args, TRUE, response_args,
			      created_ids, &kind);
	if (kind != JMAP_ERROR_INVALID_REQUEST ||
	    json_tree_node_get_child_count(response_args) == 0) {
		jmap_set_method_error(response_args, kind,
			kind == JMAP_ERROR_STATE_MISMATCH ?
			"ifInState does not match" : "Invalid arguments",
			call_id);
	}
}

void jmap_email_copy_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	(void)json_tree_node_add_object(response_args, "created");
	struct json_tree_node *not_created = json_tree_node_add_object(
		response_args, "notCreated");
	const char *to_account = jmap_arg_str(args, "toAccountId");
	const char *from_account = jmap_arg_str(args, "fromAccountId");
	const struct json_tree_node *create = jmap_json_member(args, "create");

	if ((to_account != NULL &&
	     strcmp(to_account, ctx->account_id) != 0) ||
	    (from_account != NULL &&
	     strcmp(from_account, ctx->account_id) != 0)) {
		if (create != NULL && json_tree_node_is_object(create)) {
			struct json_tree_node *child;
			for (child = json_tree_node_get_child(create);
			     child != NULL;
			     child = json_tree_node_get_next(child)) {
				jmap_add_object_error(not_created,
					json_tree_node_get_name(child),
					JMAP_ERROR_AUTHORIZATION_FAIL,
					"Cross-account email copy is not permitted");
			}
		}
	} else {
		jmap_add_object_error(not_created, "",
			JMAP_ERROR_INVALID_REQUEST,
			"Use Email/set create or Email/import for in-account copies");
	}
	(void)created_ids;
	(void)method_responses;
	(void)call_id;
}
