/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef void (*jmap_lifecycle_func_t)(void);

int main(int argc, char **argv)
{
  void *handle;
  void *init_symbol;
  void *deinit_symbol;
  const char **version;
  jmap_lifecycle_func_t init_fn;
  jmap_lifecycle_func_t deinit_fn;

  if (argc != 2) {
    fprintf(stderr, "usage: %s <module.so>\n", argv[0]);
    return 2;
  }

  handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (handle == NULL) {
    fprintf(stderr, "dlopen(%s): %s\n", argv[1], dlerror());
    return 1;
  }

  version = (const char **)dlsym(handle, "jmap_plugin_version");
  init_symbol = dlsym(handle, "jmap_plugin_init");
  deinit_symbol = dlsym(handle, "jmap_plugin_deinit");
  memcpy(&init_fn, &init_symbol, sizeof(init_fn));
  memcpy(&deinit_fn, &deinit_symbol, sizeof(deinit_fn));
  if (version == NULL || *version == NULL || (*version)[0] == '\0' ||
      init_symbol == NULL || deinit_symbol == NULL) {
    fprintf(stderr, "module is missing Dovecot plugin ABI symbols\n");
    dlclose(handle);
    return 1;
  }

  init_fn();
  deinit_fn();
  printf("module ABI OK (version=%s)\n", *version);
  dlclose(handle);
  return 0;
}
