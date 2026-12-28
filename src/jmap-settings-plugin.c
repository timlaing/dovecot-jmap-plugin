/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include <config.h>
#include <lib.h>

#include "jmap-settings.h"

/* Dovecot's config process loads every *_settings_set_infos symbol from
   /usr/lib/dovecot/modules/settings and verifies its ABI version. */
const struct setting_parser_info *jmap_settings_set_infos[] = {
	&jmap_setting_parser_info,
	NULL
};

const char *jmap_settings_version = DOVECOT_ABI_VERSION;
