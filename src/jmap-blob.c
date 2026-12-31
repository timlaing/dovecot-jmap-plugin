/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "hex-binary.h"
#include "istream.h"
#include "mail-storage.h"
#include "mail-search.h"
#include "mail-search-build.h"
#include "message-size.h"
#include "sha2.h"
#include "str.h"
#include "jmap-blob.h"
#include "jmap-email.h"
#include "jmap-errors.h"
#include "jmap-http.h"
#include "jmap-json.h"
#include "jmap-mailbox.h"
#include "jmap-session.h"
#include "jmap-state.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JMAP_UPLOAD_TTL_SECS 3600

bool jmap_blob_id_is_valid(const char *id)
{
	size_t i, len;

	if (id == NULL)
		return FALSE;
	len = strlen(id);
	if ((len != 34 && len != 35) ||
	    (strncmp(id, "bl_", 3) != 0 && strncmp(id, "up_", 3) != 0))
		return FALSE;
	for (i = 3; i < len; i++) {
		if (!((id[i] >= '0' && id[i] <= '9') ||
		      (id[i] >= 'a' && id[i] <= 'f')))
			return FALSE;
	}
	return TRUE;
}

static bool jmap_name_is_safe(const char *name)
{
	size_t i;

	if (name == NULL || name[0] == '\0' || strlen(name) > 128 ||
	    strstr(name, "..") != NULL)
		return FALSE;
	for (i = 0; name[i] != '\0'; i++) {
		unsigned char c = (unsigned char)name[i];
		if (c <= 32 || c >= 127 || c == '/' || c == '\\' || c == '%' ||
		    c == '"' || c == '<' || c == '>')
			return FALSE;
	}
	return TRUE;
}

static const char *jmap_upload_dir(const struct jmap_request_context *ctx,
				   const char *account_id)
{
	unsigned char digest[SHA256_RESULTLEN];

	sha256_get_digest(account_id, strlen(account_id), digest);
	return t_strconcat(ctx->state_dir, "/jmap-uploads/",
			   binary_to_hex(digest, 8), NULL);
}

static void jmap_upload_expire(const char *dir, time_t now)
{
	DIR *d = opendir(dir);
	struct dirent *de;

	if (d == NULL)
		return;
	while ((de = readdir(d)) != NULL) {
		const char *path;
		struct stat st;

		if (strcmp(de->d_name, ".") == 0 ||
		    strcmp(de->d_name, "..") == 0 ||
		    strncmp(de->d_name, "up_", 3) != 0)
			continue;
		path = t_strconcat(dir, "/", de->d_name, NULL);
		if (stat(path, &st) == 0 &&
		    (now - st.st_mtime) > JMAP_UPLOAD_TTL_SECS)
			(void)unlink(path);
	}
	(void)closedir(d);
}

static int jmap_write_file(const char *path, const char *data, size_t size)
{
	/* Publish via a per-process temporary file and atomic rename so a
	   killed worker never leaves a partial blob at the content-addressed
	   path. A successful re-upload also refreshes the file's expiry. */
	string_t *tmp = t_str_new(256);
	int fd;
	size_t pos = 0;

	str_printfa(tmp, "%s.tmp.%ld", path, (long)getpid());
	fd = open(str_c(tmp), O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return -1;
	while (pos < size) {
		ssize_t ret = write(fd, data + pos, size - pos);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			(void)close(fd);
			(void)unlink(str_c(tmp));
			return -1;
		}
		pos += (size_t)ret;
	}
	if (close(fd) < 0 || rename(str_c(tmp), path) < 0) {
		(void)unlink(str_c(tmp));
		return -1;
	}
	return 0;
}

static char *jmap_read_bounded_file(const char *path, size_t max_size,
				    size_t *size_r)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	char *buf;
	size_t pos = 0;

	*size_r = 0;
	if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
	    st.st_size < 0 || (uoff_t)st.st_size > max_size) {
		if (fd >= 0)
			(void)close(fd);
		return NULL;
	}
	buf = i_malloc((size_t)st.st_size + 1);
	while (pos < (size_t)st.st_size) {
		ssize_t ret = read(fd, buf + pos, (size_t)st.st_size - pos);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			(void)close(fd);
			i_free(buf);
			return NULL;
		}
		if (ret == 0)
			break;
		pos += (size_t)ret;
	}
	(void)close(fd);
	buf[pos] = '\0';
	*size_r = pos;
	return buf;
}

int jmap_blob_read_message(struct mail_user *user, const char *blob_id,
				  const char **data_r, size_t *size_r)
{
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const struct jmap_mailbox_record *mbox;
	const char *error = NULL;
	unsigned int i;

	*data_r = NULL;
	*size_r = 0;
	if (jmap_mailbox_list(user, pool_datastack_create(),
			       &mailboxes, &error) < 0) {
		return -1;
	}
	for (i = 0; i < array_count(&mailboxes); i++) {
		struct mailbox *box;
		struct mail_search_args *sargs;
		struct mailbox_transaction_context *t;
		struct mail_search_context *sctx;
		struct mail *mail;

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
		sctx = mailbox_search_init(t, sargs, NULL, MAIL_FETCH_MESSAGE_PARTS, NULL);
		if (sctx == NULL) {
			mail_search_args_deinit(sargs);
			mail_search_args_unref(&sargs);
			(void)mailbox_transaction_commit(&t);
			mailbox_free(&box);
			continue;
		}
		while (mailbox_search_next(sctx, &mail)) {
			const char *guid, *candidate;
			struct istream *input;
			struct message_size hdr_size;
			const unsigned char *buf;
			size_t size = 0;

			guid = NULL;
			(void)mail_get_special(mail, MAIL_FETCH_GUID, &guid);
			if (guid == NULL || guid[0] == '\0')
				guid = t_strdup_printf("%s:%u", mbox->id,
						       mail->uid);
			candidate = jmap_email_blob_id_from_guid(guid);

			if (strcmp(candidate, blob_id) != 0)
				continue;
			if (mail_get_stream(mail, &hdr_size, NULL, &input) < 0)
				break;
			(void)i_stream_read(input);
			buf = i_stream_get_data(input, &size);
			if (size > 1048576)
				size = 1048576;
			*data_r = p_strndup(pool_datastack_create(),
				buf == NULL ? "" : (const char *)buf, size);
			*size_r = size;
			break;
		}
		(void)mailbox_search_deinit(&sctx);
		(void)mailbox_transaction_commit(&t);
		mail_search_args_deinit(sargs);
		mail_search_args_unref(&sargs);
		mailbox_free(&box);
		if (*data_r != NULL)
			return 0;
	}
	return -1;
}

char *jmap_blob_read_upload(const char *state_dir, const char *account_id,
			    const char *blob_id, size_t *size_r)
{
	const char *file;

	if (state_dir == NULL || account_id == NULL ||
	    !jmap_blob_id_is_valid(blob_id) ||
	    strncmp(blob_id, "up_", 3) != 0)
		return NULL;
	{
		/* derive same account directory as jmap_upload_dir() */
		unsigned char digest[SHA256_RESULTLEN];
		sha256_get_digest(account_id, strlen(account_id), digest);
		file = t_strconcat(state_dir, "/jmap-uploads/",
			binary_to_hex(digest, 8), "/", blob_id, NULL);
	}
	return jmap_read_bounded_file(file, 10485760, size_r);
}

int jmap_blob_read_email(struct mail_user *user, const char *vname,
			 uint32_t uid, const char **data_r, size_t *size_r)
{
	struct mailbox *box = mailbox_alloc_for_user(user, vname, 0);
	struct mailbox_transaction_context *t;
	struct mail *mail;
	struct istream *input;
	struct message_size hdr_size;
	const unsigned char *buf;
	size_t size = 0;
	int ret = -1;

	*data_r = NULL;
	*size_r = 0;
	if (mailbox_open(box) < 0) {
		mailbox_free(&box);
		return -1;
	}
	t = mailbox_transaction_begin(box, 0, __func__);
	mail = mail_alloc(t, 0, NULL);
	if (mail_set_uid(mail, uid) &&
	    mail_get_stream(mail, &hdr_size, NULL, &input) == 0) {
		(void)i_stream_read(input);
		buf = i_stream_get_data(input, &size);
		if (size > 1048576)
			size = 1048576;
		*data_r = p_strndup(pool_datastack_create(),
			buf == NULL ? "" : (const char *)buf, size);
		*size_r = size;
		ret = 0;
	}
	mail_free(&mail);
	(void)mailbox_transaction_commit(&t);
	mailbox_free(&box);
	return ret;
}

void jmap_download_handle(struct jmap_request_context *ctx,
			  const char *path, const char *query)
{
	const char *prefix = ctx->settings->jmap_url_prefix;
	const char *dl_prefix = t_strconcat(prefix, "download/", NULL);
	const char *account_id, *blob_id, *name, *slash, *accept;
	const char *data = NULL;
	size_t size = 0;
	string_t *headers = t_str_new(256);

	if (strncmp(path, dl_prefix, strlen(dl_prefix)) != 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Unknown download path", NULL, ctx->cors_origin);
		return;
	}
	path += strlen(dl_prefix);
	slash = strchr(path, '/');
	if (slash == NULL) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Invalid download URL", NULL, ctx->cors_origin);
		return;
	}
	account_id = t_strndup(path, (size_t)(slash - path));
	path = slash + 1;
	slash = strchr(path, '/');
	if (slash == NULL) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Invalid download URL", NULL, ctx->cors_origin);
		return;
	}
	blob_id = t_strndup(path, (size_t)(slash - path));
	name = slash + 1;
	if (strcmp(account_id, jmap_account_id(ctx->identity->username)) != 0 ||
	    !jmap_blob_id_is_valid(blob_id) || !jmap_name_is_safe(name)) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Blob not found in authenticated account", NULL, ctx->cors_origin);
		return;
	}
	accept = query == NULL ? NULL : strstr(query, "accept=");
	if (accept != NULL)
		accept = accept + 7;

	if (strncmp(blob_id, "up_", 3) == 0) {
		const char *file = t_strconcat(jmap_upload_dir(ctx, account_id),
					       "/", blob_id, NULL);
		char *buf = jmap_read_bounded_file(file,
			(size_t)ctx->settings->jmap_max_request_size, &size);
		if (buf == NULL) {
			jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
				"Blob not found or expired", NULL, ctx->cors_origin);
			return;
		}
		data = buf;
	} else if (ctx->mail_user != NULL &&
		   jmap_blob_read_message(ctx->mail_user, blob_id,
					  &data, &size) < 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Blob not found in authenticated account", NULL, ctx->cors_origin);
		return;
	}
	str_printfa(headers, "Content-Disposition: attachment; filename=\"%s\"\r\n",
		    name);
	jmap_http_write_response(ctx->output, 200, "OK",
		accept == NULL ? "application/octet-stream" :
			"application/octet-stream; charset=utf-8",
		data == NULL ? "" : data, size, str_c(headers),
		ctx->cors_origin);
	jmap_audit(ctx->settings, ctx->request_id, ctx->req->method,
		   "download", "ok", 200, 0);
}

void jmap_upload_handle(struct jmap_request_context *ctx, const char *path)
{
	const char *prefix = ctx->settings->jmap_url_prefix;
	const char *up_prefix = t_strconcat(prefix, "upload/", NULL);
	const char *account_id, *dir, *blob_id, *file, *query_str;
	unsigned char digest[SHA256_RESULTLEN];
	string_t *input = t_str_new(256);
	struct json_tree_node *root;
	struct json_tree *tree;
	const char *type = "application/octet-stream";
	size_t size;

	if (strncmp(path, up_prefix, strlen(up_prefix)) != 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Unknown upload path", NULL, ctx->cors_origin);
		return;
	}
	account_id = path + strlen(up_prefix);
	{
		size_t len = strlen(account_id);
		if (len > 0 && account_id[len - 1] == '/')
			account_id = t_strndup(account_id, len - 1);
	}
	if (strcmp(account_id, jmap_account_id(ctx->identity->username)) != 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Unknown account", NULL, ctx->cors_origin);
		return;
	}
	size = ctx->req->body_len;
	if (size == 0 || size > ctx->settings->jmap_max_request_size) {
		jmap_error_problem(ctx->output, JMAP_ERROR_LIMIT,
			"Upload body exceeds configured bounds", NULL, ctx->cors_origin);
		return;
	}
	dir = jmap_upload_dir(ctx, account_id);
	jmap_upload_expire(dir, ioloop_time);
	if (jmap_private_dir_ensure(dir) < 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_SERVER_ERROR,
			"Unable to prepare upload storage", NULL, ctx->cors_origin);
		return;
	}
	str_append(input, account_id);
	str_append_c(input, '\n');
	str_append_data(input, ctx->req->body, size);
	sha256_get_digest(str_data(input), str_len(input), digest);
	blob_id = t_strconcat("up_", binary_to_hex(digest, 16), NULL);
	file = t_strconcat(dir, "/", blob_id, NULL);
	if (jmap_write_file(file, ctx->req->body, size) < 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_SERVER_ERROR,
			"Unable to store upload", NULL, ctx->cors_origin);
		return;
	}
	query_str = jmap_http_find_header(ctx->req, "Content-Type");
	if (query_str != NULL && *query_str != '\0')
		type = query_str;
	if (!json_tree_create_object(&root)) {
		(void)unlink(file);
		jmap_error_problem(ctx->output, JMAP_ERROR_SERVER_ERROR,
			"Unable to build upload response", NULL, ctx->cors_origin);
		return;
	}
	tree = json_tree_node_get_tree(root);
	(void)json_tree_node_add_string(root, "accountId", account_id);
	(void)json_tree_node_add_string(root, "blobId", blob_id);
	(void)json_tree_node_add_string(root, "type", type);
	(void)json_tree_node_add_number_int(root, "size", size);
	{
		const char *text = jmap_json_to_text(tree);
		jmap_http_write_response(ctx->output, 201, "Created",
			"application/json; charset=utf-8", text, strlen(text),
			NULL, ctx->cors_origin);
		jmap_audit(ctx->settings, ctx->request_id, ctx->req->method,
			   "upload", "ok", 201, 0);
	}
	json_tree_unref(&tree);
}
