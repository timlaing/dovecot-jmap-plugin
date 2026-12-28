/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-dispatch.h"
#include "jmap-json.h"
#include "jmap-request.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	struct jmap_settings settings;
	struct jmap_dispatch_ctx ctx;
	static const char *const caps[] = { JMAP_CORE_CAPABILITY, NULL };
	static const char *const inputs[] = {
		"",
		"null",
		"[]",
		"\"hello\"",
		"{",
		"{\"using\":null,\"methodCalls\":[]}",
		"{\"using\":[],\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{\"x\":\"\\u0000\"},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"../etc/passwd\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"createdIds\":{\"../x\":\"y\"},"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{\"x\":\"#c1/1/x\"},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"],"
		"[\"Core/echo\",{},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]],"
		"\"unknown\":999999999999999999999999999}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{\"a\":[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{\"a\":\"\xff\xfe\"},\"c1\"]]}",
		"{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{},\"c1\"],"
		"[\"Core/echo\",{},\"c2\"],"
		"[\"Core/echo\",{},\"c3\"],"
		"[\"Core/echo\",{},\"c4\"],"
		"[\"Core/echo\",{},\"c5\"]]}",
		NULL
	};
	string_t *huge = t_str_new(131072);
	unsigned int i;
	int ret = 0;

	memset(&settings, 0, sizeof(settings));
	settings.jmap_max_calls_per_request = 4;
	memset(&ctx, 0, sizeof(ctx));
	ctx.settings = &settings;

	for (i = 0; inputs[i] != NULL; i++) {
		struct json_tree *tree = NULL;
		unsigned int status = jmap_core_handle_request(&ctx,
			inputs[i], strlen(inputs[i]), caps, &tree);
		const char *text = tree == NULL ? "" : jmap_json_to_text(tree);
		if (status != 200 && status != 400 && status != 413) {
			fprintf(stderr, "abuse case %u unexpected status %u\n",
				i, status);
			ret = 1;
		}
		if (status >= 400 &&
		    (strstr(text, "\"type\"") == NULL ||
		     strstr(text, "\"status\"") == NULL)) {
			fprintf(stderr, "abuse case %u missing problem details: %s\n",
				i, text);
			ret = 1;
		}
		if (tree != NULL)
			json_tree_unref(&tree);
	}
	str_append(huge, "{\"using\":[\"urn:ietf:params:jmap:core\"],"
		"\"methodCalls\":[[\"Core/echo\",{\"a\":\"");
	{
		char *padding = t_malloc_no0(100000);
		memset(padding, 'A', 100000);
		str_append_data(huge, padding, 100000);
	}
	str_append(huge, "\"},\"c1\"]]}");
	{
		struct json_tree *tree = NULL;
		unsigned int status = jmap_core_handle_request(&ctx,
			str_c(huge), str_len(huge), caps, &tree);
		if (status == 0 || status >= 500) {
			fprintf(stderr, "oversized string case failed: %u\n", status);
			ret = 1;
		}
		if (tree != NULL)
			json_tree_unref(&tree);
	}
	if (ret == 0)
		printf("abuse-input corpus OK (%u cases)\n", i + 1);
	return ret;
}
