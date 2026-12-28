/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_AUTH_H
#define JMAP_AUTH_H

#include <lib.h>
#include <stdbool.h>
#include <sys/types.h>

/* Identity derived exclusively from a verified Dovecot auth reply. */
struct jmap_identity {
	const char *username;
	uid_t uid;
	gid_t gid;
	const char *home;
};

bool jmap_auth_basic_decode(const char *header_value, pool_t pool,
			    const char **user_r, const char **password_r,
			    const char **error_r);

const char *jmap_auth_plain_response_base64(pool_t pool, const char *user,
					    const char *password);

bool jmap_auth_identity_from_args(const char *const *args, pool_t pool,
				  struct jmap_identity *identity_r,
				  const char **error_r);

#endif
