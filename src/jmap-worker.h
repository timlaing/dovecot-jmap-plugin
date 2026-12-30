/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_WORKER_H
#define JMAP_WORKER_H

#include <lib.h>
#include "jmap-auth.h"
#include "jmap-http.h"
#include "jmap-settings.h"

struct mail_user;

/* Called in the forked, privilege-dropped storage process for each
   authenticated request. Implemented by the protocol dispatch layer. */
struct jmap_request_context {
	const struct jmap_settings *settings;
	const struct jmap_http_request *req;
	const struct jmap_identity *identity;
	struct mail_user *mail_user;
	struct ostream *output;
	const char *request_id;
	const char *state_dir;
	const char *cors_origin;
};

void jmap_worker_handle(struct jmap_request_context *ctx);

/* Structured, JSON-safe audit log. Never log credentials or mail content. */
void jmap_audit(const struct jmap_settings *settings, const char *request_id,
		const char *method, const char *route, const char *outcome,
		unsigned int status, unsigned long duration_msecs);

#endif
