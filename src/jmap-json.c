/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "json-tree-io.h"
#include "jmap-json.h"

#include <string.h>

static bool jmap_json_check_node(const struct json_tree_node *node,
				 unsigned int depth, const char **error_r)
{
	const struct json_node *jnode;
	struct json_tree_node *child;
	unsigned int count = 0;
	size_t size;
	const char *name;

	if (depth > JMAP_JSON_MAX_DEPTH) {
		*error_r = "JSON nesting exceeds limit";
		return FALSE;
	}
	name = json_tree_node_get_name(node);
	if (name != NULL && strlen(name) > JMAP_JSON_MAX_NAME) {
		*error_r = "JSON member name exceeds limit";
		return FALSE;
	}
	jnode = json_tree_node_get(node);
	switch (json_tree_node_get_type(node)) {
	case JSON_TYPE_STRING:
		(void)json_node_get_data(jnode, &size);
		if (size > JMAP_JSON_MAX_STRING) {
			*error_r = "JSON string exceeds limit";
			return FALSE;
		}
		break;
	case JSON_TYPE_OBJECT:
	case JSON_TYPE_ARRAY:
		for (child = json_tree_node_get_child(node); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (++count > JMAP_JSON_MAX_ITEMS) {
				*error_r = "JSON item count exceeds limit";
				return FALSE;
			}
			if (!jmap_json_check_node(child, depth + 1, error_r))
				return FALSE;
		}
		break;
	default:
		break;
	}
	return TRUE;
}

bool jmap_json_parse(const char *data, size_t size,
		     struct json_tree **tree_r, const char **error_r)
{
	struct json_tree *tree = NULL;
	const char *parse_error = NULL, *ignored = NULL;

	*tree_r = NULL;
	if (error_r == NULL)
		error_r = &ignored;
	if (data == NULL || size == 0) {
		*error_r = "empty JSON input";
		return FALSE;
	}
	if (size > JMAP_JSON_MAX_STRING * 8) {
		*error_r = "JSON document exceeds limit";
		return FALSE;
	}
	if (json_tree_read_data(data, size, JSON_PARSER_FLAG_STRICT,
				&tree, &parse_error) < 0 || tree == NULL) {
		*error_r = parse_error == NULL ? "invalid JSON" : parse_error;
		return FALSE;
	}
	if (!jmap_json_check_node(json_tree_get_root(tree), 0, error_r)) {
		json_tree_unref(&tree);
		return FALSE;
	}
	*tree_r = tree;
	return TRUE;
}

const char *jmap_json_to_text(const struct json_tree *tree)
{
	return json_tree_to_text_line(tree);
}

struct json_tree_node *jmap_json_member(const struct json_tree_node *obj,
					const char *name)
{
	if (obj == NULL || !json_tree_node_is_object(obj))
		return NULL;
	return json_tree_node_get_member(obj, name);
}

struct json_tree_node *jmap_json_index(const struct json_tree_node *arr,
				       unsigned int index)
{
	struct json_tree_node *child;
	unsigned int i = 0;

	if (arr == NULL || !json_tree_node_is_array(arr))
		return NULL;
	for (child = json_tree_node_get_child(arr); child != NULL;
	     child = json_tree_node_get_next(child)) {
		if (i++ == index)
			return child;
	}
	return NULL;
}

const char *jmap_json_str(const struct json_tree_node *node)
{
	if (node == NULL || !json_tree_node_is_string(node))
		return NULL;
	return json_tree_node_get_str(node);
}

bool jmap_json_intmax(const struct json_tree_node *node, intmax_t *val_r)
{
	const char *str;

	if (node == NULL || !json_tree_node_is_number(node))
		return FALSE;
	if (json_tree_node_get_intmax(node, val_r) == 0)
		return TRUE;
	str = json_node_as_str(json_tree_node_get(node));
	if (str == NULL || str[0] == '\0')
		return FALSE;
	*val_r = strtoimax(str, NULL, 10);
	return TRUE;
}

bool jmap_json_copy_node(struct json_tree_node *parent, const char *name,
			 const struct json_tree_node *src)
{
	struct json_tree_node *child, *dest;
	enum json_type type;
	const char *str;

	if (src == NULL)
		return FALSE;
	type = json_tree_node_get_type(src);
	switch (type) {
	case JSON_TYPE_OBJECT:
		dest = json_tree_node_add_object(parent, name);
		for (child = json_tree_node_get_child(src); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_json_copy_node(dest,
				json_tree_node_get_name(child), child))
				return FALSE;
		}
		return TRUE;
	case JSON_TYPE_ARRAY:
		dest = json_tree_node_add_array(parent, name);
		for (child = json_tree_node_get_child(src); child != NULL;
		     child = json_tree_node_get_next(child)) {
			if (!jmap_json_copy_node(dest, NULL, child))
				return FALSE;
		}
		return TRUE;
	case JSON_TYPE_STRING:
		str = json_tree_node_get_str(src);
		return json_tree_node_add_string(parent, name,
						 str == NULL ? "" : str) != NULL;
	case JSON_TYPE_NUMBER:
		str = json_node_as_str(json_tree_node_get(src));
		return json_tree_node_add_number_str(parent, name, str) != NULL;
	case JSON_TYPE_TRUE:
		return json_tree_node_add_true(parent, name) != NULL;
	case JSON_TYPE_FALSE:
		return json_tree_node_add_false(parent, name) != NULL;
	case JSON_TYPE_NULL:
		return json_tree_node_add_null(parent, name) != NULL;
	default:
		return FALSE;
	}
}
