#!/usr/bin/env bash
# GCC static analyzer pass over the JMAP sources (Docker/Ubuntu 26.04).
# Dovecot headers require GNU C extensions; analyzer malloc-leak warnings are
# disabled because Dovecot owns allocation via memory pools.
set -euo pipefail

cd "$(dirname "$0")/.."

for source in src/jmap-*.c; do
  printf 'ANALYZE %s\n' "$source"
  gcc -std=gnu99 -DHAVE_CONFIG_H -I/usr/include/dovecot -Isrc \
    -fanalyzer -Wno-analyzer-malloc-leak -Wall -Wextra -Werror \
    -fsyntax-only "$source"
done
printf 'PASS static analysis\n'
