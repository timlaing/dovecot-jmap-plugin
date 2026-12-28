/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-dispatch.h"
#include "jmap-json.h"
#include "jmap-request.h"

#include <stdio.h>
#include <string.h>

static const char *const capabilities[] = {
	JMAP_CORE_CAPABILITY,
	NULL
};

static unsigned int run_request(const char *body, unsigned int max_calls,
				struct json_tree **tree_r, const char **text_r)
{
	struct jmap_settings settings;
	struct jmap_dispatch_ctx ctx;
	unsigned int status;

	memset(&settings, 0, sizeof(settings));
	settings.jmap_max_calls_per_request = max_calls;
	memset(&ctx, 0, sizeof(ctx));
	ctx.settings = &settings;
	status = jmap_core_handle_request(&ctx, body, strlen(body),
					  capabilities, tree_r);
	if (text_r != NULL)
		*text_r = *tree_r == NULL ? "" : jmap_json_to_text(*tree_r);
	return status;
}

static int expect_status(const char *name, const char *body,
			 unsigned int max_calls, unsigned int expect,
			 const char *substr, const char **text_r)
{
	struct json_tree *tree = NULL;
	const char *text = NULL;
	unsigned int status = run_request(body, max_calls, &tree, &text);

	if (status != expect || (substr != NULL && strstr(text, substr) == NULL)) {
		fprintf(stderr, "FAIL %s: status=%u expected=%u text=%s\n",
			name, status, expect, text);
		if (tree != NULL)
			json_tree_unref(&tree);
		return 1;
	}
	if (text_r != NULL)
		*text_r = t_strdup(text);
	if (tree != NULL)
		json_tree_unref(&tree);
	return 0;
}

int main(void)
{
	int ret = 0;
	const char *text = NULL;
	T_BEGIN {
		ret |= expect_status("malformed-json", "{not json", 4, 400,
			"invalidRequest", NULL);
		ret |= expect_status("not-object", "[]", 4, 400,
			"Invalid Request", NULL);
		ret |= expect_status("unknown-capability",
			"{\"using\":[\"urn:example:unknown\"],"
			"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}",
			4, 400, "unknownCapability", NULL);
		ret |= expect_status("too-many-calls",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":["
			"[\"Core/echo\",{},\"c1\"],"
			"[\"Core/echo\",{},\"c2\"],"
			"[\"Core/echo\",{},\"c3\"]]}",
			2, 413, "limit", NULL);
		ret |= expect_status("duplicate-call-id",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":["
			"[\"Core/echo\",{},\"c1\"],"
			"[\"Core/echo\",{},\"c1\"]]}",
			4, 400, "Duplicate callId", NULL);
		ret |= expect_status("invalid-created-ids",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"createdIds\":{\"bad/id\":\"x\"},"
			"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}",
			4, 400, "createdIds", NULL);
		ret |= expect_status("unknown-method",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":[[\"Foo/bar\",{},\"c1\"]]}",
			4, 200, "unknownMethod", NULL);
		ret |= expect_status("mixed-order",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"createdIds\":{\"id1\":\"a1\"},"
			"\"methodCalls\":["
			"[\"Core/echo\",{\"first\":1},\"c1\"],"
			"[\"Foo/bar\",{},\"c2\"],"
			"[\"Core/echo\",{\"third\":3},\"c3\"]]}",
			4, 200, "\"first\":1", &text);
		if (ret == 0 && (strstr(text, "unknownMethod") == NULL ||
				 strstr(text, "\"third\":3") == NULL ||
				 strstr(text, "\"id1\":\"a1\"") == NULL ||
				 strstr(text, "\"c1\"") > strstr(text, "\"c2\"") ||
				 strstr(text, "\"c2\"") > strstr(text, "\"c3\""))) {
			fprintf(stderr, "FAIL mixed-order ordering/fields: %s\n", text);
			ret = 1;
		}
		ret |= expect_status("result-reference",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":["
			"[\"Core/echo\",{\"value\":\"hello\"},\"c1\"],"
			"[\"Core/echo\",{\"copy\":\"#c1/1/value\"},\"c2\"]]}",
			4, 200, "\"copy\":\"hello\"", NULL);
		ret |= expect_status("invalid-result-reference",
			"{\"using\":[\"urn:ietf:params:jmap:core\"],"
			"\"methodCalls\":["
			"[\"Core/echo\",{\"bad\":\"#c1/1/missing\"},\"c1\"]]}",
			4, 200, "invalid result reference", NULL);
		ret |= expect_status("problem-details", "[]", 4, 400,
			"\"status\":400", &text);
		if (ret == 0 && (strstr(text, "\"type\"") == NULL ||
				 strstr(text, "\"title\"") == NULL ||
				 strstr(text, "\"detail\"") == NULL)) {
			fprintf(stderr, "FAIL problem details schema: %s\n", text);
			ret = 1;
		}
	} T_END;
	if (ret == 0)
		printf("RFC 8620 core engine tests OK\n");
	return ret;
}
