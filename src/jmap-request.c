/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "jmap-request.h"

#include <string.h>

bool jmap_id_is_valid(const char *id, size_t max_len)
{
	size_t i, len;

	if (id == NULL || id[0] == '\0')
		return FALSE;
	len = strlen(id);
	if (len > max_len)
		return FALSE;
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)id[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		      (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return FALSE;
	}
	return TRUE;
}

static bool jmap_method_is_valid(const char *method)
{
	const char *slash = strchr(method, '/');
	const char *part;
	bool valid;

	if (slash == NULL || slash == method || slash[1] == '\0' ||
	    strchr(slash + 1, '/') != NULL)
		return FALSE;
	part = t_strndup(method, (size_t)(slash - method));
	valid = jmap_id_is_valid(part, 64) &&
		jmap_id_is_valid(slash + 1, 64);
	return valid;
}

static bool jmap_capability_supported(const char *cap,
				      const char *const *supported)
{
	unsigned int i;

	if (supported == NULL)
		return FALSE;
	for (i = 0; supported[i] != NULL; i++) {
		if (strcmp(supported[i], cap) == 0)
			return TRUE;
	}
	return FALSE;
}

bool jmap_request_parse(const char *data, size_t size,
			unsigned int max_calls,
			const char *const *supported_capabilities,
			struct jmap_request *req_r,
			enum jmap_error_kind *kind_r, const char **detail_r)
{
	struct json_tree *tree = NULL;
	struct json_tree_node *root, *using, *calls, *created_ids, *child, *item;
	const char *error = NULL, *cap, *method, *call_id;
	ARRAY_TYPE(const_string) call_ids;
	const char *const *ids;
	unsigned int i, count, id_count;

	memset(req_r, 0, sizeof(*req_r));
	if (!jmap_json_parse(data, size, &tree, &error)) {
		*kind_r = JMAP_ERROR_INVALID_REQUEST;
		*detail_r = t_strdup_printf("Malformed JSON: %s", error);
		return FALSE;
	}
	root = json_tree_get_root(tree);
	if (!json_tree_node_is_object(root)) {
		*kind_r = JMAP_ERROR_INVALID_REQUEST;
		*detail_r = "Request envelope must be a JSON object";
		goto fail;
	}
	using = jmap_json_member(root, "using");
	if (using == NULL || !json_tree_node_is_array(using) ||
	    json_tree_node_get_child_count(using) == 0) {
		*kind_r = JMAP_ERROR_INVALID_REQUEST;
		*detail_r = "using must be a non-empty array of capabilities";
		goto fail;
	}
	for (child = json_tree_node_get_child(using); child != NULL;
	     child = json_tree_node_get_next(child)) {
		cap = jmap_json_str(child);
		if (cap == NULL) {
			*kind_r = JMAP_ERROR_INVALID_REQUEST;
			*detail_r = "using entries must be strings";
			goto fail;
		}
		if (!jmap_capability_supported(cap, supported_capabilities)) {
			*kind_r = JMAP_ERROR_UNKNOWN_CAPABILITY;
			*detail_r = t_strdup_printf("Unsupported capability: %s", cap);
			goto fail;
		}
	}
	calls = jmap_json_member(root, "methodCalls");
	if (calls == NULL || !json_tree_node_is_array(calls) ||
	    json_tree_node_get_child_count(calls) == 0) {
		*kind_r = JMAP_ERROR_INVALID_REQUEST;
		*detail_r = "methodCalls must be a non-empty array";
		goto fail;
	}
	count = json_tree_node_get_child_count(calls);
	if (count > max_calls) {
		*kind_r = JMAP_ERROR_LIMIT;
		*detail_r = t_strdup_printf("Too many method calls (%u > %u)",
					    count, max_calls);
		goto fail;
	}
	t_array_init(&call_ids, count);
	req_r->calls = t_new(struct jmap_method_call, count);
	for (i = 0; i < count; i++) {
		item = jmap_json_index(calls, i);
		if (!json_tree_node_is_array(item) ||
		    json_tree_node_get_child_count(item) != 3) {
			*kind_r = JMAP_ERROR_INVALID_REQUEST;
			*detail_r = "Each methodCall must be a 3-element array";
			goto fail;
		}
		method = jmap_json_str(jmap_json_index(item, 0));
		call_id = jmap_json_str(jmap_json_index(item, 2));
		if (method == NULL || !jmap_method_is_valid(method) ||
		    call_id == NULL ||
		    !jmap_id_is_valid(call_id, JMAP_MAX_CALL_ID_LEN)) {
			*kind_r = JMAP_ERROR_INVALID_REQUEST;
			*detail_r = "Invalid method name or callId";
			goto fail;
		}
		ids = array_get(&call_ids, &id_count);
		for (unsigned int j = 0; j < id_count; j++) {
			if (strcmp(ids[j], call_id) == 0) {
				*kind_r = JMAP_ERROR_INVALID_REQUEST;
				*detail_r = "Duplicate callId";
				goto fail;
			}
		}
		array_append(&call_ids, &call_id, 1);
		req_r->calls[i].method = method;
		req_r->calls[i].args = jmap_json_index(item, 1);
		req_r->calls[i].call_id = call_id;
		if (!json_tree_node_is_object(req_r->calls[i].args)) {
			*kind_r = JMAP_ERROR_INVALID_REQUEST;
			*detail_r = "methodCall arguments must be an object";
			goto fail;
		}
		req_r->call_count++;
	}
	created_ids = jmap_json_member(root, "createdIds");
	if (created_ids != NULL) {
		if (!json_tree_node_is_object(created_ids)) {
			*kind_r = JMAP_ERROR_INVALID_REQUEST;
			*detail_r = "createdIds must be an object";
			goto fail;
		}
		for (child = json_tree_node_get_child(created_ids); child != NULL;
		     child = json_tree_node_get_next(child)) {
			const char *name = json_tree_node_get_name(child);
			const char *val = jmap_json_str(child);
			if (!jmap_id_is_valid(name, JMAP_MAX_CREATION_ID_LEN) ||
			    val == NULL ||
			    !jmap_id_is_valid(val, JMAP_MAX_CREATION_ID_LEN)) {
				*kind_r = JMAP_ERROR_INVALID_REQUEST;
				*detail_r = "Invalid createdIds entry";
				goto fail;
			}
		}
	}
	req_r->tree = tree;
	req_r->using = using;
	req_r->created_ids = created_ids;
	return TRUE;

fail:
	json_tree_unref(&tree);
	return FALSE;
}

void jmap_request_free(struct jmap_request *req)
{
	if (req->tree != NULL)
		json_tree_unref(&req->tree);
	memset(req, 0, sizeof(*req));
}
