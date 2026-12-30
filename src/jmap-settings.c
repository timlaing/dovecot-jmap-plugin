/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-settings.h"

#include <string.h>

static const struct jmap_settings jmap_default_settings = {
	.jmap_enabled = FALSE,
	.jmap_url_prefix = JMAP_DEFAULT_URL_PREFIX,
	.jmap_max_request_size = JMAP_DEFAULT_MAX_REQUEST_SIZE,
	.jmap_max_calls_per_request = JMAP_DEFAULT_MAX_CALLS_PER_REQUEST,
	.jmap_max_concurrent_requests = JMAP_DEFAULT_MAX_CONCURRENT_REQUESTS,
	.jmap_auth_socket = "",
	.jmap_listen = JMAP_DEFAULT_LISTEN,
	.jmap_port = JMAP_DEFAULT_PORT,
	.jmap_unix_socket = "",
	.jmap_unix_socket_group = "dovecot",
	.jmap_submission_sink = "",
	.jmap_io_timeout_msecs = JMAP_DEFAULT_IO_TIMEOUT_MSECS,
	.jmap_audit_log = TRUE,
	.jmap_allow_plain_auth = FALSE,
};

bool jmap_settings_check(void *set, pool_t pool ATTR_UNUSED,
			 const char **error_r)
{
	const struct jmap_settings *s = set;
	size_t prefix_len;

	if (s->jmap_url_prefix == NULL || s->jmap_url_prefix[0] != '/' ||
	    strstr(s->jmap_url_prefix, "..") != NULL ||
	    strchr(s->jmap_url_prefix, '?') != NULL ||
	    strchr(s->jmap_url_prefix, '#') != NULL) {
		*error_r = "jmap_url_prefix must start with '/' and contain no '..', '?' or '#'";
		return FALSE;
	}
	prefix_len = strlen(s->jmap_url_prefix);
	if (prefix_len < 2 || s->jmap_url_prefix[prefix_len - 1] != '/') {
		*error_r = "jmap_url_prefix must end with '/'";
		return FALSE;
	}
	if (prefix_len > 128) {
		*error_r = "jmap_url_prefix is too long (maximum 128 bytes)";
		return FALSE;
	}
	if (s->jmap_max_request_size < JMAP_MIN_MAX_REQUEST_SIZE ||
	    s->jmap_max_request_size > JMAP_MAX_MAX_REQUEST_SIZE) {
		*error_r = "jmap_max_request_size out of range (1024..104857600)";
		return FALSE;
	}
	if (s->jmap_max_calls_per_request < JMAP_MIN_MAX_CALLS_PER_REQUEST ||
	    s->jmap_max_calls_per_request > JMAP_MAX_MAX_CALLS_PER_REQUEST) {
		*error_r = "jmap_max_calls_per_request out of range (1..1024)";
		return FALSE;
	}
	if (s->jmap_max_concurrent_requests < JMAP_MIN_MAX_CONCURRENT_REQUESTS ||
	    s->jmap_max_concurrent_requests > JMAP_MAX_MAX_CONCURRENT_REQUESTS) {
		*error_r = "jmap_max_concurrent_requests out of range (1..256)";
		return FALSE;
	}
	if (s->jmap_io_timeout_msecs < JMAP_MIN_IO_TIMEOUT_MSECS ||
	    s->jmap_io_timeout_msecs > JMAP_MAX_IO_TIMEOUT_MSECS) {
		*error_r = "jmap_io_timeout_msecs out of range (1000..300000)";
		return FALSE;
	}
	if (s->jmap_listen == NULL || s->jmap_listen[0] == '\0' ||
	    strlen(s->jmap_listen) > 128) {
		*error_r = "jmap_listen must be a non-empty address (maximum 128 bytes)";
		return FALSE;
	}
	if (s->jmap_port == 0) {
		*error_r = "jmap_port must be non-zero";
		return FALSE;
	}
	if (s->jmap_unix_socket != NULL && s->jmap_unix_socket[0] != '\0') {
		size_t len = strlen(s->jmap_unix_socket);
		size_t i;

		if (s->jmap_unix_socket[0] != '/' ||
		    s->jmap_unix_socket[len - 1] == '/') {
			*error_r = "jmap_unix_socket must be an absolute path "
				"without a trailing '/'";
			return FALSE;
		}
		if (len > JMAP_MAX_UNIX_SOCKET_PATH) {
			*error_r = t_strdup_printf(
				"jmap_unix_socket is too long (maximum %zu bytes)",
				(size_t)JMAP_MAX_UNIX_SOCKET_PATH);
			return FALSE;
		}
		for (i = 0; i < len; i++) {
			unsigned char c = (unsigned char)s->jmap_unix_socket[i];
			if (c < 32 || c == 127) {
				*error_r = "jmap_unix_socket must not contain "
					"control characters";
				return FALSE;
			}
		}
	}
	if (s->jmap_unix_socket_group == NULL ||
	    s->jmap_unix_socket_group[0] == '\0' ||
	    strlen(s->jmap_unix_socket_group) > 32) {
		*error_r = "jmap_unix_socket_group must be a non-empty name "
			"(maximum 32 bytes)";
		return FALSE;
	}
	if (s->jmap_auth_socket != NULL && strlen(s->jmap_auth_socket) > 512) {
		*error_r = "jmap_auth_socket is too long (maximum 512 bytes)";
		return FALSE;
	}
	if (s->jmap_submission_sink != NULL &&
	    strlen(s->jmap_submission_sink) > 512) {
		*error_r = "jmap_submission_sink is too long (maximum 512 bytes)";
		return FALSE;
	}
	return TRUE;
}

#define DEF(name) SETTING_DEFINE_STRUCT_##name

static const struct setting_define jmap_setting_defines[] = {
	DEF(BOOL("jmap_enabled", jmap_enabled, struct jmap_settings)),
	DEF(STR("jmap_url_prefix", jmap_url_prefix, struct jmap_settings)),
	DEF(SIZE("jmap_max_request_size", jmap_max_request_size, struct jmap_settings)),
	DEF(UINT("jmap_max_calls_per_request", jmap_max_calls_per_request, struct jmap_settings)),
	DEF(UINT("jmap_max_concurrent_requests", jmap_max_concurrent_requests, struct jmap_settings)),
	DEF(STR("jmap_auth_socket", jmap_auth_socket, struct jmap_settings)),
	DEF(STR("jmap_listen", jmap_listen, struct jmap_settings)),
	DEF(IN_PORT("jmap_port", jmap_port, struct jmap_settings)),
	DEF(STR("jmap_unix_socket", jmap_unix_socket, struct jmap_settings)),
	DEF(STR("jmap_unix_socket_group", jmap_unix_socket_group, struct jmap_settings)),
	DEF(STR("jmap_submission_sink", jmap_submission_sink, struct jmap_settings)),
	DEF(UINT("jmap_io_timeout_msecs", jmap_io_timeout_msecs, struct jmap_settings)),
	DEF(BOOL("jmap_audit_log", jmap_audit_log, struct jmap_settings)),
	DEF(BOOL("jmap_allow_plain_auth", jmap_allow_plain_auth, struct jmap_settings)),
	SETTING_DEFINE_LIST_END
};

const struct setting_parser_info jmap_setting_parser_info = {
	.name = "jmap",
	.defines = jmap_setting_defines,
	.defaults = &jmap_default_settings,
	.struct_size = sizeof(struct jmap_settings),
	.pool_offset1 = 1 + offsetof(struct jmap_settings, pool),
	.check_func = jmap_settings_check,
};
