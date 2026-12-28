/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_DISPATCH_H
#define JMAP_DISPATCH_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "jmap-auth.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-settings.h"
#include "json-tree.h"

struct mail_user;

struct jmap_dispatch_ctx {
	const struct jmap_settings *settings;
	const struct jmap_identity *identity;
	struct mail_user *mail_user;
	const char *state_dir;
	const char *account_id;
};

typedef void (*jmap_method_handler_t)(const struct jmap_dispatch_ctx *ctx,
				      const struct json_tree_node *args,
				      struct json_tree_node *response_args,
				      struct json_tree *tree,
				      struct json_tree_node *created_ids,
				      struct json_tree_node *method_responses,
				      const char *call_id);

struct jmap_method_handler {
	const char *method;
	const char *capability;
	jmap_method_handler_t handler;
};

/* Returns 200 for a normal methodResponses envelope, or 400/413 for an
   HTTP-level problem document. */
unsigned int jmap_core_handle_request(const struct jmap_dispatch_ctx *ctx,
				      const char *body, size_t body_len,
				      const char *const *capabilities,
				      struct json_tree **response_r);

#endif
