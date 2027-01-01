/*
 * Extra coverage-focused unit tests for exported helpers.
 */
#include "lib.h"
#include "jmap-json.h"
#include "jmap-mime.h"
#include "jmap-errors.h"
#include "jmap-filter.h"
#include "str.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	pool_t pool = pool_alloconly_create("jmap cov extra", 8192);
	const char *raw =
		"From: Alice <alice@example.invalid>\r\n"
		"To: Bob <bob@example.invalid>\r\n"
		"Subject: Hello\r\n"
		"Message-ID: <m1@example.invalid>\r\n"
		"Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n"
		"MIME-Version: 1.0\r\n"
		"Content-Type: multipart/mixed; boundary=\"b1\"\r\n"
		"\r\n"
		"--b1\r\n"
		"Content-Type: text/plain; charset=UTF-8\r\n"
		"Content-Language: en\r\n"
		"Content-Location: https://example.invalid/x\r\n"
		"\r\n"
		"hello text\r\n"
		"--b1\r\n"
		"Content-Type: application/octet-stream; name=\"a.bin\"\r\n"
		"Content-Disposition: attachment; filename=\"a.bin\"\r\n"
		"Content-ID: <cid1@example.invalid>\r\n"
		"Content-Transfer-Encoding: base64\r\n"
		"\r\n"
		"aGVsbG8=\r\n"
		"--b1--\r\n";
	struct jmap_mime_part *root = NULL;
	int ret = jmap_mime_parse_raw(pool, raw, strlen(raw), "bl_test", 1024, &root);
	if (ret < 0 || root == NULL) {
		fprintf(stderr, "mime parse failed %d\n", ret);
		return 1;
	}
	(void)jmap_mime_part_is_attachment(root);
	for (struct jmap_mime_part *c = root->children; c != NULL; c = c->next)
		(void)jmap_mime_part_is_attachment(c);

	/* serialize */
	{
		struct json_tree *tree = NULL;
		const char *err = NULL;
		const char *j = "{}";
		if (jmap_json_parse(j, strlen(j), &tree, &err) && tree != NULL) {
			struct json_tree_node *rootn = json_tree_get_root(tree);
			jmap_mime_serialize_part(rootn, "bodyStructure", root, NULL);
			json_tree_unref(&tree);
		}
	}
	/* serialize with properties selection */
	{
		struct json_tree *tree = NULL;
		const char *err = NULL;
		const char *j = "{\"props\":[\"partId\",\"blobId\",\"type\",\"name\",\"disposition\",\"cid\",\"language\",\"location\",\"size\",\"charset\",\"subParts\",\"headers\"]}";
		if (jmap_json_parse(j, strlen(j), &tree, &err) && tree != NULL) {
			struct json_tree_node *rootn = json_tree_get_root(tree);
			struct json_tree_node *props = jmap_json_member(rootn, "props");
			jmap_mime_serialize_part(rootn, "bodyStructure", root, props);
			json_tree_unref(&tree);
		}
	}

	/* json helpers */
	{
		struct json_tree *tree = NULL;
		const char *err = NULL;
		const char *j = "{\"a\":1,\"b\":\"x\",\"c\":true,\"d\":null,\"e\":[1,2],\"f\":{\"g\":2}}";
		if (!jmap_json_parse(j, strlen(j), &tree, &err) || tree != NULL) {
			struct json_tree_node *rootn = json_tree_get_root(tree);
			(void)jmap_json_member(rootn, "a");
			(void)jmap_json_member(rootn, "missing");
			(void)jmap_json_str(jmap_json_member(rootn, "b"));
			(void)jmap_json_str(jmap_json_member(rootn, "c"));
			(void)jmap_json_str(jmap_json_member(rootn, "missing"));
			json_tree_unref(&tree);
		}
	}

	/* filter parse extra */
	{
		struct jmap_filter_node *f = NULL;
		struct jmap_filter_context ctx; memset(&ctx,0,sizeof(ctx));
		struct json_tree *tree = NULL;
		const char *j = "{\"operator\":\"NOT\",\"conditions\":[{\"inMailbox\":\"m1\"}]}";
		if (jmap_json_parse(j, strlen(j), &tree, NULL)) {
			(void)jmap_filter_parse(json_tree_get_root(tree), pool, &f, &ctx);
			json_tree_unref(&tree);
		}
	}

	(void)jmap_error_type(JMAP_ERROR_SINGLETON);
	(void)jmap_error_title(JMAP_ERROR_SINGLETON);
	(void)jmap_error_status(JMAP_ERROR_SINGLETON);

	printf("ok\n");
	pool_unref(&pool);
	return 0;
}
