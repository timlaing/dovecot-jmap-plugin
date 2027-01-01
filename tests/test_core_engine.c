/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-dispatch.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-request.h"
#include "jmap-submission.h"
#include "jmap-state.h"

#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static const char *vacation_response(const struct jmap_dispatch_ctx *ctx,
				    jmap_method_handler_t handler, const char *input)
{
	struct json_tree *args = NULL, *response;
	struct json_tree_node *root;
	const char *result;

	if (!jmap_json_parse(input, strlen(input), &args, NULL))
		return "";
	if (!json_tree_create_object(&root)) {
		json_tree_unref(&args);
		return "";
	}
	response = json_tree_node_get_tree(root);
	handler(ctx, json_tree_get_root(args), root, response, NULL, NULL, "v");
	result = t_strdup(jmap_json_to_text(response));
	json_tree_unref(&response);
	json_tree_unref(&args);
	return result;
}

static int test_vacation_storage(void)
{
	char dir[] = "/tmp/jmap-vacation-test-XXXXXX";
	struct jmap_dispatch_ctx ctx = { .state_dir = dir, .account_id = "synthetic" };
	const char *path, *result;
	int ret = 0;

	if (mkdtemp(dir) == NULL)
		return 1;
	path = t_strconcat(dir, "/jmap-vacation-",
			   jmap_state_account_hash(ctx.account_id), NULL);
	result = vacation_response(&ctx, jmap_vacation_get_handler, "{}");
	if (strstr(result, "\"isEnabled\":false") == NULL ||
	    strstr(result, "\"state\":\"vacation-initial\"") == NULL)
		ret = 1;
	result = vacation_response(&ctx, jmap_vacation_set_handler,
		"{\"ifInState\":\"vacation-initial\",\"update\":{\"singleton\":{}}}");
	if (strstr(result, "\"oldState\":\"vacation-initial\"") == NULL ||
	    strstr(result, "\"newState\":\"vacation-initial\"") == NULL ||
	    strstr(result, "\"updated\":{\"singleton\":null}") == NULL ||
	    access(path, F_OK) == 0)
		ret = 1;
	result = vacation_response(&ctx, jmap_vacation_set_handler,
		"{\"ifInState\":\"vacation-initial\",\"update\":{\"singleton\":"
		"{\"isEnabled\":true,\"subject\":\"\",\"textBody\":\"Away\\n"
		"isEnabled=false\\nBack soon\"},\"other\":{}},"
		"\"create\":{\"x\":{}},\"destroy\":[\"singleton\"]}");
	if (strstr(result, "\"updated\":{\"singleton\":null}") == NULL ||
	    strstr(result, "notFound") == NULL ||
	    strstr(result, "\"type\":\"singleton\"") == NULL)
		ret = 1;
	struct json_tree *set_response = NULL;
	if (!jmap_json_parse(result, strlen(result), &set_response, NULL)) {
		ret = 1;
	} else {
		const char *state = jmap_json_str(jmap_json_member(
			json_tree_get_root(set_response), "newState"));
		if (state == NULL || strcmp(state, "vacation-initial") == 0) {
			ret = 1;
		} else {
			result = vacation_response(&ctx, jmap_vacation_set_handler,
				t_strdup_printf("{\"ifInState\":\"%s\",\"update\":"
					"{\"singleton\":{\"isEnabled\":true,\"subject\":\"\","
					"\"textBody\":\"Away\\nisEnabled=false\\nBack soon\"}}}", state));
			if (strstr(result, t_strdup_printf("\"oldState\":\"%s\"", state)) == NULL ||
			    strstr(result, t_strdup_printf("\"newState\":\"%s\"", state)) == NULL ||
			    strstr(result, "\"updated\":{\"singleton\":null}") == NULL)
				ret = 1;
		}
		json_tree_unref(&set_response);
	}
	result = vacation_response(&ctx, jmap_vacation_set_handler,
		"{\"ifInState\":\"vacation-initial\",\"update\":{\"singleton\":"
		"{\"isEnabled\":false}}}");
	if (strstr(result, "stateMismatch") == NULL)
		ret = 1;
	result = vacation_response(&ctx, jmap_vacation_get_handler,
		"{\"ids\":[\"singleton\",\"missing\"]}");
	if (strstr(result, "\"isEnabled\":true") == NULL ||
	    strstr(result, "\"subject\":\"\"") == NULL ||
	    strstr(result, "Away\\nisEnabled=false\\nBack soon") == NULL ||
	    strstr(result, "\"notFound\":[\"missing\"]") == NULL)
		ret = 1;
	result = vacation_response(&ctx, jmap_vacation_get_handler,
		"{\"ids\":[null,\"missing\"]}");
	if (strstr(result, "\"list\":[]") == NULL ||
	    strstr(result, "\"notFound\":[\"missing\"]") == NULL)
		ret = 1;
	/* Force a buffered write failure while leaving the old file readable. */
	struct rlimit original, limited;
	if (getrlimit(RLIMIT_FSIZE, &original) < 0) {
		ret = 1;
	} else {
		void (*previous)(int) = signal(SIGXFSZ, SIG_IGN);
		limited = original;
		limited.rlim_cur = 0;
		if (previous == SIG_ERR || setrlimit(RLIMIT_FSIZE, &limited) < 0) {
			ret = 1;
		} else {
			result = vacation_response(&ctx, jmap_vacation_set_handler,
				"{\"update\":{\"singleton\":{\"subject\":\"lost\"}}}");
			if (setrlimit(RLIMIT_FSIZE, &original) < 0 ||
			    strstr(result, "\"notUpdated\":{\"singleton\":") == NULL ||
			    strstr(result, "serverError") == NULL)
				ret = 1;
			result = vacation_response(&ctx, jmap_vacation_get_handler, "{}");
			if (strstr(result, "\"subject\":\"\"") == NULL)
				ret = 1;
		}
		if (previous != SIG_ERR)
			(void)signal(SIGXFSZ, previous);
	}
	ctx.state_dir = t_strconcat(dir, "/missing", NULL);
	result = vacation_response(&ctx, jmap_vacation_set_handler,
		"{\"update\":{\"singleton\":{\"isEnabled\":false}}}");
	if (strstr(result, "serverError") == NULL || strstr(result, "\"updated\"") != NULL)
		ret = 1;
	ctx.state_dir = dir;
	result = vacation_response(&ctx, jmap_vacation_set_handler,
		"{\"update\":{\"singleton\":{\"textBody\":null}}}");
	if (strstr(result, "\"updated\":{\"singleton\":null}") == NULL)
		ret = 1;
	result = vacation_response(&ctx, jmap_vacation_get_handler, "{}");
	if (strstr(result, "\"textBody\":null") == NULL)
		ret = 1;
	/* Individually valid updates can exceed the stored document's limit. */
	const char *const large_fields[] = { "textBody", "htmlBody", "subject" };
	for (unsigned int i = 0; i < N_ELEMENTS(large_fields); i++) {
		string_t *request = t_str_new(130000);
		str_printfa(request, "{\"update\":{\"singleton\":{\"%s\":\"", large_fields[i]);
		for (unsigned int j = 0; j < 22000; j++)
			str_append(request, "\\u0001");
		str_append(request, "\"}}}");
		result = vacation_response(&ctx, jmap_vacation_set_handler, str_c(request));
		if (i == 0 && strstr(result, "\"updated\":{\"singleton\":null}") == NULL)
			ret = 1;
		if (i == 2 && strstr(result, "serverError") == NULL)
			ret = 1;
	}
	/* An oversized on-disk document must be rejected rather than reset. */
	FILE *oversized = fopen(path, "w");
	if (oversized == NULL) {
		ret = 1;
	} else {
		for (unsigned int i = 0; i <= JMAP_JSON_MAX_STRING * 8; i++)
			(void)fputc(' ', oversized);
		if (fclose(oversized) < 0)
			ret = 1;
		result = vacation_response(&ctx, jmap_vacation_get_handler, "{}");
		if (strstr(result, "serverError") == NULL)
			ret = 1;
	}
	FILE *corrupt = fopen(path, "w");
	if (corrupt == NULL) {
		ret = 1;
	} else {
		if (fputs("{}", corrupt) == EOF)
			ret = 1;
		if (fclose(corrupt) < 0)
			ret = 1;
		result = vacation_response(&ctx, jmap_vacation_get_handler, "{}");
		if (strstr(result, "serverError") == NULL)
			ret = 1;
	}
	(void)unlink(path);
	(void)unlink(t_strconcat(path, ".lock", NULL));
	(void)rmdir(dir);
	if (ret != 0)
		fprintf(stderr, "Vacation settings persistence or state check failed\n");
	return ret;
}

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

static int test_error_helpers(void)
{
	static const unsigned int count = JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND + 1;
	unsigned int kind;
	string_t *buf = t_str_new(256);
	struct ostream *out;
	struct json_tree *tree, *error_tree;
	struct json_tree_node *root, *container;

	for (kind = 0; kind < count; kind++) {
		const char *type = jmap_error_type((enum jmap_error_kind)kind);
		const char *title = jmap_error_title((enum jmap_error_kind)kind);
		unsigned int status = jmap_error_status((enum jmap_error_kind)kind);

		if (type == NULL || title == NULL || status == 0)
			return 1;
	}
	tree = jmap_error_object(JMAP_ERROR_LIMIT, "too many", 413);
	if (tree == NULL ||
	    strstr(jmap_json_to_text(tree), "urn:ietf:params:jmap:error:limit") == NULL) {
		fprintf(stderr, "jmap_error_object failed\n");
		return 1;
	}
	json_tree_unref(&tree);
	tree = jmap_error_object(JMAP_ERROR_NOT_FOUND, NULL, 404);
	if (tree == NULL)
		return 1;
	json_tree_unref(&tree);

	out = o_stream_create_buffer(buf);
	jmap_error_problem(out, JMAP_ERROR_NOT_IMPLEMENTED, "unsupported",
			   NULL, NULL);
	o_stream_flush(out);
	if (strstr(str_c(buf), "HTTP/1.1 501 ") == NULL ||
	    strstr(str_c(buf), "notImplemented") == NULL) {
		fprintf(stderr, "jmap_error_problem invalid: %s\n", str_c(buf));
		return 1;
	}
	o_stream_unref(&out);

	if (!json_tree_create_object(&root))
		return 1;
	container = json_tree_node_add_object(root, "errors");
	jmap_add_object_error(container, "e1", JMAP_ERROR_STATE_MISMATCH, NULL);
	jmap_set_method_error(root, JMAP_ERROR_CONCURRENCY, "busy", "c1");
	{
		struct json_tree_node *responses = json_tree_node_add_array(root, "responses");
		jmap_method_error_response(responses, JMAP_ERROR_SERVER_ERROR, NULL, "c2");
	}
	error_tree = json_tree_node_get_tree(root);
	{
		const char *text = jmap_json_to_text(error_tree);
		if (strstr(text, "stateMismatch") == NULL ||
		    strstr(text, "concurrency") == NULL ||
		    strstr(text, "serverError") == NULL) {
			fprintf(stderr, "error helper output invalid: %s\n", text);
			return 1;
		}
	}
	json_tree_unref(&error_tree);
	return 0;
}

static int test_reference_paths(void)
{
	static const char *const core_only[] = { JMAP_CORE_CAPABILITY, NULL };
	static const char *const mail_only[] = { JMAP_MAIL_CAPABILITY, NULL };
	struct jmap_settings settings;
	struct jmap_dispatch_ctx ctx;
	int ret = 0;

	memset(&settings, 0, sizeof(settings));
	settings.jmap_max_calls_per_request = 8;
	memset(&ctx, 0, sizeof(ctx));
	ctx.settings = &settings;
	T_BEGIN {
		/* Known method whose capability is not declared. */
		{
			static const char *body =
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}";
			struct json_tree *tree = NULL;
			unsigned int status = jmap_core_handle_request(&ctx,
				body, strlen(body), mail_only, &tree);
			const char *text = tree == NULL ? "" : jmap_json_to_text(tree);
			if (status != 200 || strstr(text, "unknownCapability") == NULL) {
				fprintf(stderr, "missing capability not detected: %s\n", text);
				ret = 1;
			}
			if (tree != NULL)
				json_tree_unref(&tree);
		}
		/* Result reference errors: no path, path into scalar, missing node. */
		{
			static const char *const bodies[] = {
				"{\"using\":[\"urn:ietf:params:jmap:core\"],"
				"\"methodCalls\":[[\"Core/echo\",{\"v\":\"hello\"},\"c1\"],"
				"[\"Core/echo\",{\"v\":\"#c1\"},\"c2\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:core\"],"
				"\"methodCalls\":[[\"Core/echo\",{\"v\":\"hello\"},\"c1\"],"
				"[\"Core/echo\",{\"v\":\"#c1/1/v/0\"},\"c2\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:core\"],"
				"\"methodCalls\":[[\"Core/echo\",{\"v\":{\"a\":1}},\"c1\"],"
				"[\"Core/echo\",{\"v\":\"#c1/1/v/missing\"},\"c2\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:core\"],"
				"\"methodCalls\":[[\"Core/echo\",{\"v\":\"hello\"},\"c1\"],"
				"[\"Core/echo\",{\"v\":\"#c999/1/v\"},\"c2\"]]}",
				NULL
			};
			for (unsigned int i = 0; bodies[i] != NULL; i++) {
				struct json_tree *tree = NULL;
				unsigned int status = jmap_core_handle_request(&ctx,
					bodies[i], strlen(bodies[i]), core_only, &tree);
				const char *text = tree == NULL ? "" : jmap_json_to_text(tree);
				if (status != 200 ||
				    strstr(text, "invalid result reference") == NULL) {
					fprintf(stderr,
						"reference case %u not rejected: %s\n",
						i, text);
					ret = 1;
				}
				if (tree != NULL)
					json_tree_unref(&tree);
			}
		}
	} T_END;
	return ret;
}

static int test_rfc8620_conformance(void)
{
	static const char *const caps[] = {
		JMAP_CORE_CAPABILITY, JMAP_MAIL_CAPABILITY, NULL
	};
	struct jmap_settings settings;
	struct jmap_dispatch_ctx ctx;
	struct jmap_identity identity;
	int ret = 0;

	memset(&settings, 0, sizeof(settings));
	settings.jmap_max_calls_per_request = 16;
	settings.jmap_url_prefix = "/jmap/";
	memset(&identity, 0, sizeof(identity));
	identity.username = "alice";
	memset(&ctx, 0, sizeof(ctx));
	ctx.settings = &settings;
	ctx.identity = &identity;
	ctx.account_id = "acc_test";

	T_BEGIN {
		/* RFC 8620 section 3.7 object-form result references. */
		{
			static const char *body =
				"{\"using\":[\"urn:ietf:params:jmap:core\"],"
				"\"methodCalls\":["
				"[\"Core/echo\",{\"list\":["
				"{\"id\":\"a\",\"emailIds\":[\"e1\",\"e2\"]},"
				"{\"id\":\"b\",\"emailIds\":[\"e3\"]}],"
				"\"a/b\":\"ok\",\"*\":\"star\",\"\":\"empty\","
				"\"type\":\"example\",\"payload\":"
				"{\"#label\":{\"text\":\"value\"}}},\"c1\"],"
				"[\"Core/echo\",{\"#ids\":{\"resultOf\":\"c1\","
				"\"name\":\"Core/echo\",\"path\":\"/list/*/id\"},"
				"\"#flat\":{\"resultOf\":\"c1\",\"name\":\"Core/echo\","
				"\"path\":\"/list/*/emailIds\"},"
				"\"#esc\":{\"resultOf\":\"c1\",\"name\":\"Core/echo\","
				"\"path\":\"/a~1b\"},\"#first\":{\"resultOf\":\"c1\","
				"\"name\":\"Core/echo\",\"path\":\"/list/0/id\"},"
				"\"#star\":{\"resultOf\":\"c1\",\"name\":\"Core/echo\","
				"\"path\":\"/*\"},"
				"\"#empty\":{\"resultOf\":\"c1\",\"name\":\"Core/echo\","
				"\"path\":\"/\"}},\"c2\"]]}";
			struct json_tree *tree = NULL;
			unsigned int status = jmap_core_handle_request(&ctx,
				body, strlen(body), caps, &tree);
			const char *text = tree == NULL ? "" : jmap_json_to_text(tree);
			if (status != 200 ||
			    strstr(text, "\"ids\":[\"a\",\"b\"]") == NULL ||
			    strstr(text, "\"flat\":[\"e1\",\"e2\",\"e3\"]") == NULL ||
			    strstr(text, "\"esc\":\"ok\"") == NULL ||
			    strstr(text, "\"first\":\"a\"") == NULL ||
			    strstr(text, "\"star\":\"star\"") == NULL ||
			    strstr(text, "\"empty\":\"empty\"") == NULL ||
			    strstr(text, "\"type\":\"example\"") == NULL ||
			    strstr(text, "[\"error\",{") != NULL ||
			    strstr(text, "\"sessionState\"") == NULL) {
				fprintf(stderr, "object result refs failed: %s\n", text);
				ret = 1;
			}
			if (tree != NULL)
				json_tree_unref(&tree);
		}
		/* Invalid object-form result references fail closed. */
		{
			static const char *const refs[] = {
				"{\"resultOf\":\"missing\",\"name\":\"Core/echo\",\"path\":\"/v\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Other/method\",\"path\":\"/v\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"v\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"/v~2x\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"/list/*/nope\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"/list/9/id\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"/list/4294967296/id\"}",
				"{\"resultOf\":\"c1\",\"name\":\"Core/echo\",\"path\":\"/v/0\"}",
				NULL
			};
			for (unsigned int i = 0; refs[i] != NULL; i++) {
				string_t *body = t_str_new(512);
				struct json_tree *tree = NULL;
				const char *text;
				unsigned int status;
				str_printfa(body,
					"{\"using\":[\"urn:ietf:params:jmap:core\"],"
					"\"methodCalls\":[[\"Core/echo\",{\"v\":\"x\","
					"\"list\":[{\"id\":\"a\"}]},\"c1\"],"
					"[\"Core/echo\",{\"#out\":%s},\"c2\"]]}", refs[i]);
				status = jmap_core_handle_request(&ctx, str_c(body),
					str_len(body), caps, &tree);
				text = tree == NULL ? "" : jmap_json_to_text(tree);
				if (status != 200 ||
				    strstr(text, "invalidResultReference") == NULL) {
					fprintf(stderr, "bad object ref %u: %s\n",
						i, text);
					ret = 1;
				}
				if (tree != NULL)
					json_tree_unref(&tree);
			}
		}
		/* accountId, ids and empty using validation. */
		{
			static const char *const bodies[] = {
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\",{},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_other\"},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_test\",\"ids\":\"bad\"},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_test\",\"ids\":[7]},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_test\",\"ids\":{}},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_test\",\"#ids\":\"bad\"},\"c1\"]]}",
				"{\"using\":[\"urn:ietf:params:jmap:mail\"],"
				"\"methodCalls\":[[\"Mailbox/get\","
				"{\"accountId\":\"acc_test\",\"ids\":[],"
				"\"#ids\":{\"resultOf\":\"c0\",\"name\":\"Mailbox/get\","
				"\"path\":\"/ids\"}},\"c1\"]]}",
				"{\"using\":[],"
				"\"methodCalls\":[[\"Core/echo\",{},\"c1\"]]}",
				NULL
			};
			static const char *const expected[] = {
				"invalidArguments", "accountNotFound",
				"invalidArguments", "invalidArguments",
				"invalidArguments", "invalidResultReference",
				"invalidArguments", "unknownMethod", NULL
			};
			for (unsigned int i = 0; bodies[i] != NULL; i++) {
				struct json_tree *tree = NULL;
				unsigned int status = jmap_core_handle_request(&ctx,
					bodies[i], strlen(bodies[i]), caps, &tree);
				const char *text = tree == NULL ? "" :
					jmap_json_to_text(tree);
				if (status != 200 ||
				    strstr(text, expected[i]) == NULL) {
					fprintf(stderr, "validation case %u: %s\n",
						i, text);
					ret = 1;
				}
				if (tree != NULL)
					json_tree_unref(&tree);
			}
		}
	} T_END;
	return ret;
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
		ret |= test_error_helpers();
		ret |= test_reference_paths();
		ret |= test_rfc8620_conformance();
		ret |= test_vacation_storage();
	} T_END;
	if (ret == 0)
		printf("RFC 8620 core engine tests OK\n");
	return ret;
}
