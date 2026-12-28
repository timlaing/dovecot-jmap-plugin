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
void jmap_download_handle(struct jmap_request_context *ctx,
			  const char *path, const char *query);
void jmap_upload_handle(struct jmap_request_context *ctx, const char *path);

#endif
