/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_WRITE_METHODS_H
#define JMAP_WRITE_METHODS_H

#include "jmap-dispatch.h"

void jmap_mailbox_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_import_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_email_copy_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

#endif
