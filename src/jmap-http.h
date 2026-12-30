/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_HTTP_H
#define JMAP_HTTP_H

#include <lib.h>
#include <ostream.h>
#include <stdbool.h>
#include <stddef.h>

#define JMAP_HTTP_MAX_REQUEST_LINE 8192U
#define JMAP_HTTP_MAX_HEADER_LINE 8192U
#define JMAP_HTTP_MAX_HEADERS 64U
#define JMAP_HTTP_MAX_HEADER_NAME 128U
#define JMAP_HTTP_MAX_HEADER_VALUE 4096U

#define JMAP_CORS_ALLOW_METHODS "GET, POST, OPTIONS"
#define JMAP_CORS_ALLOW_HEADERS "Authorization, Content-Type"
#define JMAP_CORS_MAX_AGE_SECS 600U

struct jmap_http_header {
	const char *name;
	const char *value;
};

struct jmap_http_request {
	const char *method;
	const char *target;
	const char *version;
	struct jmap_http_header headers[JMAP_HTTP_MAX_HEADERS];
	unsigned int header_count;
	const char *body;
	size_t body_len;
};

enum jmap_http_parse_result {
	JMAP_HTTP_INCOMPLETE = 0,
	JMAP_HTTP_OK,
	JMAP_HTTP_ERROR
};

enum jmap_http_parse_result
jmap_http_parse(const char *data, size_t size, size_t max_body_size,
		struct jmap_http_request *req_r, size_t *total_size_r,
		const char **error_r);

const char *jmap_http_find_header(const struct jmap_http_request *req,
				  const char *name);

/* Only /.well-known/jmap and paths under url_prefix are preflight targets. */
bool jmap_cors_preflight_target(const char *target, const char *url_prefix);

/* Best-effort scan of raw (possibly incomplete) request bytes for a single
   allowed Origin header before full HTTP parsing succeeds. Returns FALSE for
   ambiguous, unsafe or disallowed input; never returns untrusted origins. */
bool jmap_http_extract_allowed_origin(const char *data, size_t size,
				      const char *cors_origins,
				      const char **origin_r);

/* cors_origin must be NULL or an exact validated HTTPS origin; the response
   builder re-validates before emitting any Access-Control-* header. */
void jmap_http_write_response(struct ostream *output, unsigned int status,
			      const char *reason, const char *content_type,
			      const char *body, size_t body_len,
			      const char *extra_headers, const char *cors_origin);

void jmap_http_write_problem(struct ostream *output, unsigned int status,
			     const char *type, const char *title,
			     const char *detail, const char *extra_headers,
			     const char *cors_origin);

#endif
