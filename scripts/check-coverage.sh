#!/usr/bin/env bash
# Build with gcov instrumentation, run CTest + synthetic integration suite,
# and enforce a real line-coverage floor on the JMAP core sources.
set -euo pipefail

cd "$(dirname "$0")/.."

COV_BUILD="${COV_BUILD:-build-coverage}"
MIN_COVERAGE="${MIN_COVERAGE:-90}"

cmake -S . -B "$COV_BUILD" -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="--coverage -O0" -DJMAP_GCOV_CHILD=ON >/dev/null
cmake --build "$COV_BUILD" --parallel >/dev/null
ctest --test-dir "$COV_BUILD" --output-on-failure

DESTDIR=/tmp/jmap-cov-stage cmake --install "$COV_BUILD" >/dev/null
mkdir -p /usr/lib/dovecot/modules/settings /etc/dovecot/conf.d
cp /tmp/jmap-cov-stage/usr/lib/dovecot/modules/settings/lib25_jmap_settings.so \
  /usr/lib/dovecot/modules/settings/
cp /tmp/jmap-cov-stage/etc/dovecot/conf.d/95-jmap.conf \
  /etc/dovecot/conf.d/95-jmap.conf
# Isolate storage-child counter dumps per run so interrupted or concurrent
# runs cannot merge stale gcda files into this build.
GCOV_CHILD_DIR="$(mktemp -d /tmp/jmap-gcov-XXXXXX)"
# Storage children dump counters after dropping privileges to the synthetic
# user, so the per-run prefix directory must be writable by that user.
chmod 0777 "$GCOV_CHILD_DIR"
GCOV_FLAT=""
cleanup() {
  rm -rf "${GCOV_FLAT:-}" "$GCOV_CHILD_DIR" "${GCOV_CHILD_DIR}.lock"
}
trap cleanup EXIT

if python3 -m pytest --version >/dev/null 2>&1; then
  JMAP_GCOV_PREFIX="$GCOV_CHILD_DIR" JMAP_BUILD_DIR="$COV_BUILD" \
    python3 -m pytest -q tests/integration
fi

# Merge serialized storage-child counter dumps into the main build gcda files.
GCOV_FLAT="$(mktemp -d /tmp/jmap-gcov-flat-XXXXXX)"
while IFS= read -r -d '' child_gcda; do
  base="$(basename "$child_gcda")"
  if [[ -f "$COV_BUILD/CMakeFiles/jmap-core.dir/src/$base" ]]; then
    cp "$child_gcda" "$GCOV_FLAT/$base"
  fi
done < <(find "$GCOV_CHILD_DIR" -name '*.gcda' -print0)
if [[ -n "$(ls -A "$GCOV_FLAT")" ]]; then
  gcov-tool merge -o "$COV_BUILD/CMakeFiles/jmap-core.dir/src" \
    "$GCOV_FLAT" "$COV_BUILD/CMakeFiles/jmap-core.dir/src"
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
        count = parts[0].strip().rstrip('*')
        if count == "-":
            continue
        total += 1
        try:
            if int(count) > 0:
                hit += 1
        except ValueError:
            pass  # ##### or =====
pct = 100.0 * hit / total if total else 0.0
print(f"coverage: {hit}/{total} lines ({pct:.1f}%), floor {minimum:.1f}%")
sys.exit(0 if pct >= minimum else 1)
PY
)
