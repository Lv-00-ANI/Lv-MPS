#!/usr/bin/env bash
# Manual compile of one WP-08 probe against a private BUILD.
# Usage: compile_probe.sh <build-root> <probe-basename> [out-dir]
set -euo pipefail
BUILD_ROOT="${1:?build root}"
NAME="${2:?probe basename}"
OUT="${3:-/var/tmp/lv-mps-m10-wp08-probes}"
ROOT="${WP08_ROOT:-/mnt/c/Users/xingg/Desktop/lv-MPS}"
LIB="$BUILD_ROOT/v111"
WP="$ROOT/tests/v111/independent/m10/wp08/probes"
M4="$ROOT/tests/v111/independent/m4/probes"
mkdir -p "$OUT"
PY="$(python3-config --embed --ldflags)"
gcc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter \
  -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" -I"$WP" -I"$M4" \
  "$WP/$NAME.c" "$WP/wp08_common.c" "$WP/wp08_env.c" \
  "$M4/m4_fixture.c" "$M4/m4_helpers.c" "$M4/m4_model.c" \
  "$M4/m4_user_providers.c" "$M4/m4_probe_common.c" \
  -Wl,--whole-archive "$LIB/liblvmps_v111.a" "$LIB/libcic.a" -Wl,--no-whole-archive \
  -rdynamic -pthread -ldl -lm $PY -o "$OUT/$NAME"
echo "built $OUT/$NAME"
