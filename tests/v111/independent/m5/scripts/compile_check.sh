#!/usr/bin/env bash
# M5 independent probe compile self-check (private BUILD under /var/tmp).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
BUILD="${1:-/var/tmp/lv-mps-m5v/lib}"
OUT="${2:-/var/tmp/lv-mps-m5v/bin}"
CC="${CC:-cc}"
HERE="$ROOT/tests/v111/independent/m5/probes"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread"
INC="-I$ROOT/include -I$HERE"
LIB="$BUILD/v111/liblvmps_v111.a"
CIC="$BUILD/v111/libcic.a"
PYLDFLAGS="$(python3-config --embed --ldflags 2>/dev/null || true)"
LDLIBS="-Wl,--whole-archive $LIB $CIC -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $PYLDFLAGS"
COMMON="$HERE/m5_probe_common.c $HERE/m5_model.c $HERE/m5_deps_fixture.c"
[ -f "$HERE/m5_effect_double.c" ] && COMMON="$COMMON $HERE/m5_effect_double.c"
[ -f "$HERE/m5_rev_fixture.c" ] && COMMON="$COMMON $HERE/m5_rev_fixture.c"
mkdir -p "$OUT" || exit 1
rc=0
for src in "$HERE"/m5_p0*.c; do
  [ -f "$src" ] || continue
  name="$(basename "$src" .c)"
  # shellcheck disable=SC2086
  if ! "$CC" $CFLAGS $INC "$src" $COMMON $LDLIBS -o "$OUT/$name"; then
    echo "COMPILE FAIL $name"
    rc=1
  else
    echo "COMPILE OK $name"
  fi
done
exit $rc
