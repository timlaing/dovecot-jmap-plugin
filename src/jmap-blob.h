/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_BLOB_H
#define JMAP_BLOB_H

#include <lib.h>
#include <stdbool.h>

#include "jmap-worker.h"

bool jmap_blob_id_is_valid(const char *id);
char *jmap_blob_read_upload(const char *state_dir, const char *account_id,
			    const char *blob_id, size_t *size_r);
int jmap_blob_read_message(struct mail_user *user, const char *blob_id,
			   const char **data_r, size_t *size_r);
int jmap_blob_read_email(struct mail_user *user, const char *vname,
			 uint32_t uid, const char **data_r, size_t *size_r);
void jmap_download_handle(struct jmap_request_context *ctx,
			  const char *path, const char *query);
void jmap_upload_handle(struct jmap_request_context *ctx, const char *path);

#endif
