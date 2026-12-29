/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "jmap-auth.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
	pool_t pool = pool_alloconly_create("jmap auth test", 4096);
	const char *user, *password, *error, *plain_b64;
	struct jmap_identity identity;
	static const char *const args[] = {
		"user=canonical-user",
		"userdb_uid=1000",
		"userdb_gid=1000",
		"userdb_home=/tmp/synthetic-home",
		NULL
	};
	static const char *const no_user[] = { "userdb_uid=1000", NULL };

	/* "synthetic-user:synthetic-pass" in base64 */
	if (!jmap_auth_basic_decode("Basic c3ludGhldGljLXVzZXI6c3ludGhldGljLXBhc3M=",
				    pool, &user, &password, &error) ||
	    strcmp(user, "synthetic-user") != 0 ||
	    strcmp(password, "synthetic-pass") != 0) {
		fprintf(stderr, "basic decode failed: %s\n", error);
		return 1;
	}
	{
		static const char *const invalid[] = {
			"Basic !!!",
			"Bearer token",
			"Basic dXNlcg==",
			"Basic ",
			"Basic %%%",
			"Basic YmFkCnVzZXI6cGFzcw==",
			"Basic OnBhc3M=",
			NULL
		};
		for (unsigned int i = 0; invalid[i] != NULL; i++) {
			if (jmap_auth_basic_decode(invalid[i], pool, &user,
						   &password, &error)) {
				fprintf(stderr,
					"invalid Basic credentials accepted: '%s'\n",
					invalid[i]);
				return 1;
			}
		}
		if (jmap_auth_basic_decode(NULL, pool, &user,
					   &password, &error)) {
			fprintf(stderr, "NULL Basic header accepted\n");
			return 1;
		}
	}
	/* Multiple spaces after Basic are allowed and must be skipped. */
	if (!jmap_auth_basic_decode("Basic   dXNlcjpwYXNz", pool,
				    &user, &password, &error) ||
	    strcmp(user, "user") != 0 || strcmp(password, "pass") != 0) {
		fprintf(stderr, "extra-space Basic decode failed: %s\n", error);
		return 1;
	}

	plain_b64 = jmap_auth_plain_response_base64(pool, "synthetic-user",
						     "synthetic-pass");
	if (strcmp(plain_b64,
		   "AHN5bnRoZXRpYy11c2VyAHN5bnRoZXRpYy1wYXNz") != 0) {
		fprintf(stderr, "SASL PLAIN response incorrect: %s\n", plain_b64);
		return 1;
	}

	if (!jmap_auth_identity_from_args(args, pool, &identity, &error) ||
	    strcmp(identity.username, "canonical-user") != 0 ||
	    identity.uid != 1000 || identity.gid != 1000 ||
	    strcmp(identity.home, "/tmp/synthetic-home") != 0) {
		fprintf(stderr, "identity from auth args failed: %s\n", error);
		return 1;
	}
	if (jmap_auth_identity_from_args(no_user, pool, &identity, &error) ||
	    jmap_auth_identity_from_args(NULL, pool, &identity, &error)) {
		fprintf(stderr, "identity accepted without canonical user\n");
		return 1;
	}
	{
		static const char *const with_no_equals[] = {
			"garbage", "user=", NULL
		};
		if (jmap_auth_identity_from_args(with_no_equals, pool,
						 &identity, &error)) {
			fprintf(stderr, "empty canonical user accepted\n");
			return 1;
		}
	}
	/* Identity derivation never takes a request header or body parameter. */
	if (jmap_auth_identity_from_args(args, pool, &identity, &error) &&
	    strcmp(identity.username, "canonical-user") != 0) {
		fprintf(stderr, "identity not from auth reply\n");
		return 1;
	}

	pool_unref(&pool);
	printf("auth decoding and identity derivation tests OK\n");
	return 0;
}
