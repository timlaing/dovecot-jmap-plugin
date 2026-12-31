/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "hex-binary.h"
#include "sha2.h"
#include "str.h"
#include "jmap-json.h"
#include "jmap-request.h"
#include "jmap-state.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int jmap_private_dir_ensure(const char *dir)
{
	struct stat st;
	int fd;

	if (mkdir(dir, 0700) < 0 && errno != EEXIST)
		return -1;
	/* A predictable subdir name in a sticky world-writable parent can be
	   pre-created by another local UID; fail closed unless it is a real
	   directory owned by this euid with mode 0700. */
	fd = open(dir, O_DIRECTORY | O_NOFOLLOW | O_RDONLY);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) < 0) {
		(void)close(fd);
		return -1;
	}
	(void)close(fd);
	if (st.st_uid != geteuid() || (st.st_mode & 07777) != 0700)
		return -1;
	return 0;
}

bool jmap_state_is_valid(const char *state)
{
	size_t i, len;

	if (state == NULL)
		return FALSE;
	len = strlen(state);
	if (len < 8 || len > 96)
		return FALSE;
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)state[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		      c == '_' || c == ':' || c == '-'))
			return FALSE;
	}
	return TRUE;
}

const char *jmap_state_account_hash(const char *account_id)
{
	unsigned char digest[SHA256_RESULTLEN];

	sha256_get_digest(account_id, strlen(account_id), digest);
	return binary_to_hex(digest, 8);
}

static int state_entry_cmp(const char *const *a, const char *const *b)
{
	return strcmp(*a, *b);
}

const char *jmap_state_compute(pool_t pool, const char *kind,
			       const char *const *entries,
			       unsigned int count)
{
	ARRAY_TYPE(const_string) sorted;
	unsigned char digest[SHA256_RESULTLEN];
	const char *const *arr;
	string_t *input = t_str_new(1024);
	unsigned int i;

	t_array_init(&sorted, count);
	for (i = 0; i < count; i++)
		array_append(&sorted, &entries[i], 1);
	array_sort(&sorted, state_entry_cmp);
	arr = array_get(&sorted, &count);
	str_append(input, kind);
	str_append_c(input, '\n');
	for (i = 0; i < count; i++) {
		str_append(input, arr[i]);
		str_append_c(input, '\n');
	}
	sha256_get_digest(str_data(input), str_len(input), digest);
	return p_strconcat(pool, kind, ":",
		binary_to_hex(digest, 16), NULL);
}

static const char *state_dir_path(const char *state_dir,
				  const char *account_id, const char *subdir)
{
	return t_strconcat(state_dir, "/", subdir, "/",
			   jmap_state_account_hash(account_id), NULL);
}

static void state_journal_expire(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	ARRAY_TYPE(const_string) names;

	if (d == NULL)
		return;
	t_array_init(&names, 64);
	while ((de = readdir(d)) != NULL) {
		const char *name;
		if (de->d_name[0] == '.')
			continue;
		name = t_strdup(de->d_name);
		array_append(&names, &name, 1);
	}
	(void)closedir(d);
	array_sort(&names, state_entry_cmp);
	{
		const char *const *arr;
		unsigned int count, excess;
		arr = array_get(&names, &count);
		if (count <= JMAP_STATE_JOURNAL_MAX_SNAPSHOTS)
			return;
		excess = count - JMAP_STATE_JOURNAL_MAX_SNAPSHOTS;
		for (unsigned int i = 0; i < excess; i++) {
			const char *path = t_strconcat(dir, "/", arr[i], NULL);
			(void)unlink(path);
		}
	}
}

static int state_journal_get(pool_t pool, const char *state_dir,
			     const char *account_id, const char *state,
			     const char *subdir,
			     ARRAY_TYPE(const_string) *ids_r)
{
	const char *path, *line;
	char *buf;
	size_t pos = 0, total;
	int fd;

	p_array_init(ids_r, pool, 32);
	if (state_dir == NULL || !jmap_state_is_valid(state) ||
	    strchr(state, '/') != NULL)
		return -1;
	path = t_strconcat(state_dir_path(state_dir, account_id, subdir), "/",
			   state, NULL);
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	{
		struct stat st;
		if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) ||
		    st.st_size < 0 || st.st_size > 262144) {
			(void)close(fd);
			return -1;
		}
		total = (size_t)st.st_size;
	}
	buf = p_malloc(pool, total + 1);
	while (pos < total) {
		ssize_t ret = read(fd, buf + pos, total - pos);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			(void)close(fd);
			return -1;
		}
		if (ret == 0)
			break;
		pos += (size_t)ret;
	}
	(void)close(fd);
	buf[pos] = '\0';
	line = buf;
	while (line != NULL && *line != '\0') {
		const char *eol = strchr(line, '\n');
		const char *id = eol == NULL ? line : t_strndup(line,
			(size_t)(eol - line));
		if (id[0] != '\0') {
			id = p_strdup(pool, id);
			array_append(ids_r, &id, 1);
		}
		line = eol == NULL ? NULL : eol + 1;
	}
	return 0;
}

int jmap_state_journal_get(pool_t pool, const char *state_dir,
			   const char *account_id, const char *state,
			   ARRAY_TYPE(const_string) *ids_r)
{
	return state_journal_get(pool, state_dir, account_id, state,
				 "jmap-state", ids_r);
}

int jmap_state_journal_get_query(pool_t pool, const char *state_dir,
				 const char *account_id, const char *state,
				 ARRAY_TYPE(const_string) *ids_r)
{
	return state_journal_get(pool, state_dir, account_id, state,
				 "jmap-query", ids_r);
}

static void state_journal_put(const char *state_dir, const char *account_id,
			      const char *state, const char *subdir,
			      const char *const *ids, unsigned int count)
{
	const char *dir = state_dir_path(state_dir, account_id, subdir);
	const char *path, *tmp;
	string_t *buf = t_str_new(4096);
	unsigned int i;
	int fd;

	if (state_dir == NULL || !jmap_state_is_valid(state))
		return;
	(void)mkdir(t_strconcat(state_dir, "/", subdir, NULL), 0700);
	if (jmap_private_dir_ensure(dir) < 0)
		return;
	state_journal_expire(dir);
	path = t_strconcat(dir, "/", state, NULL);
	tmp = t_strconcat(path, ".tmp", NULL);
	for (i = 0; i < count && i < JMAP_STATE_MAX_ENTRIES; i++) {
		str_append(buf, ids[i]);
		str_append_c(buf, '\n');
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return;
	{
		size_t pos = 0;
		while (pos < str_len(buf)) {
			ssize_t ret = write(fd, str_data(buf) + pos,
					    str_len(buf) - pos);
			if (ret < 0) {
				if (errno == EINTR)
					continue;
				(void)close(fd);
				(void)unlink(tmp);
				return;
			}
			pos += (size_t)ret;
		}
	}
	if (close(fd) < 0 || rename(tmp, path) < 0)
		(void)unlink(tmp);
}

void jmap_state_journal_put(const char *state_dir, const char *account_id,
			    const char *state,
			    const char *const *ids, unsigned int count)
{
	state_journal_put(state_dir, account_id, state, "jmap-state",
			  ids, count);
}

void jmap_state_journal_put_query(const char *state_dir,
				  const char *account_id, const char *state,
				  const char *const *ids, unsigned int count)
{
	state_journal_put(state_dir, account_id, state, "jmap-query",
			  ids, count);
}

void jmap_state_add_changes(struct json_tree_node *args,
			   ARRAY_TYPE(const_string) *old_ids,
			   ARRAY_TYPE(const_string) *new_ids,
			   unsigned int max_changes, bool *has_more_r)
{
	struct json_tree_node *created = json_tree_node_add_array(args, "created");
	struct json_tree_node *updated = json_tree_node_add_array(args, "updated");
	struct json_tree_node *destroyed = json_tree_node_add_array(args, "destroyed");
	const char *const *olds, *const *news;
	unsigned int old_count, new_count, i, j, emitted = 0;
	bool more = FALSE;

	olds = array_get(old_ids, &old_count);
	news = array_get(new_ids, &new_count);
	for (i = 0; i < new_count; i++) {
		bool existed = FALSE;
		for (j = 0; j < old_count; j++) {
			if (strcmp(olds[j], news[i]) == 0) {
				existed = TRUE;
				break;
			}
		}
		if (!existed) {
			if (emitted >= max_changes) {
				more = TRUE;
				break;
			}
			(void)json_tree_node_add_string(created, NULL, news[i]);
			emitted++;
		}
	}
	for (i = 0; i < old_count && !more; i++) {
		bool exists = FALSE;
		for (j = 0; j < new_count; j++) {
			if (strcmp(news[j], olds[i]) == 0) {
				exists = TRUE;
				break;
			}
		}
		if (!exists) {
			if (emitted >= max_changes) {
				more = TRUE;
				break;
			}
			(void)json_tree_node_add_string(destroyed, NULL, olds[i]);
			emitted++;
		}
	}
	for (i = 0; i < new_count && !more; i++) {
		bool existed = FALSE;
		for (j = 0; j < old_count; j++) {
			if (strcmp(olds[j], news[i]) == 0) {
				existed = TRUE;
				break;
			}
		}
		if (existed) {
			if (emitted >= max_changes) {
				more = TRUE;
				break;
			}
			(void)json_tree_node_add_string(updated, NULL, news[i]);
			emitted++;
		}
	}
	*has_more_r = more;
	(void)json_tree_node_add_boolean(args, "hasMoreChanges", more);
}
