/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "charset-utf8.h"
#include "istream.h"
#include "mail-storage.h"
#include "message-parser.h"
#include "message-part.h"
#include "str.h"
#include "jmap-email.h"
#include "jmap-json.h"
#include "jmap-mime.h"

#include <stdlib.h>
#include <string.h>

static const char *jmap_mime_unfold(pool_t pool, const char *data, size_t size)
{
	string_t *out = t_str_new(size);
	size_t i;

	for (i = 0; i < size; i++) {
		if ((data[i] == '\r' || data[i] == '\n') &&
		    i + 1 < size && (data[i + 1] == ' ' ||
				     data[i + 1] == '\t')) {
			i++;
			str_append_c(out, ' ');
			continue;
		}
		if (data[i] == '\r' || data[i] == '\n')
			break;
		str_append_c(out, data[i]);
	}
	{
		const char *s = str_c(out);
		while (*s == ' ' || *s == '\t')
			s++;
		return p_strdup(pool, s);
	}
}

const char *jmap_mime_header_value(const char *headers, size_t size,
				    const char *name)
{
	const char *p = headers;
	size_t namelen = strlen(name);

	while (p < headers + size) {
		const char *eol = memchr(p, '\n', (size_t)(headers + size - p));
		const char *end = eol == NULL ? headers + size :
			(const char *)memchr(p, '\r', (size_t)(eol - p));
		size_t linelen = end == NULL ?
			(size_t)(eol == NULL ? headers + size : eol) - (size_t)p :
			(size_t)(end - p);
		const char *colon;

		if (linelen > namelen && strncasecmp(p, name, namelen) == 0 &&
		    p[namelen] == ':') {
			colon = p + namelen + 1;
			return jmap_mime_unfold(pool_datastack_create(), colon,
				(size_t)(p + linelen - colon));
		}
		if (eol == NULL)
			break;
		p = eol + 1;
	}
	return NULL;
}

/* Extract a parameter (or primary value) from a structured MIME header. */
static const char *jmap_mime_param(const char *hdr, const char *key)
{
	const char *p = hdr;

	if (p == NULL)
		return NULL;
	if (key == NULL) {
		const char *semi = strchr(p, ';');
		const char *end = semi == NULL ? p + strlen(p) : semi;
		while (p < end && (*p == ' ' || *p == '\t'))
			p++;
		while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
		return t_strndup(p, (size_t)(end - p));
	}
	while ((p = strchr(p, ';')) != NULL) {
		size_t keylen = strlen(key);
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		if (strncasecmp(p, key, keylen) != 0 || p[keylen] != '=')
			continue;
		p += keylen + 1;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '"') {
			string_t *val = t_str_new(64);
			p++;
			while (*p != '\0' && *p != '"') {
				if (*p == '\\' && p[1] != '\0')
					p++;
				str_append_c(val, *p++);
			}
			return p_strdup(pool_datastack_create(), str_c(val));
		}
		{
			const char *end = p;
			while (*end != '\0' && *end != ';' &&
			       *end != ' ' && *end != '\t')
				end++;
			return t_strndup(p, (size_t)(end - p));
		}
	}
	return NULL;
}

static int jmap_mime_b64_val(unsigned char c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static const char *jmap_mime_decode_base64(pool_t pool, const char *data,
					   size_t size, size_t *out_size_r)
{
	string_t *out = t_str_new(size);
	unsigned int quad = 0, bits = 0;
	size_t i;

	for (i = 0; i < size; i++) {
		int v = jmap_mime_b64_val((unsigned char)data[i]);
		if (v < 0)
			continue;
		quad = (quad << 6) | (unsigned int)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			str_append_c(out, (char)((quad >> bits) & 0xff));
		}
	}
	*out_size_r = str_len(out);
	return p_strndup(pool, str_data(out), str_len(out));
}

static int jmap_mime_hex(unsigned char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static const char *jmap_mime_decode_qp(pool_t pool, const char *data,
				       size_t size, size_t *out_size_r)
{
	string_t *out = t_str_new(size);
	size_t i;

	for (i = 0; i < size; i++) {
		if (data[i] != '=') {
			str_append_c(out, data[i]);
			continue;
		}
		if (i + 1 < size && data[i + 1] == '\n') {
			i++;
			continue;
		}
		if (i + 2 < size && data[i + 1] == '\r' &&
		    data[i + 2] == '\n') {
			i += 2;
			continue;
		}
		if (i + 2 < size) {
			int hi = jmap_mime_hex((unsigned char)data[i + 1]);
			int lo = jmap_mime_hex((unsigned char)data[i + 2]);
			if (hi >= 0 && lo >= 0) {
				str_append_c(out, (char)((hi << 4) | lo));
				i += 2;
				continue;
			}
		}
		str_append_c(out, '=');
	}
	*out_size_r = str_len(out);
	return p_strndup(pool, str_data(out), str_len(out));
}

static const char *jmap_mime_decode_text(pool_t pool, const char *data,
					 size_t size, const char *charset,
					 const char *cte, unsigned int max_bytes,
					 bool *encoding_problem_r,
					 bool *truncated_r,
					 size_t *full_size_r)
{
	const char *decoded, *utf8;
	size_t len = size;
	string_t *out;

	*encoding_problem_r = FALSE;
	*truncated_r = FALSE;
	if (cte != NULL && strcasecmp(cte, "base64") == 0)
		decoded = jmap_mime_decode_base64(pool_datastack_create(),
						  data, size, &len);
	else if (cte != NULL && strcasecmp(cte, "quoted-printable") == 0)
		decoded = jmap_mime_decode_qp(pool_datastack_create(),
					      data, size, &len);
	else
		decoded = p_strndup(pool_datastack_create(), data, size);
	*full_size_r = len;

	if (charset == NULL || charset_is_utf8(charset)) {
		enum charset_result result = CHARSET_RET_OK;
		if (charset_to_utf8_str("UTF-8", NULL, decoded,
					t_str_new(len), &result) < 0 ||
		    result != CHARSET_RET_OK)
			*encoding_problem_r = TRUE;
		utf8 = decoded;
	} else {
		enum charset_result result = CHARSET_RET_OK;

		out = t_str_new(len + 64);
		if (charset_to_utf8_str(charset, NULL, decoded, out,
					&result) < 0 ||
		    result != CHARSET_RET_OK)
			*encoding_problem_r = TRUE;
		utf8 = p_strndup(pool, str_data(out), str_len(out));
	}
	if (max_bytes > 0 && strlen(utf8) > max_bytes) {
		utf8 = t_strndup(utf8, max_bytes);
		*truncated_r = TRUE;
	}
	return p_strdup(pool, utf8);
}

static struct jmap_mime_part *jmap_mime_part_new(pool_t pool)
{
	struct jmap_mime_part *part = p_new(pool, struct jmap_mime_part, 1);

	part->type = "text/plain";
	return part;
}

static struct jmap_mime_part *jmap_mime_parse_node(
	const struct message_part *mp, const char *data, size_t size,
	const char *part_id, const char *blob_id, pool_t pool,
	unsigned int max_body_value_bytes)
{
	struct jmap_mime_part *part = jmap_mime_part_new(pool);
	const char *hdrs, *body, *ct, *cd;
	size_t hdr_size, body_size, full_size = 0;
	uoff_t pos = mp->physical_pos;

	if (part_id == NULL && mp->children == NULL)
		part_id = "1";
	part->part_id = part_id == NULL ? NULL : p_strdup(pool, part_id);
	if (pos > size)
		pos = size;
	hdr_size = mp->header_size.physical_size;
	if (hdr_size > size - pos)
		hdr_size = size - pos;
	body_size = mp->body_size.physical_size;
	if (body_size > size - pos - hdr_size)
		body_size = size - pos - hdr_size;
	hdrs = data + pos;
	body = hdrs + hdr_size;

	ct = jmap_mime_header_value(hdrs, hdr_size, "Content-Type");
	cd = jmap_mime_header_value(hdrs, hdr_size, "Content-Disposition");
	if (ct != NULL) {
		const char *type = jmap_mime_param(ct, NULL);
		if (type != NULL && *type != '\0')
			part->type = p_strdup(pool, type);
		part->charset = jmap_mime_param(ct, "charset");
		if (part->charset != NULL)
			part->charset = p_strdup(pool, part->charset);
		part->name = jmap_mime_param(ct, "name");
		if (part->name != NULL)
			part->name = p_strdup(pool, part->name);
	}
	if (cd != NULL) {
		const char *disp = jmap_mime_param(cd, NULL);
		if (disp != NULL && *disp != '\0')
			part->disposition = p_strdup(pool, disp);
		if (part->name == NULL) {
			part->name = jmap_mime_param(cd, "filename");
			if (part->name != NULL)
				part->name = p_strdup(pool, part->name);
		}
	}
	{
		const char *cid = jmap_mime_header_value(hdrs, hdr_size, "Content-ID");
		const char *lang = jmap_mime_header_value(hdrs, hdr_size,
						    "Content-Language");
		const char *loc = jmap_mime_header_value(hdrs, hdr_size,
						   "Content-Location");
		if (cid != NULL && cid[0] != '\0') {
			const char *lt = strchr(cid, '<');
			const char *gt = lt == NULL ? NULL : strchr(lt + 1, '>');
			if (lt != NULL && gt != NULL)
				cid = t_strndup(lt + 1,
					(size_t)(gt - lt - 1));
			part->cid = p_strdup(pool, cid);
		}
		if (lang != NULL && lang[0] != '\0')
			part->language = p_strdup(pool, lang);
		if (loc != NULL && loc[0] != '\0')
			part->location = p_strdup(pool, loc);
	}
	part->blob_id = blob_id;
	part->is_text = strncasecmp(part->type, "text/", 5) == 0;
	if (mp->children != NULL) {
		const struct message_part *child;
		struct jmap_mime_part **tail = &part->children;
		unsigned int index = 0;

		if (strncasecmp(part->type, "multipart/", 10) != 0)
			part->type = "multipart/mixed";
		for (child = mp->children; child != NULL;
		     child = child->next, index++) {
			*tail = jmap_mime_parse_node(child, data, size,
				t_strdup_printf("%s%s%u", part_id == NULL ? "" :
					part_id, part_id == NULL ? "" : ".",
					index + 1),
				blob_id, pool, max_body_value_bytes);
			tail = &(*tail)->next;
		}
		part->size = mp->body_size.virtual_size;
		return part;
	}
	if (part->is_text) {
		const char *cte = jmap_mime_header_value(hdrs, hdr_size,
			"Content-Transfer-Encoding");
		part->value = jmap_mime_decode_text(pool, body, body_size,
			part->charset, cte, max_body_value_bytes,
			&part->is_encoding_problem, &part->is_truncated,
			&full_size);
		part->size = full_size;
	} else
		part->size = mp->body_size.virtual_size;
	return part;
}

int jmap_mime_parse(struct mail *mail, pool_t pool, const char *blob_id,
		    unsigned int max_body_value_bytes,
		    struct jmap_mime_part **root_r, const char **error_r,
		    const char **raw_r, size_t *raw_size_r)
{
	struct message_part *mp;
	struct istream *input;
	const unsigned char *data;
	size_t size = 0;

	if (mail_get_parts(mail, &mp) < 0 ||
	    mail_get_stream(mail, NULL, NULL, &input) < 0) {
		*error_r = "Failed to read message MIME structure";
		return -1;
	}
	{
		string_t *full = t_str_new(4096);
		unsigned int no_progress = 0;

		while (str_len(full) < JMAP_MIME_MAX_MESSAGE_SIZE &&
		       no_progress < 128) {
			const unsigned char *chunk;
			size_t chunk_size = 0;
			int ret = i_stream_read(input);

			chunk = i_stream_get_data(input, &chunk_size);
			if (chunk != NULL && chunk_size > 0) {
				str_append_data(full, chunk, chunk_size);
				i_stream_skip(input, chunk_size);
				no_progress = 0;
			} else if (ret <= 0) {
				break;
			} else {
				no_progress++;
			}
			if (ret == -1)
				break;
		}
		data = (const unsigned char *)str_data(full);
		size = str_len(full);
	}
	if (blob_id == NULL)
		blob_id = jmap_email_blob_id_from_raw((const char *)data,
						      size);
	*root_r = jmap_mime_parse_node(mp, (const char *)data, size,
				       NULL, blob_id, pool,
				       max_body_value_bytes);
	if (raw_r != NULL)
		*raw_r = p_strndup(pool, (const char *)data, size);
	if (raw_size_r != NULL)
		*raw_size_r = size;
	return 0;
}

int jmap_mime_parse_raw(pool_t pool, const char *data, size_t size,
			const char *blob_id, unsigned int max_body_value_bytes,
			struct jmap_mime_part **root_r)
{
	struct message_parser_settings set;
	struct message_parser_ctx *ctx;
	struct message_block block;
	struct istream *input;
	struct message_part *parts = NULL;

	memset(&set, 0, sizeof(set));
	input = i_stream_create_from_data((const unsigned char *)data, size);
	ctx = message_parser_init(pool, input, &set);
	while (message_parser_parse_next_block(ctx, &block) > 0)
		;
	message_parser_deinit(&ctx, &parts);
	i_stream_unref(&input);
	if (parts == NULL)
		return -1;
	*root_r = jmap_mime_parse_node(parts, data, size, NULL, blob_id,
				       pool, max_body_value_bytes);
	return 0;
}

bool jmap_mime_part_is_attachment(const struct jmap_mime_part *part)
{
	if (part->children != NULL)
		return FALSE;
	if (part->disposition != NULL &&
	    strcasecmp(part->disposition, "attachment") == 0)
		return TRUE;
	if (part->disposition != NULL &&
	    strcasecmp(part->disposition, "inline") == 0)
		return FALSE;
	return part->name != NULL && part->cid == NULL;
}

static bool jmap_mime_want(const struct json_tree_node *body_properties,
			   const char *name)
{
	struct json_tree_node *child;

	if (body_properties == NULL ||
	    !json_tree_node_is_array(body_properties))
		return TRUE;
	for (child = json_tree_node_get_child(body_properties); child != NULL;
	     child = json_tree_node_get_next(child)) {
		const char *prop = jmap_json_str(child);
		if (prop != NULL && strcmp(prop, name) == 0)
			return TRUE;
	}
	return FALSE;
}

void jmap_mime_serialize_part(struct json_tree_node *parent, const char *name,
	const struct jmap_mime_part *part,
	const struct json_tree_node *body_properties)
{
	struct json_tree_node *obj = json_tree_node_add_object(parent, name);

	if (jmap_mime_want(body_properties, "partId")) {
		if (part->part_id != NULL)
			(void)json_tree_node_add_string(obj, "partId",
							part->part_id);
	}
	if (jmap_mime_want(body_properties, "blobId")) {
		if (part->blob_id != NULL)
			(void)json_tree_node_add_string(obj, "blobId",
							part->blob_id);
	}
	if (jmap_mime_want(body_properties, "type"))
		(void)json_tree_node_add_string(obj, "type", part->type);
	if (jmap_mime_want(body_properties, "name")) {
		if (part->name != NULL)
			(void)json_tree_node_add_string(obj, "name", part->name);
		else
			(void)json_tree_node_add_null(obj, "name");
	}
	if (jmap_mime_want(body_properties, "disposition")) {
		if (part->disposition != NULL)
			(void)json_tree_node_add_string(obj, "disposition",
							part->disposition);
		else
			(void)json_tree_node_add_null(obj, "disposition");
	}
	if (jmap_mime_want(body_properties, "cid")) {
		if (part->cid != NULL)
			(void)json_tree_node_add_string(obj, "cid", part->cid);
		else
			(void)json_tree_node_add_null(obj, "cid");
	}
	if (jmap_mime_want(body_properties, "language")) {
		if (part->language != NULL)
			(void)json_tree_node_add_string(obj, "language",
							part->language);
		else
			(void)json_tree_node_add_null(obj, "language");
	}
	if (jmap_mime_want(body_properties, "location")) {
		if (part->location != NULL)
			(void)json_tree_node_add_string(obj, "location",
							part->location);
		else
			(void)json_tree_node_add_null(obj, "location");
	}
	if (jmap_mime_want(body_properties, "charset")) {
		if (part->charset != NULL)
			(void)json_tree_node_add_string(obj, "charset",
							part->charset);
		else
			(void)json_tree_node_add_null(obj, "charset");
	}
	if (jmap_mime_want(body_properties, "size"))
		(void)json_tree_node_add_number_int(obj, "size", part->size);
	if (jmap_mime_want(body_properties, "isEncodingProblem"))
		(void)json_tree_node_add_boolean(obj, "isEncodingProblem",
						 part->is_encoding_problem);
	if (jmap_mime_want(body_properties, "isTruncated"))
		(void)json_tree_node_add_boolean(obj, "isTruncated",
						 part->is_truncated);
	if (part->children != NULL && jmap_mime_want(body_properties, "subParts")) {
		struct json_tree_node *subs =
			json_tree_node_add_array(obj, "subParts");
		const struct jmap_mime_part *child;
		for (child = part->children; child != NULL; child = child->next)
			jmap_mime_serialize_part(subs, NULL, child,
						 body_properties);
	}
}

void jmap_mime_collect(const struct jmap_mime_part *part,
		      enum jmap_mime_collect_kind kind,
		      ARRAY_TYPE(const_string) *part_ids_r)
{
	for (; part != NULL; part = part->next) {
		bool match = FALSE;

		if (part->children != NULL) {
			jmap_mime_collect(part->children, kind, part_ids_r);
			continue;
		}
		switch (kind) {
		case JMAP_MIME_TEXT:
			match = part->is_text &&
				strncasecmp(part->type, "text/plain", 10) == 0;
			break;
		case JMAP_MIME_HTML:
			match = part->is_text &&
				strncasecmp(part->type, "text/html", 9) == 0;
			break;
		case JMAP_MIME_ATTACHMENTS:
			match = jmap_mime_part_is_attachment(part);
			break;
		case JMAP_MIME_ALL_TEXT:
			match = part->is_text;
			break;
		}
		if (match) {
			const char *pid = part->part_id == NULL ? "" :
				part->part_id;
			array_append(part_ids_r, &pid, 1);
		}
	}
}

const struct jmap_mime_part *
jmap_mime_find(const struct jmap_mime_part *part, const char *part_id)
{
	if (part == NULL || part_id == NULL)
		return NULL;
	if ((part->part_id == NULL && part_id[0] == '\0') ||
	    (part->part_id != NULL && strcmp(part->part_id, part_id) == 0))
		return part;
	{
		const struct jmap_mime_part *found =
			jmap_mime_find(part->children, part_id);
		if (found != NULL)
			return found;
	}
	return jmap_mime_find(part->next, part_id);
}
