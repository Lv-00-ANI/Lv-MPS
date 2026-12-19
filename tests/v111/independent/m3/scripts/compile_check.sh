#!/usr/bin/env bash
# Compile (but do not run) all M3 probes against the real libraries.
# Usage: compile_check.sh [build-dir]   (default /var/tmp/lv-mps-m3v/lib)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M3="$ROOT/tests/v111/independent/m3"
LIBDIR="${1:-/var/tmp/lv-mps-m3v/lib/v111}"
OUT="${2:-/var/tmp/lv-mps-m3v/probe-compile-check}"
mkdir -p "$OUT"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M3/probes"
PY_LDFLAGS="$(python3-config --embed --ldflags)"
LINK="-Wl,--whole-archive $LIBDIR/liblvmps_v111.a $LIBDIR/libcic.a -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $PY_LDFLAGS"
COMMON="$M3/probes/m3_fixture.c $M3/probes/m3_helpers.c $M3/probes/m3_model.c $M3/probes/m3_build.c $M3/probes/m3_services.c $M3/probes/m3_proto_model.c $M3/probes/m3_unit_model.c $M3/probes/m3_probe_common.c"
fail=0
for src in "$M3"/probes/m3_p[0-9]*.c; do
    id="$(basename "$src" .c)"
    if ! cc $CFLAGS "$src" $COMMON $LINK -o "$OUT/$id"; then
        echo "COMPILE_FAIL: $id"; fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "M3 compile check OK"
exit "$fail"
