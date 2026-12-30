/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#ifndef JMAP_SESSION_H
#define JMAP_SESSION_H

#include <lib.h>
#include <stdbool.h>

#include "jmap-settings.h"
#include "json-tree.h"

#define JMAP_WELL_KNOWN_PATH "/.well-known/jmap"

const char *jmap_account_id(const char *username);
const char *jmap_session_state(const struct jmap_settings *settings,
			       const char *username);
const char *const *jmap_server_capabilities(const struct jmap_settings *settings);

struct json_tree *jmap_session_build(const struct jmap_settings *settings,
				     const char *username,
				     const char *origin);

#endif
