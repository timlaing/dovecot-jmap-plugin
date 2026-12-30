/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_READ_METHODS_H
#define JMAP_READ_METHODS_H

#include "jmap-dispatch.h"

#define JMAP_MAX_QUERY_LIMIT 256U
#define JMAP_MAX_CHANGES 256U

#include "jmap-mailbox.h"

void jmap_mailbox_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_mailbox_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_mailbox_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_thread_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_thread_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

#endif
