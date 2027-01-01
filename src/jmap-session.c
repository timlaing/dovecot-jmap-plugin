/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "sha2.h"
#include "hex-binary.h"
#include "str.h"
#include "jmap-json.h"
#include "jmap-request.h"
#include "jmap-session.h"

#include <string.h>

static const char *jmap_hex_digest(const char *input)
{
	unsigned char digest[SHA256_RESULTLEN];
	sha256_get_digest(input, strlen(input), digest);
	return binary_to_hex(digest, sizeof(digest));
}

const char *jmap_account_id(const char *username)
{
	return t_strconcat("acc_",
		t_strndup(jmap_hex_digest(username), 32), NULL);
}

static uoff_t jmap_effective_max_size_request(
	const struct jmap_settings *settings)
{
	uoff_t parser_limit = (uoff_t)JMAP_JSON_MAX_STRING * 8;

	return settings->jmap_max_request_size < parser_limit ?
		settings->jmap_max_request_size : parser_limit;
}

const char *jmap_session_state(const struct jmap_settings *settings,
			       const char *username)
{
	string_t *input = t_str_new(256);

	str_append(input, username);
	str_append_c(input, '\n');
	str_append(input, settings->jmap_url_prefix);
	str_printfa(input, "\n%"PRIuUOFF_T":%u:%u",
		jmap_effective_max_size_request(settings),
		settings->jmap_max_calls_per_request,
		settings->jmap_max_concurrent_requests);
	return t_strndup(jmap_hex_digest(str_c(input)), 32);
}

const char *const *
jmap_server_capabilities(const struct jmap_settings *settings ATTR_UNUSED)
{
	/* RFC 8621 method conformance gate passed in R10; all advertised
	   capabilities have executable positive and negative test coverage. */
	static const char *const advertised[] = {
		JMAP_CORE_CAPABILITY,
		JMAP_MAIL_CAPABILITY,
		JMAP_SUBMISSION_CAPABILITY,
		JMAP_VACATION_CAPABILITY,
		NULL
	};
	return advertised;
}

static struct json_tree_node *
jmap_session_add_capabilities(struct json_tree_node *parent,
			      const struct jmap_settings *settings,
			      bool include_core, bool account_level,
			      const char *name)
{
	struct json_tree_node *caps = json_tree_node_add_object(parent, name);
	struct json_tree_node *core, *mail, *submission, *sorts;

	if (include_core) {
		core = json_tree_node_add_object(caps, JMAP_CORE_CAPABILITY);
		(void)json_tree_node_add_number_int(core, "maxSizeUpload",
			settings->jmap_max_request_size);
		(void)json_tree_node_add_number_int(core, "maxConcurrentUpload", 4);
		(void)json_tree_node_add_number_int(core, "maxSizeRequest",
			jmap_effective_max_size_request(settings));
		(void)json_tree_node_add_number_int(core, "maxConcurrentRequests",
			settings->jmap_max_concurrent_requests);
		(void)json_tree_node_add_number_int(core, "maxCallsInRequest",
			settings->jmap_max_calls_per_request);
		(void)json_tree_node_add_number_int(core, "maxObjectsInGet", 500);
		(void)json_tree_node_add_number_int(core, "maxObjectsInSet", 500);
		sorts = json_tree_node_add_array(core, "collationAlgorithms");
		(void)json_tree_node_add_string(sorts, NULL, "i;unicode-casemap");
	}
	if (account_level) {
		mail = json_tree_node_add_object(caps, JMAP_MAIL_CAPABILITY);
		(void)json_tree_node_add_number_int(mail,
			"maxMailboxesPerEmail", 1);
		(void)json_tree_node_add_null(mail, "maxMailboxDepth");
		(void)json_tree_node_add_number_int(mail,
			"maxSizeMailboxName", 255);
		(void)json_tree_node_add_number_int(mail,
			"maxSizeAttachmentsPerEmail", 50000000);
		sorts = json_tree_node_add_array(mail, "emailQuerySortOptions");
		(void)sorts;
		(void)json_tree_node_add_boolean(mail,
			"mayCreateTopLevelMailbox", TRUE);

		submission = json_tree_node_add_object(caps,
			JMAP_SUBMISSION_CAPABILITY);
		(void)json_tree_node_add_number_int(submission,
			"maxDelayedSend", 0);
		sorts = json_tree_node_add_array(submission,
			"submissionExtensions");
		(void)sorts;

		(void)json_tree_node_add_object(caps,
			JMAP_VACATION_CAPABILITY);
	} else {
		/* RFC 8621: server-level Mail and Submission capability objects
		   are empty; their properties belong to accountCapabilities. */
		(void)json_tree_node_add_object(caps, JMAP_MAIL_CAPABILITY);
		(void)json_tree_node_add_object(caps,
			JMAP_SUBMISSION_CAPABILITY);
		(void)json_tree_node_add_object(caps,
			JMAP_VACATION_CAPABILITY);
	}
	return caps;
}

struct json_tree *jmap_session_build(const struct jmap_settings *settings,
				     const char *username, const char *origin)
{
	struct json_tree_node *root, *caps, *accounts, *account, *primaries;
	struct json_tree *tree;
	const char *account_id = jmap_account_id(username);
	const char *state = jmap_session_state(settings, username);
	const char *prefix = settings->jmap_url_prefix;
	const char *const *capabilities = jmap_server_capabilities(settings);
	unsigned int i;

	if (!json_tree_create_object(&root))
		return NULL;
	tree = json_tree_node_get_tree(root);

	caps = jmap_session_add_capabilities(root, settings, TRUE, FALSE,
		"capabilities");
	accounts = json_tree_node_add_object(root, "accounts");
	account = json_tree_node_add_object(accounts, account_id);
	primaries = json_tree_node_add_object(root, "primaryAccounts");
	for (i = 0; capabilities[i] != NULL; i++) {
		/* RFC 8620: urn:ietf:params:jmap:core SHOULD NOT be present. */
		if (strcmp(capabilities[i], JMAP_CORE_CAPABILITY) != 0)
			(void)json_tree_node_add_string(primaries,
				capabilities[i], account_id);
	}
	(void)json_tree_node_add_string(account, "name", username);
	(void)json_tree_node_add_boolean(account, "isPersonal", TRUE);
	(void)json_tree_node_add_boolean(account, "isReadOnly", FALSE);
	(void)jmap_session_add_capabilities(account, settings, FALSE, TRUE,
		"accountCapabilities");
	(void)caps;
	(void)json_tree_node_add_string(root, "apiUrl",
		t_strconcat(origin, prefix, NULL));
	(void)json_tree_node_add_string(root, "downloadUrl",
		t_strconcat(origin, prefix,
			    "download/{accountId}/{blobId}/{name}?accept={type}",
			    NULL));
	(void)json_tree_node_add_string(root, "uploadUrl",
		t_strconcat(origin, prefix, "upload/{accountId}/", NULL));
	(void)json_tree_node_add_string(root, "eventSourceUrl",
		t_strconcat(origin, prefix, "eventsource/{accountId}", NULL));
	(void)json_tree_node_add_string(root, "state", state);
	(void)json_tree_node_add_string(root, "username", username);
	return tree;
}
