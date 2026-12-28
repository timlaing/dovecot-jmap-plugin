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
	if (jmap_http_parse(bad_cl, strlen(bad_cl), 1024, &req, &total, &error)
	    != JMAP_HTTP_ERROR ||
	    jmap_http_parse(bad_te, strlen(bad_te), 1024, &req, &total, &error)
	    != JMAP_HTTP_ERROR ||
	    jmap_http_parse(bad_line, strlen(bad_line), 1024, &req, &total, &error)
	    != JMAP_HTTP_ERROR) {
		fprintf(stderr, "malformed request accepted\n");
		return 1;
	}
	return 0;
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
		"Authentication Failed", "bad \"quote\" <script>", NULL);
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
	return 0;
}

int main(void)
{
	int ret;

	T_BEGIN {
		ret = (test_parse() != 0 || test_problem_escaping() != 0) ? 1 : 0;
	} T_END;
	if (ret != 0) {
		fprintf(stderr, "http tests failed\n");
		return 1;
	}
	printf("http parsing and problem-response tests OK\n");
	return 0;
}
