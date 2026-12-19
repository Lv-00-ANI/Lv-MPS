#!/usr/bin/env bash
# Compile (but do not run) all M7V C probes against the real libraries.
# Usage: compile_check.sh [build-dir]   (default /var/tmp/lv-mps-m7v/lib)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M7V="$ROOT/tests/v111/independent/m7v"
LIBDIR="${1:-/var/tmp/lv-mps-m7v/lib/v111}"
OUT="${2:-/var/tmp/lv-mps-m7v/probe-compile-check}"
mkdir -p "$OUT"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$ROOT/src/v111 -I$M7V/probes $(python3-config --includes)"
PY_LDFLAGS="$(python3-config --embed --ldflags 2>/dev/null || true)"
LINK="-Wl,--whole-archive $LIBDIR/liblvmps_v111.a $LIBDIR/libcic.a -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $PY_LDFLAGS"
fail=0
for src in "$M7V"/probes/m7v_p0*.c; do
    [ -f "$src" ] || continue
    id="$(basename "$src" .c)"
    if ! cc $CFLAGS "$src" "$M7V/probes/m7v_helpers.c" "$M7V/probes/m7v_probe_common.c" $LINK -o "$OUT/$id"; then
        echo "COMPILE_FAIL: $id"; fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "M7V compile check OK"
exit "$fail"
