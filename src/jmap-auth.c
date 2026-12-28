/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "base64.h"
#include "buffer.h"
#include "str.h"
#include "jmap-auth.h"

#include <string.h>

bool jmap_auth_basic_decode(const char *header_value, pool_t pool,
			    const char **user_r, const char **password_r,
			    const char **error_r)
{
	const char *space;
	buffer_t *decoded;
	const unsigned char *data;
	size_t size, i, sep;

	*user_r = NULL;
	*password_r = NULL;
	if (header_value == NULL) {
		*error_r = "missing Authorization header";
		return FALSE;
	}
	space = strchr(header_value, ' ');
	if (space == NULL || strncasecmp(header_value, "Basic", 5) != 0 ||
	    space != header_value + 5) {
		*error_r = "unsupported authentication scheme";
		return FALSE;
	}
	while (*(space + 1) == ' ')
		space++;
	if (*(space + 1) == '\0') {
		*error_r = "empty Basic credentials";
		return FALSE;
	}
	decoded = t_base64_decode_str(space + 1);
	if (decoded == NULL) {
		*error_r = "invalid base64 credentials";
		return FALSE;
	}
	data = buffer_get_data(decoded, &size);
	sep = SIZE_MAX;
	for (i = 0; i < size; i++) {
		if (data[i] == ':') {
			sep = i;
			break;
		}
	}
	if (sep == SIZE_MAX || sep == 0) {
		*error_r = "malformed Basic credentials";
		return FALSE;
	}
	/* RFC 7617: username must not contain control characters or ':'. */
	for (i = 0; i < sep; i++) {
		if (data[i] < 32 || data[i] == 127) {
			*error_r = "malformed Basic username";
			return FALSE;
		}
	}
	*user_r = p_strndup(pool, data, sep);
	*password_r = p_strndup(pool, data + sep + 1, size - sep - 1);
	return TRUE;
}

const char *jmap_auth_plain_response_base64(pool_t pool, const char *user,
					    const char *password)
{
	string_t *plain = t_str_new(256);

	/* SASL PLAIN: [authzid] NUL authcid NUL passwd */
	str_append_c(plain, '\0');
	str_append(plain, user);
	str_append_c(plain, '\0');
	str_append(plain, password);
	return p_strdup(pool, str_c(t_base64_encode(0, 0,
						      str_data(plain),
						      str_len(plain))));
}

bool jmap_auth_identity_from_args(const char *const *args, pool_t pool,
				  struct jmap_identity *identity_r,
				  const char **error_r)
{
	const char *user = NULL;
	unsigned int i;

	memset(identity_r, 0, sizeof(*identity_r));
	if (args == NULL) {
		*error_r = "auth reply has no fields";
		return FALSE;
	}
	for (i = 0; args[i] != NULL; i++) {
		const char *eq = strchr(args[i], '=');
		if (eq == NULL)
			continue;
		if (strncmp(args[i], "user=", 5) == 0)
			user = eq + 1;
		else if (strncmp(args[i], "userdb_uid=", 11) == 0)
			identity_r->uid = (uid_t)strtoul(eq + 1, NULL, 10);
		else if (strncmp(args[i], "userdb_gid=", 11) == 0)
			identity_r->gid = (gid_t)strtoul(eq + 1, NULL, 10);
		else if (strncmp(args[i], "userdb_home=", 12) == 0)
			identity_r->home = p_strdup(pool, eq + 1);
	}
	if (user == NULL || user[0] == '\0') {
		*error_r = "auth reply has no canonical user";
		return FALSE;
	}
	identity_r->username = p_strdup(pool, user);
	/* Never derive the identity from request headers or body. */
	return TRUE;
}
