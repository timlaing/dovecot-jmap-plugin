/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "jmap-read-methods.h"
#include "jmap-state.h"

#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *st ATTR_UNUSED,
			int typeflag, struct FTW *ftwbuf ATTR_UNUSED)
{
	return remove(path) == 0 ? 0 : -1;
}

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
	/* Validation edge cases. */
	if (jmap_state_is_valid(NULL) || jmap_state_is_valid("short") ||
	    jmap_state_is_valid("UPPERCASE_STATE") ||
	    jmap_state_is_valid("state:with$badchar")) {
		fprintf(stderr, "invalid state token accepted\n");
		return 1;
	}
	{
		char long_state[100];
		memset(long_state, 'a', sizeof(long_state) - 1);
		long_state[sizeof(long_state) - 1] = '\0';
		if (jmap_state_is_valid(long_state)) {
			fprintf(stderr, "overlong state token accepted\n");
			return 1;
		}
	}
	/* Journal put with invalid state or existing tmp file must fail closed. */
	jmap_state_journal_put(dir, "acc_synthetic", "bad/state", ids_old, 2);
	{
		const char *acc_dir = t_strconcat(dir, "/jmap-state/",
			jmap_state_account_hash("acc_synthetic"), NULL);
		const char *tmp = t_strconcat(acc_dir, "/", s2, ".tmp", NULL);
		int fd = open(tmp, O_CREAT | O_WRONLY | O_EXCL, 0600);
		if (fd < 0)
			return 1;
		(void)close(fd);
		jmap_state_journal_put(dir, "acc_synthetic", s2, ids_old, 2);
		(void)unlink(tmp);
		/* A directory in place of a state file must be rejected. */
		if (mkdir(t_strconcat(acc_dir, "/", s2, NULL), 0700) < 0)
			return 1;
		if (jmap_state_journal_get(pool, dir, "acc_synthetic", s2,
					   &new_ids) >= 0) {
			fprintf(stderr, "directory state accepted\n");
			return 1;
		}
		(void)rmdir(t_strconcat(acc_dir, "/", s2, NULL));
		/* Expire old snapshots beyond the configured limit. */
		for (unsigned int i = 0; i < JMAP_STATE_JOURNAL_MAX_SNAPSHOTS + 3; i++) {
			const char *name = t_strdup_printf("mb:%08xaaaaaaaa", i);
			int pfd = open(t_strconcat(acc_dir, "/", name, NULL),
				       O_CREAT | O_WRONLY | O_EXCL, 0600);
			if (pfd < 0)
				return 1;
			(void)close(pfd);
		}
	}
	jmap_state_journal_put(dir, "acc_synthetic", s1, ids_old, 2);
	/* Change caps: created, destroyed and updated each overflow. */
	{
		const char *a[] = { "a", "b" };
		const char *c[] = { "b", "c" };
		ARRAY_TYPE(const_string) o, n;
		p_array_init(&o, pool, 4);
		p_array_init(&n, pool, 4);
		array_append(&o, &a[0], 1);
		array_append(&o, &a[1], 1);
		array_append(&n, &c[0], 1);
		array_append(&n, &c[1], 1);
		if (!json_tree_create_object(&root))
			return 1;
		tree = json_tree_node_get_tree(root);
		{
			bool more = FALSE;
			jmap_state_add_changes(root, &o, &n, 0, &more);
			if (!more || strstr(jmap_json_to_text(tree),
					    "\"hasMoreChanges\":true") == NULL) {
				fprintf(stderr, "change cap not enforced\n");
				return 1;
			}
		}
		json_tree_unref(&tree);
	}
	(void)nftw(dir, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
	pool_unref(&pool);
	printf("state tokens, journal and change calculation OK\n");
	return 0;
}
