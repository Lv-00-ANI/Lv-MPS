#!/usr/bin/env bash
# Build M6c independent probes against the v111 library in a private BUILD.
# Usage: build_probe.sh <build-root> <out-dir> <probe-basename>...
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
BUILD="${1:-/var/tmp/lv-mps-m6cv/lib}"
OUT="${2:-/var/tmp/lv-mps-m6cv/bin}"
shift 2 || true
mkdir -p "$OUT"
PYLIB="$(python3-config --embed --ldflags 2>/dev/null || true)"
rc=0
for name in "$@"; do
  src="$ROOT/tests/v111/independent/m6c/probes/${name}.c"
  out="$OUT/${name}"
  rm -f "$out"
  if ! cc -std=c17 -O2 -g -Wall -Wextra -Werror -I"$ROOT/include" -I"$ROOT/tests/v111/independent/m6c/probes" \
      "$src" "$ROOT/tests/v111/independent/m6c/probes/m6cv_model.c" "$ROOT/tests/v111/independent/m6c/probes/m6cv_fixture.c" \
      -Wl,--whole-archive "$BUILD/v111/liblvmps_v111.a" "$BUILD/v111/libcic.a" -Wl,--no-whole-archive \
      -rdynamic -ldl -lm -pthread $PYLIB -o "$out"; then
    echo "[build] FAIL $name"; rc=1; continue
  fi
  chmod +x "$out" 2>/dev/null || true
  echo "[build] OK $name"
done
exit $rc