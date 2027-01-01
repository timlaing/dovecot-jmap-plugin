/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "base64.h"
#include "buffer.h"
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JMAP_MAX_WRITE_OBJECTS 64U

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

	if (jmap_mailbox_list(user, pool, NULL, NULL, &mailboxes, error_r) < 0)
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

static const char *jmap_mailbox_vname_by_id(pool_t pool,
	const ARRAY_TYPE(jmap_mailbox_record) *mailboxes, const char *id)
{
	for (unsigned int i = 0; i < array_count(mailboxes); i++) {
		const struct jmap_mailbox_record *rec = array_idx(mailboxes, i);
		if (strcmp(rec->id, id) == 0)
			return p_strdup(pool, rec->vname);
	}
	return NULL;
}

static bool jmap_parse_iso8601(const char *str, time_t *ts_r)
{
	struct tm tm;
	time_t t;
	int tz_h = 0, tz_m = 0;
	char tz_sign = 'Z';

	memset(&tm, 0, sizeof(tm));
	if (str == NULL ||
	    sscanf(str, "%4d-%2d-%2dT%2d:%2d:%2d%c%2d:%2d",
		   &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
		   &tm.tm_hour, &tm.tm_min, &tm.tm_sec,
		   &tz_sign, &tz_h, &tz_m) < 6)
		return FALSE;
	tm.tm_year -= 1900;
	tm.tm_mon -= 1;
	tm.tm_isdst = 0;
	t = timegm(&tm);
	if (tz_sign == '+' || tz_sign == '-') {
		int offset = tz_h * 3600 + tz_m * 60;
		t += tz_sign == '+' ? -offset : offset;
	}
	*ts_r = t;
	return TRUE;
}

static int jmap_save_raw_message(struct mail_user *user, const char *vname,
				 const char *data, size_t size,
				 time_t received_at, const char **error_r)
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
	if (received_at != 0)
		mailbox_save_set_received_date(save_ctx, received_at, 0);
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

static const char *jmap_body_value_str(
	const struct json_tree_node *body_values, const char *part_id)
{
	const struct json_tree_node *part;

	if (part_id == NULL || body_values == NULL ||
	    !json_tree_node_is_object(body_values))
		return "";
	part = jmap_json_member(body_values, part_id);
	if (part == NULL)
		return "";
	{
		const char *val = jmap_arg_str(part, "value");
		return val == NULL ? "" : val;
	}
}

static bool jmap_append_mime_part(string_t *msg, const char *boundary,
	const struct json_tree_node *part,
	const struct json_tree_node *body_values,
	const char *state_dir, const char *account_id,
	unsigned int *boundary_seq, size_t max_size)
{
	const char *type = jmap_arg_str(part, "type");
	const char *part_id = jmap_arg_str(part, "partId");
	const char *name = jmap_arg_str(part, "name");
	const char *disposition = jmap_arg_str(part, "disposition");
	const char *cid = jmap_arg_str(part, "cid");
	const char *blob_id = jmap_arg_str(part, "blobId");
	const struct json_tree_node *sub_parts =
		jmap_json_member(part, "subParts");
	bool is_text = type == NULL || strncasecmp(type, "text/", 5) == 0;
	bool is_multipart = type != NULL &&
		strncasecmp(type, "multipart/", 10) == 0;
	char *uploaded = NULL;
	size_t uploaded_len = 0;

	if (type == NULL)
		type = "text/plain";
	if (!jmap_header_safe(type) || !jmap_header_safe(name) ||
	    !jmap_header_safe(disposition) || !jmap_header_safe(cid) ||
	    !jmap_header_safe(type) ||
	    str_len(msg) + 512 > max_size)
		return FALSE;
	str_printfa(msg, "--%s\r\nContent-Type: %s", boundary, type);
	if (is_text)
		str_append(msg, "; charset=UTF-8");
	if (name != NULL)
		str_printfa(msg, "; name=\"%s\"", name);
	str_append(msg, "\r\n");
	if (disposition != NULL) {
		str_printfa(msg, "Content-Disposition: %s", disposition);
		if (name != NULL)
			str_printfa(msg, "; filename=\"%s\"", name);
		str_append(msg, "\r\n");
	}
	if (cid != NULL)
		str_printfa(msg, "Content-ID: <%s>\r\n", cid);
	if (blob_id != NULL && !is_text) {
		buffer_t *encoded;

		uploaded = jmap_blob_read_upload(state_dir, account_id,
			blob_id, &uploaded_len);
		if (uploaded == NULL) {
			/* Unknown attachment blob: fail this create. */
			return FALSE;
		}
		{
			size_t enc_len = 0;
			const void *enc_data;

			encoded = t_base64_encode(0, 0, uploaded, uploaded_len);
			enc_data = buffer_get_data(encoded, &enc_len);
			str_append(msg, "Content-Transfer-Encoding: base64\r\n\r\n");
			str_append_data(msg, enc_data, enc_len);
			str_append(msg, "\r\n");
		}
		i_free(uploaded);
		return TRUE;
	}
	if (is_multipart && sub_parts != NULL &&
	    json_tree_node_is_array(sub_parts)) {
		const char *sub_boundary = t_strdup_printf(
			"----=_JMAP_%u", ++(*boundary_seq));
		struct json_tree_node *child;

		str_printfa(msg,
			"; boundary=\"%s\"\r\n\r\n", sub_boundary);
		for (child = json_tree_node_get_child(sub_parts); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_append_mime_part(msg, sub_boundary, child,
				body_values, state_dir, account_id,
				boundary_seq, max_size))
				return FALSE;
		}
		str_printfa(msg, "--%s--\r\n", sub_boundary);
		return str_len(msg) <= max_size;
	}
	str_append(msg, "Content-Transfer-Encoding: 7bit\r\n\r\n");
	{
		const char *body = jmap_body_value_str(body_values, part_id);
		str_append(msg, body);
		if (body[0] == '\0' || body[strlen(body) - 1] != '\n')
			str_append(msg, "\r\n");
	}
	return str_len(msg) <= max_size;
}

static const char *jmap_build_message(pool_t pool,
	const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, size_t max_size)
{
	const char *subject = jmap_arg_str(args, "subject");
	const char *from = jmap_arg_str(args, "from");
	const struct json_tree_node *to_node = jmap_json_member(args, "to");
	const char *to_str = jmap_json_str(to_node);
	const struct json_tree_node *body_values =
		jmap_json_member(args, "bodyValues");
	const struct json_tree_node *body_structure =
		jmap_json_member(args, "bodyStructure");
	string_t *msg = t_str_new(512);
	string_t *to_hdr = t_str_new(128);
	unsigned int boundary_seq = 0;

	if (to_node != NULL && json_tree_node_is_array(to_node)) {
		struct json_tree_node *a;
		bool first = TRUE;
		for (a = json_tree_node_get_child(to_node); a != NULL;
		     a = json_tree_node_get_next(a)) {
			const char *name = jmap_arg_str(a, "name");
			const char *email = jmap_arg_str(a, "email");
			if (email == NULL)
				continue;
			if (!first)
				str_append(to_hdr, ", ");
			first = FALSE;
			if (name != NULL && name[0] != '\0') {
				str_append(to_hdr, name);
				str_append(to_hdr, " <");
				str_append(to_hdr, email);
				str_append_c(to_hdr, '>');
			} else {
				str_append(to_hdr, email);
			}
		}
	} else if (to_str != NULL) {
		if (!jmap_header_safe(to_str))
			return NULL;
		str_append(to_hdr, to_str);
	}
	if (from == NULL)
		from = "synthetic@example.invalid";
	if (!jmap_header_safe(subject) || !jmap_header_safe(from) ||
	    !jmap_header_safe(str_c(to_hdr))) {
		return NULL;
	}
	str_append(msg, "From: ");
	str_append(msg, from);
	if (str_len(to_hdr) > 0) {
		str_append(msg, "\r\nTo: ");
		str_append(msg, str_c(to_hdr));
	}
	str_append(msg, "\r\nSubject: ");
	str_append(msg, subject == NULL ? "(no subject)" : subject);
	{
		static unsigned int sequence = 0;
		str_printfa(msg,
			"\r\nMessage-ID: <jmap-%ld-%u-%u@example.invalid>\r\n"
			"Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n",
			(long)time(NULL), (unsigned int)getpid(), ++sequence);
	}
	if (body_structure != NULL && json_tree_node_is_object(body_structure)) {
		const char *type = jmap_arg_str(body_structure, "type");
		if (type != NULL && strncasecmp(type, "multipart/", 10) == 0) {
			const char *boundary = t_strdup_printf(
				"----=_JMAP_MIXED_%u", ++boundary_seq);
			const struct json_tree_node *sub_parts =
				jmap_json_member(body_structure, "subParts");
			struct json_tree_node *child;

			str_append(msg, "MIME-Version: 1.0\r\n");
			str_printfa(msg,
				"Content-Type: %s; boundary=\"%s\"\r\n\r\n",
				type, boundary);
			for (child = sub_parts == NULL ? NULL :
				json_tree_node_get_child(sub_parts);
			     child != NULL;
			     child = json_tree_node_get_next(child)) {
				if (!jmap_append_mime_part(msg, boundary, child,
					body_values, ctx->state_dir,
					ctx->account_id, &boundary_seq, max_size))
					return NULL;
			}
			str_printfa(msg, "--%s--\r\n", boundary);
		} else {
			const char *body = "";
			if (type != NULL && !jmap_header_safe(type))
				return NULL;
			if (body_values != NULL &&
			    json_tree_node_is_object(body_values)) {
				struct json_tree_node *part =
					json_tree_node_get_child(body_values);
				if (part != NULL)
					body = jmap_body_value_str(body_values,
						json_tree_node_get_name(part));
			}
			str_append(msg, "MIME-Version: 1.0\r\n");
			str_printfa(msg, "Content-Type: %s; charset=UTF-8\r\n\r\n",
				type == NULL ? "text/plain" : type);
			str_append(msg, body);
		}
	} else {
		str_append(msg, "\r\n");
		{
			const char *body = "";
			if (body_values != NULL &&
			    json_tree_node_is_object(body_values)) {
				struct json_tree_node *part =
					json_tree_node_get_child(body_values);
				if (part != NULL)
					body = jmap_body_value_str(body_values,
						json_tree_node_get_name(part));
			}
			str_append(msg, body);
		}
	}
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
		if (jmap_mailbox_list(user, pool, NULL, NULL, &mboxes, &error) < 0)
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
	if (jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir, ctx->account_id, &mb_records, &error) == 0)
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
		ARRAY_TYPE(const_string) created_vnames;

		t_array_init(&created_vnames, 8);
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
				if (!duplicate) {
					for (mi = 0;
					     mi < array_count(&created_vnames);
					     mi++) {
						if (strcmp(*array_idx(&created_vnames,
								     mi), vname) == 0) {
							duplicate = TRUE;
							break;
						}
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
				jmap_mailbox_store_id(ctx->state_dir,
					ctx->account_id, vname, id);
				struct json_tree_node *obj =
					json_tree_node_add_object(created, client_id);
				(void)json_tree_node_add_string(obj, "id", id);
				(void)json_tree_node_add_string(obj, "name", name);
				(void)json_tree_node_add_string(created_ids,
					client_id, id);
				{
					intmax_t so_val = 0;
			int so = -1;
			if (jmap_json_intmax(jmap_json_member(child,
					"sortOrder"), &so_val) &&
			    so_val >= 0 && so_val <= UINT_MAX)
				so = (int)so_val;
					if (so >= 0)
						jmap_mailbox_sort_store(
							ctx->state_dir,
							ctx->account_id, id,
							(unsigned int)so);
				}
				array_append(&created_vnames, &vname, 1);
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
			const char *parent_id = jmap_arg_str(child, "parentId");
			const char *vname = NULL, *dest_vname = NULL;
			intmax_t so_val = 0;
			bool has_so = jmap_json_intmax(
				jmap_json_member(child, "sortOrder"), &so_val);

			if (name == NULL && parent_id == NULL && has_so) {
				if (!jmap_find_mailbox_vname(ctx->mail_user, pool,
						id, &vname, &error)) {
					jmap_add_object_error(not_updated, id,
						JMAP_ERROR_NOT_FOUND,
						"Unknown mailbox");
					continue;
				}
				if (so_val < 0 || so_val > UINT_MAX) {
					jmap_add_object_error(not_updated, id,
						JMAP_ERROR_INVALID_REQUEST,
						"Invalid sortOrder");
					continue;
				}
				jmap_mailbox_sort_store(ctx->state_dir,
					ctx->account_id, id,
					(unsigned int)so_val);
				(void)json_tree_node_add_string(updated, NULL, id);
				continue;
			}
			if (!jmap_find_mailbox_vname(ctx->mail_user, pool, id,
							&vname, &error) ||
			    vname == NULL) {
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_NOT_FOUND,
					"Unknown mailbox");
				continue;
			}
			{
				const char *old_name = vname;
				const char *dot = strrchr(vname, '.');
				const char *base_name = dot == NULL ? vname :
					dot + 1;
				const char *new_name = name == NULL ? base_name :
					name;
				const char *new_parent_vname = NULL;

				if (name != NULL && (strpbrk(name, "/.") != NULL ||
				    strlen(name) > 255)) {
					jmap_add_object_error(not_updated, id,
						JMAP_ERROR_INVALID_REQUEST,
						"Invalid mailbox name");
					continue;
				}
				if (parent_id != NULL) {
					if (!jmap_find_mailbox_vname(
						ctx->mail_user, pool, parent_id,
						&new_parent_vname, &error) ||
					    new_parent_vname == NULL) {
						jmap_add_object_error(not_updated,
							id,
							JMAP_ERROR_NOT_FOUND,
							"Unknown parentId");
						continue;
					}
				} else {
					new_parent_vname = dot == NULL ? NULL :
						t_strndup(vname,
							(size_t)(dot - vname));
				}
				if (new_parent_vname == NULL)
					dest_vname = p_strdup(pool, new_name);
				else
					dest_vname = t_strconcat(
						new_parent_vname, ".", new_name,
						NULL);
				(void)old_name;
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
					jmap_mailbox_store_id(ctx->state_dir,
						ctx->account_id, dest_vname, id);
					jmap_mailbox_remove_id(ctx->state_dir,
						ctx->account_id, vname);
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
			{
				bool has_child = FALSE;
				unsigned int mi;
				for (mi = 0; mi < array_count(&mb_records); mi++) {
					const struct jmap_mailbox_record *r =
						array_idx(&mb_records, mi);
					if (r->parent_id != NULL &&
					    strcmp(r->parent_id, id) == 0) {
						has_child = TRUE;
						break;
					}
				}
				if (has_child) {
					jmap_add_object_error(not_destroyed, id,
						JMAP_ERROR_MAILBOX_HAS_CHILD,
						"Mailbox has child");
					continue;
				}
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

	if (jmap_mailbox_list(user, pool, NULL, NULL, &mailboxes, &error) < 0)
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
			const char *raw = NULL;
			size_t raw_len = 0;
			const char *candidate;

			if (jmap_blob_read_email(user, mbox->vname, mail->uid,
						 &raw, &raw_len) < 0)
				continue;
			candidate = jmap_email_id_from_raw(raw, raw_len);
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

bool jmap_find_email_in_mailbox(struct mail_user *user, pool_t pool,
				const char *email_id, const char *vname,
				uint32_t *uid_r)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mail_search_args *sargs;
	struct mailbox_transaction_context *t;
	struct mail_search_context *sctx;
	struct mail *mail;
	bool found = FALSE;

	if (mailbox_open(box) < 0 ||
	    mailbox_sync(box, MAILBOX_SYNC_FLAG_FULL_READ) < 0) {
		mailbox_free(&box);
		return FALSE;
	}
	sargs = mail_search_build_init();
	mail_search_build_add_all(sargs);
	mail_search_args_init(sargs, box, FALSE, NULL);
	t = mailbox_transaction_begin(box, 0, __func__);
	sctx = mailbox_search_init(t, sargs, NULL, 0, NULL);
	while (mailbox_search_next(sctx, &mail)) {
		const char *raw = NULL;
		size_t raw_len = 0;
		if (jmap_blob_read_email(user, vname, mail->uid,
					 &raw, &raw_len) == 0 &&
		    strcmp(jmap_email_id_from_raw(raw, raw_len),
			   email_id) == 0) {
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
	(void)pool;
	return found;
}

int jmap_apply_email_flags(struct mail_user *user, pool_t pool ATTR_UNUSED,
				  const char *vname, uint32_t uid,
				  const ARRAY_TYPE(const_string) *keywords)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mailbox_transaction_context *t;
	struct mail *mail;
	struct mail_keywords *kw = NULL;
	ARRAY_TYPE(const_string) kws;
	int ret = -1;

	t_array_init(&kws, 8);
	if (keywords != NULL) {
		const char *const *arr;
		unsigned int count, i;

		arr = array_get(keywords, &count);
		for (i = 0; i < count; i++)
			array_append(&kws, &arr[i], 1);
	}
	array_append_zero(&kws);
	if (mailbox_open(box) < 0) {
		mailbox_free(&box);
		return -1;
	}
	t = mailbox_transaction_begin(box, 0, __func__);
	mail = mail_alloc(t, MAIL_FETCH_FLAGS, NULL);
	if (mail_set_uid(mail, uid)) {
		if (mailbox_keywords_create(box, array_front(&kws), &kw) == 0) {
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

	if (jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir, ctx->account_id, &records, &error) == 0)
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
	if (jmap_mailbox_list(ctx->mail_user, pool, ctx->state_dir, ctx->account_id, &mailboxes, &error) < 0) {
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
			const struct json_tree_node *mb_node =
				jmap_json_member(child, "mailboxIds");
			ARRAY_TYPE(const_string) target_vnames, saved_vnames;
			ARRAY_TYPE(uint32_t) saved_uids;
			const char *raw = NULL;
			char *uploaded = NULL;
			size_t raw_len = 0;
			time_t received_at = 0;
			const struct json_tree_node *kw_node =
				jmap_json_member(child, "keywords");
			ARRAY_TYPE(const_string) keywords;

			t_array_init(&target_vnames, 4);
			t_array_init(&saved_vnames, 4);
			t_array_init(&saved_uids, 4);
			t_array_init(&keywords, 8);
			if (kw_node != NULL && json_tree_node_is_object(kw_node)) {
				const struct json_tree_node *kw;
				for (kw = json_tree_node_get_child(kw_node);
				     kw != NULL;
				     kw = json_tree_node_get_next(kw)) {
					if (json_tree_node_is_true(kw)) {
						const char *name =
							json_tree_node_get_name(kw);
						array_append(&keywords, &name, 1);
					}
				}
			}
			if (mb_node != NULL && json_tree_node_is_object(mb_node)) {
				const struct json_tree_node *m;
				bool bad = FALSE;
				for (m = json_tree_node_get_child(mb_node);
				     m != NULL;
				     m = json_tree_node_get_next(m)) {
					const char *vn;
					if (!json_tree_node_is_true(m))
						continue;
					vn = jmap_mailbox_vname_by_id(pool,
						&mailboxes,
						json_tree_node_get_name(m));
					if (vn == NULL) {
						bad = TRUE;
						break;
					}
					array_append(&target_vnames, &vn, 1);
				}
				if (bad)
					array_clear(&target_vnames);
			}
			(void)jmap_parse_iso8601(jmap_arg_str(child,
				"receivedAt"), &received_at);
			if (import_mode) {
				const char *blob_id = jmap_arg_str(child, "blobId");
				raw = jmap_arg_str(child, "raw");
				if (blob_id != NULL) {
					uploaded = jmap_blob_read_upload(
						ctx->state_dir, ctx->account_id,
						blob_id, &raw_len);
					raw = uploaded;
					if (uploaded == NULL) {
						jmap_add_object_error(not_created,
							client_id,
							JMAP_ERROR_INVALID_PROPERTIES,
							"blobId not found");
						continue;
					}
				}
				if (raw != NULL && uploaded == NULL)
					raw_len = strlen(raw);
			} else {
				raw = jmap_build_message(pool, ctx, child,
					(size_t)ctx->settings->jmap_max_request_size);
				if (raw != NULL)
					raw_len = strlen(raw);
			}

			if (array_count(&target_vnames) == 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Missing or unknown mailboxIds");
				i_free(uploaded);
				continue;
			}
			if (raw == NULL || raw_len == 0 ||
			    (import_mode && !jmap_email_raw_is_rfc5322(raw,
								     raw_len))) {
				jmap_add_object_error(not_created, client_id,
					import_mode ?
					JMAP_ERROR_INVALID_PROPERTIES :
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid message payload");
				i_free(uploaded);
				continue;
			}
			for (unsigned int t = 0;
			     t < array_count(&target_vnames); t++) {
				const char *tv = *array_idx(&target_vnames, t);
				struct mailbox *box =
					mailbox_alloc_for_user(ctx->mail_user,
							       tv, 0);
				struct mailbox_status status;
				uint32_t uid;

				if (jmap_save_raw_message(ctx->mail_user, tv, raw,
							  raw_len, received_at,
							  &error) < 0 ||
				    mailbox_open(box) < 0 ||
				    mailbox_get_status(box, STATUS_UIDNEXT,
						       &status) < 0) {
					mailbox_free(&box);
					jmap_add_object_error(not_created,
						client_id,
						JMAP_ERROR_SERVER_ERROR,
						error == NULL ?
						"Failed to save message" : error);
					break;
				}
				uid = status.uidnext < 2 ? 1 : status.uidnext - 1;
				mailbox_free(&box);
				array_append(&saved_vnames, &tv, 1);
				array_append(&saved_uids, &uid, 1);
			}
			if (array_count(&saved_vnames) !=
			    array_count(&target_vnames)) {
				i_free(uploaded);
				continue;
			}
			{
				const char *id = jmap_email_id_from_raw(raw,
									raw_len);
				const char *blob_id = jmap_email_blob_id_from_raw(
					raw, raw_len);
				struct json_tree_node *obj;

				obj = json_tree_node_add_object(created,
								client_id);
				(void)json_tree_node_add_string(obj, "id", id);
				(void)json_tree_node_add_string(obj, "blobId",
								blob_id);
				{
					const char *mid = strstr(raw,
						"Message-ID: <");
					const char *gt = mid == NULL ? NULL :
						strchr(mid + 13, '>');
					const char *thread_src = mid == NULL ||
						gt == NULL ? id :
						t_strndup(mid + 13,
							(size_t)(gt - mid - 13 + 1));
					(void)json_tree_node_add_string(obj,
						"threadId",
						jmap_email_thread_id(thread_src));
				}
				(void)json_tree_node_add_number_int(obj, "size",
								    raw_len);
				(void)json_tree_node_add_string(created_ids,
					client_id, id);
				for (unsigned int t = 0;
				     t < array_count(&saved_vnames); t++) {
					(void)jmap_apply_email_flags(
						ctx->mail_user, pool,
						*array_idx(&saved_vnames, t),
						*array_idx(&saved_uids, t),
						&keywords);
				}
			}
			i_free(uploaded);
		}
	}
	node = jmap_json_member(args, "update");
	if (node != NULL && json_tree_node_is_object(node)) {
		ARRAY_TYPE(jmap_email_record) emails;
		bool have_emails = jmap_email_list(ctx->mail_user, pool,
						   &emails, &error) == 0;
		struct json_tree_node *child;

		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = json_tree_node_get_name(child);
			const struct json_tree_node *kw_obj =
				jmap_json_member(child, "keywords");
			const struct json_tree_node *mb_obj =
				jmap_json_member(child, "mailboxIds");
			const struct json_tree_node *prop;
			const char *vname = NULL;
			uint32_t uid = 0;
			ARRAY_TYPE(const_string) keywords, orig_keywords;
			bool failed = FALSE, supported = FALSE;

			supported = (kw_obj != NULL &&
				     json_tree_node_is_object(kw_obj)) ||
				(mb_obj != NULL &&
				 json_tree_node_is_object(mb_obj));
			if ((kw_obj != NULL && !json_tree_node_is_object(kw_obj)) ||
			    (mb_obj != NULL && !json_tree_node_is_object(mb_obj))) {
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_INVALID_PROPERTIES,
					"Invalid keywords or mailboxIds");
				continue;
			}
			if (!jmap_find_email(ctx->mail_user, pool, id,
					     &vname, &uid)) {
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_NOT_FOUND, "Unknown email");
				continue;
			}
			t_array_init(&keywords, 8);
			if (have_emails) {
				for (unsigned int i = 0;
				     i < array_count(&emails); i++) {
					const struct jmap_email_record *r =
						array_idx(&emails, i);
					if (strcmp(r->id, id) != 0)
						continue;
					for (unsigned int k = 0;
					     k < array_count(&r->keywords);
					     k++) {
						const char *kw = *array_idx(
							&r->keywords, k);
						array_append(&keywords,
							     &kw, 1);
					}
					break;
				}
			}
			t_array_init(&orig_keywords, 8);
			for (unsigned int k = 0;
			     k < array_count(&keywords); k++) {
				const char *kw = *array_idx(&keywords, k);
				array_append(&orig_keywords, &kw, 1);
			}
			if (kw_obj != NULL &&
			    json_tree_node_is_object(kw_obj)) {
				struct json_tree_node *m;

				array_clear(&keywords);
				for (m = json_tree_node_get_child(kw_obj);
				     m != NULL;
				     m = json_tree_node_get_next(m)) {
					if (json_tree_node_is_true(m)) {
						const char *kw =
							json_tree_node_get_name(m);
						array_append(&keywords,
							     &kw, 1);
					}
				}
			}
			for (prop = json_tree_node_get_child(child);
			     prop != NULL && !failed;
			     prop = json_tree_node_get_next(prop)) {
				const char *pname =
					json_tree_node_get_name(prop);
				bool set = json_tree_node_is_true(prop);
				bool clear = json_tree_node_is_null(prop) ||
					json_tree_node_is_false(prop);

				if (pname == NULL)
					continue;
				if (strncmp(pname, "keywords/", 9) == 0 &&
				    (set || clear)) {
					supported = TRUE;
					const char *kw = pname + 9;
					unsigned int k;
					bool present = FALSE;
					const char *const *kws = array_get(
						&keywords, &k);

					for (k = 0; k < array_count(&keywords);
					     k++) {
						if (strcmp(kws[k], kw) == 0) {
							present = TRUE;
							break;
						}
					}
					if (set && !present)
						array_append(&keywords, &kw, 1);
					else if (clear && present)
						array_delete(&keywords, k, 1);
				} else if (strncmp(pname, "mailboxIds/", 11) == 0 &&
					   (set || clear)) {
					supported = TRUE;
					const char *mbid = pname + 11;
					const char *dest_vname =
						jmap_mailbox_vname_by_id(pool,
							&mailboxes, mbid);

					if (dest_vname == NULL) {
						failed = TRUE;
						break;
					}
					if (set) {
						uint32_t duid = 0;
						if (!jmap_find_email_in_mailbox(
							ctx->mail_user, pool, id,
							dest_vname, &duid)) {
							const char *raw = NULL;
							size_t raw_len = 0;
							if (jmap_blob_read_email(
								ctx->mail_user,
								vname, uid, &raw,
								&raw_len) < 0 ||
							    jmap_save_raw_message(
								ctx->mail_user,
								dest_vname, raw,
								raw_len, 0,
								&error) < 0)
								failed = TRUE;
						}
					} else {
						uint32_t duid = uid;
						const char *evname = vname;
						if (strcmp(dest_vname, vname) != 0) {
							if (!jmap_find_email_in_mailbox(
								ctx->mail_user, pool, id,
								dest_vname, &duid))
								continue;
							evname = dest_vname;
						}
						if (jmap_expunge_email(
							ctx->mail_user, evname,
							duid) < 0)
							failed = TRUE;
					}
				}
			}
			if (!supported)
				failed = TRUE;
			/* Validate all requested mailbox IDs exist first. */
			if (!failed && mb_obj != NULL &&
			    json_tree_node_is_object(mb_obj)) {
				struct json_tree_node *m;
				for (m = json_tree_node_get_child(mb_obj);
				     m != NULL && !failed;
				     m = json_tree_node_get_next(m)) {
					if (!json_tree_node_is_true(m))
						continue;
					if (jmap_mailbox_vname_by_id(pool, &mailboxes,
						json_tree_node_get_name(m)) == NULL) {
						failed = TRUE;
						break;
					}
				}
			}
			/* Full mailboxIds replacement */
			if (!failed && mb_obj != NULL &&
			    json_tree_node_is_object(mb_obj)) {
				struct json_tree_node *m;
				ARRAY_TYPE(const_string) wanted;
				const char *raw = NULL;
				size_t raw_len = 0;

				t_array_init(&wanted, 8);
				for (m = json_tree_node_get_child(mb_obj);
				     m != NULL;
				     m = json_tree_node_get_next(m)) {
					if (json_tree_node_is_true(m)) {
						const char *mbid =
							json_tree_node_get_name(m);
						array_append(&wanted, &mbid, 1);
					}
				}
				for (unsigned int i = 0;
				     i < array_count(&mailboxes) && !failed;
				     i++) {
					const struct jmap_mailbox_record *r =
						array_idx(&mailboxes, i);
					uint32_t duid = 0;
					bool want = FALSE;

					for (unsigned int w = 0;
					     w < array_count(&wanted); w++) {
						if (strcmp(*array_idx(&wanted, w),
							   r->id) == 0) {
							want = TRUE;
							break;
						}
					}
					if (!jmap_find_email_in_mailbox(
						ctx->mail_user, pool, id,
						r->vname, &duid)) {
						if (!want)
							continue;
						if (raw == NULL &&
						    jmap_blob_read_email(
							ctx->mail_user, vname, uid,
							&raw, &raw_len) < 0) {
							failed = TRUE;
							break;
						}
						if (jmap_save_raw_message(
							ctx->mail_user, r->vname,
							raw, raw_len, 0,
							&error) < 0)
							failed = TRUE;
					} else if (!want) {
						if (jmap_expunge_email(
							ctx->mail_user, r->vname,
							duid) < 0)
							failed = TRUE;
					}
				}
			}
			{
				bool kw_changed = array_count(&orig_keywords) !=
					array_count(&keywords);
				for (unsigned int k = 0;
				     !kw_changed && k < array_count(&keywords);
				     k++) {
					bool found = FALSE;
					for (unsigned int o = 0;
					     o < array_count(&orig_keywords);
					     o++) {
						if (strcmp(*array_idx(&keywords, k),
							   *array_idx(&orig_keywords,
								      o)) == 0) {
							found = TRUE;
							break;
						}
					}
					if (!found)
						kw_changed = TRUE;
				}
				if (!failed && kw_changed) {
					if (jmap_apply_email_flags(ctx->mail_user,
						pool, vname, uid, &keywords) < 0)
						failed = TRUE;
				}
			}
			if (failed)
				jmap_add_object_error(not_updated, id,
					JMAP_ERROR_INVALID_REQUEST,
					"Failed to update email");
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
			uint32_t uid = 0;
			unsigned int mi;
			bool found = FALSE, failed = FALSE;

			if (id == NULL)
				id = "";
			for (mi = 0; mi < array_count(&mailboxes); mi++) {
				const struct jmap_mailbox_record *r =
					array_idx(&mailboxes, mi);
				if (jmap_find_email_in_mailbox(ctx->mail_user,
					pool, id, r->vname, &uid)) {
					found = TRUE;
					if (jmap_expunge_email(ctx->mail_user,
						r->vname, uid) < 0)
						failed = TRUE;
				}
			}
			if (!found)
				jmap_add_object_error(not_destroyed, id,
					JMAP_ERROR_NOT_FOUND, "Unknown email");
			else if (failed)
				jmap_add_object_error(not_destroyed, id,
					JMAP_ERROR_SERVER_ERROR,
					"Failed to destroy email");
			else
				(void)json_tree_node_add_string(destroyed, NULL,
								id);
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
