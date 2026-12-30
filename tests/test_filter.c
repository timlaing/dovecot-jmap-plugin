/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-dispatch.h"
#include "jmap-filter.h"
#include "jmap-json.h"

#include <stdio.h>
#include <string.h>

#include "str.h"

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
	/* Numeric comparator with a string operator hits the default branch. */
	if (!parse_filter(pool, "{\"field\":\"size\",\"operator\":\"contains\","
			 "\"value\":\"123\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "numeric contains filter should not match\n");
		return 1;
	}
	/* Keyword and mailboxIds comparisons with synthetic records. */
	{
		ARRAY_TYPE(jmap_mailbox_record) mailboxes;
		struct jmap_mailbox_record *m;
		const char *mb_id = "mb_synthetic";
		const char *em_id = "em_synthetic";
		const char *kw = "$seen";

		p_array_init(&email.mailbox_ids, pool, 2);
		array_append(&email.mailbox_ids, &mb_id, 1);
		p_array_init(&mailboxes, pool, 2);
		m = array_append_space(&mailboxes);
		memset(m, 0, sizeof(*m));
		m->id = mb_id;
		m->name = "INBOX";
		m->vname = "INBOX";
		(void)em_id;

		if (!parse_filter(pool, "{\"field\":\"keywords\",\"operator\":\"eq\","
				 "\"value\":\"$seen\"}", &root) ||
		    !jmap_filter_eval_email(root, &email, &mailboxes) ||
		    !parse_filter(pool, "{\"field\":\"keywords\","
				 "\"operator\":\"ne\",\"value\":\"$draft\"}", &root) ||
		    !jmap_filter_eval_email(root, &email, &mailboxes) ||
		    !parse_filter(pool, "{\"field\":\"mailboxIds\","
				 "\"operator\":\"eq\",\"value\":\"INBOX\"}", &root) ||
		    !jmap_filter_eval_email(root, &email, &mailboxes) ||
		    !parse_filter(pool, "{\"field\":\"mailboxIds\","
				 "\"operator\":\"ne\",\"value\":\"Archive\"}", &root) ||
		    !jmap_filter_eval_email(root, &email, &mailboxes)) {
			fprintf(stderr, "keyword/mailboxIds filter failed\n");
			return 1;
		}
	}
	/* Too many conditions (> JMAP_FILTER_MAX_CONDITIONS). */
	{
		string_t *json = t_str_new(8192);
		unsigned int i;
		str_append(json, "{\"operator\":\"and\",\"conditions\":[");
		for (i = 0; i < JMAP_FILTER_MAX_CONDITIONS + 2; i++) {
			if (i > 0)
				str_append_c(json, ',');
			str_append(json, "{\"field\":\"subject\",\"operator\":\"eq\","
				   "\"value\":\"x\"}");
		}
		str_append(json, "]}");
		if (parse_filter(pool, str_c(json), &root)) {
			fprintf(stderr, "too many filter conditions accepted\n");
			return 1;
		}
	}
	/* NULL filter node evaluates to TRUE. */
	if (!jmap_filter_eval_email(NULL, &email, NULL)) {
		fprintf(stderr, "NULL filter should match\n");
		return 1;
	}
	/* SearchSnippet/get error branches with no mail_user. */
	{
		struct jmap_dispatch_ctx ctx;
		struct json_tree *tree;
		struct json_tree_node *root_node, *args_node, *resp_node;
		const char *text;

		memset(&ctx, 0, sizeof(ctx));
		if (!json_tree_create_object(&root_node))
			return 1;
		tree = json_tree_node_get_tree(root_node);
		args_node = json_tree_node_add_object(root_node, "args");
		resp_node = json_tree_node_add_object(root_node, "response");
		jmap_search_snippet_get_handler(&ctx, args_node, resp_node,
						tree, NULL, NULL, "c1");
		if (strstr(jmap_json_to_text(tree), "invalidRequest") == NULL) {
			fprintf(stderr, "missing filter should fail closed\n");
			return 1;
		}
		{
			struct json_tree_node *filter =
				json_tree_node_add_object(args_node, "filter");
			(void)json_tree_node_add_string(filter, "field", "subject");
			(void)json_tree_node_add_string(filter, "operator", "eq");
			(void)json_tree_node_add_string(filter, "value", "x");
		}
		jmap_search_snippet_get_handler(&ctx, args_node, resp_node,
						tree, NULL, NULL, "c1");
		text = jmap_json_to_text(tree);
		if (strstr(text, "invalidRequest") == NULL ||
		    strstr(text, "serverError") == NULL) {
			fprintf(stderr, "snippet error branches missing: %s\n", text);
			return 1;
		}
		json_tree_unref(&tree);
	}
	/* RFC 8621 inMailbox / inMailboxOtherThan shorthand and conditions. */
	p_array_init(&email.mailbox_ids, pool, 2);
	{
		const char *id = "mb_inbox";
		array_append(&email.mailbox_ids, &id, 1);
	}
	if (!parse_filter(pool, "{\"inMailbox\":\"mb_inbox\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"inMailboxOtherThan\":[\"mb_trash\",\"mb_junk\"]}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "inMailbox shorthand filter failed\n");
		return 1;
	}
	{
		const char *trash = "mb_trash";
		array_append(&email.mailbox_ids, &trash, 1);
		if (!parse_filter(pool,
			"{\"inMailboxOtherThan\":[\"mb_trash\"]}", &root) ||
		    !jmap_filter_eval_email(root, &email, NULL) ||
		    !parse_filter(pool,
			"{\"inMailboxOtherThan\":[\"mb_inbox\","
			"\"mb_trash\"]}", &root) ||
		    jmap_filter_eval_email(root, &email, NULL)) {
			fprintf(stderr,
				"inMailboxOtherThan multi-mailbox failed\n");
			return 1;
		}
		array_delete(&email.mailbox_ids,
			     array_count(&email.mailbox_ids) - 1, 1);
	}
	if (!parse_filter(pool, "{\"inMailbox\":\"mb_other\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"field\":\"inMailbox\",\"operator\":\"eq\","
		"\"value\":\"mb_inbox\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"field\":\"inMailboxOtherThan\",\"operator\":\"eq\","
		"\"value\":\"mb_other\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"field\":\"inMailbox\",\"operator\":\"ne\","
		"\"value\":\"mb_inbox\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "inMailbox condition filter failed\n");
		return 1;
	}
	if (parse_filter(pool, "{\"inMailbox\":7}", &root) ||
	    parse_filter(pool, "{\"inMailbox\":\"mb_inbox\",\"unknown\":1}",
			 &root)) {
		fprintf(stderr, "invalid inMailbox shorthand accepted\n");
		return 1;
	}
	/* Combined constraints all apply (RFC 8621 section 4.4.1). */
	if (!parse_filter(pool,
		"{\"inMailbox\":\"mb_inbox\",\"subject\":\"nope\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"inMailbox\":\"mb_inbox\",\"field\":\"subject\","
		"\"operator\":\"eq\",\"value\":\"nope\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"inMailbox\":\"mb_inbox\","
		"\"inMailboxOtherThan\":[\"mb_other\"]}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "combined filter constraints failed\n");
		return 1;
	}
	pool_unref(&pool);
	printf("RFC 8621 filter AST, comparators and bounds OK\n");
	return 0;
}
