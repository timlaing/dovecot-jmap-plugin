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
	settings.jmap_staged_features = FALSE;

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

	tree = jmap_session_build(&settings, "alice");
	if (tree == NULL) {
		fprintf(stderr, "session build failed\n");
		return 1;
	}
	root = json_tree_get_root(tree);
	text = jmap_json_to_text(tree);
	if (jmap_json_member(root, "capabilities") == NULL ||
	    jmap_json_member(root, "accounts") == NULL ||
	    jmap_json_member(root, "primaryAccounts") == NULL ||
	    jmap_json_member(root, "apiUrl") == NULL ||
	    jmap_json_member(root, "downloadUrl") == NULL ||
	    jmap_json_member(root, "uploadUrl") == NULL ||
	    jmap_json_member(root, "eventSourceUrl") == NULL ||
	    jmap_json_member(root, "state") == NULL ||
	    jmap_json_member(root, "username") == NULL ||
	    strstr(text, "urn:ietf:params:jmap:mail") != NULL ||
	    strstr(text, "\"apiUrl\":\"/jmap/\"") == NULL ||
	    strstr(text, "\"username\":\"alice\"") == NULL ||
	    strstr(text, "\"eventSourceUrl\":\"/jmap/eventsource/{accountId}\"") == NULL) {
		fprintf(stderr, "invalid RFC 8620 session: %s\n", text);
		json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);

	settings.jmap_staged_features = TRUE;
	tree = jmap_session_build(&settings, "alice");
	if (tree == NULL ||
	    strstr(jmap_json_to_text(tree), "urn:ietf:params:jmap:mail") == NULL ||
	    strcmp(jmap_session_state(&settings, "alice"), state) == 0) {
		fprintf(stderr, "staged capability gating failed\n");
		if (tree != NULL)
			json_tree_unref(&tree);
		return 1;
	}
	json_tree_unref(&tree);

	printf("RFC 8620 session serialization and capability gating OK\n");
	return 0;
}
