/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_EMAIL_H
#define JMAP_EMAIL_H

#include <lib.h>
#include <stdbool.h>
#include <stddef.h>

#include "array.h"
#include "json-tree.h"
#include "jmap-mime.h"

struct mail_user;
struct jmap_dispatch_ctx;

#define JMAP_EMAIL_MAX_HEADERS 64U
#define JMAP_EMAIL_MAX_HEADER_VALUE 8192U
#define JMAP_EMAIL_MAX_BODY_VALUE 8192U
#define JMAP_EMAIL_MAX_BODY_PARTS 64U

struct jmap_email_record {
	const char *id;
	const char *blob_id;
	const char *thread_id;
	const char *subject;
	const char *from;
	const char *to;
	const char *cc;
	const char *bcc;
	const char *date;
	const char *message_id;
	const char *in_reply_to;
	const char *references;
	time_t received_at;
	time_t sent_at;
	uoff_t size;
	struct jmap_mime_part *mime_root;
	bool has_attachment;
	bool body_truncated;
	unsigned int part_count;
	const char *body_value;
	ARRAY_TYPE(const_string) mailbox_ids;
	ARRAY_TYPE(const_string) keywords;
	ARRAY_TYPE(const_string) header_names;
	ARRAY_TYPE(const_string) header_values;
};

ARRAY_DEFINE_TYPE(jmap_email_record, struct jmap_email_record);

const char *jmap_email_id_from_raw(const char *data, size_t size);
const char *jmap_email_blob_id_from_raw(const char *data, size_t size);
const char *jmap_email_thread_id(const char *source);
bool jmap_email_raw_is_rfc5322(const char *data, size_t size);
struct json_tree *jmap_email_serialize(const struct jmap_email_record *rec);
struct json_tree *
jmap_email_serialize_filtered(const struct jmap_email_record *rec,
			      const struct json_tree_node *properties,
			      const struct json_tree_node *body_properties,
			      bool fetch_all_body_values,
			      bool fetch_text_body_values,
			      bool fetch_html_body_values,
			      unsigned int max_body_value_bytes);

int jmap_email_list(struct mail_user *user, pool_t pool,
		    ARRAY_TYPE(jmap_email_record) *records_r,
		    const char **error_r);

void jmap_email_state_entries(pool_t pool,
	const ARRAY_TYPE(jmap_email_record) *records,
	ARRAY_TYPE(const_string) *entries_r);

void jmap_email_get_handler(const struct jmap_dispatch_ctx *ctx,
			    const struct json_tree_node *args,
			    struct json_tree_node *response_args,
			    struct json_tree *tree,
			    struct json_tree_node *created_ids,
			    struct json_tree_node *method_responses,
			    const char *call_id);

#endif
