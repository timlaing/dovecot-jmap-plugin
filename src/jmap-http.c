/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "json-generator.h"
#include "jmap-http.h"
#include "jmap-session.h"
#include "jmap-settings.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static bool jmap_line_is_safe(const char *line, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)line[i];
		if (c == '\0' || (c < 32 && c != '\t') || c == 127)
			return FALSE;
	}
	return TRUE;
}

static bool jmap_parse_content_length(const char *value, size_t *len_r)
{
	size_t len = 0;
	size_t i;

	if (value[0] == '\0')
		return FALSE;
	for (i = 0; value[i] != '\0'; i++) {
		if (value[i] < '0' || value[i] > '9')
			return FALSE;
		if (len > (SIZE_MAX - (size_t)(value[i] - '0')) / 10)
			return FALSE;
		len = len * 10 + (size_t)(value[i] - '0');
	}
	*len_r = len;
	return TRUE;
}

enum jmap_http_parse_result
jmap_http_parse(const char *data, size_t size, size_t max_body_size,
		struct jmap_http_request *req_r, size_t *total_size_r,
		const char **error_r)
{
	const char *crlf, *pos, *end;
	size_t content_length = 0, header_end, i;
	const char *method, *target, *version;

	memset(req_r, 0, sizeof(*req_r));
	if (size == 0)
		return JMAP_HTTP_INCOMPLETE;

	crlf = memchr(data, '\n', size);
	if (crlf == NULL) {
		if (size > JMAP_HTTP_MAX_REQUEST_LINE) {
			*error_r = "request line too long";
			return JMAP_HTTP_ERROR;
		}
		return JMAP_HTTP_INCOMPLETE;
	}
	if ((size_t)(crlf - data) + 1 > JMAP_HTTP_MAX_REQUEST_LINE) {
		*error_r = "request line too long";
		return JMAP_HTTP_ERROR;
	}
	if (crlf == data || crlf[-1] != '\r' ||
	    !jmap_line_is_safe(data, (size_t)(crlf - data) - 1)) {
		*error_r = "malformed request line";
		return JMAP_HTTP_ERROR;
	}

	/* Parse: METHOD SP target SP HTTP/1.1 */
	{
		size_t line_len = (size_t)(crlf - data) - 1;
		const char *line_end = data + line_len;
		const char *sp1 = memchr(data, ' ', line_len);
		const char *sp2;
		if (sp1 == NULL) {
			*error_r = "malformed request line";
			return JMAP_HTTP_ERROR;
		}
		sp2 = memchr(sp1 + 1, ' ', (size_t)(line_end - sp1 - 1));
		if (sp2 == NULL || sp2 + 1 >= line_end ||
		    memchr(sp2 + 1, ' ', (size_t)(line_end - sp2 - 1)) != NULL) {
			*error_r = "malformed request line";
			return JMAP_HTTP_ERROR;
		}
		method = t_strndup(data, (size_t)(sp1 - data));
		target = t_strndup(sp1 + 1, (size_t)(sp2 - sp1 - 1));
		version = t_strndup(sp2 + 1, (size_t)(line_end - sp2 - 1));
	}
	if (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0 &&
	    strcmp(method, "HEAD") != 0 && strcmp(method, "OPTIONS") != 0) {
		*error_r = "unsupported HTTP method";
		return JMAP_HTTP_ERROR;
	}
	if (target[0] != '/' || strstr(target, "\r") != NULL ||
	    strstr(target, "\n") != NULL) {
		*error_r = "invalid request target";
		return JMAP_HTTP_ERROR;
	}
	if (strcmp(version, "HTTP/1.1") != 0 &&
	    strcmp(version, "HTTP/1.0") != 0) {
		*error_r = "unsupported HTTP version";
		return JMAP_HTTP_ERROR;
	}
	req_r->method = method;
	req_r->target = target;
	req_r->version = version;

	pos = crlf + 1;
	end = data + size;
	for (;;) {
		const char *colon;
		size_t name_len, value_len, value_start;
		const char *line;
		size_t line_len;

		crlf = NULL;
		for (i = 0; pos + i < end && i + 1 <= JMAP_HTTP_MAX_HEADER_LINE; i++) {
			if (pos[i] == '\n') {
				crlf = pos + i;
				break;
			}
		}
		if (crlf == NULL) {
			if (end - pos > JMAP_HTTP_MAX_HEADER_LINE) {
				*error_r = "header line too long";
				return JMAP_HTTP_ERROR;
			}
			return JMAP_HTTP_INCOMPLETE;
		}
		line = pos;
		line_len = (size_t)(crlf - line);
		if (line_len > 0 && line[line_len - 1] == '\r')
			line_len--;
		if (line_len == 0) {
			header_end = (size_t)((crlf + 1) - data);
			break;
		}
		if (crlf == pos || crlf[-1] != '\r' ||
		    !jmap_line_is_safe(line, line_len) ||
		    req_r->header_count >= JMAP_HTTP_MAX_HEADERS) {
			*error_r = "malformed or too many headers";
			return JMAP_HTTP_ERROR;
		}
		colon = memchr(line, ':', line_len);
		if (colon == NULL || colon == line) {
			*error_r = "malformed header";
			return JMAP_HTTP_ERROR;
		}
		name_len = (size_t)(colon - line);
		if (name_len > JMAP_HTTP_MAX_HEADER_NAME) {
			*error_r = "header name too long";
			return JMAP_HTTP_ERROR;
		}
		for (i = 0; i < name_len; i++) {
			if (!((line[i] >= 'a' && line[i] <= 'z') ||
			      (line[i] >= 'A' && line[i] <= 'Z') ||
			      (line[i] >= '0' && line[i] <= '9') ||
			      line[i] == '-')) {
				*error_r = "invalid header name";
				return JMAP_HTTP_ERROR;
			}
		}
		value_start = name_len + 1;
		value_len = line_len - value_start;
		while (value_len > 0 && (line[value_start] == ' ' ||
					 line[value_start] == '\t')) {
			value_start++;
			value_len--;
		}
		while (value_len > 0 && (line[value_start + value_len - 1] == ' ' ||
					 line[value_start + value_len - 1] == '\t'))
			value_len--;
		if (value_len > JMAP_HTTP_MAX_HEADER_VALUE) {
			*error_r = "header value too long";
			return JMAP_HTTP_ERROR;
		}
		req_r->headers[req_r->header_count].name =
			t_strndup(line, name_len);
		req_r->headers[req_r->header_count].value =
			t_strndup(line + value_start, value_len);
		req_r->header_count++;
		pos = crlf + 1;
	}

	if (jmap_http_find_header(req_r, "Transfer-Encoding") != NULL) {
		*error_r = "chunked transfer encoding is not supported";
		return JMAP_HTTP_ERROR;
	}
	{
		const char *cl = jmap_http_find_header(req_r, "Content-Length");
		if (cl != NULL) {
			if (!jmap_parse_content_length(cl, &content_length)) {
				*error_r = "invalid Content-Length";
				return JMAP_HTTP_ERROR;
			}
		}
	}
	if (content_length > max_body_size) {
		*error_r = "request body exceeds limit";
		return JMAP_HTTP_ERROR;
	}
	if (header_end > size || size - header_end < content_length)
		return JMAP_HTTP_INCOMPLETE;
	if (size - header_end > content_length + max_body_size) {
		*error_r = "trailing bytes beyond request body";
		return JMAP_HTTP_ERROR;
	}
	req_r->body = data + header_end;
	req_r->body_len = content_length;
	*total_size_r = header_end + content_length;
	return JMAP_HTTP_OK;
}

const char *jmap_http_find_header(const struct jmap_http_request *req,
				  const char *name)
{
	unsigned int i;

	for (i = 0; i < req->header_count; i++) {
		if (strcasecmp(req->headers[i].name, name) == 0)
			return req->headers[i].value;
	}
	return NULL;
}

bool jmap_cors_preflight_target(const char *target, const char *url_prefix)
{
	const char *query = strchr(target, '?');
	const char *path = query == NULL ? target :
		t_strndup(target, (size_t)(query - target));
	size_t prefix_len;

	if (strcmp(path, JMAP_WELL_KNOWN_PATH) == 0)
		return TRUE;
	prefix_len = strlen(url_prefix);
	return strncmp(path, url_prefix, prefix_len) == 0;
}

bool jmap_http_extract_allowed_origin(const char *data, size_t size,
				      const char *cors_origins,
				      const char **origin_r)
{
	static const char name[] = "Origin:";
	size_t pos = 0, lines = 0, limit;
	bool seen_origin = FALSE, found = FALSE;

	*origin_r = NULL;
	if (cors_origins == NULL || cors_origins[0] == '\0' || data == NULL)
		return FALSE;
	limit = size < 65536U ? size : 65536U;
	while (pos < limit && lines <= JMAP_HTTP_MAX_HEADERS + 1) {
		const char *line = data + pos;
		const char *nl = memchr(line, '\n', limit - pos);
		size_t len = nl == NULL ? limit - pos : (size_t)(nl - line);
		size_t value_start, value_len;

		if (len > 0 && line[len - 1] == '\r')
			len--;
		if (len == 0)
			break; /* end of header block */
		if (!jmap_line_is_safe(line, len)) {
			*origin_r = NULL;
			return FALSE;
		}
		lines++;
		if (len >= sizeof(name) - 1 &&
		    strncasecmp(line, name, sizeof(name) - 1) == 0) {
			const char *origin;

			if (seen_origin || nl == NULL) {
				*origin_r = NULL;
				return FALSE; /* ambiguous or incomplete Origin */
			}
			seen_origin = TRUE;
			value_start = sizeof(name) - 1;
			while (value_start < len && (line[value_start] == ' ' ||
						    line[value_start] == '\t'))
				value_start++;
			value_len = len - value_start;
			while (value_len > 0 &&
			       (line[value_start + value_len - 1] == ' ' ||
				line[value_start + value_len - 1] == '\t'))
				value_len--;
			origin = t_strndup(line + value_start, value_len);
			if (jmap_cors_origin_allowed(cors_origins, origin)) {
				*origin_r = origin;
				found = TRUE;
			}
		}
		if (nl == NULL)
			break;
		pos = (size_t)(nl - data) + 1;
	}
	return found;
}

void jmap_http_write_response(struct ostream *output, unsigned int status,
			      const char *reason, const char *content_type,
			      const char *body, size_t body_len,
			      const char *extra_headers, const char *cors_origin)
{
	string_t *hdr = t_str_new(512);

	str_printfa(hdr, "HTTP/1.1 %u %s\r\n", status, reason);
	str_append(hdr, "Content-Type: ");
	str_append(hdr, content_type);
	str_printfa(hdr, "\r\nContent-Length: %zu\r\n", body_len);
	str_append(hdr, "Cache-Control: no-store\r\n");
	str_append(hdr, "X-Content-Type-Options: nosniff\r\n");
	str_append(hdr, "Vary: Origin\r\n");
	if (jmap_cors_origin_is_valid(cors_origin)) {
		str_printfa(hdr, "Access-Control-Allow-Origin: %s\r\n"
			    "Access-Control-Allow-Credentials: true\r\n",
			    cors_origin);
	}
	if (extra_headers != NULL && extra_headers[0] != '\0') {
		str_append(hdr, extra_headers);
		if (hdr->used < 2 || str_data(hdr)[hdr->used - 2] != '\r' ||
		    str_data(hdr)[hdr->used - 1] != '\n')
			str_append(hdr, "\r\n");
	}
	str_append(hdr, "Connection: close\r\n\r\n");
	o_stream_nsend(output, str_data(hdr), hdr->used);
	if (body_len > 0)
		o_stream_nsend(output, body, body_len);
	o_stream_flush(output);
}

void jmap_http_write_problem(struct ostream *output, unsigned int status,
			     const char *type, const char *title,
			     const char *detail, const char *extra_headers,
			     const char *cors_origin)
{
	string_t *body = t_str_new(512);

	str_append(body, "{\"type\":\"");
	json_append_escaped(body, type);
	str_append(body, "\",\"title\":\"");
	json_append_escaped(body, title);
	str_append(body, "\",\"detail\":\"");
	json_append_escaped(body, detail == NULL ? "" : detail);
	str_printfa(body, "\",\"status\":%u}", status);
	jmap_http_write_response(output, status, title,
				 "application/problem+json; charset=utf-8",
				 (const char *)str_data(body), str_len(body),
				 extra_headers, cors_origin);
}
