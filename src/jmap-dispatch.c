/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-dispatch.h"
#include "jmap-email.h"
#include "jmap-filter.h"
#include "jmap-mailbox.h"
#include "jmap-read-methods.h"
#include "jmap-request.h"
#include "jmap-session.h"
#include "jmap-submission.h"
#include "jmap-write-methods.h"

#include <stdlib.h>
#include <string.h>

static void jmap_echo_handler(const struct jmap_dispatch_ctx *ctx ATTR_UNUSED,
			      const struct json_tree_node *args,
			      struct json_tree_node *response_args,
			      struct json_tree *tree ATTR_UNUSED,
			      struct json_tree_node *created_ids ATTR_UNUSED,
			      struct json_tree_node *method_responses ATTR_UNUSED,
			      const char *call_id ATTR_UNUSED)
{
	{
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(args); child != NULL;
		     child = json_tree_node_get_next(child)) {
			(void)jmap_json_copy_node(response_args,
				json_tree_node_get_name(child), child);
		}
	}
}

static void jmap_blob_copy_handler(const struct jmap_dispatch_ctx *ctx,
				  const struct json_tree_node *args,
				  struct json_tree_node *response_args,
				  struct json_tree *tree ATTR_UNUSED,
				  struct json_tree_node *created_ids ATTR_UNUSED,
				  struct json_tree_node *method_responses ATTR_UNUSED,
				  const char *call_id)
{
	const char *from = jmap_json_str(jmap_json_member(args, "fromAccountId"));

	/* The dispatcher has already authorized the destination account. */
	if (from == NULL || strcmp(from, ctx->account_id) == 0) {
		jmap_set_method_error(response_args, JMAP_ERROR_INVALID_ARGUMENTS,
			"Blob/copy requires a different source account", call_id);
		return;
	}
	/* No other account is accessible until shared-account routing is available. */
	jmap_set_method_error(response_args, JMAP_ERROR_FROM_ACCOUNT_NOT_FOUND,
			      "Source account not found", call_id);
}

static const struct jmap_method_handler jmap_handlers[] = {
	{ "Core/echo", JMAP_CORE_CAPABILITY, jmap_echo_handler },
	{ "Blob/copy", JMAP_CORE_CAPABILITY, jmap_blob_copy_handler },
	{ "Mailbox/get", JMAP_MAIL_CAPABILITY, jmap_mailbox_get_handler },
	{ "Email/get", JMAP_MAIL_CAPABILITY, jmap_email_get_handler },
	{ "Mailbox/changes", JMAP_MAIL_CAPABILITY, jmap_mailbox_changes_handler },
	{ "Mailbox/query", JMAP_MAIL_CAPABILITY, jmap_mailbox_query_handler },
	{ "Mailbox/queryChanges", JMAP_MAIL_CAPABILITY, jmap_mailbox_query_changes_handler },
	{ "Email/changes", JMAP_MAIL_CAPABILITY, jmap_email_changes_handler },
	{ "Email/query", JMAP_MAIL_CAPABILITY, jmap_email_query_handler },
	{ "Email/queryChanges", JMAP_MAIL_CAPABILITY, jmap_email_query_changes_handler },
	{ "Thread/get", JMAP_MAIL_CAPABILITY, jmap_thread_get_handler },
	{ "Thread/changes", JMAP_MAIL_CAPABILITY, jmap_thread_changes_handler },
	{ "Mailbox/set", JMAP_MAIL_CAPABILITY, jmap_mailbox_set_handler },
	{ "Email/set", JMAP_MAIL_CAPABILITY, jmap_email_set_handler },
	{ "Email/import", JMAP_MAIL_CAPABILITY, jmap_email_import_handler },
	{ "Email/copy", JMAP_MAIL_CAPABILITY, jmap_email_copy_handler },
	{ "Email/parse", JMAP_MAIL_CAPABILITY, jmap_email_parse_handler },
	{ "SearchSnippet/get", JMAP_MAIL_CAPABILITY, jmap_search_snippet_get_handler },
	{ "Identity/get", JMAP_SUBMISSION_CAPABILITY, jmap_identity_get_handler },
	{ "Identity/changes", JMAP_SUBMISSION_CAPABILITY, jmap_identity_changes_handler },
	{ "Identity/set", JMAP_SUBMISSION_CAPABILITY, jmap_identity_set_handler },
	{ "VacationResponse/get", JMAP_VACATION_CAPABILITY, jmap_vacation_get_handler },
	{ "VacationResponse/set", JMAP_VACATION_CAPABILITY, jmap_vacation_set_handler },
	{ "EmailSubmission/get", JMAP_SUBMISSION_CAPABILITY, jmap_submission_get_handler },
	{ "EmailSubmission/changes", JMAP_SUBMISSION_CAPABILITY, jmap_submission_changes_handler },
	{ "EmailSubmission/query", JMAP_SUBMISSION_CAPABILITY, jmap_submission_query_handler },
	{ "EmailSubmission/queryChanges", JMAP_SUBMISSION_CAPABILITY, jmap_submission_query_changes_handler },
	{ "EmailSubmission/set", JMAP_SUBMISSION_CAPABILITY, jmap_submission_set_handler },
	{ NULL, NULL, NULL }
};

static jmap_method_handler_t
jmap_find_handler(const char *method, const struct json_tree_node *using,
		  const char **required_capability_r)
{
	struct json_tree_node *child;
	const char *cap;
	unsigned int i;

	for (i = 0; jmap_handlers[i].method != NULL; i++) {
		if (strcmp(jmap_handlers[i].method, method) != 0)
			continue;
		*required_capability_r = jmap_handlers[i].capability;
		for (child = json_tree_node_get_child(using); child != NULL;
		     child = json_tree_node_get_next(child)) {
			cap = jmap_json_str(child);
			if (cap != NULL && strcmp(cap,
				jmap_handlers[i].capability) == 0)
				return jmap_handlers[i].handler;
		}
		return NULL;
	}
	*required_capability_r = NULL;
	return NULL;
}

static struct json_tree_node *
jmap_resolve_reference_path(struct json_tree_node *responses,
			    const char *call_id, const char *path)
{
	struct json_tree_node *resp, *node;
	const char *seg, *slash;

	for (resp = json_tree_node_get_child(responses); resp != NULL;
	     resp = json_tree_node_get_next(resp)) {
		const char *id = jmap_json_str(jmap_json_index(resp, 2));
		if (id != NULL && strcmp(id, call_id) == 0)
			break;
	}
	if (resp == NULL)
		return NULL;
	node = resp;
	seg = path;
	while (seg != NULL && *seg != '\0') {
		slash = strchr(seg, '/');
		size_t len = slash == NULL ? strlen(seg) : (size_t)(slash - seg);
		const char *part = t_strndup(seg, len);

		if (*part >= '0' && *part <= '9' &&
		    json_tree_node_is_array(node)) {
			unsigned long idx = strtoul(part, NULL, 10);
			node = jmap_json_index(node, (unsigned int)idx);
		} else if (json_tree_node_is_object(node)) {
			node = json_tree_node_get_member(node, part);
		} else {
			return NULL;
		}
		if (node == NULL)
			return NULL;
		seg = slash == NULL ? NULL : slash + 1;
	}
	return node;
}

/* Append matched values into dest, flattening array results as required by
   RFC 8620 section 3.7 wildcard traversal. */
static bool jmap_pointer_append(const struct json_tree_node *node,
				struct json_tree_node *dest)
{
	const struct json_tree_node *child;

	if (json_tree_node_is_array(node)) {
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_pointer_append(child, dest))
				return FALSE;
		}
		return TRUE;
	}
	return jmap_json_copy_node(dest, NULL, node);
}

static bool jmap_pointer_resolve(const struct json_tree_node *node,
				 const char *const *tokens, unsigned int count,
				 unsigned int idx, struct json_tree_node *dest,
				 bool *wildcard_r)
{
	const char *tok;
	struct json_tree_node *child;

	if (idx == count)
		return jmap_pointer_append(node, dest);
	tok = tokens[idx];
	if (strcmp(tok, "*") == 0 && json_tree_node_is_array(node)) {
		*wildcard_r = TRUE;
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_pointer_resolve(child, tokens, count,
						  idx + 1, dest, wildcard_r))
				return FALSE;
		}
		return TRUE;
	}
	if (tok[0] >= '0' && tok[0] <= '9' &&
	    json_tree_node_is_array(node)) {
		char *end = NULL;
		unsigned long num = strtoul(tok, &end, 10);

		if (end == NULL || *end != '\0' || num > UINT_MAX ||
		    num >= json_tree_node_get_child_count(node))
			return FALSE;
		child = jmap_json_index(node, (unsigned int)num);
		return jmap_pointer_resolve(child, tokens, count, idx + 1, dest,
					    wildcard_r);
	}
	if (json_tree_node_is_object(node)) {
		child = json_tree_node_get_member(node, tok);
		if (child == NULL)
			return FALSE;
		return jmap_pointer_resolve(child, tokens, count, idx + 1, dest,
					    wildcard_r);
	}
	return FALSE;
}

/* RFC 8620 section 3.7: object-form result references:
   "#arg": {"resultOf": callId, "name": method, "path": "/ids"} */
static struct json_tree_node *
jmap_resolve_rfc_reference(struct json_tree_node *responses,
			   const struct json_tree_node *ref,
			   struct json_tree **owned_tree_r)
{
	const char *result_of = jmap_json_str(jmap_json_member(ref, "resultOf"));
	const char *method = jmap_json_str(jmap_json_member(ref, "name"));
	const char *path = jmap_json_str(jmap_json_member(ref, "path"));
	struct json_tree_node *resp, *result_root = NULL;
	struct json_tree *result_tree;
	ARRAY_TYPE(const_string) tokens;
	const char *seg;
	unsigned int count = 0, i;
	bool wildcard = FALSE;

	*owned_tree_r = NULL;
	if (result_of == NULL || method == NULL || path == NULL || path[0] != '/')
		return NULL;
	for (resp = json_tree_node_get_child(responses); resp != NULL;
	     resp = json_tree_node_get_next(resp)) {
		const char *id = jmap_json_str(jmap_json_index(resp, 2));
		if (id != NULL && strcmp(id, result_of) == 0)
			break;
	}
	if (resp == NULL || strcmp(method, "error") == 0 ||
	    strcmp(jmap_json_str(jmap_json_index(resp, 0)), method) != 0)
		return NULL;
	t_array_init(&tokens, 8);
	seg = path + 1;
	for (;;) {
		const char *slash = strchr(seg, '/');
		size_t len = slash == NULL ? strlen(seg) : (size_t)(slash - seg);
		string_t *unescaped = t_str_new(len);
		const char *token;

		for (i = 0; i < len; i++) {
			if (seg[i] == '~' && i + 1 < len) {
				if (seg[++i] == '1')
					str_append_c(unescaped, '/');
				else if (seg[i] == '0')
					str_append_c(unescaped, '~');
				else
					return NULL;
			} else {
				str_append_c(unescaped, seg[i]);
			}
		}
		token = str_c(unescaped);
		array_append(&tokens, &token, 1);
		if (slash == NULL)
			break;
		seg = slash + 1;
	}
	if (!json_tree_create_array(&result_root))
		return NULL;
	count = array_count(&tokens);
	result_tree = json_tree_node_get_tree(result_root);
	if (!jmap_pointer_resolve(jmap_json_index(resp, 1),
				  array_front(&tokens), count, 0,
				  result_root, &wildcard)) {
		json_tree_unref(&result_tree);
		return NULL;
	}
	*owned_tree_r = result_tree;
	if (!wildcard) {
		struct json_tree_node *child =
			json_tree_node_get_child(result_root);
		if (child != NULL && json_tree_node_get_next(child) == NULL)
			return child;
	}
	return result_root;
}

static const char *jmap_resolve_creation_id(
	struct json_tree_node *created_ids, const char *client_id)
{
	struct json_tree_node *created = jmap_json_member(created_ids,
							  client_id);
	const char *id = jmap_json_str(created);

	if (id == NULL && created != NULL)
		id = jmap_json_str(jmap_json_member(created, "id"));
	return id;
}

static bool jmap_resolve_node(const struct json_tree_node *src,
			      struct json_tree_node *dest, const char *name,
			      struct json_tree_node *responses,
			      struct json_tree_node *created_ids,
			      const char **error_r)
{
	struct json_tree_node *child;
	const char *str, *slash;

	switch (json_tree_node_get_type(src)) {
	case JSON_TYPE_OBJECT:
		dest = json_tree_node_add_object(dest, name);
		if (dest == NULL)
			return FALSE;
		for (child = json_tree_node_get_child(src); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *cname = json_tree_node_get_name(child);
			const char *dest_name = cname;

			if (cname != NULL && cname[0] == '#' &&
			    strchr(cname + 1, '/') == NULL) {
				const char *resolved =
					jmap_resolve_creation_id(created_ids,
						cname + 1);
				if (resolved != NULL)
					dest_name = resolved;
			}
			if (!jmap_resolve_node(child, dest, dest_name, responses,
				created_ids, error_r))
				return FALSE;
		}
		return TRUE;
	case JSON_TYPE_ARRAY:
		dest = json_tree_node_add_array(dest, name);
		if (dest == NULL)
			return FALSE;
		for (child = json_tree_node_get_child(src); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_resolve_node(child, dest, NULL, responses,
				created_ids, error_r))
				return FALSE;
		}
		return TRUE;
	case JSON_TYPE_STRING:
		str = json_tree_node_get_str(src);
		if (str != NULL && str[0] == '#') {
			struct json_tree_node *found;

			slash = strchr(str + 1, '/');
			if (slash == NULL) {
				/* RFC 8620 section 3.7 short-form creation id */
				const char *id = jmap_resolve_creation_id(
					created_ids, str + 1);

				if (id == NULL) {
					*error_r = "invalid result reference";
					return FALSE;
				}
				(void)json_tree_node_add_string(dest, name, id);
				return TRUE;
			}
			found = jmap_resolve_reference_path(responses,
				t_strndup(str + 1,
					(size_t)(slash - str - 1)),
				slash + 1);
			if (found == NULL) {
				*error_r = "invalid result reference";
				return FALSE;
			}
			return jmap_json_copy_node(dest, name, found);
		}
		return jmap_json_copy_node(dest, name, src);
	default:
		return jmap_json_copy_node(dest, name, src);
	}
}

unsigned int jmap_core_handle_request(const struct jmap_dispatch_ctx *ctx,
				      const char *body, size_t body_len,
				      const char *const *capabilities,
				      struct json_tree **response_r)
{
	struct jmap_request req;
	struct json_tree *out = NULL;
	struct json_tree_node *root, *responses, *created_ids, *resp, *args;
	enum jmap_error_kind kind = JMAP_ERROR_INVALID_REQUEST;
	const char *detail = NULL;
	unsigned int i;

	*response_r = NULL;
	if (!jmap_request_parse(body, body_len,
				ctx->settings->jmap_max_calls_per_request,
				capabilities, &req, &kind, &detail)) {
		*response_r = jmap_error_object(kind, detail,
						jmap_error_status(kind));
		return jmap_error_status(kind);
	}
	if (!json_tree_create_object(&root)) {
		jmap_request_free(&req);
		return 500;
	}
	out = json_tree_node_get_tree(root);
	responses = json_tree_node_add_array(root, "methodResponses");
	created_ids = json_tree_node_add_object(root, "createdIds");
	if (ctx->identity != NULL && ctx->identity->username != NULL &&
	    ctx->settings->jmap_url_prefix != NULL) {
		(void)json_tree_node_add_string(root, "sessionState",
			jmap_session_state(ctx->settings,
					   ctx->identity->username));
	}
	if (req.created_ids != NULL) {
		struct json_tree_node *child;
		for (child = json_tree_node_get_child(req.created_ids);
		     child != NULL; child = json_tree_node_get_next(child)) {
			(void)json_tree_node_add_string(created_ids,
				json_tree_node_get_name(child),
				json_tree_node_get_str(child));
		}
	}

	for (i = 0; i < req.call_count; i++) {
		const struct jmap_method_call *call = &req.calls[i];
		const char *required_cap = NULL;
		jmap_method_handler_t handler;
		const char *resolve_error = NULL;
		bool ids_from_ref = FALSE;
		struct json_tree_node *resolved_root;
		struct json_tree *resolved_tree;

		handler = jmap_find_handler(call->method, req.using,
					    &required_cap);
		if (handler == NULL) {
			bool empty_using =
				json_tree_node_get_child_count(req.using) == 0;
			jmap_method_error_response(responses,
				required_cap == NULL || empty_using ?
					JMAP_ERROR_UNKNOWN_METHOD :
					JMAP_ERROR_UNKNOWN_CAPABILITY,
				required_cap == NULL ? "Unknown method" :
					"Method requires an undeclared capability",
				call->call_id);
			continue;
		}
		if (!json_tree_create_object(&resolved_root)) {
			json_tree_unref(&out);
			jmap_request_free(&req);
			return 500;
		}
		resolved_tree = json_tree_node_get_tree(resolved_root);
		{
			struct json_tree_node *child;
			bool ok = TRUE, duplicate_arg = FALSE;
			for (child = json_tree_node_get_child(call->args);
			     child != NULL;
			     child = json_tree_node_get_next(child)) {
				const char *cname = json_tree_node_get_name(child);
				if (cname != NULL && cname[0] == '#' &&
				    jmap_json_member(call->args, cname + 1) != NULL) {
					duplicate_arg = TRUE;
					resolve_error =
						"both literal and referenced argument";
					break;
				}
			}
			for (child = json_tree_node_get_child(call->args);
			     ok && child != NULL;
			     child = json_tree_node_get_next(child)) {
				const char *cname = json_tree_node_get_name(child);
				if (cname != NULL && cname[0] == '#') {
					struct json_tree *owned = NULL;
					struct json_tree_node *found;

					if (!json_tree_node_is_object(child)) {
						ok = FALSE;
						resolve_error =
							"invalid result reference";
						break;
					}
					found = jmap_resolve_rfc_reference(responses,
						child, &owned);
					if (found == NULL ||
					    !jmap_json_copy_node(resolved_root,
								 cname + 1, found)) {
						ok = FALSE;
						resolve_error =
							"invalid result reference";
					}
					if (strcmp(cname, "#ids") == 0)
						ids_from_ref = TRUE;
					if (owned != NULL)
						json_tree_unref(&owned);
				} else if (!jmap_resolve_node(child, resolved_root,
					cname, responses, created_ids,
					&resolve_error)) {
					ok = FALSE;
				}
			}
			if (!ok) {
				json_tree_unref(&resolved_tree);
				jmap_method_error_response(responses,
					duplicate_arg ? JMAP_ERROR_INVALID_ARGUMENTS :
					JMAP_ERROR_INVALID_RESULT_REFERENCE,
					resolve_error, call->call_id);
				continue;
			}
		}
		if (strcmp(call->method, "Core/echo") != 0) {
			const struct json_tree_node *account =
				jmap_json_member(resolved_root, "accountId");
			const char *account_id = jmap_json_str(account);

			if (account == NULL || account_id == NULL) {
				json_tree_unref(&resolved_tree);
				jmap_method_error_response(responses,
					JMAP_ERROR_INVALID_ARGUMENTS,
					"accountId is required", call->call_id);
				continue;
			}
			if (strcmp(account_id, ctx->account_id) != 0) {
				json_tree_unref(&resolved_tree);
				jmap_method_error_response(responses,
					JMAP_ERROR_ACCOUNT_NOT_FOUND,
					"Account not found", call->call_id);
				continue;
			}
			/* RFC 8620 section 5.1: /get ids must be null or Id[]. */
			if (strstr(call->method, "/get") != NULL) {
				const struct json_tree_node *ids =
					jmap_json_member(resolved_root, "ids");
				if (ids != NULL && !json_tree_node_is_null(ids)) {
					struct json_tree_node *child;
					bool valid = json_tree_node_is_array(ids);
					if (valid) {
						for (child = json_tree_node_get_child(ids);
						     child != NULL;
						     child = json_tree_node_get_next(child)) {
							if (jmap_json_str(child) == NULL) {
								valid = FALSE;
								break;
							}
						}
					}
					if (!valid) {
						json_tree_unref(&resolved_tree);
						jmap_method_error_response(responses,
							ids_from_ref ?
							JMAP_ERROR_INVALID_RESULT_REFERENCE :
							JMAP_ERROR_INVALID_ARGUMENTS,
							"ids must be an array of Id",
							call->call_id);
						continue;
					}
				}
			}
		}
		if (!json_tree_create_object(&args)) {
			json_tree_unref(&resolved_tree);
			json_tree_unref(&out);
			jmap_request_free(&req);
			return 500;
		}
		{
			struct json_tree *call_tree = json_tree_node_get_tree(args);
			bool is_error;

			jmap_method_error_reset();
			handler(ctx, resolved_root, args, out, created_ids,
				responses, call->call_id);
			is_error = jmap_method_error_occurred();
			json_tree_unref(&resolved_tree);
			if (!is_error && strcmp(call->method, "Core/echo") != 0 &&
			    jmap_json_member(args, "accountId") == NULL) {
				(void)json_tree_node_add_string(args,
					"accountId", ctx->account_id);
			}
			resp = json_tree_node_add_array(responses, NULL);
			(void)json_tree_node_add_string(resp, NULL,
				is_error ? "error" : call->method);
			{
				struct json_tree_node *resp_args =
					json_tree_node_add_object(resp, NULL);
				struct json_tree_node *child;
				for (child = json_tree_node_get_child(args);
				     child != NULL;
				     child = json_tree_node_get_next(child)) {
					(void)jmap_json_copy_node(resp_args,
						json_tree_node_get_name(child), child);
				}
			}
			(void)json_tree_node_add_string(resp, NULL, call->call_id);
			(void)json_tree_node_add_object(resp, NULL);
			json_tree_unref(&call_tree);
		}
	}

	jmap_request_free(&req);
	*response_r = out;
	return 200;
}

