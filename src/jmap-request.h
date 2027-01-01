/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_REQUEST_H
#define JMAP_REQUEST_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "jmap-errors.h"
#include "jmap-json.h"

#define JMAP_CORE_CAPABILITY "urn:ietf:params:jmap:core"
#define JMAP_MAIL_CAPABILITY "urn:ietf:params:jmap:mail"
#define JMAP_SUBMISSION_CAPABILITY "urn:ietf:params:jmap:submission"
#define JMAP_VACATION_CAPABILITY "urn:ietf:params:jmap:vacationresponse"

#define JMAP_MAX_CALL_ID_LEN 64U
#define JMAP_MAX_CREATION_ID_LEN 64U

struct jmap_method_call {
	const char *method;
	const char *call_id;
	struct json_tree_node *args;
};

struct jmap_request {
	struct json_tree *tree;
	struct json_tree_node *using;
	struct jmap_method_call *calls;
	unsigned int call_count;
	struct json_tree_node *created_ids;
};

/* Returns TRUE on a valid envelope; otherwise fills kind_r and detail_r with
   an HTTP-level RFC 7807/8620 problem error. */
bool jmap_request_parse(const char *data, size_t size,
			unsigned int max_calls,
			const char *const *supported_capabilities,
			struct jmap_request *req_r,
			enum jmap_error_kind *kind_r, const char **detail_r);

void jmap_request_free(struct jmap_request *req);

bool jmap_id_is_valid(const char *id, size_t max_len);

#endif
