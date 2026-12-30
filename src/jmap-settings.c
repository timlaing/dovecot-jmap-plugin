/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "net.h"
#include "str.h"
#include "jmap-settings.h"

#include <string.h>
#include <sys/socket.h>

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
	.jmap_cors_origins = "",
	.jmap_public_url = "",
};

static bool jmap_cors_port_is_valid(const char *p)
{
	unsigned int port = 0;

	if (*p == '\0' || p[0] == '0' || strlen(p) > 5)
		return FALSE;
	for (; *p != '\0'; p++) {
		if (*p < '0' || *p > '9')
			return FALSE;
		port = port * 10 + (unsigned int)(*p - '0');
	}
	return port >= 1 && port <= 65535;
}

bool jmap_cors_origin_is_valid(const char *origin)
{
	static const char scheme[] = "https://";
	const char *host, *colon, *after_host;
	size_t host_len, i;
	struct ip_addr ip;

	if (origin == NULL || strlen(origin) > JMAP_CORS_MAX_ORIGIN_LEN ||
	    strncmp(origin, scheme, sizeof(scheme) - 1) != 0)
		return FALSE;
	host = origin + sizeof(scheme) - 1;
	if (host[0] == '[') {
		/* Bracketed IPv6 literal, serialized canonically by browsers. */
		char literal[46];
		const char *end = strchr(host + 1, ']');

		if (end == NULL)
			return FALSE;
		host_len = (size_t)(end - (host + 1));
		if (host_len == 0 || host_len > 45)
			return FALSE;
		memcpy(literal, host + 1, host_len);
		literal[host_len] = '\0';
		if (strchr(literal, '%') != NULL ||
		    strchr(literal, '.') != NULL ||
		    net_addr2ip(literal, &ip) != 0 || ip.family != AF_INET6 ||
		    strcmp(literal, net_ip2addr(&ip)) != 0)
			return FALSE;
		after_host = end + 1;
	} else {
		colon = strchr(host, ':');
		host_len = colon == NULL ? strlen(host) : (size_t)(colon - host);
		if (host_len == 0 || host_len > 253)
			return FALSE;
		i = 0;
		while (i < host_len) {
			size_t start = i, label_len;

			while (i < host_len &&
			       ((host[i] >= 'a' && host[i] <= 'z') ||
				(host[i] >= '0' && host[i] <= '9') ||
				host[i] == '-'))
				i++;
			label_len = i - start;
			if (label_len == 0 || label_len > 63 ||
			    host[start] == '-' || host[i - 1] == '-')
				return FALSE;
			if (i == host_len)
				break;
			if (host[i] != '.')
				return FALSE;
			i++;
		}
		after_host = colon;
	}
	if (after_host == NULL || *after_host == '\0')
		return TRUE;
	return *after_host == ':' && jmap_cors_port_is_valid(after_host + 1);
}

bool jmap_cors_origins_valid(const char *value, const char **error_r)
{
	size_t seen_off[JMAP_CORS_MAX_ORIGINS];
	size_t seen_len[JMAP_CORS_MAX_ORIGINS];
	unsigned int count = 0;
	const char *p, *comma;

	if (value == NULL || value[0] == '\0')
		return TRUE;
	if (strlen(value) > JMAP_CORS_MAX_VALUE_LEN) {
		*error_r = "jmap_cors_origins is too long (maximum 4096 bytes)";
		return FALSE;
	}
	p = value;
	for (;;) {
		char origin[JMAP_CORS_MAX_ORIGIN_LEN + 1];
		size_t len;
		unsigned int i;

		while (*p == ' ' || *p == '\t')
			p++;
		comma = strchr(p, ',');
		len = comma == NULL ? strlen(p) : (size_t)(comma - p);
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t'))
			len--;
		if (len == 0) {
			*error_r = "jmap_cors_origins contains an empty origin";
			return FALSE;
		}
		if (len > JMAP_CORS_MAX_ORIGIN_LEN) {
			*error_r = "jmap_cors_origins contains an overlong origin";
			return FALSE;
		}
		memcpy(origin, p, len);
		origin[len] = '\0';
		if (!jmap_cors_origin_is_valid(origin)) {
			*error_r = "jmap_cors_origins requires exact lowercase "
				"HTTPS origins with optional port, no wildcards";
			return FALSE;
		}
		for (i = 0; i < count; i++) {
			if (seen_len[i] == len &&
			    memcmp(value + seen_off[i], p, len) == 0) {
				*error_r = "jmap_cors_origins contains a duplicate origin";
				return FALSE;
			}
		}
		if (count >= JMAP_CORS_MAX_ORIGINS) {
			*error_r = "jmap_cors_origins exceeds 16 origins";
			return FALSE;
		}
		seen_off[count] = (size_t)(p - value);
		seen_len[count] = len;
		count++;
		if (comma == NULL)
			break;
		p = comma + 1;
	}
	return TRUE;
}

bool jmap_cors_origin_allowed(const char *cors_origins, const char *origin)
{
	const char *p, *comma;
	size_t origin_len;

	if (!jmap_cors_origin_is_valid(origin))
		return FALSE;
	if (cors_origins == NULL || cors_origins[0] == '\0')
		return FALSE;
	origin_len = strlen(origin);
	p = cors_origins;
	for (;;) {
		size_t len;

		while (*p == ' ' || *p == '\t')
			p++;
		comma = strchr(p, ',');
		len = comma == NULL ? strlen(p) : (size_t)(comma - p);
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t'))
			len--;
		if (len == origin_len && memcmp(p, origin, len) == 0)
			return TRUE;
		if (comma == NULL)
			break;
		p = comma + 1;
	}
	return FALSE;
}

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
	if (!jmap_cors_origins_valid(s->jmap_cors_origins, error_r))
		return FALSE;
	if (s->jmap_public_url == NULL)
		return FALSE;
	if (s->jmap_public_url[0] != '\0') {
		const char *scheme = NULL, *host;
		bool valid;

		if (strncmp(s->jmap_public_url, "https://", 8) == 0)
			scheme = "https://";
		else if (strncmp(s->jmap_public_url, "http://", 7) == 0)
			scheme = "http://";
		if (scheme == NULL ||
		    strlen(s->jmap_public_url) > JMAP_CORS_MAX_ORIGIN_LEN) {
			*error_r = "jmap_public_url must be an http(s) origin";
			return FALSE;
		}
		host = s->jmap_public_url + strlen(scheme);
		valid = jmap_cors_origin_is_valid(
			t_strconcat("https://", host, NULL));
		if (!valid) {
			*error_r = "jmap_public_url must be an http(s) origin "
				"without path or query";
			return FALSE;
		}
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
	DEF(STR("jmap_cors_origins", jmap_cors_origins, struct jmap_settings)),
	DEF(STR("jmap_public_url", jmap_public_url, struct jmap_settings)),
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
