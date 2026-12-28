/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-worker.h"

#include <stdio.h>

void jmap_worker_handle(struct jmap_request_context *ctx)
{
	/* R02: authenticated identity and storage context are established, but
	   no protocol endpoints are exposed yet (R03-R09). */
	jmap_http_write_problem(ctx->output, 501,
		"urn:ietf:params:jmap:error:notImplemented",
		"Not Implemented",
		"JMAP protocol endpoints are assigned to roadmap R03-R09",
		NULL);
}

void jmap_audit(const struct jmap_settings *settings, const char *request_id,
		const char *method, const char *route, const char *outcome,
		unsigned int status, unsigned long duration_msecs)
{
	if (!settings->jmap_audit_log)
		return;
	/* route is a static category chosen by the server; untrusted URL
	   components, request headers and message bodies are never logged. */
	i_info("jmap audit request_id=%s method=%s route=%s outcome=%s "
	       "status=%u duration_msecs=%lu",
	       request_id == NULL ? "-" : request_id,
	       method == NULL ? "-" : method,
	       route == NULL ? "unknown" : route,
	       outcome == NULL ? "-" : outcome,
	       status, duration_msecs);
}
