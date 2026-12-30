/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "str.h"
#include "jmap-settings.h"

#include <stdio.h>
#include <string.h>

static int check_config(const char *key, const char *value,
			struct jmap_settings **set_r, const char **error_r)
{
	pool_t pool = pool_alloconly_create("jmap settings test", 4096);
	struct setting_parser_context *ctx;
	int ret;

	ctx = settings_parser_init(pool, &jmap_setting_parser_info, 0);
	ret = settings_parse_keyvalue(ctx, key, value);
	if (ret == 0) {
		*error_r = "unknown setting";
	} else if (ret > 0) {
		if (!settings_parser_check(ctx, pool, NULL, error_r))
			ret = -1;
		else {
			*set_r = settings_parser_get_set(ctx);
			return 1;
		}
	} else {
		*error_r = settings_parser_get_error(ctx);
	}
	settings_parser_unref(&ctx);
	pool_unref(&pool);
	return ret;
}

static int test_defaults(void)
{
	pool_t pool = pool_alloconly_create("jmap settings defaults", 4096);
	struct setting_parser_context *ctx;
	const struct jmap_settings *s;
	const char *error = NULL;

	ctx = settings_parser_init(pool, &jmap_setting_parser_info, 0);
	if (!settings_parser_check(ctx, pool, NULL, &error)) {
		fprintf(stderr, "defaults rejected: %s\n", error);
		return 1;
	}
	s = settings_parser_get_set(ctx);
	if (s->jmap_enabled || strcmp(s->jmap_url_prefix, "/jmap/") != 0 ||
	    s->jmap_max_request_size != 10485760 ||
	    s->jmap_max_calls_per_request != 64 ||
	    s->jmap_max_concurrent_requests != 16 ||
	    strcmp(s->jmap_listen, "127.0.0.1") != 0 ||
	    s->jmap_port != 8080 || s->jmap_unix_socket == NULL ||
	    s->jmap_unix_socket[0] != '\0' || s->jmap_unix_socket_group == NULL ||
	    strcmp(s->jmap_unix_socket_group, "dovecot") != 0 ||
	    !s->jmap_audit_log || strcmp(s->jmap_cors_origins, "") != 0 ||
	    s->jmap_public_url == NULL || s->jmap_public_url[0] != '\0') {
		fprintf(stderr, "unexpected default settings\n");
		return 1;
	}
	settings_parser_unref(&ctx);
	pool_unref(&pool);
	return 0;
}

static int test_length_limits(void)
{
	string_t *value = t_str_new(1024);
	static const char *const keys[] = {
		"jmap_url_prefix", "jmap_auth_socket", "jmap_unix_socket",
		"jmap_submission_sink", NULL
	};
	unsigned int i;

	for (i = 0; keys[i] != NULL; i++) {
		const char *error = NULL;
		struct jmap_settings *set = NULL;
		int ret;

		str_truncate(value, 0);
		str_append_c(value, '/');
		for (unsigned int j = 0; j < 600; j++)
			str_append_c(value, 'a');
		if (keys[i][0] == 'j' && strcmp(keys[i], "jmap_url_prefix") == 0)
			str_append_c(value, '/');
		ret = check_config(keys[i], str_c(value), &set, &error);
		if (ret != -1) {
			fprintf(stderr, "overlong %s accepted\n", keys[i]);
			return 1;
		}
	}
	return 0;
}

static int test_unix_socket_check(void)
{
	pool_t pool = pool_alloconly_create("jmap unix socket check", 4096);
	struct setting_parser_context *ctx;
	struct jmap_settings *s;
	const char *error = NULL;
	static const char *const invalid[] = {
		"run/dovecot/jmap.sock",
		"/run/dovecot/jmap.sock/",
		"/run/dovecot/jmap\nsock",
		"/run/dovecot/jmap\tsock",
		"/run/dovecot/jmap\x7fsock",
		NULL
	};
	char path[JMAP_MAX_UNIX_SOCKET_PATH + 4];
	unsigned int i;

	ctx = settings_parser_init(pool, &jmap_setting_parser_info, 0);
	if (!settings_parser_check(ctx, pool, NULL, &error)) {
		fprintf(stderr, "defaults rejected: %s\n", error);
		settings_parser_unref(&ctx);
		pool_unref(&pool);
		return 1;
	}
	s = settings_parser_get_set(ctx);

	for (i = 0; invalid[i] != NULL; i++) {
		struct jmap_settings copy = *s;
		copy.jmap_unix_socket = invalid[i];
		if (jmap_settings_check(&copy, pool, &error)) {
			fprintf(stderr, "jmap_settings_check accepted invalid '%s'\n",
				invalid[i]);
			settings_parser_unref(&ctx);
			pool_unref(&pool);
			return 1;
		}
	}

	memset(path, 'a', sizeof(path) - 1);
	path[0] = '/';
	{
		struct jmap_settings copy = *s;
		path[JMAP_MAX_UNIX_SOCKET_PATH] = '\0';
		copy.jmap_unix_socket = path;
		if (!jmap_settings_check(&copy, pool, &error)) {
			fprintf(stderr, "%zu-byte jmap_unix_socket rejected: %s\n",
				(size_t)JMAP_MAX_UNIX_SOCKET_PATH,
				error == NULL ? "" : error);
			settings_parser_unref(&ctx);
			pool_unref(&pool);
			return 1;
		}
		path[JMAP_MAX_UNIX_SOCKET_PATH] = 'b';
		path[JMAP_MAX_UNIX_SOCKET_PATH + 1] = '\0';
		if (jmap_settings_check(&copy, pool, &error)) {
			fprintf(stderr, "%zu-byte jmap_unix_socket accepted\n",
				(size_t)(JMAP_MAX_UNIX_SOCKET_PATH + 1));
			settings_parser_unref(&ctx);
			pool_unref(&pool);
			return 1;
		}
	}
	{
		struct jmap_settings copy = *s;
		copy.jmap_unix_socket_group = "";
		if (jmap_settings_check(&copy, pool, &error)) {
			fprintf(stderr, "empty jmap_unix_socket_group accepted\n");
			settings_parser_unref(&ctx);
			pool_unref(&pool);
			return 1;
		}
		copy.jmap_unix_socket_group = "group-with-more-than-32-characters";
		if (jmap_settings_check(&copy, pool, &error)) {
			fprintf(stderr, "overlong jmap_unix_socket_group accepted\n");
			settings_parser_unref(&ctx);
			pool_unref(&pool);
			return 1;
		}
	}
	settings_parser_unref(&ctx);
	pool_unref(&pool);
	return 0;
}

static int test_cors_origins(void)
{
	static const char *const allowed[] = {
		"https://client.example.invalid",
		"https://app.example.invalid:8443",
		"https://[::1]:8443",
		NULL
	};
	static const char *const denied[] = {
		"https://evil.example.invalid",
		"https://client.example.invalid/",
		"https://client.example.invalid:8443",
		"https://sub.client.example.invalid",
		"http://client.example.invalid",
		"https://[::1]",
		"*",
		NULL
	};
	const char *list = " https://client.example.invalid , "
		"https://app.example.invalid:8443 , https://[::1]:8443 ";
	unsigned int i;

	if (!jmap_cors_origin_allowed(list, allowed[0]) ||
	    !jmap_cors_origin_allowed(list, allowed[1]) ||
	    !jmap_cors_origin_allowed(list, allowed[2]) ||
	    jmap_cors_origin_allowed(list, NULL) ||
	    jmap_cors_origin_allowed(list, "")) {
		fprintf(stderr, "CORS origin matching incorrect\n");
		return 1;
	}
	for (i = 0; denied[i] != NULL; i++) {
		if (jmap_cors_origin_allowed(list, denied[i])) {
			fprintf(stderr, "disallowed CORS origin matched: %s\n",
				denied[i]);
			return 1;
		}
	}
	return 0;
}

static int test_cors_bounds(void)
{
	string_t *value = t_str_new(8192);
	const char *error = NULL;
	struct jmap_settings *set = NULL;
	unsigned int i;

	for (i = 0; i < JMAP_CORS_MAX_ORIGINS; i++) {
		if (i > 0)
			str_append_c(value, ',');
		str_printfa(value, "https://client%u.example.invalid", i);
	}
	if (check_config("jmap_cors_origins", str_c(value), &set, &error) != 1) {
		fprintf(stderr, "maximum CORS origin list rejected: %s\n",
			error == NULL ? "" : error);
		return 1;
	}
	str_append(value, ",https://extra.example.invalid");
	if (check_config("jmap_cors_origins", str_c(value), &set, &error) != -1) {
		fprintf(stderr, "overlong CORS origin list accepted\n");
		return 1;
	}
	str_truncate(value, 0);
	str_append(value, "https://");
	for (i = 0; i < JMAP_CORS_MAX_ORIGIN_LEN; i++)
		str_append_c(value, 'a');
	if (check_config("jmap_cors_origins", str_c(value), &set, &error) != -1) {
		fprintf(stderr, "overlong CORS origin accepted\n");
		return 1;
	}
	str_truncate(value, 0);
	str_append(value, "https://a.example.invalid,");
	while (str_len(value) <= JMAP_CORS_MAX_VALUE_LEN)
		str_append_c(value, ' ');
	str_append(value, "https://b.example.invalid");
	if (check_config("jmap_cors_origins", str_c(value), &set, &error) != -1) {
		fprintf(stderr, "overlong CORS setting value accepted\n");
		return 1;
	}
	return 0;
}

int main(void)
{
	static const struct {
		const char *key;
		const char *value;
		bool valid;
	} cases[] = {
		{ "jmap_public_url", "", TRUE },
		{ "jmap_public_url", "https://jmap.example.invalid", TRUE },
		{ "jmap_public_url", "http://127.0.0.1:18093", TRUE },
		{ "jmap_public_url", "https://[::1]:8443", TRUE },
		{ "jmap_public_url", "jmap.example.invalid", FALSE },
		{ "jmap_public_url", "https://jmap.example.invalid/path", FALSE },
		{ "jmap_public_url", "https://", FALSE },
		{ "jmap_cors_origins", "", TRUE },
		{ "jmap_cors_origins", "https://client.example.invalid", TRUE },
		{ "jmap_cors_origins", "https://client.example.invalid, "
			"https://app.example.invalid:8443", TRUE },
		{ "jmap_cors_origins", "https://[::1]", TRUE },
		{ "jmap_cors_origins", "https://[::1]:8443", TRUE },
		{ "jmap_cors_origins", "https://[2001:db8::1]:443", TRUE },
		{ "jmap_cors_origins", "https://127.0.0.1:8443", TRUE },
		{ "jmap_cors_origins", "https://[::1", FALSE },
		{ "jmap_cors_origins", "https://[]", FALSE },
		{ "jmap_cors_origins", "https://[fe80::1%eth0]", FALSE },
		{ "jmap_cors_origins", "https://[0:0:0:0:0:0:0:1]", FALSE },
		{ "jmap_cors_origins", "https://[::1]:0", FALSE },
		{ "jmap_cors_origins", "https://[::1]:65536", FALSE },
		{ "jmap_cors_origins", "https://[::1]/path", FALSE },
		{ "jmap_cors_origins", "https://[::ffff:192.0.2.1]", FALSE },
		{ "jmap_cors_origins", "https://[::192.0.2.1]", FALSE },
		{ "jmap_cors_origins", "*", FALSE },
		{ "jmap_cors_origins", "https://*.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid,*", FALSE },
		{ "jmap_cors_origins", "http://client.example.invalid", FALSE },
		{ "jmap_cors_origins", "HTTPS://client.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://Client.Example.Invalid", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid/", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid/path", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid?x=1", FALSE },
		{ "jmap_cors_origins", "https://user@client.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://", FALSE },
		{ "jmap_cors_origins", "https://-bad.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://bad-.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://bad..example.invalid", FALSE },
		{ "jmap_cors_origins", "https://exa mple.invalid", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid:0", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid:0443", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid:65536", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid:abc", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid,", FALSE },
		{ "jmap_cors_origins", ",https://client.example.invalid", FALSE },
		{ "jmap_cors_origins", "https://client.example.invalid,"
			"https://client.example.invalid", FALSE },
		{ "jmap_enabled", "yes", TRUE },
		{ "jmap_enabled", "no", TRUE },
		{ "jmap_url_prefix", "/jmap/v1/", TRUE },
		{ "jmap_url_prefix", "jmap/", FALSE },
		{ "jmap_url_prefix", "/jmap/../", FALSE },
		{ "jmap_url_prefix", "/jmap", FALSE },
		{ "jmap_max_request_size", "1024", TRUE },
		{ "jmap_max_request_size", "104857600", TRUE },
		{ "jmap_max_request_size", "1023", FALSE },
		{ "jmap_max_request_size", "104857601", FALSE },
		{ "jmap_max_calls_per_request", "1", TRUE },
		{ "jmap_max_calls_per_request", "1024", TRUE },
		{ "jmap_max_calls_per_request", "0", FALSE },
		{ "jmap_max_calls_per_request", "1025", FALSE },
		{ "jmap_max_concurrent_requests", "1", TRUE },
		{ "jmap_max_concurrent_requests", "256", TRUE },
		{ "jmap_max_concurrent_requests", "0", FALSE },
		{ "jmap_max_concurrent_requests", "257", FALSE },
		{ "jmap_io_timeout_msecs", "30000", TRUE },
		{ "jmap_io_timeout_msecs", "999", FALSE },
		{ "jmap_listen", "127.0.0.1", TRUE },
		{ "jmap_listen", "", FALSE },
		{ "jmap_port", "0", FALSE },
		{ "jmap_unix_socket", "", TRUE },
		{ "jmap_unix_socket", "/run/dovecot/jmap.sock", TRUE },
		{ "jmap_unix_socket", "run/dovecot/jmap.sock", FALSE },
		{ "jmap_unix_socket", "/run/dovecot/jmap.sock/", FALSE },
		{ "jmap_unix_socket", "/run/dovecot/jmap\nsock", FALSE },
		{ "jmap_unix_socket_group", "dovecot", TRUE },
		{ "jmap_unix_socket_group", "", FALSE },
		{ "jmap_unix_socket_group", "group-with-more-than-32-characters", FALSE },
		{ "jmap_auth_socket", "/run/dovecot/auth-client", TRUE },
		{ "jmap_url_prefix", "/jmap/?x=1/", FALSE },
		{ "jmap_url_prefix", "/jmap/#x/", FALSE },
		{ "unknown_setting", "yes", FALSE },

	};
	const char *error;
	struct jmap_settings *set;
	unsigned int i;

	if (test_defaults() != 0 || test_length_limits() != 0 ||
	    test_unix_socket_check() != 0 ||
	    test_cors_origins() != 0 || test_cors_bounds() != 0)
		return 1;

	for (i = 0; i < N_ELEMENTS(cases); i++) {
		int ret = check_config(cases[i].key, cases[i].value,
				       &set, &error);
		if ((ret == 1) != cases[i].valid) {
			fprintf(stderr,
				"case %u (%s=%s) expected %s, got %s: %s\n",
				i, cases[i].key, cases[i].value,
				cases[i].valid ? "valid" : "invalid",
				ret == 1 ? "valid" : "invalid",
				error == NULL ? "" : error);
			return 1;
		}
	}
	printf("settings defaults and bounds OK (%u cases)\n",
	       (unsigned int)N_ELEMENTS(cases) + 1);
	return 0;
}
