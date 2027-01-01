/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_MAILBOX_H
#define JMAP_MAILBOX_H

#include <lib.h>
#include <stdbool.h>

#include "array.h"
#include "guid.h"
#include "json-tree.h"

struct mail_user;
struct jmap_dispatch_ctx;

struct jmap_mailbox_record {
	const char *id;
	const char *name;
	const char *parent_id;
	const char *role;
	const char *state;
	const char *vname; /* internal Dovecot name, never serialized */
	char sep;
	unsigned int unread_emails;
	unsigned int total_emails;
	unsigned int unread_threads;
	unsigned int total_threads;
	unsigned int sort_order;
	bool is_subscribed;
	bool readonly;
};

ARRAY_DEFINE_TYPE(jmap_mailbox_record, struct jmap_mailbox_record);

const char *jmap_mailbox_role_from_special_use(const char *special_use);
const char *jmap_mailbox_id_from_guid(const guid_128_t guid);
const char *jmap_mailbox_load_id(const char *state_dir, const char *account_id,
				 const char *vname);
void jmap_mailbox_store_id(const char *state_dir, const char *account_id,
			   const char *vname, const char *id);
void jmap_mailbox_remove_id(const char *state_dir, const char *account_id,
			    const char *vname);
struct json_tree *jmap_mailbox_serialize(const struct jmap_mailbox_record *rec);
struct json_tree *
jmap_mailbox_serialize_filtered(const struct jmap_mailbox_record *rec,
				const struct json_tree_node *properties);

void jmap_mailbox_sort_store(const char *state_dir, const char *account_id,
			     const char *id, unsigned int val);

int jmap_mailbox_list(struct mail_user *user, pool_t pool,
		      const char *state_dir, const char *account_id,
		      ARRAY_TYPE(jmap_mailbox_record) *records_r,
		      const char **error_r);

const char *jmap_mailbox_state(pool_t pool, const char *state_dir,
	const char *account_id,
	const ARRAY_TYPE(jmap_mailbox_record) *records,
	ARRAY_TYPE(const_string) *ids_r);

void jmap_mailbox_get_handler(const struct jmap_dispatch_ctx *ctx,
			      const struct json_tree_node *args,
			      struct json_tree_node *response_args,
			      struct json_tree *tree,
			      struct json_tree_node *created_ids,
			      struct json_tree_node *method_responses,
			      const char *call_id);

#endif
