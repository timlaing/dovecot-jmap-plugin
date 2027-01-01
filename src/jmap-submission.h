/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_SUBMISSION_H
#define JMAP_SUBMISSION_H

#include "lib.h"
#include "array.h"
#include "json-tree.h"
#include <stddef.h>

#include "jmap-dispatch.h"

#define JMAP_MAX_RECIPIENTS 16U

void jmap_identity_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_identity_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_identity_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

void jmap_vacation_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

void jmap_vacation_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_submission_get_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_submission_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_submission_query_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_submission_query_changes_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);
void jmap_submission_set_handler(const struct jmap_dispatch_ctx *ctx,
	const struct json_tree_node *args, struct json_tree_node *response_args,
	struct json_tree *tree, struct json_tree_node *created_ids,
	struct json_tree_node *method_responses, const char *call_id);

#endif
