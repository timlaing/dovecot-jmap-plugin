/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-blob.h"
#include "jmap-json.h"
#include "jmap-request.h"

#include <stdio.h>
#include <string.h>

static const char *const caps[] = {
	"urn:ietf:params:jmap:core",
	NULL
};

static int check_parse_reject(const char *name, const char *data, size_t size)
{
	struct json_tree *tree = NULL;
	const char *error = NULL;

	if (jmap_json_parse(data, size, &tree, &error)) {
		fprintf(stderr, "FAIL %s: oversized/invalid JSON accepted\n", name);
		if (tree != NULL)
			json_tree_unref(&tree);
		return 1;
	}
	if (tree != NULL) {
		fprintf(stderr, "FAIL %s: tree not NULL on error\n", name);
		json_tree_unref(&tree);
		return 1;
	}
	return 0;
}

static int test_json_limits(void)
{
	string_t *doc = t_str_new(1048576);
	const char *error = NULL;
	struct json_tree *tree = NULL, *dest_tree;
	struct json_tree_node *root, *dest, *copied;
	char *padding;
	unsigned int i;
	int ret = 0;

	ret |= check_parse_reject("null-input", NULL, 0);
	ret |= check_parse_reject("empty-input", "", 0);
	ret |= check_parse_reject("size-limit", "x",
		JMAP_JSON_MAX_STRING * 8 + 1);
	ret |= check_parse_reject("invalid-json", "{oops", 5);

	/* Nesting depth beyond JMAP_JSON_MAX_DEPTH. */
	str_append(doc, "{\"a\":");
	for (i = 0; i <= JMAP_JSON_MAX_DEPTH + 1; i++)
		str_append_c(doc, '[');
	for (i = 0; i <= JMAP_JSON_MAX_DEPTH + 1; i++)
		str_append_c(doc, ']');
	str_append_c(doc, '}');
	ret |= check_parse_reject("depth-limit", str_c(doc), str_len(doc));

	/* Member name longer than JMAP_JSON_MAX_NAME. */
	str_truncate(doc, 0);
	str_append(doc, "{\"");
	padding = t_malloc_no0(JMAP_JSON_MAX_NAME + 8);
	memset(padding, 'k', JMAP_JSON_MAX_NAME + 8);
	str_append_data(doc, padding, JMAP_JSON_MAX_NAME + 8);
	str_append(doc, "\":1}");
	ret |= check_parse_reject("name-limit", str_c(doc), str_len(doc));

	/* String value longer than JMAP_JSON_MAX_STRING. */
	str_truncate(doc, 0);
	str_append(doc, "{\"a\":\"");
	padding = t_malloc_no0(JMAP_JSON_MAX_STRING + 8);
	memset(padding, 's', JMAP_JSON_MAX_STRING + 8);
	str_append_data(doc, padding, JMAP_JSON_MAX_STRING + 8);
	str_append(doc, "\"}");
	ret |= check_parse_reject("string-limit", str_c(doc), str_len(doc));

	/* More than JMAP_JSON_MAX_ITEMS children. */
	str_truncate(doc, 0);
	str_append_c(doc, '[');
	for (i = 0; i <= JMAP_JSON_MAX_ITEMS; i++) {
		if (i > 0)
			str_append_c(doc, ',');
		str_append_c(doc, '0');
	}
	str_append_c(doc, ']');
	ret |= check_parse_reject("item-limit", str_c(doc), str_len(doc));

	/* NULL error_r is allowed. */
	if (!jmap_json_parse("{\"a\":1}", 7, &tree, NULL) || tree == NULL) {
		fprintf(stderr, "FAIL parse with NULL error_r\n");
		ret = 1;
	} else {
		root = json_tree_get_root(tree);
		if (jmap_json_member(NULL, "a") != NULL ||
		    jmap_json_member(root, "missing") != NULL ||
		    jmap_json_index(NULL, 0) != NULL ||
		    jmap_json_index(root, 0) != NULL ||
		    jmap_json_str(NULL) != NULL ||
		    jmap_json_str(jmap_json_member(root, "a")) != NULL ||
		    jmap_json_to_text(tree) == NULL) {
			fprintf(stderr, "FAIL json accessor edge cases\n");
			ret = 1;
		}
		if (jmap_json_copy_node(root, "copied", NULL)) {
			fprintf(stderr, "FAIL copy NULL node should be FALSE\n");
			ret = 1;
		}
		json_tree_unref(&tree);
	}

	/* Exercise jmap_json_copy_node across every JSON value type. */
	{
		const char *src_text =
			"{\"obj\":{\"k\":\"v\"},\"arr\":[1,true,false,null,\"s\"],"
			"\"num\":42,\"t\":true,\"f\":false,\"n\":null}";
		const char *out;
		if (!jmap_json_parse(src_text, strlen(src_text), &tree, &error)) {
			fprintf(stderr, "FAIL source parse: %s\n", error);
			return 1;
		}
		if (!json_tree_create_object(&dest)) {
			json_tree_unref(&tree);
			return 1;
		}
		copied = json_tree_node_get_member(json_tree_get_root(tree), "obj");
		if (!jmap_json_copy_node(dest, "o", copied)) {
			fprintf(stderr, "FAIL object copy\n");
			ret = 1;
		}
		copied = json_tree_node_get_member(json_tree_get_root(tree), "arr");
		if (!jmap_json_copy_node(dest, "a", copied)) {
			fprintf(stderr, "FAIL array copy\n");
			ret = 1;
		}
		copied = json_tree_node_get_member(json_tree_get_root(tree), "t");
		if (!jmap_json_copy_node(dest, "t", copied)) {
			fprintf(stderr, "FAIL true copy\n");
			ret = 1;
		}
		copied = json_tree_node_get_member(json_tree_get_root(tree), "f");
		if (!jmap_json_copy_node(dest, "f", copied)) {
			fprintf(stderr, "FAIL false copy\n");
			ret = 1;
		}
		copied = json_tree_node_get_member(json_tree_get_root(tree), "n");
		if (!jmap_json_copy_node(dest, "n", copied)) {
			fprintf(stderr, "FAIL null copy\n");
			ret = 1;
		}
		dest_tree = json_tree_node_get_tree(dest);
		out = jmap_json_to_text(dest_tree);
		if (strstr(out, "\"o\":{\"k\":\"v\"}") == NULL ||
		    strstr(out, "\"a\":[1,true,false,null,\"s\"]") == NULL) {
			fprintf(stderr, "FAIL copied text: %s\n", out);
			ret = 1;
		}
		json_tree_unref(&dest_tree);
		json_tree_unref(&tree);
	}
	return ret;
}

static int check_request_reject(const char *name, const char *body)
{
	struct jmap_request req;
	enum jmap_error_kind kind = JMAP_ERROR_INVALID_REQUEST;
	const char *detail = NULL;

	if (jmap_request_parse(body, strlen(body), 4, caps, &req,
			       &kind, &detail)) {
		fprintf(stderr, "FAIL %s: invalid request accepted\n", name);
		jmap_request_free(&req);
		return 1;
	}
	return 0;
}

static int test_request_validation(void)
{
	int ret = 0;

	ret |= check_request_reject("malformed", "{");
	ret |= check_request_reject("not-object", "[]");
	ret |= check_request_reject("using-missing", "{\"methodCalls\":[]}");
	ret |= check_request_reject("using-not-array",
		"{\"using\":\"x\",\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");
	/* RFC 8620 section 3.6.1: an empty using array is processed normally,
	   with each method call returning an unknownMethod error. */
	ret |= check_request_reject("using-non-string",
		"{\"using\":[42],\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("using-unknown",
		"{\"using\":[\"urn:example:other\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("calls-missing",
		"{\"using\":[\"urn:ietf:params:jmap:core\"]}");
	ret |= check_request_reject("calls-not-array",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":{}}");
	ret |= check_request_reject("calls-empty",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[]}");
	ret |= check_request_reject("calls-limit",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"],"
		"[\"Core/echo\",{},\"c2\"],"
		"[\"Core/echo\",{},\"c3\"],"
		"[\"Core/echo\",{},\"c4\"],"
		"[\"Core/echo\",{},\"c5\"]]}");
	ret |= check_request_reject("call-not-array",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[{}]}");
	ret |= check_request_reject("call-wrong-length",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{}]]}");
	ret |= check_request_reject("method-missing-slash",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"CoreEcho\",{},\"c1\"]]}");
	ret |= check_request_reject("method-empty-prefix",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("method-two-slashes",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo/x\",{},\"c1\"]]}");
	ret |= check_request_reject("method-invalid-char",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core.bad/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("call-id-invalid",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"bad/id\"]]}");
	ret |= check_request_reject("call-id-duplicate",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"],"
		"[\"Core/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("args-not-object",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",[],\"c1\"]]}");
	ret |= check_request_reject("created-ids-not-object",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"createdIds\":[],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("created-ids-invalid-name",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"createdIds\":{\"bad/id\":\"v\"},"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");
	ret |= check_request_reject("created-ids-invalid-value",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"createdIds\":{\"k\":42},"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}");

	/* Also exercise NULL supported_capabilities and jmap_id_is_valid. */
	{
		struct jmap_request req;
		enum jmap_error_kind kind;
		const char *detail;
		static const char *body =
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}";
		if (jmap_request_parse(body, strlen(body), 4, NULL,
				       &req, &kind, &detail)) {
			fprintf(stderr, "FAIL NULL capabilities accepted\n");
			jmap_request_free(&req);
			ret = 1;
		}
	}
	if (jmap_id_is_valid(NULL, 64) || jmap_id_is_valid("", 64) ||
	    jmap_id_is_valid("abcdefghij", 4) ||
	    jmap_id_is_valid("a.b", 64) ||
	    !jmap_id_is_valid("Ab_0-9", 64)) {
		fprintf(stderr, "FAIL jmap_id_is_valid\n");
		ret = 1;
	}
	{
		string_t *bad = t_str_new(64);
		str_append(bad, "up_");
		for (unsigned int i = 0; i < 32; i++)
			str_append_c(bad, 'g');
		if (jmap_blob_id_is_valid(NULL) ||
		    jmap_blob_id_is_valid("bl_short") ||
		    jmap_blob_id_is_valid(str_c(bad)) ||
		    !jmap_blob_id_is_valid("up_0123456789abcdef0123456789abcdef") ||
		    !jmap_blob_id_is_valid("bl_0123456789abcdef0123456789abcdef")) {
			fprintf(stderr, "FAIL jmap_blob_id_is_valid\n");
			ret = 1;
		}
	}
	return ret;
}

int main(void)
{
	int ret;

	T_BEGIN {
		ret = (test_json_limits() != 0 ||
		       test_request_validation() != 0) ? 1 : 0;
	} T_END;
	if (ret != 0) {
		fprintf(stderr, "JSON/request validation tests failed\n");
		return 1;
	}
	printf("JSON limits and request validation tests OK\n");
	return 0;
}
