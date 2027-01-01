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
	p_array_init(&email.mailbox_ids, pool, 2);
	p_array_init(&email.header_names, pool, 8);
	p_array_init(&email.header_values, pool, 8);
	{
		const char *hname = "Subject";
		const char *hval = "Synthetic fixture message";
		array_append(&email.header_names, &hname, 1);
		array_append(&email.header_values, &hval, 1);
	}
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
	/* RFC 8621 4.4.1: an empty FilterCondition matches every email. */
	if (!parse_filter(pool, "{}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "empty filter match-all failed (root=%p)\n", (void *)root);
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
	/* RFC 8621 shorthand condition forms. */
	if (!parse_filter(pool, "{\"minSize\":100,\"maxSize\":200,"
		"\"hasKeyword\":\"$seen\",\"hasAttachment\":true,"
		"\"text\":\"Synthetic body\",\"header\":[\"Subject\",\"Fixture\"]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"before\":\"2020-01-01T00:00:00Z\"}",
		&root) || jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"after\":\"2020-01-01T00:00:00Z\"}",
		&root) || !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"hasAttachment\":false}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"notKeyword\":\"$seen\"}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"header\":[\"X-Missing\"]}", &root) ||
	    jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "RFC 8621 shorthand conditions failed\n");
		return 1;
	}
	{
		const char *kw = "$flagged";
		array_append(&email.keywords, &kw, 1);
		if (!parse_filter(pool,
			"{\"operator\":\"AND\",\"conditions\":["
			"{\"hasKeyword\":\"$flagged\"},{\"subject\":\"Fixture\"}]}",
			&root) || !jmap_filter_eval_email(root, &email, NULL) ||
		    !parse_filter(pool,
			"{\"and\":[{\"hasKeyword\":\"$flagged\"},"
			"{\"notKeyword\":\"$seen\"}]}", &root) ||
		    jmap_filter_eval_email(root, &email, NULL) ||
		    !parse_filter(pool,
			"{\"not\":[{\"hasKeyword\":\"$seen\"}]}", &root) ||
		    jmap_filter_eval_email(root, &email, NULL)) {
			fprintf(stderr, "RFC 8621 operator forms failed\n");
			return 1;
		}
		array_delete(&email.keywords,
			     array_count(&email.keywords) - 1, 1);
	}
	email.cc = "Carol <carol@example.invalid>";
	email.body_value = "Synthetic body for container-only tests.";
	if (!parse_filter(pool, "{\"from\":\"synthetic\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"to\":\"alice\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"cc\":\"Carol\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool, "{\"body\":\"container\"}", &root) ||
	    !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "header/body RFC shorthand filters failed\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"text\":\"zzz\"}", &root)) {
		fprintf(stderr, "A parse\n");
		return 1;
	}
	if (jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "A eval\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"someInThreadHaveKeyword\":\"$answered\"}", &root)) {
		fprintf(stderr, "B parse\n");
		return 1;
	}
	if (jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "B eval\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"noneInThreadHaveKeyword\":\"$answered\"}", &root)) {
		fprintf(stderr, "C parse\n");
		return 1;
	}
	if (!jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "C eval\n");
		return 1;
	}
	if (!parse_filter(pool, "{\"text\":\"zzz\"}", &root)) {
		fprintf(stderr, "D parse\n");
		return 1;
	}
	if (jmap_filter_eval_mailbox(root, &mbox)) {
		fprintf(stderr, "D mailbox eval\n");
		return 1;
	}
	if (!parse_filter(pool,
		"{\"and\":[{\"hasKeyword\":\"$seen\"},{\"minSize\":100}]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL) ||
	    !parse_filter(pool,
		"{\"or\":[{\"subject\":\"nope\"},{\"subject\":\"Fixture\"}]}",
		&root) || !jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "shorthand AND/OR operator filters failed\n");
		return 1;
	}
	/* Mailbox shorthand and thread-wide keyword conditions. */
	{
		struct jmap_mailbox_record mbox;
		struct jmap_email_record other;
		ARRAY_TYPE(jmap_email_record) all;
		const char *kw;

		email.thread_id = "th_test";
		memset(&mbox, 0, sizeof(mbox));
		mbox.name = "INBOX";
		mbox.role = "inbox";
		mbox.is_subscribed = TRUE;
		if (!parse_filter(pool,
			"{\"role\":\"inbox\",\"name\":\"INBOX\","
			"\"parentId\":null,\"hasAnyRole\":true,"
			"\"isSubscribed\":true}", &root) ||
		    !jmap_filter_eval_mailbox(root, &mbox) ||
		    !parse_filter(pool, "{\"role\":\"archive\"}", &root) ||
		    jmap_filter_eval_mailbox(root, &mbox)) {
			fprintf(stderr, "mailbox shorthand filters failed\n");
			return 1;
		}
		memset(&other, 0, sizeof(other));
		other.thread_id = "th_test";
		p_array_init(&other.keywords, pool, 2);
		kw = "$answered";
		array_append(&other.keywords, &kw, 1);
		p_array_init(&all, pool, 2);
		array_append(&all, &email, 1);
		array_append(&all, &other, 1);
		if (!parse_filter(pool,
			"{\"someInThreadHaveKeyword\":\"$answered\"}",
			&root) ||
		    !jmap_filter_eval_email_all(root, &email, NULL, &all) ||
		    !parse_filter(pool,
			"{\"noneInThreadHaveKeyword\":\"$answered\"}",
			&root) ||
		    jmap_filter_eval_email_all(root, &email, NULL, &all)) {
			fprintf(stderr, "thread keyword filters failed\n");
			return 1;
		}
	}
	/* Nested empty conditions and N-ary filter operators. */
	{
		static const char *const empty_and[] = {
			"{\"and\":[{},{},{},{},{},{},{},{}]}",
			"{\"operator\":\"and\",\"conditions\":[{},{},{},{},{},{},{},{}]}",
			"{\"operator\":\"and\",\"conditions\":[{},{},{},{},{},{},{},{},{}]}",
			NULL
		};
		for (unsigned int i = 0; empty_and[i] != NULL; i++) {
			struct jmap_filter_node *r = NULL;
			if (!parse_filter(pool, empty_and[i], &r)) {
				fprintf(stderr, "balanced empty and failed: %s\n",
					empty_and[i]);
				return 1;
			}
		}
		if (!parse_filter(pool,
			"{\"or\":[{},{\"subject\":\"x\"},{\"subject\":\"y\"}]}",
			&root) ||
		    !jmap_filter_eval_email(root, &email, NULL) ||
		    parse_filter(pool, "{\"not\":[{},{}]}", &root)) {
			fprintf(stderr, "nested empty operator cases failed\n");
			return 1;
		}
	}
	/* More error/edge branches for coverage. */
	{
		/* deep nesting */
		string_t *deep = t_str_new(2048);
		for (unsigned int i = 0; i < 70; i++)
			str_append(deep, "{\"operator\":\"AND\",\"conditions\":[");
		str_append(deep, "{}");
		for (unsigned int i = 0; i < 70; i++)
			str_append(deep, "]}");
		if (parse_filter(pool, str_c(deep), &root)) {
			fprintf(stderr, "deep filter should fail\n");
			return 1;
		}
	}
	/* Malformed RFC 8621 shorthand filters fail closed. */
	{
		static const char *const bad[] = {
			"{\"and\":{}}",
			"{\"and\":[{\"subject\":\"a\"}]}",
			"{\"header\":[]}",
			"{\"header\":[\"Subject\",\"a\",\"b\"]}",
			"{\"header\":[7]}",
			"{\"minSize\":\"100\"}",
			"{\"hasAttachment\":\"true\"}",
			"{\"before\":\"not-a-date\"}",
			"{\"inMailboxOtherThan\":[7]}",
			"{\"unknownKey\":\"x\"}",
			"{\"operator\":\"XOR\",\"conditions\":[]}",
			"{\"operator\":\"AND\",\"conditions\":\"nope\"}",
			"{\"operator\":\"NOT\",\"conditions\":[{},{}]}",
			"{\"operator\":\"AND\",\"conditions\":[{\"minSize\":\"bad\"}]}",
			"{\"operator\":\"AND\",\"conditions\":[{\"header\":[\"X\"]}]}",
			"{\"operator\":\"AND\",\"conditions\":[{\"before\":\"nope\"}]}",
			"{\"operator\":\"AND\",\"conditions\":[{\"inMailbox\":5}]}",
			"{\"operator\":\"AND\",\"conditions\":[{\"text\":5}]}",
			NULL
		};
		for (unsigned int i = 0; bad[i] != NULL; i++) {
			if (parse_filter(pool, bad[i], &root)) {
				fprintf(stderr, "bad RFC filter %u accepted: %s\n",
					i, bad[i]);
				return 1;
			}
		}
	}
	if (!parse_filter(pool, "{\"parentId\":\"mb_parent\"}", &root) ||
	    jmap_filter_eval_mailbox(root, &mbox)) {
		fprintf(stderr, "parent filter matched a top-level mailbox\n");
		return 1;
	}
	mbox.parent_id = "mb_parent";
	if (!jmap_filter_eval_mailbox(root, &mbox)) {
		fprintf(stderr, "parent filter did not match the child mailbox\n");
		return 1;
	}
	if (!parse_filter(pool,
		"{\"field\":\"inMailboxOtherThan\",\"operator\":\"eq\",\"value\":\"mb_inbox\"}",
		&root) || jmap_filter_eval_email(root, &email, NULL)) {
		fprintf(stderr, "legacy mailbox exclusion matched its excluded mailbox\n");
		return 1;
	}
	{
		struct json_tree *tree = NULL;
		struct jmap_filter_context ctx = { .depth = JMAP_FILTER_MAX_DEPTH };
		if (!jmap_json_parse("{}", 2, &tree, NULL))
			return 1;
		bool accepted = jmap_filter_parse(json_tree_get_root(tree), pool, &root, &ctx);
		json_tree_unref(&tree);
		if (accepted || ctx.error == NULL) {
			fprintf(stderr, "filter parser accepted a node past the depth limit\n");
			return 1;
		}
	}
	pool_unref(&pool);
	printf("RFC 8621 filter AST, comparators and bounds OK\n");
	return 0;
}
