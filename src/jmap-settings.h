/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_SETTINGS_H
#define JMAP_SETTINGS_H

#include <config.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/un.h>

#include "settings-parser.h"

/* sockaddr_un.sun_path is 108 bytes on Linux; reserve the terminating NUL. */
#define JMAP_MAX_UNIX_SOCKET_PATH (sizeof(((struct sockaddr_un *)0)->sun_path) - 1)

#define JMAP_DEFAULT_URL_PREFIX "/jmap/"
#define JMAP_DEFAULT_MAX_REQUEST_SIZE ((uoff_t)10485760)
#define JMAP_DEFAULT_MAX_CALLS_PER_REQUEST 64U
#define JMAP_DEFAULT_MAX_CONCURRENT_REQUESTS 16U
#define JMAP_DEFAULT_LISTEN "127.0.0.1"
#define JMAP_DEFAULT_PORT 8080U
#define JMAP_DEFAULT_IO_TIMEOUT_MSECS 30000U

#define JMAP_MIN_MAX_REQUEST_SIZE ((uoff_t)1024)
#define JMAP_MAX_MAX_REQUEST_SIZE ((uoff_t)104857600)
#define JMAP_MIN_MAX_CALLS_PER_REQUEST 1U
#define JMAP_MAX_MAX_CALLS_PER_REQUEST 1024U
#define JMAP_MIN_MAX_CONCURRENT_REQUESTS 1U
#define JMAP_MAX_MAX_CONCURRENT_REQUESTS 256U
#define JMAP_MIN_IO_TIMEOUT_MSECS 1000U
#define JMAP_MAX_IO_TIMEOUT_MSECS 300000U

/* Exact HTTPS origin: "https://" (8) + DNS host (253) + ":65535" (6);
   bracketed canonical IPv6 literals are also accepted. */
#define JMAP_CORS_MAX_ORIGIN_LEN 267U
#define JMAP_CORS_MAX_ORIGINS 16U
#define JMAP_CORS_MAX_VALUE_LEN 4096U

struct jmap_settings {
	/* Dovecot's settings_get() writes the allocating pool at pool_offset1. */
	pool_t pool;
	bool jmap_enabled;
	const char *jmap_url_prefix;
	uoff_t jmap_max_request_size;
	unsigned int jmap_max_calls_per_request;
	unsigned int jmap_max_concurrent_requests;
	const char *jmap_auth_socket;
	const char *jmap_listen;
	in_port_t jmap_port;
	const char *jmap_unix_socket;
	const char *jmap_unix_socket_group;
	const char *jmap_submission_sink;
	unsigned int jmap_io_timeout_msecs;
	bool jmap_audit_log;
	bool jmap_allow_plain_auth;
	const char *jmap_cors_origins;
	const char *jmap_public_url;
};

extern const struct setting_parser_info jmap_setting_parser_info;
extern const struct setting_parser_info *jmap_settings_set_infos[];
extern const char *jmap_settings_version;

bool jmap_settings_check(void *set, pool_t pool, const char **error_r);

/* Fail-closed exact-origin parser/matcher: lowercase HTTPS scheme, DNS-style
   host or bracketed canonical IPv6 literal and optional numeric port only;
   no wildcards, paths, zone IDs or userinfo. */
bool jmap_cors_origin_is_valid(const char *origin);
bool jmap_cors_origins_valid(const char *value, const char **error_r);
bool jmap_cors_origin_allowed(const char *cors_origins, const char *origin);

#endif
