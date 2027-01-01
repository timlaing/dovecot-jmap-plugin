/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-errors.h"
#include "jmap-json.h"
#include "jmap-request.h"

const char *jmap_error_type(enum jmap_error_kind kind)
{
	switch (kind) {
	case JMAP_ERROR_INVALID_REQUEST:	return "invalidRequest";
	case JMAP_ERROR_UNKNOWN_CAPABILITY:	return "unknownCapability";
	case JMAP_ERROR_UNKNOWN_METHOD:		return "unknownMethod";
	case JMAP_ERROR_LIMIT:			return "limit";
	case JMAP_ERROR_NOT_FOUND:		return "notFound";
	case JMAP_ERROR_CANNOT_CALCULATE_CHANGES: return "cannotCalculateChanges";
	case JMAP_ERROR_STATE_MISMATCH:		return "stateMismatch";
	case JMAP_ERROR_CONCURRENCY:		return "concurrency";
	case JMAP_ERROR_SERVER_ERROR:		return "serverError";
	case JMAP_ERROR_AUTHENTICATION_FAIL:	return "authenticationFail";
	case JMAP_ERROR_AUTHORIZATION_FAIL:	return "authorizationFail";
	case JMAP_ERROR_NOT_IMPLEMENTED:	return "notImplemented";
	case JMAP_ERROR_DISABLED:		return "disabled";
	case JMAP_ERROR_TIMEOUT:		return "timeout";
	case JMAP_ERROR_AUTH_OUTAGE:		return "authOutage";
	case JMAP_ERROR_INVALID_RESULT_REFERENCE: return "invalidResultReference";
	case JMAP_ERROR_INVALID_ARGUMENTS:	return "invalidArguments";
	case JMAP_ERROR_ACCOUNT_NOT_FOUND:	return "accountNotFound";
	case JMAP_ERROR_ANCHOR_NOT_FOUND:	return "anchorNotFound";
	case JMAP_ERROR_ALREADY_EXISTS:		return "alreadyExists";
	case JMAP_ERROR_INVALID_PROPERTIES: return "invalidProperties";
	case JMAP_ERROR_MAILBOX_HAS_CHILD:  return "mailboxHasChild";
	case JMAP_ERROR_SINGLETON:          return "singleton";
	case JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND: return "fromAccountNotFound";
	}
	return "serverError";
}

const char *jmap_error_title(enum jmap_error_kind kind)
{
	switch (kind) {
	case JMAP_ERROR_INVALID_REQUEST:	return "Invalid Request";
	case JMAP_ERROR_UNKNOWN_CAPABILITY:	return "Unknown Capability";
	case JMAP_ERROR_UNKNOWN_METHOD:		return "Unknown Method";
	case JMAP_ERROR_LIMIT:			return "Limit Exceeded";
	case JMAP_ERROR_NOT_FOUND:		return "Not Found";
	case JMAP_ERROR_CANNOT_CALCULATE_CHANGES: return "Cannot Calculate Changes";
	case JMAP_ERROR_STATE_MISMATCH:		return "State Mismatch";
	case JMAP_ERROR_CONCURRENCY:		return "Concurrency Limit";
	case JMAP_ERROR_SERVER_ERROR:		return "Internal Error";
	case JMAP_ERROR_AUTHENTICATION_FAIL:	return "Authentication Failed";
	case JMAP_ERROR_AUTHORIZATION_FAIL:	return "Authorization Failed";
	case JMAP_ERROR_NOT_IMPLEMENTED:	return "Not Implemented";
	case JMAP_ERROR_DISABLED:		return "Service Unavailable";
	case JMAP_ERROR_TIMEOUT:		return "Request Timeout";
	case JMAP_ERROR_AUTH_OUTAGE:		return "Authentication Unavailable";
	case JMAP_ERROR_INVALID_RESULT_REFERENCE: return "Invalid Result Reference";
	case JMAP_ERROR_INVALID_ARGUMENTS:	return "Invalid Arguments";
	case JMAP_ERROR_ACCOUNT_NOT_FOUND:	return "Account Not Found";
	case JMAP_ERROR_ANCHOR_NOT_FOUND:	return "Anchor Not Found";
	case JMAP_ERROR_ALREADY_EXISTS:		return "Already Exists";
	case JMAP_ERROR_INVALID_PROPERTIES: return "Invalid Properties";
	case JMAP_ERROR_MAILBOX_HAS_CHILD:  return "Mailbox Has Child";
	case JMAP_ERROR_SINGLETON:          return "Singleton";
	case JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND: return "Source Account Not Found";
	}
	return "Internal Error";
}

unsigned int jmap_error_status(enum jmap_error_kind kind)
{
	switch (kind) {
	case JMAP_ERROR_INVALID_REQUEST:	return 400;
	case JMAP_ERROR_UNKNOWN_CAPABILITY:	return 400;
	case JMAP_ERROR_UNKNOWN_METHOD:		return 400;
	case JMAP_ERROR_LIMIT:			return 413;
	case JMAP_ERROR_NOT_FOUND:		return 404;
	case JMAP_ERROR_CANNOT_CALCULATE_CHANGES: return 400;
	case JMAP_ERROR_STATE_MISMATCH:		return 409;
	case JMAP_ERROR_CONCURRENCY:		return 429;
	case JMAP_ERROR_AUTHENTICATION_FAIL:	return 401;
	case JMAP_ERROR_AUTHORIZATION_FAIL:	return 403;
	case JMAP_ERROR_NOT_IMPLEMENTED:	return 501;
	case JMAP_ERROR_DISABLED:		return 503;
	case JMAP_ERROR_TIMEOUT:		return 408;
	case JMAP_ERROR_AUTH_OUTAGE:		return 503;
	case JMAP_ERROR_INVALID_RESULT_REFERENCE: return 400;
	case JMAP_ERROR_INVALID_ARGUMENTS:	return 400;
	case JMAP_ERROR_ACCOUNT_NOT_FOUND:	return 400;
	case JMAP_ERROR_ANCHOR_NOT_FOUND:	return 400;
	case JMAP_ERROR_ALREADY_EXISTS:		return 400;
	case JMAP_ERROR_INVALID_PROPERTIES: return 400;
	case JMAP_ERROR_MAILBOX_HAS_CHILD:  return 400;
	case JMAP_ERROR_SINGLETON:          return 400;
	case JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND: return 404;
	case JMAP_ERROR_SERVER_ERROR:		return 500;
	}
	return 500;
}

struct json_tree *jmap_error_object(enum jmap_error_kind kind,
				    const char *detail, unsigned int status)
{
	struct json_tree_node *root;
	struct json_tree *tree;
	string_t *urn = t_str_new(128);

	if (!json_tree_create_object(&root))
		return NULL;
	tree = json_tree_node_get_tree(root);
	str_append(urn, "urn:ietf:params:jmap:error:");
	str_append(urn, jmap_error_type(kind));
	(void)json_tree_node_add_string(root, "type", str_c(urn));
	(void)json_tree_node_add_string(root, "title", jmap_error_title(kind));
	(void)json_tree_node_add_string(root, "detail",
					detail == NULL ? "" : detail);
	(void)json_tree_node_add_number_int(root, "status", status);
	return tree;
}

void jmap_error_problem(struct ostream *output, enum jmap_error_kind kind,
			const char *detail, const char *extra_headers,
			const char *cors_origin)
{
	struct json_tree *tree;
	unsigned int status = jmap_error_status(kind);
	const char *text;

	tree = jmap_error_object(kind, detail, status);
	if (tree == NULL) {
		jmap_http_write_problem(output, status,
			"urn:ietf:params:jmap:error:serverError",
			"Internal Error", "Unable to serialize problem details",
			extra_headers, cors_origin);
		return;
	}
	text = jmap_json_to_text(tree);
	jmap_http_write_response(output, status, jmap_error_title(kind),
		"application/problem+json; charset=utf-8", text, strlen(text),
		extra_headers, cors_origin);
	json_tree_unref(&tree);
}

void jmap_method_error_response(struct json_tree_node *method_responses,
				enum jmap_error_kind kind, const char *detail,
				const char *call_id)
{
	struct json_tree_node *resp, *err;

	resp = json_tree_node_add_array(method_responses, NULL);
	(void)json_tree_node_add_string(resp, NULL, "error");
	err = json_tree_node_add_object(resp, NULL);
	(void)json_tree_node_add_string(err, "type", jmap_error_type(kind));
	(void)json_tree_node_add_string(err, "title", jmap_error_title(kind));
	(void)json_tree_node_add_string(err, "detail",
					detail == NULL ? "" : detail);
	(void)json_tree_node_add_number_int(err, "status",
					    jmap_error_status(kind));
	(void)json_tree_node_add_string(resp, NULL, call_id);
}

void jmap_add_object_error(struct json_tree_node *container, const char *key,
			   enum jmap_error_kind kind, const char *detail)
{
	struct json_tree_node *err = json_tree_node_add_object(container, key);

	(void)json_tree_node_add_string(err, "type", jmap_error_type(kind));
	(void)json_tree_node_add_string(err, "title", jmap_error_title(kind));
	(void)json_tree_node_add_string(err, "detail",
					detail == NULL ? "" : detail);
	(void)json_tree_node_add_number_int(err, "status",
					    jmap_error_status(kind));
}

static bool method_error_occurred = FALSE;

void jmap_method_error_reset(void)
{
	method_error_occurred = FALSE;
}

bool jmap_method_error_occurred(void)
{
	return method_error_occurred;
}

void jmap_set_method_error(struct json_tree_node *response_args,
			   enum jmap_error_kind kind, const char *detail,
			   const char *call_id ATTR_UNUSED)
{
	method_error_occurred = TRUE;
	(void)json_tree_node_add_string(response_args, "type",
					jmap_error_type(kind));
	(void)json_tree_node_add_string(response_args, "title",
					jmap_error_title(kind));
	(void)json_tree_node_add_string(response_args, "detail",
					detail == NULL ? "" : detail);
	(void)json_tree_node_add_number_int(response_args, "status",
					    jmap_error_status(kind));
}
