/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_STATE_H
#define JMAP_STATE_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "array.h"
#include "json-tree.h"

#define JMAP_STATE_MAX_ENTRIES 8192U
#define JMAP_STATE_JOURNAL_MAX_SNAPSHOTS 64U

bool jmap_state_is_valid(const char *state);
int jmap_private_dir_ensure(const char *dir);
const char *jmap_state_compute(pool_t pool, const char *kind,
			       const char *const *entries,
			       unsigned int count);
const char *jmap_state_account_hash(const char *account_id);

int jmap_state_journal_get(pool_t pool, const char *state_dir,
			   const char *account_id, const char *state,
			   ARRAY_TYPE(const_string) *ids_r);
void jmap_state_journal_put(const char *state_dir, const char *account_id,
			    const char *state,
			    const char *const *ids, unsigned int count);

int jmap_state_journal_get_query(pool_t pool, const char *state_dir,
				 const char *account_id, const char *state,
				 ARRAY_TYPE(const_string) *ids_r);
void jmap_state_journal_put_query(const char *state_dir,
				  const char *account_id, const char *state,
				  const char *const *ids, unsigned int count);

void jmap_state_add_changes(struct json_tree_node *args,
			   ARRAY_TYPE(const_string) *old_ids,
			   ARRAY_TYPE(const_string) *new_ids,
			   unsigned int max_changes, bool *has_more_r);

#endif
