/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "jmap-read-methods.h"
#include "jmap-state.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
	pool_t pool = pool_alloconly_create("jmap state test", 8192);
	const char *entries1[] = { "b:2", "a:1" };
	const char *entries2[] = { "a:2", "b:2" };
	const char *ids_old[] = { "a", "b" };
	const char *ids_new[] = { "b", "c" };
	const char *s1, *s2;
	ARRAY_TYPE(const_string) old_ids, new_ids;
	struct json_tree *tree;
	struct json_tree_node *root;
	const char *text;
	char dir[] = "/tmp/jmap-state-test-XXXXXX";

	if (!mkdtemp(dir)) {
		perror("mkdtemp");
		return 1;
	}
	s1 = jmap_state_compute(pool, "mb", entries1, 2);
	s2 = jmap_state_compute(pool, "mb", entries2, 2);
	if (strcmp(s1, s2) == 0 || !jmap_state_is_valid(s1) ||
	    jmap_state_is_valid("bad/state")) {
		fprintf(stderr, "state token stability/validation failed: s1=%s s2=%s valid=%d bad=%d\n",
			s1, s2, jmap_state_is_valid(s1),
			jmap_state_is_valid("bad/state"));
		return 1;
	}
	p_array_init(&old_ids, pool, 4);
	p_array_init(&new_ids, pool, 4);
	array_append(&old_ids, &ids_old[0], 1);
	array_append(&old_ids, &ids_old[1], 1);
	array_append(&new_ids, &ids_new[0], 1);
	array_append(&new_ids, &ids_new[1], 1);
	if (!json_tree_create_object(&root)) {
		fprintf(stderr, "tree creation failed\n");
		return 1;
	}
	tree = json_tree_node_get_tree(root);
	{
		bool more = TRUE;
		jmap_state_add_changes(root, &old_ids, &new_ids, 100, &more);
	}
	text = jmap_json_to_text(tree);
	if (strstr(text, "\"created\":[\"c\"]") == NULL ||
	    strstr(text, "\"destroyed\":[\"a\"]") == NULL ||
	    strstr(text, "\"updated\":[\"b\"]") == NULL ||
	    strstr(text, "\"hasMoreChanges\":false") == NULL) {
		fprintf(stderr, "invalid changes payload: %s\n", text);
		return 1;
	}
	json_tree_unref(&tree);

	jmap_state_journal_put(dir, "acc_synthetic", s1, ids_old, 2);
	if (jmap_state_journal_get(pool, dir, "acc_synthetic", s1,
				   &old_ids) < 0 ||
	    array_count(&old_ids) != 2) {
		fprintf(stderr, "state journal read failed\n");
		return 1;
	}
	if (jmap_state_journal_get(pool, dir, "acc_synthetic", s2,
				   &new_ids) >= 0) {
		fprintf(stderr, "unknown state unexpectedly found\n");
		return 1;
	}
	(void)unlink(t_strconcat(dir, "/jmap-state/",
		jmap_state_account_hash("acc_synthetic"), "/", s1, NULL));
	(void)rmdir(t_strconcat(dir, "/jmap-state/",
		jmap_state_account_hash("acc_synthetic"), NULL));
	(void)rmdir(t_strconcat(dir, "/jmap-state", NULL));
	(void)rmdir(dir);
	pool_unref(&pool);
	printf("state tokens, journal and change calculation OK\n");
	return 0;
}
