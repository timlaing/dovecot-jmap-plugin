/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-http.h"

#include <stdio.h>
#include <string.h>

static int expect_parse(const char *name, const char *data, size_t size,
			size_t max_body, enum jmap_http_parse_result expect)
{
	struct jmap_http_request req;
	size_t total = 0;
	const char *error = NULL;
	enum jmap_http_parse_result result =
		jmap_http_parse(data, size, max_body, &req, &total, &error);

	if (result != expect) {
		fprintf(stderr, "FAIL %s: got %d expected %d (error=%s)\n",
			name, (int)result, (int)expect,
			error == NULL ? "" : error);
		return 1;
	}
	return 0;
}

static int test_parse(void)
{
	static const char *good =
		"POST /jmap/ HTTP/1.1\r\n"
		"Host: example.invalid\r\n"
		"Content-Length: 5\r\n"
		"Authorization: Basic dGVzdA==\r\n"
		"\r\n"
		"hello";
	static const char *bad_cl =
		"POST /jmap/ HTTP/1.1\r\nContent-Length: 99999\r\n\r\n";
	static const char *bad_te =
		"POST /jmap/ HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
	static const char *bad_line =
		"POST /jmap/ HTTP/1.1 BAD\r\n\r\n";
	struct jmap_http_request req;
	size_t total = 0;
	const char *error = NULL;
	char long_line[JMAP_HTTP_MAX_REQUEST_LINE + 16];
	string_t *trailing;
	string_t *msg;
	int ret = 0;

	memset(long_line, 'A', sizeof(long_line) - 1);
	long_line[sizeof(long_line) - 1] = '\0';

	if (jmap_http_parse(good, strlen(good) - 1, 1024, &req, &total, &error)
	    != JMAP_HTTP_INCOMPLETE) {
		fprintf(stderr, "truncated request should be incomplete "
			"(error=%s, total=%zu)\n",
			error == NULL ? "" : error, total);
		return 1;
	}
	if (jmap_http_parse(good, strlen(good), 4, &req, &total, &error)
	    != JMAP_HTTP_ERROR) {
		fprintf(stderr, "oversized body should be rejected\n");
		return 1;
	}
	if (jmap_http_parse(good, strlen(good), 1024, &req, &total, &error)
	    != JMAP_HTTP_OK) {
		fprintf(stderr, "valid request rejected: %s\n", error);
		return 1;
	}
	if (strcmp(req.method, "POST") != 0 || strcmp(req.target, "/jmap/") != 0 ||
	    req.body_len != 5 || memcmp(req.body, "hello", 5) != 0 ||
	    strcmp(jmap_http_find_header(&req, "content-length"), "5") != 0 ||
	    strcmp(jmap_http_find_header(&req, "AUTHORIZATION"),
		   "Basic dGVzdA==") != 0) {
		fprintf(stderr, "parsed request fields incorrect\n");
		return 1;
	}
	if (total != strlen(good)) {
		fprintf(stderr, "total size incorrect: %zu\n", total);
		return 1;
	}
	ret |= expect_parse("empty", "", 0, 1024, JMAP_HTTP_INCOMPLETE);
	ret |= expect_parse("no-newline", long_line,
		JMAP_HTTP_MAX_REQUEST_LINE + 1, 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("request-line-incomplete", "GET /jmap/", 10,
		1024, JMAP_HTTP_INCOMPLETE);
	ret |= expect_parse("request-line-too-long", long_line,
		strlen(long_line), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("control-char",
		"GET /jmap/ HTTP/1.1\x01\r\n\r\n",
		strlen("GET /jmap/ HTTP/1.1\x01\r\n\r\n"), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("no-spaces", "GET\r\n\r\n",
		strlen("GET\r\n\r\n"), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("unsupported-method",
		"PUT /jmap/ HTTP/1.1\r\n\r\n",
		strlen("PUT /jmap/ HTTP/1.1\r\n\r\n"), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("preflight-method",
		"OPTIONS /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid\r\n\r\n",
		strlen("OPTIONS /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid\r\n\r\n"),
		1024, JMAP_HTTP_OK);
	ret |= expect_parse("invalid-target",
		"GET target HTTP/1.1\r\n\r\n",
		strlen("GET target HTTP/1.1\r\n\r\n"), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("unsupported-version",
		"GET /jmap/ HTTP/2.0\r\n\r\n",
		strlen("GET /jmap/ HTTP/2.0\r\n\r\n"), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("header-incomplete",
		"GET /jmap/ HTTP/1.1\r\nX: y",
		strlen("GET /jmap/ HTTP/1.1\r\nX: y"), 1024,
		JMAP_HTTP_INCOMPLETE);
	ret |= expect_parse("header-control-char",
		"GET /jmap/ HTTP/1.1\r\nX: a\x01b\r\n\r\n",
		strlen("GET /jmap/ HTTP/1.1\r\nX: a\x01b\r\n\r\n"), 1024,
		JMAP_HTTP_ERROR);
	ret |= expect_parse("header-no-colon",
		"GET /jmap/ HTTP/1.1\r\nInvalid\r\n\r\n",
		strlen("GET /jmap/ HTTP/1.1\r\nInvalid\r\n\r\n"), 1024,
		JMAP_HTTP_ERROR);
	ret |= expect_parse("header-empty-name",
		"GET /jmap/ HTTP/1.1\r\n: value\r\n\r\n",
		strlen("GET /jmap/ HTTP/1.1\r\n: value\r\n\r\n"), 1024,
		JMAP_HTTP_ERROR);
	ret |= expect_parse("header-invalid-name",
		"GET /jmap/ HTTP/1.1\r\nBad Name: value\r\n\r\n",
		strlen("GET /jmap/ HTTP/1.1\r\nBad Name: value\r\n\r\n"), 1024,
		JMAP_HTTP_ERROR);

	msg = t_str_new(65536);
	str_append(msg, "GET /jmap/ HTTP/1.1\r\n");
	str_append(msg, "X-Long: ");
	{
		char *padding = t_malloc_no0(JMAP_HTTP_MAX_HEADER_LINE + 16);
		memset(padding, 'B', JMAP_HTTP_MAX_HEADER_LINE + 16);
		str_append_data(msg, padding, JMAP_HTTP_MAX_HEADER_LINE + 16);
	}
	ret |= expect_parse("header-line-too-long", str_c(msg),
		str_len(msg), 1024, JMAP_HTTP_ERROR);

	msg = t_str_new(65536);
	str_append(msg, "GET /jmap/ HTTP/1.1\r\n");
	str_append(msg, long_line);
	str_append(msg, ": v\r\n\r\n");
	ret |= expect_parse("header-name-too-long", str_c(msg),
		str_len(msg), 1024, JMAP_HTTP_ERROR);

	msg = t_str_new(65536);
	str_append(msg, "GET /jmap/ HTTP/1.1\r\nX-H: ");
	{
		char *padding = t_malloc_no0(JMAP_HTTP_MAX_HEADER_VALUE + 16);
		memset(padding, 'C', JMAP_HTTP_MAX_HEADER_VALUE + 16);
		str_append_data(msg, padding, JMAP_HTTP_MAX_HEADER_VALUE + 16);
	}
	str_append(msg, "\r\n\r\n");
	ret |= expect_parse("header-value-too-long", str_c(msg),
		str_len(msg), 1024, JMAP_HTTP_ERROR);

	msg = t_str_new(65536);
	str_append(msg, "GET /jmap/ HTTP/1.1\r\n");
	{
		unsigned int i;
		for (i = 0; i < JMAP_HTTP_MAX_HEADERS + 2; i++)
			str_append(msg, "X-H: v\r\n");
	}
	str_append(msg, "\r\n");
	ret |= expect_parse("too-many-headers", str_c(msg),
		str_len(msg), 1024, JMAP_HTTP_ERROR);

	ret |= expect_parse("bad-cl",
		"POST /jmap/ HTTP/1.1\r\nContent-Length: 12x\r\n\r\n",
		strlen("POST /jmap/ HTTP/1.1\r\nContent-Length: 12x\r\n\r\n"),
		1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("empty-cl",
		"POST /jmap/ HTTP/1.1\r\nContent-Length: \r\n\r\n",
		strlen("POST /jmap/ HTTP/1.1\r\nContent-Length: \r\n\r\n"),
		1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("overflow-cl",
		"POST /jmap/ HTTP/1.1\r\n"
		"Content-Length: 99999999999999999999999999999\r\n\r\n",
		strlen("POST /jmap/ HTTP/1.1\r\n"
		"Content-Length: 99999999999999999999999999999\r\n\r\n"),
		1024, JMAP_HTTP_ERROR);
	trailing = t_str_new(16384);
	str_append(trailing,
		"POST /jmap/ HTTP/1.1\r\nContent-Length: 1\r\n\r\nA");
	str_append(trailing, long_line);
	ret |= expect_parse("trailing-bytes", str_c(trailing),
		str_len(trailing), 1024, JMAP_HTTP_ERROR);
	ret |= expect_parse("bad-cl-2", bad_cl, strlen(bad_cl), 1024,
		JMAP_HTTP_ERROR);
	ret |= expect_parse("bad-te", bad_te, strlen(bad_te), 1024,
		JMAP_HTTP_ERROR);
	ret |= expect_parse("bad-line", bad_line, strlen(bad_line), 1024,
		JMAP_HTTP_ERROR);
	return ret;
}

static int test_problem_escaping(void)
{
	string_t *buf = t_str_new(256);
	struct ostream *out;
	const char *data;
	size_t size;

	out = o_stream_create_buffer(buf);
	jmap_http_write_problem(out, 401,
		"urn:ietf:params:jmap:error:authenticationFail",
		"Authentication Failed", "bad \"quote\" <script>", NULL, NULL);
	o_stream_flush(out);
	data = (const char *)str_data(buf);
	size = str_len(buf);
	if (strstr(data, "HTTP/1.1 401 ") == NULL ||
	    strstr(data, "application/problem+json") == NULL ||
	    strstr(data, "\\\"quote\\\"") == NULL ||
	    strstr(data, "\"status\":401") == NULL ||
	    size > 1024) {
		fprintf(stderr, "problem response invalid or unescaped:\n%.*s\n",
			(int)size, data);
		return 1;
	}
	o_stream_unref(&out);

	/* extra_headers lacking a trailing CRLF must still be terminated. */
	buf = t_str_new(256);
	out = o_stream_create_buffer(buf);
	jmap_http_write_problem(out, 401,
		"urn:ietf:params:jmap:error:authenticationFail",
		"Authentication Failed", "detail",
		"WWW-Authenticate: Basic realm=\"JMAP\"", NULL);
	o_stream_flush(out);
	data = (const char *)str_data(buf);
	if (strstr(data, "WWW-Authenticate: Basic realm=\"JMAP\"\r\n"
		  "Connection: close\r\n\r\n") == NULL) {
		fprintf(stderr, "extra header not terminated properly:\n%.*s\n",
			(int)str_len(buf), data);
		return 1;
	}
	o_stream_unref(&out);
	return 0;
}

static int test_cors_response(void)
{
	string_t *buf = t_str_new(512);
	struct ostream *out;
	const char *allowed = "https://client.example.invalid";
	const char *data;

	if (!jmap_cors_preflight_target("/.well-known/jmap", "/jmap/") ||
	    !jmap_cors_preflight_target("/jmap/session?x=1", "/jmap/") ||
	    jmap_cors_preflight_target("/other", "/jmap/")) {
		fprintf(stderr, "preflight target detection incorrect\n");
		return 1;
	}
	out = o_stream_create_buffer(buf);
	jmap_http_write_response(out, 204, "No Content",
		"text/plain; charset=utf-8", "", 0, NULL, allowed);
	o_stream_flush(out);
	data = str_c(buf);
	if (strstr(data, "Vary: Origin\r\n") == NULL ||
	    strstr(data, "Access-Control-Allow-Origin: https://client.example.invalid\r\n")
		    == NULL ||
	    strstr(data, "Access-Control-Allow-Credentials: true\r\n") == NULL) {
		fprintf(stderr, "allowed-origin response missing CORS headers:\n%s\n",
			data);
		return 1;
	}
	o_stream_unref(&out);

	/* Wildcards and malformed origins must never be emitted. */
	buf = t_str_new(256);
	out = o_stream_create_buffer(buf);
	jmap_http_write_problem(out, 401,
		"urn:ietf:params:jmap:error:authenticationFail",
		"Authentication Failed", "Invalid credentials", NULL, "*");
	o_stream_flush(out);
	data = str_c(buf);
	if (strstr(data, "Access-Control-") != NULL ||
	    strstr(data, "Vary: Origin\r\n") == NULL) {
		fprintf(stderr, "wildcard origin leaked into response:\n%s\n",
			data);
		return 1;
	}
	o_stream_unref(&out);
	return 0;
}

static int test_extract_allowed_origin(void)
{
	static const char list[] = "https://client.example.invalid, "
		"https://[::1]:8443";
	static const struct {
		const char *data;
		const char *cors_origins;
		bool expect;
		const char *origin;
	} cases[] = {
		{ "GET /jmap/ HTTP/1.1\r\n"
		  "Host: example.invalid\r\n"
		  "Origin: https://client.example.invalid\r\n\r\n",
		  list, TRUE, "https://client.example.invalid" },
		{ "GET /jmap/ HTTP/1.1\r\norigin:\t https://[::1]:8443 \r\n",
		  list, TRUE, "https://[::1]:8443" },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://client.example.inv",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://evil.example.invalid\r\n",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid\r\n"
		  "Origin: https://evil.example.invalid\r\n",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://evil.example.invalid\r\n"
		  "Origin: https://client.example.invalid\r\n",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid\r\n"
		  "Bad: a\x01b\r\n",
		  list, FALSE, NULL },
		{ "GET /jmap/ HTTP/1.1\r\nOrigin: https://client.example.invalid\r\n",
		  "", FALSE, NULL },
		{ NULL, NULL, FALSE, NULL }
	};
	unsigned int i;

	for (i = 0; cases[i].data != NULL; i++) {
		const char *origin = "unset";
		bool ret = jmap_http_extract_allowed_origin(cases[i].data,
			strlen(cases[i].data), cases[i].cors_origins, &origin);

		if (ret != cases[i].expect ||
		    (ret && strcmp(origin, cases[i].origin) != 0) ||
		    (!ret && origin != NULL)) {
			fprintf(stderr, "extract origin case %u failed: "
				"got %d/%s expected %d/%s\n", i, (int)ret,
				origin == NULL ? "(null)" : origin,
				(int)cases[i].expect,
				cases[i].origin == NULL ? "(null)" :
				cases[i].origin);
			return 1;
		}
	}
	return 0;
}

int main(void)
{
	int ret;

	T_BEGIN {
		ret = (test_parse() != 0 || test_problem_escaping() != 0 ||
		       test_cors_response() != 0 ||
		       test_extract_allowed_origin() != 0) ? 1 : 0;
	} T_END;
	if (ret != 0) {
		fprintf(stderr, "http tests failed\n");
		return 1;
	}
	printf("http parsing and problem-response tests OK\n");
	return 0;
}
