/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_JSON_H
#define JMAP_JSON_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "json-tree.h"

#define JMAP_JSON_MAX_DEPTH 16U
#define JMAP_JSON_MAX_STRING 32768U
#define JMAP_JSON_MAX_NAME 1024U
#define JMAP_JSON_MAX_ITEMS 1024U

bool jmap_json_parse(const char *data, size_t size,
		     struct json_tree **tree_r, const char **error_r);
const char *jmap_json_to_text(const struct json_tree *tree);

struct json_tree_node *jmap_json_member(const struct json_tree_node *obj,
					const char *name);
struct json_tree_node *jmap_json_index(const struct json_tree_node *arr,
				       unsigned int index);
const char *jmap_json_str(const struct json_tree_node *node);
bool jmap_json_intmax(const struct json_tree_node *node, intmax_t *val_r);

bool jmap_json_copy_node(struct json_tree_node *parent, const char *name,
			 const struct json_tree_node *src);

#endif
