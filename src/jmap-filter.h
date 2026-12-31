/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_FILTER_H
#define JMAP_FILTER_H

#include <lib.h>
#include <stdbool.h>

#include "array.h"
#include "json-tree.h"

#include "jmap-email.h"
#include "jmap-mailbox.h"

struct jmap_dispatch_ctx;

#define JMAP_FILTER_MAX_DEPTH 8U
#define JMAP_FILTER_MAX_CONDITIONS 64U
#define JMAP_FILTER_MAX_STRING 1024U

enum jmap_filter_kind {
	JMAP_FILTER_CONDITION = 0,
	JMAP_FILTER_AND,
	JMAP_FILTER_OR,
	JMAP_FILTER_NOT,
	JMAP_FILTER_MATCH_ALL
};

enum jmap_compare_op {
	JMAP_CMP_EQ,
	JMAP_CMP_NE,
	JMAP_CMP_GT,
	JMAP_CMP_GE,
	JMAP_CMP_LT,
	JMAP_CMP_LE,
	JMAP_CMP_CONTAINS,
	JMAP_CMP_NOT_CONTAINS
};

struct jmap_filter_node {
	enum jmap_filter_kind kind;
	enum jmap_compare_op op;
	const char *field;
	const char *value;
	const char *rfc_field;
	const char *rfc_value;
	const char *rfc_value2;
	ARRAY_TYPE(const_string) values;
	bool bool_value;
	bool rfc_bool;
	struct jmap_filter_node *left, *right;
};

struct jmap_filter_context {
	unsigned int depth;
	unsigned int conditions;
	const char *error;
};

bool jmap_filter_parse(const struct json_tree_node *filter, pool_t pool,
		       struct jmap_filter_node **root_r,
		       struct jmap_filter_context *ctx);

bool jmap_filter_eval_email(const struct jmap_filter_node *node,
			    const struct jmap_email_record *rec,
			    const ARRAY_TYPE(jmap_mailbox_record) *mailboxes);
bool jmap_filter_eval_email_all(const struct jmap_filter_node *node,
				const struct jmap_email_record *rec,
				const ARRAY_TYPE(jmap_mailbox_record) *mailboxes,
				const ARRAY_TYPE(jmap_email_record) *all_records);
bool jmap_filter_eval_mailbox(const struct jmap_filter_node *node,
			      const struct jmap_mailbox_record *rec);

void jmap_search_snippet_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

#endif
