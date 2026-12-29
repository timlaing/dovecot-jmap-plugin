#!/usr/bin/env bash
# Build with gcov instrumentation, run CTest + synthetic integration suite,
# and enforce a real line-coverage floor on the JMAP core sources.
set -euo pipefail

cd "$(dirname "$0")/.."

COV_BUILD="${COV_BUILD:-build-coverage}"
MIN_COVERAGE="${MIN_COVERAGE:-25}"

cmake -S . -B "$COV_BUILD" -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="--coverage -O0" >/dev/null
cmake --build "$COV_BUILD" --parallel >/dev/null
ctest --test-dir "$COV_BUILD" --output-on-failure

DESTDIR=/tmp/jmap-cov-stage cmake --install "$COV_BUILD" >/dev/null
mkdir -p /usr/lib/dovecot/modules/settings /etc/dovecot/conf.d
cp /tmp/jmap-cov-stage/usr/lib/dovecot/modules/settings/lib25_jmap_settings.so \
  /usr/lib/dovecot/modules/settings/
cp /tmp/jmap-cov-stage/etc/dovecot/conf.d/95-jmap.conf \
  /etc/dovecot/conf.d/95-jmap.conf
if python3 -m pytest --version >/dev/null 2>&1; then
  JMAP_BUILD_DIR="$COV_BUILD" python3 -m pytest -q tests/integration
fi

(
  cd "$COV_BUILD"
  mapfile -t gcda_files < <(find CMakeFiles/jmap-core.dir/src -name '*.gcda' | sort)
  gcov "${gcda_files[@]}" >/dev/null 2>&1
  python3 - "$MIN_COVERAGE" <<'PY'
import glob, sys
minimum = float(sys.argv[1])
total = hit = 0
for path in sorted(glob.glob("jmap-*.c.gcov")):
    for line in open(path, errors="ignore"):
        parts = line.split(":", 2)
        if len(parts) < 3:
            continue
        count = parts[0].strip()
        if count == "-":
            continue
        total += 1
        if count.isdigit() and int(count) > 0:
            hit += 1
pct = 100.0 * hit / total if total else 0.0
print(f"coverage: {hit}/{total} lines ({pct:.1f}%), floor {minimum:.1f}%")
sys.exit(0 if pct >= minimum else 1)
PY
)
