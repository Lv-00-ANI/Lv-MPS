#!/usr/bin/env bash
# M6b independent probe compile self-check (task-50). Builds probes into /var/tmp
# against a private v111 BUILD; never writes repository build artifacts.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
INDEP="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$INDEP/../../../.." && pwd)"
BUILD_ROOT="${M6B_BUILD_ROOT:-/var/tmp/lv-mps-m6bv-compile}"
cd "$ROOT" || exit 1
make -s -j8 BUILD="$BUILD_ROOT/lib" v111-build v111-cic v111-plugins >/dev/null || {
  echo "COMPILE_FAIL: library build failed"; exit 1;
}
LIB="$BUILD_ROOT/lib/v111/liblvmps_v111.a"
CIC="$BUILD_ROOT/lib/v111/libcic.a"
PYLD="$(python3-config --embed --ldflags 2>/dev/null || true)"
mkdir -p "$BUILD_ROOT/probes"
fail=0
for f in "$INDEP"/probes/m6b_p0*.c; do
  name="$(basename "$f" .c)"
  echo "== compile $name"
  if ! cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter \
      -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" -I"$INDEP/probes" \
      "$f" "$INDEP/probes/m6b_fixture.c" "$INDEP/probes/m6b_helpers.c" \
      "$INDEP/probes/m6b_model.c" "$INDEP/probes/m6b_probe_common.c" \
      -Wl,--whole-archive "$LIB" "$CIC" -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $PYLD \
      -o "$BUILD_ROOT/probes/$name"; then
    fail=1
  fi
done
if [ "$fail" -ne 0 ]; then echo "COMPILE_FAIL"; exit 1; fi
echo "COMPILE_OK"
