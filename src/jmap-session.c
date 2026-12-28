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

const char *jmap_session_state(const struct jmap_settings *settings,
			       const char *username)
{
	string_t *input = t_str_new(256);

	str_append(input, username);
	str_append_c(input, '\n');
	str_append(input, settings->jmap_url_prefix);
	str_append_c(input, '\n');
	str_append(input, settings->jmap_staged_features ? "staged" : "core");
	return t_strndup(jmap_hex_digest(str_c(input)), 32);
}

const char *const *jmap_server_capabilities(const struct jmap_settings *settings)
{
	static const char *const core_only[] = {
		JMAP_CORE_CAPABILITY,
		NULL
	};
	static const char *const staged[] = {
		JMAP_CORE_CAPABILITY,
		JMAP_MAIL_CAPABILITY,
		JMAP_SUBMISSION_CAPABILITY,
		NULL
	};
	return settings->jmap_staged_features ? staged : core_only;
}

struct json_tree *jmap_session_build(const struct jmap_settings *settings,
				     const char *username)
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

	caps = json_tree_node_add_array(root, "capabilities");
	accounts = json_tree_node_add_object(root, "accounts");
	account = json_tree_node_add_object(accounts, account_id);
	primaries = json_tree_node_add_object(root, "primaryAccounts");
	for (i = 0; capabilities[i] != NULL; i++) {
		(void)json_tree_node_add_string(caps, NULL, capabilities[i]);
		(void)json_tree_node_add_string(primaries, capabilities[i],
						account_id);
	}
	(void)json_tree_node_add_string(account, "name", username);
	(void)json_tree_node_add_string(root, "apiUrl", prefix);
	(void)json_tree_node_add_string(root, "downloadUrl",
		t_strconcat(prefix, "download/{accountId}/{blobId}/{name}", NULL));
	(void)json_tree_node_add_string(root, "uploadUrl",
		t_strconcat(prefix, "upload/{accountId}/", NULL));
	(void)json_tree_node_add_string(root, "eventSourceUrl",
		t_strconcat(prefix, "eventsource/{accountId}", NULL));
	(void)json_tree_node_add_string(root, "state", state);
	(void)json_tree_node_add_string(root, "username", username);
	return tree;
}
