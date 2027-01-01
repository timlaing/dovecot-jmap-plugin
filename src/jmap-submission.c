/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "hex-binary.h"
#include "sha2.h"
#include "str.h"
#include "jmap-blob.h"
#include "jmap-email.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-request.h"
#include "jmap-state.h"
#include "jmap-submission.h"
#include "jmap-mailbox.h"
#include "message-address.h"
#include <stdio.h>
#include "jmap-write-methods.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define JMAP_MAX_SUBMISSION_OBJECTS 64U

struct jmap_submission_record {
	const char *id;
	const char *email_id;
	const char *identity_id;
	const char *mail_from;
	ARRAY_TYPE(const_string) rcpt_to;
	time_t send_at;
	const char *status;
};

ARRAY_DEFINE_TYPE(jmap_submission_record, struct jmap_submission_record);

static const char *jmap_arg_str(const struct json_tree_node *args,
				const char *key)
{
	return jmap_json_str(jmap_json_member(args, key));
}

static const char *jmap_submission_id(const char *account_id,
				      const char *email_id, time_t when)
{
	unsigned char digest[SHA256_RESULTLEN];
	string_t *input = t_str_new(256);

	str_append(input, account_id);
	str_append_c(input, '\n');
	str_append(input, email_id);
	str_printfa(input, "\n%ld", (long)when);
	sha256_get_digest(str_data(input), str_len(input), digest);
	return t_strconcat("sub_", binary_to_hex(digest, 16), NULL);
}

static const char *jmap_identity_id(const char *account_id)
{
	unsigned char digest[SHA256_RESULTLEN];

	sha256_get_digest(account_id, strlen(account_id), digest);
	return t_strconcat("id_", binary_to_hex(digest, 8), NULL);
}

static const char *jmap_identity_state_file(const char *state_dir,
					    const char *account_id)
{
	return t_strconcat(state_dir, "/jmap-identity-",
			   jmap_state_account_hash(account_id), NULL);
}

static void jmap_identity_unescape(char *s)
{
	char *r = s, *w = s;

	while (*r != '\0') {
		if (*r == '\\' && r[1] == 'n') {
			*w++ = '\n';
			r += 2;
		} else {
			*w++ = *r++;
		}
	}
	*w = '\0';
}

static void jmap_identity_load(const char *state_dir, const char *account_id,
			      char **name_r, char **text_sig_r,
			      char **html_sig_r, char **reply_to_r,
			      int *version_r)
{
	FILE *f;
	char line[4096];

	*name_r = NULL;
	*text_sig_r = NULL;
	*html_sig_r = NULL;
	*reply_to_r = NULL;
	*version_r = 0;
	if (state_dir == NULL || account_id == NULL)
		return;
	f = fopen(jmap_identity_state_file(state_dir, account_id), "r");
	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f) != NULL) {
		char *eq = strchr(line, '=');
		char *nl;
		if (eq == NULL)
			continue;
		*eq = '\0';
		eq++;
		nl = strchr(eq, '\n');
		if (nl != NULL)
			*nl = '\0';
		jmap_identity_unescape(eq);
		if (strcmp(line, "name") == 0)
			*name_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "textSignature") == 0)
			*text_sig_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "htmlSignature") == 0)
			*html_sig_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "replyTo") == 0)
			*reply_to_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "version") == 0)
			*version_r = atoi(eq);
	}
	(void)fclose(f);
}

static void jmap_identity_escape(string_t *out, const char *s)
{
	if (s == NULL)
		return;
	for (; *s != '\0'; s++) {
		if (*s == '\n') {
			str_append(out, "\\n");
		} else {
			str_append_c(out, *s);
		}
	}
}

static void jmap_identity_save(const char *state_dir, const char *account_id,
			      const char *name, const char *text_sig,
			      const char *html_sig, const char *reply_to,
			      int version)
{
	FILE *f;
	string_t *buf;

	if (state_dir == NULL || account_id == NULL)
		return;
	f = fopen(jmap_identity_state_file(state_dir, account_id), "w");
	if (f == NULL)
		return;
	buf = t_str_new(256);
	str_append(buf, "name=");
	jmap_identity_escape(buf, name == NULL ? "" : name);
	str_append_c(buf, '\n');
	(void)fwrite(str_data(buf), 1, str_len(buf), f);
	buf = t_str_new(256);
	str_append(buf, "textSignature=");
	jmap_identity_escape(buf, text_sig == NULL ? "" : text_sig);
	str_append_c(buf, '\n');
	(void)fwrite(str_data(buf), 1, str_len(buf), f);
	buf = t_str_new(256);
	str_append(buf, "htmlSignature=");
	jmap_identity_escape(buf, html_sig == NULL ? "" : html_sig);
	str_append_c(buf, '\n');
	(void)fwrite(str_data(buf), 1, str_len(buf), f);
	buf = t_str_new(256);
	str_append(buf, "replyTo=");
	jmap_identity_escape(buf, reply_to == NULL ? "" : reply_to);
	str_append_c(buf, '\n');
	(void)fwrite(str_data(buf), 1, str_len(buf), f);
	fprintf(f, "version=%d\\n", version);
	(void)fclose(f);
}

static const char *jmap_submission_file(const char *state_dir,
					const char *account_id)
{
	return t_strconcat(state_dir, "/jmap-state/",
		jmap_state_account_hash(account_id), "/submissions", NULL);
}

static int jmap_submission_load(pool_t pool, const char *state_dir,
				const char *account_id,
				ARRAY_TYPE(jmap_submission_record) *records_r)
{
	const char *path = jmap_submission_file(state_dir, account_id);
	char *buf;
	size_t size;
	p_array_init(records_r, pool, 16);
	{
		int fd = open(path, O_RDONLY);
		struct stat st;
		if (fd < 0)
			return 0;
		if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
		    st.st_size < 0 || st.st_size > 262144) {
			(void)close(fd);
			return -1;
		}
		buf = p_malloc(pool, (size_t)st.st_size + 1);
		size = 0;
		while (size < (size_t)st.st_size) {
			ssize_t n = read(fd, buf + size, (size_t)st.st_size - size);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				(void)close(fd);
				return -1;
			}
			if (n == 0)
				break;
			size += (size_t)n;
		}
		(void)close(fd);
		buf[size] = '\0';
	}
	{
		char *line = buf, *saveptr = NULL;
		for (line = strtok_r(buf, "\n", &saveptr); line != NULL;
		     line = strtok_r(NULL, "\n", &saveptr)) {
			char *id = strtok_r(line, "\t", &saveptr);
			char *email_id = strtok_r(NULL, "\t", &saveptr);
			char *identity_id = strtok_r(NULL, "\t", &saveptr);
			char *mail_from = strtok_r(NULL, "\t", &saveptr);
			char *rcpts = strtok_r(NULL, "\t", &saveptr);
			char *send_at = strtok_r(NULL, "\t", &saveptr);
			char *status = strtok_r(NULL, "\t", &saveptr);
			struct jmap_submission_record *rec;
			char *r, *rsave = NULL;

			if (id == NULL || email_id == NULL ||
			    identity_id == NULL || mail_from == NULL ||
			    rcpts == NULL || send_at == NULL || status == NULL)
				continue;
			rec = array_append_space(records_r);
			p_array_init(&rec->rcpt_to, pool, 4);
			rec->id = p_strdup(pool, id);
			rec->email_id = p_strdup(pool, email_id);
			rec->identity_id = p_strdup(pool, identity_id);
			rec->mail_from = p_strdup(pool, mail_from);
			rec->send_at = (time_t)strtol(send_at, NULL, 10);
			rec->status = p_strdup(pool, status);
			for (r = strtok_r(rcpts, ",", &rsave); r != NULL;
			     r = strtok_r(NULL, ",", &rsave)) {
				const char *rcpt = p_strdup(pool, r);
				array_append(&rec->rcpt_to, &rcpt, 1);
			}
		}
	}
	return 0;
}

static void jmap_submission_append(const char *state_dir,
				   const char *account_id,
				   const struct jmap_submission_record *rec)
{
	const char *path = jmap_submission_file(state_dir, account_id);
	const char *dir = t_strconcat(state_dir, "/jmap-state/",
		jmap_state_account_hash(account_id), NULL);
	string_t *line = t_str_new(512);
	const char *const *rcpts;
	unsigned int i, count;
	int fd;

	(void)mkdir(t_strconcat(state_dir, "/jmap-state", NULL), 0700);
	if (jmap_private_dir_ensure(dir) < 0)
		return;
	str_append(line, rec->id);
	str_append_c(line, '\t');
	str_append(line, rec->email_id);
	str_append_c(line, '\t');
	str_append(line, rec->identity_id);
	str_append_c(line, '\t');
	str_append(line, rec->mail_from);
	str_append_c(line, '\t');
	rcpts = array_get(&rec->rcpt_to, &count);
	for (i = 0; i < count; i++) {
		if (i > 0)
			str_append_c(line, ',');
		str_append(line, rcpts[i]);
	}
	str_printfa(line, "\t%ld\t%s\n", (long)rec->send_at, rec->status);
	fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
	if (fd < 0)
		return;
	{
		struct stat st;
		if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
		    st.st_uid != geteuid() || (st.st_mode & 07777) != 0600) {
			(void)close(fd);
			return;
		}
	}
	{
		size_t pos = 0;
		while (pos < str_len(line)) {
			ssize_t n = write(fd, str_data(line) + pos,
					  str_len(line) - pos);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			pos += (size_t)n;
		}
	}
	(void)close(fd);
}

static const char *jmap_submission_state(pool_t pool,
	const ARRAY_TYPE(jmap_submission_record) *records,
	ARRAY_TYPE(const_string) *ids_r)
{
	const struct jmap_submission_record *rec;
	ARRAY_TYPE(const_string) entries;
	unsigned int i, count = array_count(records);

	t_array_init(&entries, count);
	p_array_init(ids_r, pool, count);
	for (i = 0; i < count; i++) {
		const char *entry, *id;
		rec = array_idx(records, i);
		entry = t_strdup_printf("%s:%ld:%s", rec->id,
					(long)rec->send_at, rec->status);
		id = rec->id;
		array_append(&entries, &entry, 1);
		array_append(ids_r, &id, 1);
	}
	return jmap_state_compute(pool, "sub",
		count == 0 ? NULL : array_front(&entries), count);
}

static struct json_tree *jmap_submission_serialize(
	const struct jmap_submission_record *rec)
{
	struct json_tree_node *root, *envelope, *rcpts;
	struct json_tree *tree;
	unsigned int i, count;

	if (!json_tree_create_object(&root))
		return NULL;
	tree = json_tree_node_get_tree(root);
	(void)json_tree_node_add_string(root, "id", rec->id);
	(void)json_tree_node_add_string(root, "emailId", rec->email_id);
	(void)json_tree_node_add_string(root, "identityId", rec->identity_id);
	(void)json_tree_node_add_number_int(root, "sendAt",
					    (uintmax_t)rec->send_at);
	envelope = json_tree_node_add_object(root, "envelope");
	(void)json_tree_node_add_string(envelope, "mailFrom", rec->mail_from);
	rcpts = json_tree_node_add_array(envelope, "rcptTo");
	count = array_count(&rec->rcpt_to);
	for (i = 0; i < count; i++) {
		const char *const *rcpt = array_idx(&rec->rcpt_to, i);
		(void)json_tree_node_add_string(rcpts, NULL, *rcpt);
	}
	(void)json_tree_node_add_string(root, "status", rec->status);
	(void)json_tree_node_add_string(root, "undoStatus", "final");
	return tree;
}

/* VacationResponse persistence helpers. */
static const char *jmap_vacation_file(const char *state_dir,
					const char *account_id)
{
	return t_strconcat(state_dir, "/jmap-vacation-",
			   jmap_state_account_hash(account_id), NULL);
}

static void jmap_vacation_load(const char *state_dir, const char *account_id,
			      bool *enabled_r, char **from_r, char **to_r,
			      char **subject_r, char **text_r, char **html_r)
{
	FILE *f;
	char line[4096];

	*enabled_r = FALSE;
	*from_r = NULL;
	*to_r = NULL;
	*subject_r = NULL;
	*text_r = NULL;
	*html_r = NULL;
	if (state_dir == NULL || account_id == NULL)
		return;
	f = fopen(jmap_vacation_file(state_dir, account_id), "r");
	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f) != NULL) {
		char *eq = strchr(line, '=');
		char *nl;
		if (eq == NULL)
			continue;
		*eq = '\0';
		eq++;
		nl = strchr(eq, '\n');
		if (nl != NULL)
			*nl = '\0';
		if (strcmp(line, "isEnabled") == 0)
			*enabled_r = (strcmp(eq, "true") == 0);
		else if (strcmp(line, "fromDate") == 0 && eq[0] != '\0')
			*from_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "toDate") == 0 && eq[0] != '\0')
			*to_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "subject") == 0 && eq[0] != '\0')
			*subject_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "textBody") == 0 && eq[0] != '\0')
			*text_r = p_strdup(pool_datastack_create(), eq);
		else if (strcmp(line, "htmlBody") == 0 && eq[0] != '\0')
			*html_r = p_strdup(pool_datastack_create(), eq);
	}
	(void)fclose(f);
}

static void jmap_vacation_save(const char *state_dir, const char *account_id,
			      bool enabled, const char *from, const char *to,
			      const char *subject, const char *text,
			      const char *html)
{
	FILE *f;

	if (state_dir == NULL || account_id == NULL)
		return;
	f = fopen(jmap_vacation_file(state_dir, account_id), "w");
	if (f == NULL)
		return;
	fprintf(f, "isEnabled=%s\n", enabled ? "true" : "false");
	fprintf(f, "fromDate=%s\n", from == NULL ? "" : from);
	fprintf(f, "toDate=%s\n", to == NULL ? "" : to);
	fprintf(f, "subject=%s\n", subject == NULL ? "" : subject);
	fprintf(f, "textBody=%s\n", text == NULL ? "" : text);
	fprintf(f, "htmlBody=%s\n", html == NULL ? "" : html);
	(void)fclose(f);
}

void jmap_vacation_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	const struct json_tree_node *ids_node = jmap_json_member(args, "ids");
	bool ids_all = ids_node == NULL || json_tree_node_is_null(ids_node);
	bool enabled = FALSE;
	char *from = NULL, *to = NULL, *subject = NULL, *text = NULL, *html = NULL;
	struct json_tree_node *list, *not_found;

	jmap_vacation_load(ctx->state_dir, ctx->account_id, &enabled, &from, &to,
			   &subject, &text, &html);
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	if (!ids_all && json_tree_node_is_array(ids_node)) {
		struct json_tree_node *c;
		for (c = json_tree_node_get_child(ids_node); c != NULL;
		     c = json_tree_node_get_next(c)) {
			const char *rid = jmap_json_str(c);
			if (rid == NULL)
				continue;
			if (strcmp(rid, "singleton") == 0) {
				struct json_tree_node *obj =
					json_tree_node_add_object(list, NULL);
				(void)json_tree_node_add_string(obj, "id", "singleton");
				(void)json_tree_node_add_boolean(obj, "isEnabled", enabled);
				if (from == NULL || from[0] == '\0')
					(void)json_tree_node_add_null(obj, "fromDate");
				else
					(void)json_tree_node_add_string(obj, "fromDate", from);
				if (to == NULL || to[0] == '\0')
					(void)json_tree_node_add_null(obj, "toDate");
				else
					(void)json_tree_node_add_string(obj, "toDate", to);
				if (subject == NULL || subject[0] == '\0')
					(void)json_tree_node_add_null(obj, "subject");
				else
					(void)json_tree_node_add_string(obj, "subject", subject);
				if (text == NULL || text[0] == '\0')
					(void)json_tree_node_add_null(obj, "textBody");
				else
					(void)json_tree_node_add_string(obj, "textBody", text);
				if (html == NULL || html[0] == '\0')
					(void)json_tree_node_add_null(obj, "htmlBody");
				else
					(void)json_tree_node_add_string(obj, "htmlBody", html);
			} else {
				(void)json_tree_node_add_string(not_found, NULL, rid);
			}
		}
	} else {
		struct json_tree_node *obj = json_tree_node_add_object(list, NULL);
		(void)json_tree_node_add_string(obj, "id", "singleton");
		(void)json_tree_node_add_boolean(obj, "isEnabled", enabled);
		if (from == NULL || from[0] == '\0')
			(void)json_tree_node_add_null(obj, "fromDate");
		else
			(void)json_tree_node_add_string(obj, "fromDate", from);
		if (to == NULL || to[0] == '\0')
			(void)json_tree_node_add_null(obj, "toDate");
		else
			(void)json_tree_node_add_string(obj, "toDate", to);
		if (subject == NULL || subject[0] == '\0')
			(void)json_tree_node_add_null(obj, "subject");
		else
			(void)json_tree_node_add_string(obj, "subject", subject);
		if (text == NULL || text[0] == '\0')
			(void)json_tree_node_add_null(obj, "textBody");
		else
			(void)json_tree_node_add_string(obj, "textBody", text);
		if (html == NULL || html[0] == '\0')
			(void)json_tree_node_add_null(obj, "htmlBody");
		else
			(void)json_tree_node_add_string(obj, "htmlBody", html);
	}
	(void)json_tree_node_add_string(response_args, "state", "singleton");
}

void jmap_vacation_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	const struct json_tree_node *node = jmap_json_member(args, "update");
	struct json_tree_node *updated = json_tree_node_add_array(
		response_args, "updated");
	struct json_tree_node *not_updated = json_tree_node_add_object(
		response_args, "notUpdated");
	struct json_tree_node *not_created = json_tree_node_add_object(
		response_args, "notCreated");
	struct json_tree_node *not_destroyed = json_tree_node_add_object(
		response_args, "notDestroyed");
	bool enabled = FALSE;
	char *from = NULL, *to = NULL, *subject = NULL, *text = NULL, *html = NULL;

	jmap_vacation_load(ctx->state_dir, ctx->account_id, &enabled, &from, &to,
			   &subject, &text, &html);
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *iid = json_tree_node_get_name(child);
			if (iid == NULL || strcmp(iid, "singleton") != 0) {
				jmap_add_object_error(not_updated, iid == NULL ? "" : iid,
					JMAP_ERROR_NOT_FOUND, "Unknown identity");
				continue;
			}
			{
				const struct json_tree_node *v;
				v = jmap_json_member(child, "isEnabled");
				if (v != NULL && json_tree_node_is_boolean(v))
					enabled = json_tree_node_is_true(v);
				v = jmap_json_member(child, "fromDate");
				if (v != NULL) {
					if (json_tree_node_is_null(v))
						from = NULL;
					else {
						const char *s = jmap_json_str(v);
						if (s != NULL) from = p_strdup(pool_datastack_create(), s);
					}
				}
				v = jmap_json_member(child, "toDate");
				if (v != NULL) {
					if (json_tree_node_is_null(v))
						to = NULL;
					else {
						const char *s = jmap_json_str(v);
						if (s != NULL) to = p_strdup(pool_datastack_create(), s);
					}
				}
				v = jmap_json_member(child, "subject");
				if (v != NULL) {
					if (json_tree_node_is_null(v))
						subject = NULL;
					else {
						const char *s = jmap_json_str(v);
						if (s != NULL) subject = p_strdup(pool_datastack_create(), s);
					}
				}
				v = jmap_json_member(child, "textBody");
				if (v != NULL) {
					if (json_tree_node_is_null(v))
						text = NULL;
					else {
						const char *s = jmap_json_str(v);
						if (s != NULL) text = p_strdup(pool_datastack_create(), s);
					}
				}
				v = jmap_json_member(child, "htmlBody");
				if (v != NULL) {
					if (json_tree_node_is_null(v))
						html = NULL;
					else {
						const char *s = jmap_json_str(v);
						if (s != NULL) html = p_strdup(pool_datastack_create(), s);
					}
				}
			}
			jmap_vacation_save(ctx->state_dir, ctx->account_id, enabled,
				from, to, subject, text, html);
			(void)json_tree_node_add_string(updated, NULL, "singleton");
		}
	}
	if (jmap_json_member(args, "create") != NULL) {
		struct json_tree_node *c = jmap_json_member(args, "create");
		if (c != NULL && json_tree_node_is_object(c)) {
			struct json_tree_node *ch;
			for (ch = json_tree_node_get_child(c); ch != NULL;
			     ch = json_tree_node_get_next(ch)) {
				jmap_add_object_error(not_created,
					json_tree_node_get_name(ch),
					JMAP_ERROR_SINGLETON, "Cannot create");
			}
		}
	}
	if (jmap_json_member(args, "destroy") != NULL) {
		struct json_tree_node *d = jmap_json_member(args, "destroy");
		if (d != NULL && json_tree_node_is_array(d)) {
			struct json_tree_node *ch;
			for (ch = json_tree_node_get_child(d); ch != NULL;
			     ch = json_tree_node_get_next(ch)) {
				const char *did = jmap_json_str(ch);
				jmap_add_object_error(not_destroyed,
					did == NULL ? "" : did,
					JMAP_ERROR_SINGLETON, "Cannot destroy");
			}
		}
	}
	(void)json_tree_node_add_string(response_args, "oldState", "singleton");
	(void)json_tree_node_add_string(response_args, "newState", "singleton");
}

/* Minimal SMTP client for the container-local mock sink only. */
static int jmap_smtp_read_reply(int fd, char *buf, size_t size)
{
	for (;;) {
		size_t pos = 0;
		ssize_t n;
		int code;

		while (pos + 1 < size) {
			n = read(fd, buf + pos, 1);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				return -1;
			}
			if (n == 0)
				return -1;
			buf[++pos] = '\0';
			if (pos >= 4 && buf[pos - 2] == '\r' &&
			    buf[pos - 1] == '\n') {
				buf[pos - 2] = '\0';
				break;
			}
		}
		if (pos < 4 || buf[0] < '0' || buf[0] > '9' ||
		    buf[1] < '0' || buf[1] > '9' ||
		    buf[2] < '0' || buf[2] > '9')
			return -1;
		code = atoi(buf);
		if (buf[3] != '-')
			return code;
	}
}

static int jmap_smtp_send_line(int fd, const char *line)
{
	size_t len = strlen(line), pos = 0;

	while (pos < len) {
		ssize_t n = write(fd, line + pos, len - pos);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		pos += (size_t)n;
	}
	return 0;
}

static int jmap_smtp_send(const char *sink, const char *mail_from,
			  const ARRAY_TYPE(const_string) *rcpts,
			  const char *data, size_t size, int *code_r)
{
	const char *colon = strrchr(sink, ':');
	char host[128], reply[512];
	int port, fd, code = -1;
	struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
	struct addrinfo hints, *res = NULL;
	const char *const *arr;
	unsigned int i, count;

	*code_r = 0;
	if (sink == NULL || sink[0] == '\0' || colon == NULL ||
	    (size_t)(colon - sink) >= sizeof(host) ||
	    str_to_int(colon + 1, &port) < 0 || port <= 0 || port > 65535)
		return -1;
	memcpy(host, sink, (size_t)(colon - sink));
	host[colon - sink] = '\0';
	if (strcmp(host, "127.0.0.1") != 0 && strcmp(host, "::1") != 0)
		return -1; /* container-local sink only */
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, colon + 1, &hints, &res) != 0 || res == NULL)
		return -1;
	fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (fd < 0) {
		freeaddrinfo(res);
		return -1;
	}
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
		(void)close(fd);
		freeaddrinfo(res);
		return -1;
	}
	freeaddrinfo(res);
	code = jmap_smtp_read_reply(fd, reply, sizeof(reply));
	if (code / 100 != 2)
		goto fail;
	if (jmap_smtp_send_line(fd, "EHLO jmap.local\r\n") < 0 ||
	    (code = jmap_smtp_read_reply(fd, reply, sizeof(reply))) / 100 != 2)
		goto fail;
	if (jmap_smtp_send_line(fd,
		t_strconcat("MAIL FROM:<", mail_from, ">\r\n", NULL)) < 0 ||
	    (code = jmap_smtp_read_reply(fd, reply, sizeof(reply))) / 100 != 2)
		goto fail;
	arr = array_get(rcpts, &count);
	for (i = 0; i < count; i++) {
		if (jmap_smtp_send_line(fd,
			t_strconcat("RCPT TO:<", arr[i], ">\r\n", NULL)) < 0 ||
		    (code = jmap_smtp_read_reply(fd, reply, sizeof(reply))) / 100 != 2)
			goto fail;
	}
	if (jmap_smtp_send_line(fd, "DATA\r\n") < 0 ||
	    (code = jmap_smtp_read_reply(fd, reply, sizeof(reply))) != 354) {
		goto fail;
	}
	/* Dot-stuff lines and terminate with CRLF.CRLF. */
	{
		string_t *stuffed = t_str_new(size + 64);
		bool at_line_start = TRUE;
		size_t i2;
		for (i2 = 0; i2 < size; i2++) {
			char c = data[i2];
			if (at_line_start && c == '.')
				str_append_c(stuffed, '.');
			str_append_c(stuffed, c);
			if (c == '\r' || c == '\n')
				at_line_start = TRUE;
			else
				at_line_start = FALSE;
		}
		if (jmap_smtp_send_line(fd, str_c(stuffed)) < 0)
			goto fail;
	}
	if (jmap_smtp_send_line(fd, data) < 0 ||
	    jmap_smtp_send_line(fd, "\r\n.\r\n") < 0)
		goto fail;
	code = jmap_smtp_read_reply(fd, reply, sizeof(reply));
	(void)jmap_smtp_send_line(fd, "QUIT\r\n");
	(void)close(fd);
	*code_r = code;
	return code / 100 == 2 ? 0 : -1;
fail:
	(void)close(fd);
	return -1;
}

void jmap_identity_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	const struct json_tree_node *ids_node = jmap_json_member(args, "ids");
	const struct json_tree_node *properties =
		jmap_json_member(args, "properties");
	const char *id = jmap_identity_id(ctx->account_id);
	const char *email = t_strconcat(ctx->identity->username,
					"@example.invalid", NULL);
	char *name = NULL, *text_sig = NULL, *html_sig = NULL, *reply_to = NULL;
	int version = 0;
	struct json_tree_node *list, *not_found;
	bool ids_all = ids_node == NULL || json_tree_node_is_null(ids_node);
	const char *state_str;

	jmap_identity_load(ctx->state_dir, ctx->account_id, &name, &text_sig,
			   &html_sig, &reply_to, &version);
	state_str = t_strdup_printf("%s:%d", id, version);
	if (name == NULL)
		name = p_strdup(pool_datastack_create(),
				ctx->identity->username);
	if (text_sig == NULL)
		text_sig = p_strdup(pool_datastack_create(), "");
	if (html_sig == NULL)
		html_sig = p_strdup(pool_datastack_create(), "");
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	if (!ids_all && json_tree_node_is_array(ids_node)) {
		struct json_tree_node *c;
		for (c = json_tree_node_get_child(ids_node); c != NULL;
		     c = json_tree_node_get_next(c)) {
			const char *rid = jmap_json_str(c);
			if (rid == NULL)
				continue;
			if (strcmp(rid, id) == 0) {
				struct json_tree_node *obj =
					json_tree_node_add_object(list, NULL);
				(void)json_tree_node_add_string(obj, "id", id);
				(void)json_tree_node_add_string(obj, "name", name);
				(void)json_tree_node_add_string(obj, "email", email);
				(void)json_tree_node_add_string(obj, "textSignature",
								text_sig);
				(void)json_tree_node_add_string(obj, "htmlSignature",
								html_sig);
				if (reply_to == NULL || reply_to[0] == '\0')
					(void)json_tree_node_add_null(obj, "replyTo");
				else {
					struct json_tree_node *arr =
						json_tree_node_add_array(obj, "replyTo");
					struct json_tree_node *a =
						json_tree_node_add_object(arr, NULL);
					(void)json_tree_node_add_string(a, "name", "");
					(void)json_tree_node_add_string(a, "email", reply_to);
				}
				(void)json_tree_node_add_null(obj, "bcc");
				(void)json_tree_node_add_boolean(obj, "mayDelete",
					FALSE);
			} else {
				(void)json_tree_node_add_string(not_found, NULL, rid);
			}
		}
	} else {
		struct json_tree_node *obj = json_tree_node_add_object(list, NULL);
		(void)json_tree_node_add_string(obj, "id", id);
		(void)json_tree_node_add_string(obj, "name", name);
		(void)json_tree_node_add_string(obj, "email", email);
		(void)json_tree_node_add_string(obj, "textSignature", text_sig);
		(void)json_tree_node_add_string(obj, "htmlSignature", html_sig);
		if (reply_to == NULL || reply_to[0] == '\0')
			(void)json_tree_node_add_null(obj, "replyTo");
		else {
			struct json_tree_node *arr =
				json_tree_node_add_array(obj, "replyTo");
			struct json_tree_node *a =
				json_tree_node_add_object(arr, NULL);
			(void)json_tree_node_add_string(a, "name", "");
			(void)json_tree_node_add_string(a, "email", reply_to);
		}
		(void)json_tree_node_add_null(obj, "bcc");
		(void)json_tree_node_add_boolean(obj, "mayDelete", FALSE);
	}
	(void)properties; /* TODO: apply property filtering */
	{
		const char *identity_state = jmap_state_compute(
			pool_datastack_create(), "id", &state_str, 1);
		jmap_state_journal_put(ctx->state_dir, ctx->account_id,
			identity_state, &id, 1);
			
		(void)json_tree_node_add_string(response_args, "state",
			identity_state);
	}
	/* store for changes handler comparison */
	(void)state_str;
}

void jmap_identity_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	const char *id = jmap_identity_id(ctx->account_id);
	char *name = NULL, *text_sig = NULL, *html_sig = NULL, *reply_to = NULL;
	int version = 0;
	const char *state_str;
	const char *since = jmap_arg_str(args, "sinceState");
	jmap_identity_load(ctx->state_dir, ctx->account_id, &name, &text_sig,
			   &html_sig, &reply_to, &version);
	state_str = t_strdup_printf("%s:%d", id, version);
	const char *identity_state = jmap_state_compute(
		pool_datastack_create(), "id",
		(const char *const *)&state_str, 1);
	(void)json_tree_node_add_string(response_args, "oldState",
		since == NULL ? identity_state : since);
	(void)json_tree_node_add_string(response_args, "newState", identity_state);
	
	if (since == NULL || strcmp(since, identity_state) == 0) {
		(void)json_tree_node_add_boolean(response_args,
			"hasMoreChanges", FALSE);
		(void)json_tree_node_add_array(response_args, "created");
		(void)json_tree_node_add_array(response_args, "updated");
		(void)json_tree_node_add_array(response_args, "destroyed");
		return;
	}
	{
		ARRAY_TYPE(const_string) old_ids;
		if (jmap_state_journal_get(pool_datastack_create(), ctx->state_dir,
					   ctx->account_id, since, &old_ids) < 0) {
			jmap_set_method_error(response_args,
				JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
				"Cannot calculate changes from the given state",
				call_id);
			return;
		}
		{
			ARRAY_TYPE(const_string) cur;
			p_array_init(&cur, pool_datastack_create(), 1);
			array_append(&cur, &id, 1);
			jmap_state_add_changes(response_args, &old_ids, &cur,
				256, &(bool){FALSE});
		}
	}
}

void jmap_identity_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	const char *id = jmap_identity_id(ctx->account_id);
	struct json_tree_node *node = jmap_json_member(args, "update");
	struct json_tree_node *updated = json_tree_node_add_array(
		response_args, "updated");
	struct json_tree_node *not_updated = json_tree_node_add_object(
		response_args, "notUpdated");
	const char *if_in_state = jmap_arg_str(args, "ifInState");
	pool_t pool = pool_datastack_create();

	(void)json_tree_node_add_string(response_args, "oldState", id);
	if (node != NULL && json_tree_node_is_object(node)) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *iid = json_tree_node_get_name(child);
			if (iid == NULL || strcmp(iid, id) != 0) {
				jmap_add_object_error(not_updated, iid == NULL ? "" : iid,
					JMAP_ERROR_NOT_FOUND, "Unknown identity");
				continue;
			}
			(void)json_tree_node_add_string(updated, NULL, iid);
			/* Persist updated properties */
			{
		const struct json_tree_node *u = jmap_json_member(child, "name");
		const struct json_tree_node *ts = jmap_json_member(child, "textSignature");
		const struct json_tree_node *hs = jmap_json_member(child, "htmlSignature");
		const struct json_tree_node *rt = jmap_json_member(child, "replyTo");
		char *name = NULL, *text_sig = NULL, *html_sig = NULL, *reply_to = NULL;
		int version = 0;

		jmap_identity_load(ctx->state_dir, ctx->account_id, &name, &text_sig,
				   &html_sig, &reply_to, &version);
		if (name == NULL) name = p_strdup(pool_datastack_create(), ctx->identity->username);
		if (text_sig == NULL) text_sig = p_strdup(pool_datastack_create(), "");
		if (html_sig == NULL) html_sig = p_strdup(pool_datastack_create(), "");
		if (reply_to == NULL) reply_to = p_strdup(pool_datastack_create(), "");
		if (u != NULL) {
			const char *v = jmap_json_str(u);
			if (v != NULL) name = p_strdup(pool_datastack_create(), v);
		}
		if (ts != NULL) {
			const char *v = jmap_json_str(ts);
			if (v != NULL) text_sig = p_strdup(pool_datastack_create(), v);
		}
		if (hs != NULL) {
			const char *v = jmap_json_str(hs);
			if (v != NULL) html_sig = p_strdup(pool_datastack_create(), v);
		}
		if (rt != NULL && json_tree_node_is_null(rt)) {
			reply_to = p_strdup(pool_datastack_create(), "");
		} else if (rt != NULL && json_tree_node_is_array(rt)) {
			struct json_tree_node *first =
				json_tree_node_get_child(rt);
			const char *em = first == NULL ? NULL :
				jmap_arg_str(first, "email");
			reply_to = p_strdup(pool_datastack_create(),
				em == NULL ? "" : em);
		}
		version++;
		jmap_identity_save(ctx->state_dir, ctx->account_id, name, text_sig,
				   html_sig, reply_to, version);
		{
			const char *iid = jmap_identity_id(ctx->account_id);
			const char *vstr = t_strdup_printf("%s:%d", iid, version);
			const char *istate = jmap_state_compute(
				pool_datastack_create(), "id", &vstr, 1);
			jmap_state_journal_put(ctx->state_dir, ctx->account_id,
				istate, &iid, 1);
		}
		}
	}
	}
	(void)json_tree_node_add_string(response_args, "newState", id);
	(void)if_in_state;
	(void)pool;
}

void jmap_submission_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args ATTR_UNUSED,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	ARRAY_TYPE(jmap_submission_record) records;
	ARRAY_TYPE(const_string) ids;
	const struct json_tree_node *ids_node = jmap_json_member(args, "ids");
	struct json_tree_node *list, *not_found;
	unsigned int i;

	if (jmap_submission_load(pool_datastack_create(), ctx->state_dir,
				 ctx->account_id, &records) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			"Storage unavailable", call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "state",
		jmap_submission_state(pool_datastack_create(), &records, &ids));
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	if (ids_node == NULL || json_tree_node_is_null(ids_node)) {
		for (i = 0; i < array_count(&records); i++) {
			struct json_tree *sub =
				jmap_submission_serialize(array_idx(&records, i));
			if (sub != NULL) {
				(void)jmap_json_copy_node(list, NULL,
					json_tree_get_root(sub));
				json_tree_unref(&sub);
			}
		}
	} else if (json_tree_node_is_array(ids_node)) {
		struct json_tree_node *c;
		for (c = json_tree_node_get_child(ids_node); c != NULL;
		     c = json_tree_node_get_next(c)) {
			const char *rid = jmap_json_str(c);
			bool found = FALSE;
			if (rid == NULL)
				continue;
			for (i = 0; i < array_count(&records); i++) {
				const struct jmap_submission_record *sr =
					array_idx(&records, i);
				if (strcmp(sr->id, rid) != 0)
					continue;
				{
					struct json_tree *sub =
						jmap_submission_serialize(sr);
					if (sub != NULL) {
						(void)jmap_json_copy_node(list, NULL,
							json_tree_get_root(sub));
						json_tree_unref(&sub);
					}
				}
				found = TRUE;
				break;
			}
			if (!found)
				(void)json_tree_node_add_string(not_found, NULL, rid);
		}
	}
}

static void jmap_submission_changes_common(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id, bool query_mode)
{
	ARRAY_TYPE(jmap_submission_record) records;
	ARRAY_TYPE(const_string) ids, old_ids;
	const char *since = jmap_arg_str(args, query_mode ?
		"sinceQueryState" : "sinceState");
	const char *state;

	if (jmap_submission_load(pool_datastack_create(), ctx->state_dir,
				 ctx->account_id, &records) < 0) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_SERVER_ERROR, "Storage unavailable", call_id);
		return;
	}
	state = jmap_submission_state(pool_datastack_create(), &records, &ids);
	jmap_state_journal_put(ctx->state_dir, ctx->account_id, state,
		array_count(&ids) == 0 ? NULL : array_front(&ids),
		array_count(&ids));
	if (since == NULL || strcmp(since, state) == 0) {
		(void)json_tree_node_add_string(response_args, "oldState",
			since == NULL ? state : since);
		(void)json_tree_node_add_string(response_args, "newState", state);
		(void)json_tree_node_add_array(response_args, "created");
		(void)json_tree_node_add_array(response_args, "updated");
		(void)json_tree_node_add_array(response_args, "destroyed");
		(void)json_tree_node_add_array(response_args, "added");
		(void)json_tree_node_add_array(response_args, "removed");
		(void)json_tree_node_add_boolean(response_args, "hasMoreChanges",
			FALSE);
		(void)json_tree_node_add_boolean(response_args,
			"canCalculateChanges", TRUE);
		(void)json_tree_node_add_number_int(response_args, "total",
			array_count(&ids));
		return;
	}
	if (jmap_state_journal_get(pool_datastack_create(), ctx->state_dir,
				   ctx->account_id, since, &old_ids) < 0) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
			"Cannot calculate changes from the given state",
			call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "oldState", since);
	(void)json_tree_node_add_string(response_args, "newState", state);
	(void)json_tree_node_add_array(response_args, "created");
	(void)json_tree_node_add_array(response_args, "updated");
	(void)json_tree_node_add_array(response_args, "destroyed");
	(void)json_tree_node_add_array(response_args, "added");
	(void)json_tree_node_add_array(response_args, "removed");
	(void)json_tree_node_add_boolean(response_args, "hasMoreChanges", FALSE);
	(void)json_tree_node_add_boolean(response_args,
		"canCalculateChanges", TRUE);
	(void)json_tree_node_add_number_int(response_args, "total",
					    array_count(&ids));
}

void jmap_submission_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args ATTR_UNUSED,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	jmap_submission_changes_common(ctx, args, response_args,
		method_responses, call_id, FALSE);
}

void jmap_submission_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args ATTR_UNUSED,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED,
	const char *call_id ATTR_UNUSED)
{
	ARRAY_TYPE(jmap_submission_record) records;
	ARRAY_TYPE(const_string) ids;
	struct json_tree_node *result;
	unsigned int i;

	if (jmap_submission_load(pool_datastack_create(), ctx->state_dir,
				 ctx->account_id, &records) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			"Storage unavailable", call_id);
		return;
	}
	(void)json_tree_node_add_string(response_args, "state",
		jmap_submission_state(pool_datastack_create(), &records, &ids));
	(void)json_tree_node_add_string(response_args, "queryState",
		jmap_submission_state(pool_datastack_create(), &records, &ids));
	result = json_tree_node_add_array(response_args, "ids");
	for (i = 0; i < array_count(&records); i++) {
		const struct jmap_submission_record *rec =
			array_idx(&records, i);
		(void)json_tree_node_add_string(result, NULL, rec->id);
	}
	(void)json_tree_node_add_number_int(response_args, "total",
					    array_count(&records));
	(void)json_tree_node_add_boolean(response_args, "canCalculateChanges",
		TRUE);
	(void)json_tree_node_add_number_int(response_args, "position", 0);
}

void jmap_submission_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args ATTR_UNUSED,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids ATTR_UNUSED,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	jmap_submission_changes_common(ctx, args, response_args,
		method_responses, call_id, TRUE);
}

void jmap_submission_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args,
	struct json_tree_node *response_args,
	struct json_tree *tree ATTR_UNUSED,
	struct json_tree_node *created_ids,
	struct json_tree_node *method_responses ATTR_UNUSED, const char *call_id)
{
	struct json_tree_node *create = jmap_json_member(args, "create");
	struct json_tree_node *created = json_tree_node_add_object(
		response_args, "created");
	struct json_tree_node *not_created = json_tree_node_add_object(
		response_args, "notCreated");
	struct json_tree_node *on_success_update = json_tree_node_add_object(
		response_args, "onSuccessUpdateEmail");
	struct json_tree_node *on_success_destroy = json_tree_node_add_object(
		response_args, "onSuccessDestroyEmail");
	const char *identity_id = jmap_identity_id(ctx->account_id);

	if (create == NULL || !json_tree_node_is_object(create)) {
		jmap_set_method_error(response_args,
			JMAP_ERROR_INVALID_REQUEST, "Missing create object",
			call_id);
		return;
	}
	if (ctx->settings->jmap_submission_sink[0] == '\0') {
		jmap_set_method_error(response_args,
			JMAP_ERROR_AUTHORIZATION_FAIL,
			"No submission sink configured; relay disabled",
			call_id);
		return;
	}
	if (json_tree_node_get_child_count(create) > JMAP_MAX_SUBMISSION_OBJECTS) {
		jmap_set_method_error(response_args, JMAP_ERROR_LIMIT,
			"Too many submission objects", call_id);
		return;
	}
	{
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(create); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *client_id = json_tree_node_get_name(child);
			const char *email_id = jmap_arg_str(child, "emailId");
			const char *given_identity = jmap_arg_str(child,
								"identityId");
			const char *vname = NULL;
			uint32_t uid = 0;
			struct json_tree_node *envelope =
				jmap_json_member(child, "envelope");
			struct json_tree_node *rcpts =
				envelope == NULL ? NULL :
					jmap_json_member(envelope, "rcptTo");
			if (envelope == NULL) {
				const char *raw = NULL;
				size_t raw_len = 0;
				const char *from_hdr = NULL, *to_hdr = NULL;
				struct message_address *addr;
				char *mail_from = NULL;
				struct json_tree_node *env_node, *rcpt_arr;

				if (email_id != NULL && jmap_find_email(ctx->mail_user,
						    pool_datastack_create(),
						    email_id, &vname, &uid) &&
				    jmap_blob_read_email(ctx->mail_user, vname, uid,
							&raw, &raw_len) == 0) {
					from_hdr = jmap_mime_header_value(raw, raw_len,
						"From");
					to_hdr = jmap_mime_header_value(raw, raw_len,
						"To");
				}
				env_node = json_tree_node_add_object(child, "envelope");
				if (from_hdr != NULL) {
					addr = message_address_parse(
						pool_datastack_create(),
						(const unsigned char *)from_hdr,
						strlen(from_hdr), 1, 0);
					if (addr != NULL && addr->mailbox != NULL &&
					    addr->mailbox[0] != '\0') {
						string_t *mf = t_str_new(128);
						str_append(mf, addr->mailbox);
						if (addr->domain != NULL &&
						    addr->domain[0] != '\0') {
							str_append_c(mf, '@');
							str_append(mf, addr->domain);
						}
						mail_from = (char *)p_strdup(
							pool_datastack_create(),
							str_c(mf));
					}
				}
				if (mail_from == NULL)
					mail_from = (char *)t_strdup_printf("%s@example.invalid",
						ctx->identity->username);
				json_tree_node_add_string(env_node, "mailFrom",
					mail_from);
				rcpt_arr = json_tree_node_add_array(env_node, "rcptTo");
				if (to_hdr != NULL) {
					addr = message_address_parse(
						pool_datastack_create(),
						(const unsigned char *)to_hdr,
						strlen(to_hdr), 32, 0);
					for (; addr != NULL; addr = addr->next) {
						string_t *em = t_str_new(128);
						if (addr->mailbox == NULL ||
						    addr->mailbox[0] == '\0')
							continue;
						str_append(em, addr->mailbox);
						if (addr->domain != NULL &&
						    addr->domain[0] != '\0') {
							str_append_c(em, '@');
							str_append(em, addr->domain);
						}
						json_tree_node_add_string(rcpt_arr, NULL,
							str_c(em));
					}
				}
				envelope = env_node;
				rcpts = rcpt_arr;
				fprintf(stderr, "SUBMIT derived mail_from=%s rcpts=%u to_hdr=%s\n",
					mail_from == NULL ? "(null)" : mail_from,
					json_tree_node_get_child_count(rcpt_arr),
					to_hdr == NULL ? "(null)" : to_hdr);
				fprintf(stderr, "SUBMIT derived rcpts=%u\n",
					json_tree_node_get_child_count(rcpt_arr));
			}
			const char *mail_from;
			const char *data = NULL;
			size_t data_size = 0, size;
			ARRAY_TYPE(const_string) recipients;
			struct jmap_submission_record rec;
			int smtp_code = 0, ret;

			if (email_id == NULL) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Missing emailId");
				continue;
			}
			if (given_identity != NULL &&
			    strcmp(given_identity, identity_id) != 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid identityId");
				continue;
			}
			if (envelope == NULL || rcpts == NULL ||
			    !json_tree_node_is_array(rcpts) ||
			    json_tree_node_get_child_count(rcpts) == 0 ||
			    json_tree_node_get_child_count(rcpts) >
				JMAP_MAX_RECIPIENTS) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid submission, identity or envelope");
				continue;
			}
			const struct json_tree_node *mf_node =
				jmap_json_member(envelope, "mailFrom");
			if (mf_node != NULL && json_tree_node_is_object(mf_node))
				mail_from = jmap_arg_str(mf_node, "email");
			else
				mail_from = jmap_arg_str(envelope, "mailFrom");
			if (mail_from == NULL || strchr(mail_from, '@') == NULL ||
			    strpbrk(mail_from, "\r\n<>") != NULL) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_INVALID_REQUEST,
					"Invalid envelope mailFrom");
				continue;
			}
			t_array_init(&recipients, 4);
			{
				struct json_tree_node *r;
				for (r = json_tree_node_get_child(rcpts); r != NULL;
				     r = json_tree_node_get_next(r)) {
					const char *addr;
					if (json_tree_node_is_object(r))
						addr = jmap_arg_str(r, "email");
					else
						addr = jmap_json_str(r);
					if (addr == NULL ||
					    strchr(addr, '@') == NULL ||
					    strpbrk(addr, "\r\n<>") != NULL)
						break;
					array_append(&recipients, &addr, 1);
				}
				if (array_count(&recipients) == 0 ||
				    r != NULL) {
					jmap_add_object_error(not_created,
						client_id,
						JMAP_ERROR_INVALID_REQUEST,
						"Invalid envelope rcptTo");
					continue;
				}
			}
			if (!jmap_find_email(ctx->mail_user,
					     pool_datastack_create(), email_id,
					     &vname, &uid)) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_NOT_FOUND, "Unknown emailId");
				continue;
			}
			if (jmap_blob_read_email(ctx->mail_user, vname, uid,
						 &data, &data_size) < 0) {
				jmap_add_object_error(not_created, client_id,
					JMAP_ERROR_NOT_FOUND,
					"Email content unavailable");
				continue;
			}
			size = data_size;
			ret = jmap_smtp_send(ctx->settings->jmap_submission_sink,
					     mail_from, &recipients, data, size,
					     &smtp_code);
			i_info("jmap submission request_id=- outcome=%s status=%d",
				ret == 0 ? "accepted" : "rejected", smtp_code);
			if (ret < 0) {
				jmap_add_object_error(not_created, client_id,
					smtp_code >= 400 && smtp_code < 500 ?
						JMAP_ERROR_LIMIT :
						JMAP_ERROR_SERVER_ERROR,
					"Submission rejected by sink");
				continue;
			}
			memset(&rec, 0, sizeof(rec));
			rec.id = p_strdup(pool_datastack_create(),
				jmap_submission_id(ctx->account_id, email_id,
						   ioloop_time));
			rec.email_id = p_strdup(pool_datastack_create(), email_id);
			rec.identity_id = p_strdup(pool_datastack_create(),
						   identity_id);
			rec.mail_from = p_strdup(pool_datastack_create(),
						 mail_from);
			rec.rcpt_to = recipients;
			rec.send_at = ioloop_time;
			rec.status = "submitted";
			jmap_submission_append(ctx->state_dir, ctx->account_id,
					       &rec);
			{
				struct json_tree *obj =
					jmap_submission_serialize(&rec);
				if (obj != NULL) {
					(void)jmap_json_copy_node(created, client_id,
						json_tree_get_root(obj));
					json_tree_unref(&obj);
				}
			}
			(void)json_tree_node_add_string(created_ids, client_id,
							rec.id);
			{
				const struct json_tree_node *destroy =
					jmap_json_member(child,
						"onSuccessDestroyEmail");
				struct json_tree_node *d;
				for (d = destroy == NULL ? NULL :
					json_tree_node_get_child(destroy);
				     d != NULL;
				     d = json_tree_node_get_next(d)) {
					const char *eid = jmap_json_str(d);
					if (eid != NULL &&
					    strcmp(eid, email_id) == 0 &&
					    jmap_expunge_email(ctx->mail_user,
							       vname, uid) == 0)
						(void)json_tree_node_add_true(
							on_success_destroy, eid);
				}
			}
			(void)on_success_update;
		}
	}
}
