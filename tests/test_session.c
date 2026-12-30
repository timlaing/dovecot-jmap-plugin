/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-session.h"
#include "jmap-json.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	struct jmap_settings settings;
	struct json_tree *tree;
	struct json_tree_node *root;
	const char *text, *id, *state;

	memset(&settings, 0, sizeof(settings));
	settings.jmap_url_prefix = "/jmap/";

	id = jmap_account_id("alice");
	if (strcmp(id, jmap_account_id("alice")) != 0 ||
	    strstr(id, "alice") != NULL || strchr(id, '/') != NULL ||
	    strlen(id) < 16) {
		fprintf(stderr, "account ID must be stable, opaque and path-free\n");
		return 1;
	}
	if (strcmp(id, jmap_account_id("bob")) == 0) {
		fprintf(stderr, "account IDs must not collide\n");
		return 1;
	}
	state = jmap_session_state(&settings, "alice");
	if (strcmp(state, jmap_session_state(&settings, "alice")) != 0 ||
	    strcmp(state, jmap_session_state(&settings, "bob")) == 0) {
		fprintf(stderr, "session state stability failed\n");
		return 1;
	}

	tree = jmap_session_build(&settings, "alice", "http://localhost:18080");
	if (tree == NULL) {
		fprintf(stderr, "session build failed\n");
		return 1;
	}
	root = json_tree_get_root(tree);
	text = jmap_json_to_text(tree);
	if (!json_tree_node_is_object(jmap_json_member(root, "capabilities")) ||
	    !json_tree_node_is_object(jmap_json_member(jmap_json_member(root,
		"capabilities"), "urn:ietf:params:jmap:core")) ||
	    jmap_json_member(root, "accounts") == NULL ||
	    jmap_json_member(root, "primaryAccounts") == NULL ||
	    jmap_json_member(jmap_json_member(root, "primaryAccounts"),
		"urn:ietf:params:jmap:core") != NULL ||
	    jmap_json_member(jmap_json_member(root, "accounts"), id) == NULL ||
	    jmap_json_member(jmap_json_member(jmap_json_member(root, "accounts"),
		id), "accountCapabilities") == NULL ||
	    jmap_json_member(root, "apiUrl") == NULL ||
	    jmap_json_member(root, "downloadUrl") == NULL ||
	    jmap_json_member(root, "uploadUrl") == NULL ||
	    jmap_json_member(root, "eventSourceUrl") == NULL ||
	    jmap_json_member(root, "state") == NULL ||
	    jmap_json_member(root, "username") == NULL ||
	    strstr(text, "urn:ietf:params:jmap:mail") == NULL ||
	    strstr(text, "urn:ietf:params:jmap:submission") == NULL ||
	    strstr(text, "\"apiUrl\":\"http://localhost:18080/jmap/\"") == NULL ||
	    strstr(text, "{accountId}/{blobId}/{name}?accept={type}") == NULL ||
	    strstr(text, "\"username\":\"alice\"") == NULL ||
	    strstr(text, "\"eventSourceUrl\":\"http://localhost:18080/jmap/eventsource/{accountId}\"") == NULL) {
		fprintf(stderr, "invalid RFC 8620 session: %s\n", text);
		json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);

	if (strcmp(jmap_session_state(&settings, "alice"), state) != 0) {
		fprintf(stderr, "session state changed with staged setting\n");
		return 1;
	}
	printf("RFC 8620 session serialization and capabilities OK\n");
	return 0;
}
