/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-blob.h"
#include "jmap-dispatch.h"
#include "jmap-errors.h"
#include "jmap-http.h"
#include "jmap-json.h"
#include "jmap-request.h"
#include "jmap-session.h"
#include "jmap-worker.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

static bool jmap_content_type_is_json(const char *value)
{
	size_t len = strlen("application/json");

	if (value == NULL || strncasecmp(value, "application/json", len) != 0)
		return FALSE;
	value += len;
	while (*value == ' ' || *value == '\t')
		value++;
	return *value == '\0' || *value == ';';
}

static const char *jmap_route_path(const char *target)
{
	const char *query = strchr(target, '?');

	return query == NULL ? target : t_strndup(target, (size_t)(query - target));
}

static void jmap_route_audit(struct jmap_request_context *ctx,
			     unsigned int status, const char *route)
{
	jmap_audit(ctx->settings, ctx->request_id, ctx->req->method,
		   route, status < 400 ? "ok" : "error", status, 0);
}

static void jmap_send_json(struct jmap_request_context *ctx,
			   unsigned int status, const char *reason,
			   struct json_tree *tree)
{
	const char *text = jmap_json_to_text(tree);

	jmap_http_write_response(ctx->output, status, reason,
		"application/json; charset=utf-8", text, strlen(text), NULL,
		ctx->cors_origin);
}

static void jmap_handle_eventsource(struct jmap_request_context *ctx,
				    const char *path)
{
	const char *prefix = ctx->settings->jmap_url_prefix;
	const char *expected = t_strconcat(prefix, "eventsource/",
		jmap_account_id(ctx->identity->username), NULL);
	const char *state = jmap_session_state(ctx->settings,
					       ctx->identity->username);
	string_t *body = t_str_new(256);
	string_t *headers = t_str_new(128);

	if (strcmp(path, expected) != 0) {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"Unknown event stream account", NULL, ctx->cors_origin);
		return;
	}
	str_append(headers, "Cache-Control: no-cache\r\n");
	str_append(headers, "X-Accel-Buffering: no\r\n");
	str_printfa(body, "retry: 30000\r\nevent: state\r\ndata: {\"state\":\"%s\"}\r\n\r\n",
		    state);
	jmap_http_write_response(ctx->output, 200, "OK",
		"text/event-stream; charset=utf-8", str_c(body), str_len(body),
		str_c(headers), ctx->cors_origin);
	jmap_route_audit(ctx, 200, "eventsource");
}

void jmap_worker_handle(struct jmap_request_context *ctx)
{
	const char *path = jmap_route_path(ctx->req->target);
	const char *prefix = ctx->settings->jmap_url_prefix;
	const char *well_known = JMAP_WELL_KNOWN_PATH;
	const char *session_path = t_strconcat(prefix, "session", NULL);
	const char *eventsource_prefix = t_strconcat(prefix, "eventsource/", NULL);
	const char *download_prefix = t_strconcat(prefix, "download/", NULL);
	const char *upload_prefix = t_strconcat(prefix, "upload/", NULL);
	const char *query = strchr(ctx->req->target, '?');

	if (strcmp(ctx->req->method, "GET") == 0 &&
	    strncmp(path, download_prefix, strlen(download_prefix)) == 0) {
		jmap_download_handle(ctx, path,
			query == NULL ? NULL : query + 1);
	} else if (strcmp(ctx->req->method, "POST") == 0 &&
		   strncmp(path, upload_prefix, strlen(upload_prefix)) == 0) {
		jmap_upload_handle(ctx, path);
	} else if (strcmp(ctx->req->method, "GET") == 0 &&
	    strcmp(path, well_known) == 0) {
		string_t *headers = t_str_new(128);
		str_printfa(headers, "Location: %s\r\n", session_path);
		jmap_http_write_response(ctx->output, 302, "Found",
			"text/plain; charset=utf-8", "", 0, str_c(headers),
			ctx->cors_origin);
		jmap_route_audit(ctx, 302, "well-known");
	} else if (strcmp(ctx->req->method, "GET") == 0 &&
		   strcmp(path, session_path) == 0) {
		const char *host = jmap_http_find_header(ctx->req, "Host");
		const char *public_url = ctx->settings->jmap_public_url;
		const char *origin = public_url != NULL && public_url[0] != '\0' ?
			public_url : t_strconcat("http://",
				host == NULL || host[0] == '\0' ? "localhost" :
				host, NULL);
		struct json_tree *tree = jmap_session_build(ctx->settings,
			ctx->identity->username, origin);
		if (tree == NULL) {
			jmap_error_problem(ctx->output, JMAP_ERROR_SERVER_ERROR,
				"Unable to build session object", NULL,
				ctx->cors_origin);
			return;
		}
		jmap_route_audit(ctx, 200, "session");
		jmap_send_json(ctx, 200, "OK", tree);
		json_tree_unref(&tree);
	} else if (strcmp(ctx->req->method, "GET") == 0 &&
		   strncmp(path, eventsource_prefix,
			   strlen(eventsource_prefix)) == 0) {
		jmap_handle_eventsource(ctx, path);
	} else if (strcmp(ctx->req->method, "POST") == 0 &&
		   strcmp(path, prefix) == 0) {
		struct jmap_dispatch_ctx dctx;
		const char *content_type = jmap_http_find_header(ctx->req,
			"Content-Type");

		if (!jmap_content_type_is_json(content_type)) {
			jmap_error_problem(ctx->output, JMAP_ERROR_INVALID_REQUEST,
				"Content-Type must be application/json", NULL,
				ctx->cors_origin);
			jmap_route_audit(ctx, 400, "api");
			return;
		}
		struct json_tree *response = NULL;
		unsigned int status;

		dctx.settings = ctx->settings;
		dctx.identity = ctx->identity;
		dctx.mail_user = ctx->mail_user;
		dctx.state_dir = ctx->state_dir;
		dctx.account_id = jmap_account_id(ctx->identity->username);
		status = jmap_core_handle_request(&dctx, ctx->req->body,
			ctx->req->body_len,
			jmap_server_capabilities(ctx->settings),
			&response);
		if (response == NULL) {
			jmap_error_problem(ctx->output, JMAP_ERROR_SERVER_ERROR,
				"Unable to build response", NULL,
				ctx->cors_origin);
			return;
		}
		jmap_route_audit(ctx, status, "api");
		jmap_send_json(ctx, status,
			status == 200 ? "OK" : "Invalid Request", response);
		json_tree_unref(&response);
	} else {
		jmap_error_problem(ctx->output, JMAP_ERROR_NOT_FOUND,
			"No JMAP endpoint at this path", NULL, ctx->cors_origin);
		jmap_route_audit(ctx, 404, "unknown");
	}
}

void jmap_audit(const struct jmap_settings *settings, const char *request_id,
		const char *method, const char *route, const char *outcome,
		unsigned int status, unsigned long duration_msecs)
{
	if (!settings->jmap_audit_log)
		return;
	i_info("jmap audit request_id=%s method=%s route=%s outcome=%s "
	       "status=%u duration_msecs=%lu",
	       request_id == NULL ? "-" : request_id,
	       method == NULL ? "-" : method,
	       route == NULL ? "unknown" : route,
	       outcome == NULL ? "-" : outcome,
	       status, duration_msecs);
}
