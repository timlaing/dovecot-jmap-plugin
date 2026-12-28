/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include <lib.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include "settings-parser.h"

int main(int argc, char **argv)
{
	void *handle;
	const char **version;
	const struct setting_parser_info **set_infos;
	const struct setting_parser_info *info;

	if (argc != 2) {
		fprintf(stderr, "usage: %s <settings.so>\n", argv[0]);
		return 2;
	}
	handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL) {
		fprintf(stderr, "dlopen(%s): %s\n", argv[1], dlerror());
		return 1;
	}
	version = (const char **)dlsym(handle, "jmap_settings_version");
	set_infos = (const struct setting_parser_info **)dlsym(handle,
		"jmap_settings_set_infos");
	if (version == NULL || *version == NULL ||
	    strcmp(*version, DOVECOT_ABI_VERSION) != 0 ||
	    set_infos == NULL || set_infos[0] == NULL || set_infos[1] != NULL) {
		fprintf(stderr, "settings module ABI symbols invalid\n");
		dlclose(handle);
		return 1;
	}
	info = set_infos[0];
	if (info->check_func == NULL || info->struct_size == 0 ||
	    strcmp(info->name, "jmap") != 0) {
		fprintf(stderr, "settings parser info invalid\n");
		dlclose(handle);
		return 1;
	}
	printf("settings module ABI OK (version=%s, name=%s)\n",
	       *version, info->name);
	dlclose(handle);
	return 0;
}
