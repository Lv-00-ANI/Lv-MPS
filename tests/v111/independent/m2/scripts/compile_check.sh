#!/usr/bin/env bash
# Compile (but do not run) all M2 probes against the real libraries.
# Usage: compile_check.sh [build-dir]   (default /var/tmp/lv-mps-m2v/lib)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M2="$ROOT/tests/v111/independent/m2"
LIBDIR="${1:-/var/tmp/lv-mps-m2v/lib/v111}"
OUT="${2:-/var/tmp/lv-mps-m2v/probe-compile-check}"
mkdir -p "$OUT"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M2/probes"
LINK="-Wl,--whole-archive $LIBDIR/liblvmps_v111.a $LIBDIR/libcic.a -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm"
fail=0
for src in "$M2"/probes/m2_p[0-9]*.c; do
    id="$(basename "$src" .c)"
    if ! cc $CFLAGS "$src" "$M2/probes/m2_fixture.c" "$M2/probes/m2_helpers.c" "$M2/probes/m2_model.c" "$M2/probes/m2_probe_common.c" $LINK -o "$OUT/$id"; then
        echo "COMPILE_FAIL: $id"; fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "M2 compile check OK"
exit "$fail"
