#!/usr/bin/env bash
# Compile (but do not run) all M1 probes against the real libraries.
# Usage: compile_check.sh [build-dir]   (default /var/tmp/lv-mps-m1v/lib)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M1="$ROOT/tests/v111/independent/m1"
LIBDIR="${1:-/var/tmp/lv-mps-m1v/lib/v111}"
OUT="${2:-/var/tmp/lv-mps-m1v/probe-compile-check}"
mkdir -p "$OUT"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M1/probes"
LINK="-Wl,--whole-archive $LIBDIR/liblvmps_v111.a $LIBDIR/libcic.a -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm"
fail=0
for src in "$M1"/probes/m1_p[0-9]*.c; do
    id="$(basename "$src" .c)"
    if ! cc $CFLAGS "$src" "$M1/probes/m1_fixture.c" "$M1/probes/m1_helpers.c" "$M1/probes/m1_model.c" "$M1/probes/m1_probe_common.c" $LINK -o "$OUT/$id"; then
        echo "COMPILE_FAIL: $id"; fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "M1 compile check OK"
exit "$fail"
