/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "hex-binary.h"
#include "istream.h"
#include "mail-storage.h"
#include "mail-search.h"
#include "mail-search-build.h"
#include "message-address.h"
#include "message-date.h"
#include "message-part.h"
#include "message-part-data.h"
#include "sha2.h"
#include "str.h"
#include "jmap-dispatch.h"
#include "jmap-email.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-mailbox.h"
#include "jmap-read-methods.h"

#include <ctype.h>
#include <string.h>
#include <time.h>

static const char *jmap_sha256_prefix(const char *input, const char *prefix,
				      unsigned int hex_len)
{
	unsigned char digest[SHA256_RESULTLEN];

	sha256_get_digest(input, strlen(input), digest);
	return t_strconcat(prefix,
		t_strndup(binary_to_hex(digest, sizeof(digest)), hex_len),
		NULL);
}

const char *jmap_email_id_from_guid(const char *guid)
{
	return jmap_sha256_prefix(guid, "em_", 32);
}

const char *jmap_email_blob_id_from_guid(const char *guid)
{
	return jmap_sha256_prefix(guid, "bl_", 32);
}

static const char *jmap_first_line(const char *str)
{
	const char *eol = strpbrk(str, "\r\n");

	return eol == NULL ? str : t_strndup(str, (size_t)(eol - str));
}

static void jmap_append_bounded_header(ARRAY_TYPE(const_string) *names,
				       ARRAY_TYPE(const_string) *values,
				       const char *name, const char *value,
				       pool_t pool)
{
	size_t len;

	if (name == NULL || value == NULL || array_count(names) >=
	    JMAP_EMAIL_MAX_HEADERS)
		return;
	len = strlen(value);
	if (len > JMAP_EMAIL_MAX_HEADER_VALUE)
		len = JMAP_EMAIL_MAX_HEADER_VALUE;
	value = p_strndup(pool, value, len);
	array_append(names, &name, 1);
	array_append(values, &value, 1);
}

/* Detect a Content-Disposition: attachment MIME header line in raw message
   bytes, without misclassifying multipart/alternative bodies or prose. */
static bool jmap_has_attachment_disposition(const char *data, size_t size)
{
	static const char *key = "content-disposition";
	size_t i;

	if (data == NULL)
		return FALSE;
	for (i = 0; i + strlen(key) + 12 < size; i++) {
		const char *p;

		if (strncasecmp(data + i, key, strlen(key)) != 0)
			continue;
		p = data + i + strlen(key);
		while (p < data + size && (*p == ' ' || *p == '\t'))
			p++;
		if (p >= data + size || *p != ':')
			continue;
		p++;
		while (p < data + size && (*p == ' ' || *p == '\t'))
			p++;
		if ((size_t)(p - data) + 10 >= size)
			continue;
		if (strncasecmp(p, "attachment", 10) == 0)
			return TRUE;
	}
	return FALSE;
}

static const char *jmap_iso_utc(time_t t)
{
	struct tm tm;
	static char buf[32];

	if (gmtime_r(&t, &tm) == NULL)
		return "1970-01-01T00:00:00Z";
	if (strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
		return "1970-01-01T00:00:00Z";
	return buf;
}

static void jmap_serialize_addresses(struct json_tree_node *root,
				     const char *name, const char *value)
{
	struct json_tree_node *arr = name == NULL ? root :
		json_tree_node_add_array(root, name);
	struct message_address *addr;

	if (value == NULL)
		return;
	addr = message_address_parse(pool_datastack_create(),
		(const unsigned char *)value, strlen(value), 32, 0);
	for (; addr != NULL; addr = addr->next) {
		struct json_tree_node *obj;
		string_t *email = t_str_new(128);

		if (addr->mailbox != NULL && addr->mailbox[0] != '\0') {
			str_append(email, addr->mailbox);
			if (addr->domain != NULL && addr->domain[0] != '\0') {
				str_append_c(email, '@');
				str_append(email, addr->domain);
			}
		}
		obj = json_tree_node_add_object(arr, NULL);
		(void)json_tree_node_add_string(obj, "name",
			addr->name == NULL ? "" : addr->name);
		(void)json_tree_node_add_string(obj, "email", str_c(email));
	}
}

static void jmap_serialize_message_ids(struct json_tree_node *root,
				       const char *name, const char *value)
{
	struct json_tree_node *arr = name == NULL ? root :
		json_tree_node_add_array(root, name);
	const char *p = value;

	while (p != NULL && *p != '\0') {
		const char *lt = strchr(p, '<');
		const char *gt;

		if (lt == NULL)
			break;
		gt = strchr(lt + 1, '>');
		if (gt == NULL)
			break;
		(void)json_tree_node_add_string(arr, NULL,
			t_strndup(lt + 1, (size_t)(gt - lt - 1)));
		p = gt + 1;
	}
}

static void jmap_serialize_body_structure(struct json_tree_node *root,
					  const struct jmap_email_record *rec)
{
	struct json_tree_node *bs, *body;

	bs = json_tree_node_add_object(root, "bodyStructure");
	body = json_tree_node_add_object(bs, "body");
	(void)json_tree_node_add_string(body, "type", "text/plain");
	(void)json_tree_node_add_string(body, "partId",
		t_strdup_printf("%s_1", rec->blob_id));
	(void)json_tree_node_add_number_int(body, "size", rec->size);
	(void)json_tree_node_add_boolean(body, "isEncodingProblem", FALSE);
	(void)json_tree_node_add_boolean(body, "isTruncated",
					 rec->body_truncated);
}

static void jmap_serialize_body_part(struct json_tree_node *arr,
				     const struct jmap_email_record *rec)
{
	struct json_tree_node *part = json_tree_node_add_object(arr, NULL);

	(void)json_tree_node_add_string(part, "partId",
		t_strdup_printf("%s_1", rec->blob_id));
	(void)json_tree_node_add_string(part, "blobId", rec->blob_id);
	(void)json_tree_node_add_string(part, "type", "text/plain");
	(void)json_tree_node_add_number_int(part, "size",
		strlen(rec->body_value == NULL ? "" : rec->body_value));
	(void)json_tree_node_add_null(part, "name");
	(void)json_tree_node_add_null(part, "disposition");
	(void)json_tree_node_add_null(part, "cid");
	(void)json_tree_node_add_null(part, "language");
	(void)json_tree_node_add_null(part, "location");
}

static void jmap_serialize_headers(struct json_tree_node *root,
				   const struct jmap_email_record *rec)
{
	struct json_tree_node *headers;
	unsigned int i, count = array_count(&rec->header_names);

	headers = json_tree_node_add_array(root, "headers");
	for (i = 0; i < count; i++) {
		const char *const *names = array_idx(&rec->header_names, i);
		const char *const *values = array_idx(&rec->header_values, i);
		struct json_tree_node *h = json_tree_node_add_object(headers, NULL);

		(void)json_tree_node_add_string(h, "name", *names);
		(void)json_tree_node_add_string(h, "value", *values);
	}
}

static bool jmap_want_property(const struct json_tree_node *properties,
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

static bool jmap_extract_urls(const char *value, ARRAY_TYPE(const_string) *urls)
{
	const char *p = value;

	while ((p = strchr(p, '<')) != NULL) {
		const char *gt = strchr(p + 1, '>');
		const char *url;
		if (gt == NULL)
			break;
		url = t_strndup(p + 1, (size_t)(gt - p - 1));
		if (strncasecmp(url, "http://", 7) == 0 ||
		    strncasecmp(url, "https://", 8) == 0 ||
		    strncasecmp(url, "mailto:", 7) == 0)
			array_append(urls, &url, 1);
		p = gt + 1;
	}
	return array_count(urls) > 0;
}

/* Emit a single header instance in the requested RFC 8621 form. Returns FALSE
   when the value cannot be parsed for the requested form. */
static bool jmap_add_header_form(struct json_tree_node *parent,
				 const char *name, const char *form,
				 const char *value)
{
	if (strcmp(form, "asAddresses") == 0) {
		jmap_serialize_addresses(parent, name, value);
		return TRUE;
	}
	if (strcmp(form, "asMessageIds") == 0) {
		jmap_serialize_message_ids(parent, name, value);
		return TRUE;
	}
	if (strcmp(form, "asDate") == 0) {
		time_t ts = 0;
		int tz = 0;
		if (!message_date_parse((const unsigned char *)value,
					strlen(value), &ts, &tz))
			return FALSE;
		(void)json_tree_node_add_string(parent, name, jmap_iso_utc(ts));
		return TRUE;
	}
	if (strcmp(form, "asURLs") == 0) {
		ARRAY_TYPE(const_string) urls;
		struct json_tree_node *arr;
		const char *const *v;
		unsigned int n;

		t_array_init(&urls, 4);
		if (!jmap_extract_urls(value, &urls))
			return FALSE;
		arr = name == NULL ? parent : json_tree_node_add_array(parent, name);
		v = array_get(&urls, &n);
		for (unsigned int i = 0; i < n; i++)
			(void)json_tree_node_add_string(arr, NULL, v[i]);
		return TRUE;
	}
	if (strcmp(form, "asGroupedAddresses") == 0) {
		struct json_tree_node *groups = name == NULL ? parent :
			json_tree_node_add_array(parent, name);
		const char *gcolon = strchr(value, ':');
		const char *gsemi = gcolon == NULL ? NULL : strchr(gcolon, ';');
		struct message_address *addr;
		struct json_tree_node *group = NULL;
		bool any_group = FALSE, has_group = FALSE;
		const char *parse_str = value;

		if (gcolon != NULL && gsemi != NULL) {
			group = json_tree_node_add_object(groups, NULL);
			(void)json_tree_node_add_string(group, "name",
				t_strndup(value, (size_t)(gcolon - value)));
			(void)json_tree_node_add_array(group, "addresses");
			any_group = has_group = TRUE;
			parse_str = t_strndup(gcolon + 1,
				(size_t)(gsemi - gcolon - 1));
		}
		addr = message_address_parse(pool_datastack_create(),
			(const unsigned char *)parse_str, strlen(parse_str),
			64, 0);

		for (; addr != NULL; addr = addr->next) {
			struct json_tree_node *obj;
			string_t *email = t_str_new(128);

			if (addr->mailbox == NULL || addr->mailbox[0] == '\0') {
				if (addr->name != NULL && addr->name[0] != '\0') {
					group = json_tree_node_add_object(groups, NULL);
					(void)json_tree_node_add_string(group, "name",
						addr->name);
					(void)json_tree_node_add_array(group, "addresses");
					has_group = any_group = TRUE;
				} else {
					group = NULL;
					has_group = FALSE;
				}
				continue;
			}
			str_append(email, addr->mailbox);
			if (addr->domain != NULL && addr->domain[0] != '\0') {
				str_append_c(email, '@');
				str_append(email, addr->domain);
			}
			if (!any_group) {
				if (group == NULL) {
					group = json_tree_node_add_object(
						groups, NULL);
					(void)json_tree_node_add_null(group,
						"name");
					(void)json_tree_node_add_array(group,
						"addresses");
				}
				obj = json_tree_node_add_object(
					json_tree_node_get_member(group,
						"addresses"), NULL);
			} else {
				obj = json_tree_node_add_object(has_group ?
					json_tree_node_get_member(group,
						"addresses") : groups, NULL);
			}
			(void)json_tree_node_add_string(obj, "name",
				addr->name == NULL ? "" : addr->name);
			(void)json_tree_node_add_string(obj, "email", str_c(email));
		}
		return TRUE;
	}
	(void)json_tree_node_add_string(parent, name, value);
	return TRUE;
}

static void jmap_serialize_custom_header(struct json_tree_node *root,
					 const struct jmap_email_record *rec,
					 const char *prop)
{
	const char *wanted = prop + strlen("header:");
	const char *colon = strrchr(wanted, ':');
	const char *form = "asText";
	const char *const *values;
	unsigned int i, count = array_count(&rec->header_names), matches = 0;
	bool all = FALSE;
	ARRAY_TYPE(const_string) found;

	t_array_init(&found, 4);
	if (colon != NULL && strcmp(colon + 1, "all") == 0) {
		all = TRUE;
		wanted = t_strndup(wanted, (size_t)(colon - wanted));
		colon = strrchr(wanted, ':');
	}
	if (colon != NULL) {
		const char *suffix = colon + 1;
		if (strcmp(suffix, "asAddresses") == 0 ||
		    strcmp(suffix, "asMessageIds") == 0 ||
		    strcmp(suffix, "asDate") == 0 ||
		    strcmp(suffix, "asURLs") == 0 ||
		    strcmp(suffix, "asGroupedAddresses") == 0)
			form = suffix;
		wanted = t_strndup(wanted, (size_t)(colon - wanted));
	}
	for (i = 0; i < count; i++) {
		const char *const *names = array_idx(&rec->header_names, i);
		if (strcasecmp(*names, wanted) == 0)
			array_append(&found, array_idx(&rec->header_values, i), 1);
	}
	values = array_get(&found, &matches);
	if (matches == 0) {
		if (all)
			(void)json_tree_node_add_array(root, prop);
		else
			(void)json_tree_node_add_null(root, prop);
		return;
	}
	if (all) {
		struct json_tree_node *arr =
			json_tree_node_add_array(root, prop);
		for (i = 0; i < matches; i++) {
			if (!jmap_add_header_form(arr, NULL, form, values[i]))
				(void)json_tree_node_add_null(arr, NULL);
		}
		return;
	}
	if (!jmap_add_header_form(root, prop, form, values[matches - 1]))
		(void)json_tree_node_add_null(root, prop);
}

struct json_tree *jmap_email_serialize(const struct jmap_email_record *rec)
{
	return jmap_email_serialize_filtered(rec, NULL, NULL, FALSE, 0);
}

struct json_tree *
jmap_email_serialize_filtered(const struct jmap_email_record *rec,
			      const struct json_tree_node *properties,
			      const struct json_tree_node *body_properties,
			      bool fetch_all_body_values,
			      unsigned int max_body_value_bytes)
{
	struct json_tree_node *root, *mailbox_ids, *keywords, *body_values;
	struct json_tree_node *child;
	struct json_tree *tree;
	unsigned int i, count;
	const char *part_id = t_strdup_printf("%s_1", rec->blob_id);

	if (!json_tree_create_object(&root))
		return NULL;
	tree = json_tree_node_get_tree(root);
	(void)json_tree_node_add_string(root, "id", rec->id);
	if (jmap_want_property(properties, "blobId"))
		(void)json_tree_node_add_string(root, "blobId", rec->blob_id);
	if (jmap_want_property(properties, "threadId"))
		(void)json_tree_node_add_string(root, "threadId", rec->thread_id);
	if (jmap_want_property(properties, "size"))
		(void)json_tree_node_add_number_int(root, "size", rec->size);
	if (jmap_want_property(properties, "receivedAt"))
		(void)json_tree_node_add_string(root, "receivedAt",
			jmap_iso_utc(rec->received_at));
	if (jmap_want_property(properties, "sentAt")) {
		time_t sent = rec->received_at;
		if (rec->date != NULL) {
			int tz = 0;
			time_t parsed = 0;
			if (message_date_parse(
				(const unsigned char *)rec->date,
				strlen(rec->date), &parsed, &tz))
				sent = parsed;
		}
		(void)json_tree_node_add_string(root, "sentAt",
			jmap_iso_utc(sent));
	}
	if (jmap_want_property(properties, "subject") && rec->subject != NULL)
		(void)json_tree_node_add_string(root, "subject", rec->subject);
	if (jmap_want_property(properties, "from"))
		jmap_serialize_addresses(root, "from", rec->from);
	if (jmap_want_property(properties, "to"))
		jmap_serialize_addresses(root, "to", rec->to);
	if (jmap_want_property(properties, "cc"))
		jmap_serialize_addresses(root, "cc", rec->cc);
	if (jmap_want_property(properties, "bcc"))
		jmap_serialize_addresses(root, "bcc", rec->bcc);
	if (jmap_want_property(properties, "messageId"))
		jmap_serialize_message_ids(root, "messageId", rec->message_id);
	if (jmap_want_property(properties, "inReplyTo"))
		jmap_serialize_message_ids(root, "inReplyTo", rec->in_reply_to);
	if (jmap_want_property(properties, "references"))
		jmap_serialize_message_ids(root, "references", rec->references);
	if (jmap_want_property(properties, "preview")) {
		const char *body = rec->body_value == NULL ? "" : rec->body_value;
		(void)json_tree_node_add_string(root, "preview",
			t_strndup(body, strlen(body) > 256 ? 256 :
				  strlen(body)));
	}
	if (jmap_want_property(properties, "mailboxIds")) {
		mailbox_ids = json_tree_node_add_object(root, "mailboxIds");
		count = array_count(&rec->mailbox_ids);
		for (i = 0; i < count; i++) {
			const char *const *id = array_idx(&rec->mailbox_ids, i);
			(void)json_tree_node_add_true(mailbox_ids, *id);
		}
	}
	if (jmap_want_property(properties, "keywords")) {
		keywords = json_tree_node_add_object(root, "keywords");
		count = array_count(&rec->keywords);
		for (i = 0; i < count; i++) {
			const char *const *kw = array_idx(&rec->keywords, i);
			(void)json_tree_node_add_true(keywords, *kw);
		}
	}
	if (jmap_want_property(properties, "hasAttachment"))
		(void)json_tree_node_add_boolean(root, "hasAttachment",
						 rec->has_attachment);
	if (jmap_want_property(properties, "headers"))
		jmap_serialize_headers(root, rec);
	if (jmap_want_property(properties, "bodyStructure"))
		jmap_serialize_body_structure(root, rec);
	if (jmap_want_property(properties, "textBody")) {
		struct json_tree_node *arr =
			json_tree_node_add_array(root, "textBody");
		jmap_serialize_body_part(arr, rec);
	}
	if (jmap_want_property(properties, "htmlBody"))
		(void)json_tree_node_add_array(root, "htmlBody");
	if (jmap_want_property(properties, "attachments"))
		(void)json_tree_node_add_array(root, "attachments");
	if (jmap_want_property(properties, "bodyValues") ||
	    fetch_all_body_values) {
		const char *body = rec->body_value == NULL ? "" : rec->body_value;
		size_t len = strlen(body);
		bool truncated = rec->body_truncated;

		if (max_body_value_bytes > 0 && len > max_body_value_bytes) {
			len = max_body_value_bytes;
			truncated = TRUE;
		}
		body_values = json_tree_node_add_object(root, "bodyValues");
		{
			struct json_tree_node *part =
				json_tree_node_add_object(body_values, part_id);
			(void)json_tree_node_add_string(part, "value",
				t_strndup(body, len));
			(void)json_tree_node_add_boolean(part, "isTruncated",
							 truncated);
			(void)json_tree_node_add_boolean(part, "isUTF8", TRUE);
		}
	}
	if (properties != NULL && json_tree_node_is_array(properties)) {
		for (child = json_tree_node_get_child(properties); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *prop = jmap_json_str(child);
			if (prop != NULL && strncmp(prop, "header:", 7) == 0)
				jmap_serialize_custom_header(root, rec, prop);
		}
	}
	(void)body_properties;
	return tree;
}

static int jmap_str_cmp(const char *const *a, const char *const *b)
{
	return strcmp(*a, *b);
}

static const char *jmap_sorted_list_str(ARRAY_TYPE(const_string) *arr)
{
	const char *const *v;
	unsigned int count;
	string_t *out = t_str_new(256);

	array_sort(arr, jmap_str_cmp);
	v = array_get(arr, &count);
	for (unsigned int i = 0; i < count; i++) {
		if (i > 0)
			str_append_c(out, ',');
		str_append(out, v[i]);
	}
	return str_c(out);
}

void jmap_email_state_entries(pool_t pool,
	const ARRAY_TYPE(jmap_email_record) *records,
	ARRAY_TYPE(const_string) *entries_r)
{
	const struct jmap_email_record *rec;
	unsigned int i, count = array_count(records);

	p_array_init(entries_r, pool, count);
	for (i = 0; i < count; i++) {
		ARRAY_TYPE(const_string) mailboxes, keywords;
		const char *entry;

		rec = array_idx(records, i);
		t_array_init(&mailboxes, array_count(&rec->mailbox_ids));
		t_array_init(&keywords, array_count(&rec->keywords));
		for (unsigned int j = 0;
		     j < array_count(&rec->mailbox_ids); j++)
			array_append(&mailboxes,
				array_idx(&rec->mailbox_ids, j), 1);
		for (unsigned int j = 0; j < array_count(&rec->keywords); j++)
			array_append(&keywords,
				array_idx(&rec->keywords, j), 1);
		entry = t_strdup_printf("%s:%"PRIuUOFF_T":%ld:%s:%s:%s",
			rec->id, rec->size, (long)rec->received_at,
			rec->thread_id == NULL ? "" : rec->thread_id,
			jmap_sorted_list_str(&keywords),
			jmap_sorted_list_str(&mailboxes));
		entry = p_strdup(pool, entry);
		array_append(entries_r, &entry, 1);
	}
}

static struct jmap_email_record *
jmap_email_find_or_add(ARRAY_TYPE(jmap_email_record) *records,
		       pool_t pool, const char *id)
{
	struct jmap_email_record *rec;
	unsigned int i;

	for (i = 0; i < array_count(records); i++) {
		rec = array_idx_modifiable(records, i);
		if (strcmp(rec->id, id) == 0)
			return rec;
	}
	rec = array_append_space(records);
	p_array_init(&rec->mailbox_ids, pool, 2);
	p_array_init(&rec->keywords, pool, 4);
	p_array_init(&rec->header_names, pool, 8);
	p_array_init(&rec->header_values, pool, 8);
	rec->id = id;
	return rec;
}

static void jmap_collect_headers(struct mail *mail, pool_t pool,
				 struct jmap_email_record *rec)
{
	static const char *const wanted[] = {
		"Subject", "From", "To", "Cc", "Bcc", "Date", "Message-ID",
		"In-Reply-To", "References", "List-Unsubscribe",
		"X-Custom-Header", "Content-Type", "Content-Disposition", NULL
	};
	unsigned int i;
	const char *const *values;

	for (i = 0; wanted[i] != NULL; i++) {
		if (mail_get_headers_utf8(mail, wanted[i], &values) > 0) {
			unsigned int j;
			for (j = 0; values[j] != NULL; j++) {
				const char *val = jmap_first_line(values[j]);
				jmap_append_bounded_header(&rec->header_names,
					&rec->header_values, wanted[i], val, pool);
				if (rec->subject == NULL &&
				    strcmp(wanted[i], "Subject") == 0)
					rec->subject = p_strdup(pool, val);
				if (rec->from == NULL &&
				    strcmp(wanted[i], "From") == 0)
					rec->from = p_strdup(pool, val);
				if (rec->to == NULL &&
				    strcmp(wanted[i], "To") == 0)
					rec->to = p_strdup(pool, val);
				if (rec->cc == NULL &&
				    strcmp(wanted[i], "Cc") == 0)
					rec->cc = p_strdup(pool, val);
				if (rec->bcc == NULL &&
				    strcmp(wanted[i], "Bcc") == 0)
					rec->bcc = p_strdup(pool, val);
				if (rec->date == NULL &&
				    strcmp(wanted[i], "Date") == 0) {
					time_t ts = 0;
					int tz = 0;
					rec->date = p_strdup(pool, val);
					if (message_date_parse(
						(const unsigned char *)val,
						strlen(val), &ts, &tz))
						rec->sent_at = ts;
				}
				if (rec->message_id == NULL &&
				    strcmp(wanted[i], "Message-ID") == 0)
					rec->message_id = p_strdup(pool, val);
				if (rec->in_reply_to == NULL &&
				    strcmp(wanted[i], "In-Reply-To") == 0)
					rec->in_reply_to = p_strdup(pool, val);
				if (rec->references == NULL &&
				    strcmp(wanted[i], "References") == 0)
					rec->references = p_strdup(pool, val);
				if (strcmp(wanted[i], "Content-Disposition") == 0 &&
				    strcasestr(val, "attachment") != NULL)
					rec->has_attachment = TRUE;
			}
		}
	}
	/* Collect additional headers from the raw header block so arbitrary
	   header:<name> properties can be resolved. */
	{
		struct istream *input;
		struct message_size hdr_size;
		const unsigned char *data;
		size_t size = 0;

		if (mail_get_stream(mail, &hdr_size, NULL, &input) == 0) {
			(void)i_stream_read(input);
			data = i_stream_get_data(input, &size);
			if (data != NULL) {
				size_t limit = size < hdr_size.physical_size ?
					size : hdr_size.physical_size;
				size_t pos = 0;
				while (pos < limit) {
					const unsigned char *eol = memchr(data + pos,
						'\n', limit - pos);
					size_t line_len = eol == NULL ? limit - pos :
						(size_t)(eol - data - pos);
					const char *line = (const char *)data + pos;
					const char *colon;
					unsigned int k, n;

					if (line_len > 0 && line[line_len - 1] == '\r')
						line_len--;
					if (line_len == 0)
						break;
					colon = memchr(line, ':', line_len);
					pos = eol == NULL ? limit :
						(size_t)(eol - data) + 1;
					if (colon == NULL || colon == line)
						continue;
					{
						const char *name = t_strndup(line,
							(size_t)(colon - line));
						const char *val = colon + 1;
						size_t vlen = line_len -
							(size_t)(colon - line) - 1;
						bool seen = FALSE;

						while (vlen > 0 && (*val == ' ' ||
								   *val == '\t')) {
							val++; vlen--;
						}
						n = array_count(&rec->header_names);
						for (k = 0; k < n; k++) {
							const char *const *e =
								array_idx(&rec->header_names, k);
							if (strcasecmp(*e, name) == 0) {
								seen = TRUE;
								break;
							}
						}
						if (!seen)
							jmap_append_bounded_header(
								&rec->header_names,
								&rec->header_values,
								p_strdup(pool, name),
								t_strndup(val, vlen), pool);
					}
				}
			}
		}
	}
}

int jmap_email_list(struct mail_user *user, pool_t pool,
		    ARRAY_TYPE(jmap_email_record) *records_r,
		    const char **error_r)
{
	ARRAY_TYPE(jmap_mailbox_record) mailboxes;
	const struct jmap_mailbox_record *mbox;
	struct jmap_email_record *rec;
	unsigned int i;
	const char *error = NULL;

	p_array_init(records_r, pool, 32);
	if (jmap_mailbox_list(user, pool, &mailboxes, &error) < 0) {
		*error_r = error;
		return -1;
	}
	for (i = 0; i < array_count(&mailboxes); i++) {
		struct mailbox *box;
		struct mailbox_transaction_context *t;
		struct mail_search_args *sargs;
		struct mail_search_context *sctx;
		struct mail *mail;
		const char *guid;
		const char *const *keywords;

		mbox = array_idx(&mailboxes, i);
		box = mailbox_alloc_for_user(user, mbox->vname, 0);
		if (mailbox_open(box) < 0 ||
		    mailbox_sync(box, MAILBOX_SYNC_FLAG_FULL_READ) < 0) {
			mailbox_free(&box);
			*error_r = t_strdup_printf("Failed to open mailbox %s",
						   mbox->vname);
			return -1;
		}
		sargs = mail_search_build_init();
		mail_search_build_add_all(sargs);
		mail_search_args_init(sargs, box, FALSE, NULL);
		t = mailbox_transaction_begin(box, 0, __func__);
		sctx = mailbox_search_init(t, sargs, NULL, MAIL_FETCH_MESSAGE_PARTS, NULL);
		while (mailbox_search_next(sctx, &mail)) {
			const char *id, *blob_id;
			time_t received = 0;
			uoff_t size = 0;

			guid = NULL;
			(void)mail_get_special(mail, MAIL_FETCH_GUID, &guid);
			if (guid == NULL || guid[0] == '\0')
				guid = t_strdup_printf("%s:%u", mbox->id, mail->uid);
			id = p_strdup(pool, jmap_email_id_from_guid(guid));
			blob_id = p_strdup(pool, jmap_email_blob_id_from_guid(guid));
			rec = jmap_email_find_or_add(records_r, pool, id);
			array_append(&rec->mailbox_ids, &mbox->id, 1);
			if (rec->blob_id == NULL)
				rec->blob_id = blob_id;
			if (mail_get_received_date(mail, &received) == 0)
				rec->received_at = received;
			if (mail_get_virtual_size(mail, &size) == 0)
				rec->size = size;
			jmap_collect_headers(mail, pool, rec);
			if (rec->sent_at == 0)
				rec->sent_at = rec->received_at;
			if (rec->thread_id == NULL) {
				const char *src = rec->references == NULL ?
					(rec->in_reply_to == NULL ?
					 (rec->message_id == NULL ? guid :
					  rec->message_id) :
					 rec->in_reply_to) : rec->references;
				const char *lt = strchr(src, '<');
				const char *gt = lt == NULL ? NULL :
					strchr(lt + 1, '>');
				if (lt != NULL && gt != NULL)
					src = t_strndup(lt, (size_t)(gt - lt + 1));
				rec->thread_id = p_strdup(pool,
					jmap_sha256_prefix(src, "th_", 32));
			}
			keywords = mail_get_keywords(mail);
			if (keywords != NULL) {
				unsigned int k;
				for (k = 0; keywords[k] != NULL; k++) {
					const char *kw = p_strdup(pool, keywords[k]);
					array_append(&rec->keywords, &kw, 1);
				}
			}
			rec->has_attachment = FALSE;
			if (rec->body_value == NULL) {
				struct istream *input;
				struct message_size hdr_size;
				const unsigned char *data;
				size_t size = 0, total = 0;

				if (mail_get_stream(mail, &hdr_size, NULL,
						    &input) == 0) {
					i_stream_skip(input,
						hdr_size.physical_size);
					(void)i_stream_read(input);
					data = i_stream_get_data(input, &size);
					if (jmap_has_attachment_disposition(
						(const char *)data, size))
						rec->has_attachment = TRUE;
					if (size > JMAP_EMAIL_MAX_BODY_VALUE) {
						size = JMAP_EMAIL_MAX_BODY_VALUE;
						rec->body_truncated = TRUE;
					}
					rec->body_value = p_strndup(pool,
						data == NULL ? "" : (const char *)data,
						size);
					if (i_stream_get_size(input, TRUE, &total) == 0 &&
					    total > size)
						rec->body_truncated = TRUE;
				}
			}
		}
		if (mailbox_search_deinit(&sctx) < 0 ||
		    mailbox_transaction_commit(&t) < 0) {
			mail_search_args_deinit(sargs);
			mail_search_args_unref(&sargs);
			mailbox_free(&box);
			*error_r = "Failed to read mailbox messages";
			return -1;
		}
		mail_search_args_deinit(sargs);
		mail_search_args_unref(&sargs);
		mailbox_free(&box);
	}
	/* Copies of the same RFC 5322 message in different mailboxes may get
	   distinct Dovecot GUIDs; RFC 8621 requires a single Email object with
	   all of its mailboxIds. */
	{
		ARRAY_TYPE(jmap_email_record) unique;

		p_array_init(&unique, pool, array_count(records_r));
		for (i = 0; i < array_count(records_r); i++) {
			struct jmap_email_record *r =
				array_idx_modifiable(records_r, i);
			bool merged = FALSE;

			if (r->message_id != NULL) {
				const char *key = t_strdup_printf(
					"%s|%s|%ld|%"PRIuUOFF_T"|%s",
					r->message_id,
					r->subject == NULL ? "" : r->subject,
					(long)r->sent_at, r->size,
					r->body_value == NULL ? "" :
					r->body_value);
				unsigned int j;
				for (j = 0; j < array_count(&unique); j++) {
					struct jmap_email_record *u =
						array_idx_modifiable(&unique, j);
					const char *ukey;
					if (u->message_id == NULL)
						continue;
					ukey = t_strdup_printf(
						"%s|%s|%ld|%"PRIuUOFF_T"|%s",
						u->message_id,
						u->subject == NULL ? "" :
						u->subject,
						(long)u->sent_at, u->size,
						u->body_value == NULL ? "" :
						u->body_value);
					if (strcmp(ukey, key) != 0)
						continue;
					for (unsigned int k = 0;
					     k < array_count(&r->mailbox_ids);
					     k++) {
						const char *mb = *array_idx(
							&r->mailbox_ids, k);
						array_append(&u->mailbox_ids,
							     &mb, 1);
					}
					for (unsigned int k = 0;
					     k < array_count(&r->keywords);
					     k++) {
						const char *kw = *array_idx(
							&r->keywords, k);
						array_append(&u->keywords,
							     &kw, 1);
					}
					merged = TRUE;
					break;
				}
			}
			if (!merged)
				array_append(&unique, r, 1);
		}
		*records_r = unique;
	}
	return 0;
}

void jmap_email_get_handler(const struct jmap_dispatch_ctx *ctx,
			    const struct json_tree_node *args,
			    struct json_tree_node *response_args,
			    struct json_tree *tree ATTR_UNUSED,
			    struct json_tree_node *created_ids ATTR_UNUSED,
			    struct json_tree_node *method_responses ATTR_UNUSED,
			    const char *call_id ATTR_UNUSED)
{
	ARRAY_TYPE(jmap_email_record) records;
	ARRAY_TYPE(const_string) requested_ids;
	const struct json_tree_node *ids_node = jmap_json_member(args, "ids");
	const struct json_tree_node *properties =
		jmap_json_member(args, "properties");
	const struct json_tree_node *body_properties =
		jmap_json_member(args, "bodyProperties");
	const struct json_tree_node *fetch_all_node =
		jmap_json_member(args, "fetchAllBodyValues");
	const struct json_tree_node *max_bytes_node =
		jmap_json_member(args, "maxBodyValueBytes");
	const struct jmap_email_record *rec;
	const char *error = NULL;
	struct json_tree_node *list, *not_found;
	bool ids_all = ids_node == NULL || json_tree_node_is_null(ids_node);
	bool fetch_all = fetch_all_node != NULL &&
		json_tree_node_get_type(fetch_all_node) == JSON_TYPE_TRUE;
	unsigned int max_bytes = 0, i, j;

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
	if (max_bytes_node != NULL && json_tree_node_is_number(max_bytes_node)) {
		intmax_t val;
		if (json_tree_node_get_intmax(max_bytes_node, &val) >= 0 &&
		    val > 0)
			max_bytes = (unsigned int)val;
	}
	if (ctx->mail_user == NULL) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			"Storage unavailable", call_id);
		return;
	}
	if (jmap_email_list(ctx->mail_user, pool_datastack_create(),
			    &records, &error) < 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_SERVER_ERROR,
			error, call_id);
		return;
	}
	{
		ARRAY_TYPE(const_string) state_ids;
		(void)json_tree_node_add_string(response_args, "state",
			jmap_email_state(pool_datastack_create(), ctx->state_dir,
					 ctx->account_id, &records, &state_ids));
	}
	t_array_init(&requested_ids, 16);
	if (!ids_all) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(ids_node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *id = jmap_json_str(child);
			if (id != NULL)
				array_append(&requested_ids, &id, 1);
		}
	}
	list = json_tree_node_add_array(response_args, "list");
	not_found = json_tree_node_add_array(response_args, "notFound");
	for (i = 0; i < array_count(&records); i++) {
		struct json_tree *email;
		bool wanted = ids_all;

		rec = array_idx(&records, i);
		for (j = 0; !wanted && j < array_count(&requested_ids); j++) {
			const char *const *req = array_idx(&requested_ids, j);
			if (strcmp(*req, rec->id) == 0)
				wanted = TRUE;
		}
		if (!wanted)
			continue;
		email = jmap_email_serialize_filtered(rec, properties,
			body_properties, fetch_all, max_bytes);
		if (email != NULL) {
			(void)jmap_json_copy_node(list, NULL,
				json_tree_get_root(email));
			json_tree_unref(&email);
		}
	}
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
