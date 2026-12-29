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

static const struct jmap_method_handler jmap_handlers[] = {
	{ "Core/echo", JMAP_CORE_CAPABILITY, jmap_echo_handler },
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
	{ "SearchSnippet/get", JMAP_MAIL_CAPABILITY, jmap_search_snippet_get_handler },
	{ "Identity/get", JMAP_SUBMISSION_CAPABILITY, jmap_identity_get_handler },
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

static bool jmap_resolve_node(const struct json_tree_node *src,
			      struct json_tree_node *dest, const char *name,
			      struct json_tree_node *responses,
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
			if (!jmap_resolve_node(child, dest,
				json_tree_node_get_name(child), responses,
				error_r))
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
				error_r))
				return FALSE;
		}
		return TRUE;
	case JSON_TYPE_STRING:
		str = json_tree_node_get_str(src);
		if (str != NULL && str[0] == '#') {
			const char *call_id, *path;
			struct json_tree_node *found;

			slash = strchr(str + 1, '/');
			if (slash == NULL) {
				*error_r = "invalid result reference: missing path";
				return FALSE;
			}
			call_id = t_strndup(str + 1, (size_t)(slash - str - 1));
			path = slash + 1;
			found = jmap_resolve_reference_path(responses, call_id,
							    path);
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
		struct json_tree_node *resolved_root;
		struct json_tree *resolved_tree;

		handler = jmap_find_handler(call->method, req.using,
					    &required_cap);
		if (handler == NULL) {
			jmap_method_error_response(responses,
				required_cap == NULL ? JMAP_ERROR_UNKNOWN_METHOD :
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
			bool ok = TRUE;
			for (child = json_tree_node_get_child(call->args);
			     child != NULL;
			     child = json_tree_node_get_next(child)) {
				if (!jmap_resolve_node(child, resolved_root,
					json_tree_node_get_name(child), responses,
					&resolve_error)) {
					ok = FALSE;
					break;
				}
			}
			if (!ok) {
				json_tree_unref(&resolved_tree);
				jmap_method_error_response(responses,
					JMAP_ERROR_INVALID_REQUEST,
					resolve_error, call->call_id);
				continue;
			}
		}
		resp = json_tree_node_add_array(responses, NULL);
		if (!json_tree_node_add_string(resp, NULL, call->method)) {
			json_tree_unref(&resolved_tree);
			json_tree_unref(&out);
			jmap_request_free(&req);
			return 500;
		}
		args = json_tree_node_add_object(resp, NULL);
		{
			struct json_tree_node *child;
			for (child = json_tree_node_get_child(resolved_root);
			     child != NULL;
			     child = json_tree_node_get_next(child)) {
				(void)jmap_json_copy_node(args,
					json_tree_node_get_name(child), child);
			}
		}
		(void)json_tree_node_add_string(resp, NULL, call->call_id);
		{
			struct json_tree_node *call_created =
				json_tree_node_add_object(resp, NULL);
			handler(ctx, resolved_root, args, out, call_created,
				responses, call->call_id);
			json_tree_unref(&resolved_tree);
			{
				struct json_tree_node *child;
				for (child = json_tree_node_get_child(call_created);
				     child != NULL;
				     child = json_tree_node_get_next(child)) {
					(void)json_tree_node_add_string(created_ids,
						json_tree_node_get_name(child),
						json_tree_node_get_str(child));
				}
			}
		}
	}

	jmap_request_free(&req);
	*response_r = out;
	return 200;
}

