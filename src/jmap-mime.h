/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_MIME_H
#define JMAP_MIME_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "array.h"
#include "json-tree.h"

struct mail;

#define JMAP_MIME_MAX_MESSAGE_SIZE (4U * 1024U * 1024U)

struct jmap_mime_part {
	const char *part_id;
	const char *type;
	const char *name;
	const char *disposition;
	const char *cid;
	const char *language;
	const char *location;
	const char *charset;
	const char *blob_id;
	const char *value;
	uoff_t size;
	bool is_text;
	bool is_encoding_problem;
	bool is_truncated;
	struct jmap_mime_part *next;
	struct jmap_mime_part *children;
};

int jmap_mime_parse(struct mail *mail, pool_t pool, const char *blob_id,
		    unsigned int max_body_value_bytes,
		    struct jmap_mime_part **root_r, const char **error_r,
		    const char **raw_r, size_t *raw_size_r);

int jmap_mime_parse_raw(pool_t pool, const char *data, size_t size,
			const char *blob_id, unsigned int max_body_value_bytes,
			struct jmap_mime_part **root_r);

void jmap_mime_serialize_part(struct json_tree_node *parent, const char *name,
	const struct jmap_mime_part *part,
	const struct json_tree_node *body_properties);

bool jmap_mime_part_is_attachment(const struct jmap_mime_part *part);

enum jmap_mime_collect_kind {
	JMAP_MIME_TEXT = 0,
	JMAP_MIME_HTML,
	JMAP_MIME_ATTACHMENTS,
	JMAP_MIME_ALL_TEXT
};

void jmap_mime_collect(const struct jmap_mime_part *part,
		      enum jmap_mime_collect_kind kind,
		      ARRAY_TYPE(const_string) *part_ids_r);

const struct jmap_mime_part *
jmap_mime_find(const struct jmap_mime_part *part, const char *part_id);

const char *jmap_mime_header_value(const char *data, size_t size,
				   const char *name);

#endif
