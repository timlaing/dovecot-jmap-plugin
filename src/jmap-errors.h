/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_ERRORS_H
#define JMAP_ERRORS_H

#include <lib.h>
#include <stdbool.h>

#include "jmap-http.h"
#include "json-tree.h"

enum jmap_error_kind {
	JMAP_ERROR_INVALID_REQUEST,
	JMAP_ERROR_UNKNOWN_CAPABILITY,
	JMAP_ERROR_UNKNOWN_METHOD,
	JMAP_ERROR_LIMIT,
	JMAP_ERROR_NOT_FOUND,
	JMAP_ERROR_CANNOT_CALCULATE_CHANGES,
	JMAP_ERROR_STATE_MISMATCH,
	JMAP_ERROR_CONCURRENCY,
	JMAP_ERROR_SERVER_ERROR,
	JMAP_ERROR_AUTHENTICATION_FAIL,
	JMAP_ERROR_AUTHORIZATION_FAIL,
	JMAP_ERROR_NOT_IMPLEMENTED,
	JMAP_ERROR_DISABLED,
	JMAP_ERROR_TIMEOUT,
	JMAP_ERROR_AUTH_OUTAGE,
	JMAP_ERROR_INVALID_RESULT_REFERENCE,
	JMAP_ERROR_INVALID_ARGUMENTS,
	JMAP_ERROR_ACCOUNT_NOT_FOUND,
	JMAP_ERROR_ANCHOR_NOT_FOUND,
	JMAP_ERROR_ALREADY_EXISTS,
	JMAP_ERROR_INVALID_PROPERTIES,
	JMAP_ERROR_MAILBOX_HAS_CHILD,
	JMAP_ERROR_SINGLETON,
	JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND
};

const char *jmap_error_type(enum jmap_error_kind kind);
const char *jmap_error_title(enum jmap_error_kind kind);
unsigned int jmap_error_status(enum jmap_error_kind kind);

/* RFC 8620 problem details object (type, title, detail, status). */
struct json_tree *jmap_error_object(enum jmap_error_kind kind,
				    const char *detail, unsigned int status);

void jmap_error_problem(struct ostream *output, enum jmap_error_kind kind,
			const char *detail, const char *extra_headers,
			const char *cors_origin);

/* Append ["error", {type,title,detail,status}, callId] to methodResponses. */
void jmap_method_error_response(struct json_tree_node *method_responses,
				enum jmap_error_kind kind, const char *detail,
				const char *call_id);

void jmap_add_object_error(struct json_tree_node *container, const char *key,
			   enum jmap_error_kind kind, const char *detail);

/* Set error fields inside an existing per-call response object. */
void jmap_set_method_error(struct json_tree_node *response_args,
			   enum jmap_error_kind kind, const char *detail,
			   const char *call_id);

/* Explicit per-call error signal for the dispatch loop. */
void jmap_method_error_reset(void);
bool jmap_method_error_occurred(void);

#endif
