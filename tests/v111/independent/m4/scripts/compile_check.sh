#!/usr/bin/env bash
# Compile (but do not run) all M4 probes against the real libraries.
# Usage: compile_check.sh [build-dir]   (default /var/tmp/lv-mps-m4v/lib)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M4="$ROOT/tests/v111/independent/m4"
LIBDIR="${1:-/var/tmp/lv-mps-m4v/lib/v111}"
OUT="${2:-/var/tmp/lv-mps-m4v/probe-compile-check}"
mkdir -p "$OUT"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M4/probes"
PY_LDFLAGS="$(python3-config --embed --ldflags 2>/dev/null || true)"
LINK="-Wl,--whole-archive $LIBDIR/liblvmps_v111.a $LIBDIR/libcic.a -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $PY_LDFLAGS"
fail=0
EXTRA=""
for e in m4_fixture.c m4_helpers.c m4_model.c m4_user_providers.c m4_binding_oracle.c m4_probe_common.c; do
    [ -f "$M4/probes/$e" ] && EXTRA="$EXTRA $M4/probes/$e"
done
for src in "$M4"/probes/m4_p[0-9]*.c; do
    [ -f "$src" ] || continue
    id="$(basename "$src" .c)"
    if ! cc $CFLAGS "$src" $EXTRA $LINK -o "$OUT/$id"; then
        echo "COMPILE_FAIL: $id"; fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "M4 compile check OK"
exit "$fail"