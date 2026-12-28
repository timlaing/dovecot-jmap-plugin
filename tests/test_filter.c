/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-filter.h"
#include "jmap-json.h"

#include <stdio.h>
#include <string.h>

static bool parse_filter(pool_t pool, const char *json,
			 struct jmap_filter_node **root_r)
{
	struct json_tree *tree = NULL;
	struct jmap_filter_context ctx;
	bool ok;

	ctx.error = NULL;

	if (!jmap_json_parse(json, strlen(json), &tree, NULL))
		return FALSE;
	memset(&ctx, 0, sizeof(ctx));
	ok = jmap_filter_parse(json_tree_get_root(tree), pool, root_r, &ctx);
	if (!ok && ctx.error != NULL)
		fprintf(stderr, "filter parse error: %s (json=%s)\n", ctx.error, json);
	json_tree_unref(&tree);
	return ok;
}

int main(void)
{
	pool_t pool = pool_alloconly_create("jmap filter test", 8192);
	struct jmap_email_record email;
	struct jmap_mailbox_record mbox;
	struct jmap_filter_node *root;

	memset(&email, 0, sizeof(email));
	email.subject = "Synthetic fixture message";
	email.from = "synthetic@example.invalid";
	email.to = "alice@example.invalid";
	email.body_value = "Synthetic body for container-only tests.";
	email.size = 123;
	email.received_at = 1766923200;
	email.has_attachment = TRUE;
	p_array_init(&email.keywords, pool, 2);
	{
		const char *kw = "$seen";
		array_append(&email.keywords, &kw, 1);
	}
	memset(&mbox, 0, sizeof(mbox));
	mbox.name = "INBOX";
	mbox.role = "inbox";
	mbox.total_emails = 1;
	mbox.unread_emails = 1;

	if (!parse_filter(pool, "{\"operator\":\"and\",\"conditions\":["
		"{\"field\":\"subject\",\"operator\":\"contains\",\"value\":\"Fixture\"},"
		"{\"field\":\"hasAttachment\",\"operator\":\"eq\",\"value\":\"true\"}]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "nested AND filter failed (root=%p)\n", (void *)root);
		return 1;
	}
	if (!parse_filter(pool, "{\"operator\":\"or\",\"conditions\":["
		"{\"field\":\"subject\",\"operator\":\"eq\",\"value\":\"nope\"},"
		"{\"field\":\"size\",\"operator\":\"ge\",\"value\":\"100\"}]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "OR/size filter failed\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"operator\":\"not\",\"conditions\":["
		"{\"field\":\"from\",\"operator\":\"contains\",\"value\":\"bob\"}]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "NOT filter failed\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"field\":\"role\",\"operator\":\"eq\","
		"\"value\":\"inbox\"}", &root) ||
	    !jmap_filter_eval_mailbox(root, &mbox)) {
		fprintf(stderr, "mailbox filter failed\n");
		return 1;
	}
	if (parse_filter(pool, "{\"field\":\"unknown\",\"operator\":\"eq\","
			 "\"value\":\"x\"}", &root) ||
	    parse_filter(pool, "{\"field\":\"subject\",\"operator\":\"contains\","
			 "\"value\":\"line\\ninjection\"}", &root) ||
	    parse_filter(pool, "{\"operator\":\"and\",\"conditions\":["
			 "{\"field\":\"subject\",\"operator\":\"eq\",\"value\":\"a\"},"
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"operator\":\"not\",\"conditions\":["
			 "{\"field\":\"subject\",\"operator\":\"eq\",\"value\":\"a\"}]}]}]}]}]}]}]}]}]}",
		&root)) {
		fprintf(stderr, "invalid/oversized filter accepted\n");
		return 1;
	}
	pool_unref(&pool);
	printf("RFC 8621 filter AST, comparators and bounds OK\n");
	return 0;
}
