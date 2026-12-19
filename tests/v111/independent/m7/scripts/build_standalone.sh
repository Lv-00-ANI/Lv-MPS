#!/usr/bin/env bash
# Standalone M7 build (does not modify or depend on the Makefile).
# Compiles src/v111/**.c (excluding plugins/**), external CIC (read-only) into
# libcic.a, the C business example, and the M7 unit/negative/adversarial tests
# plus independent M7 probes, all with python3-config --embed flags.
# Usage: build_standalone.sh [BUILD_DIR] [--lib-only]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
cd "$ROOT"
BUILD="${1:-/var/tmp/lv-mps-m7}"
LIB_ONLY=0
[ "${2:-}" = "--lib-only" ] && LIB_ONLY=1
PYINC="$(python3-config --includes)"
PYEMBED="$(python3-config --embed --ldflags)"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Iexternal/level-cic-kernel/src $PYINC"
TESTCFLAGS="$CFLAGS -Itests/v111"
CIC_ROOT="external/level-cic-kernel"
V="$BUILD/v111"
mkdir -p "$V/obj" "$V/tests/unit" "$V/tests/negative" "$V/tests/adversarial" "$V/examples" "$BUILD/logs"
LOG="$BUILD/logs/compile.log"
: > "$LOG"
# M7 standalone build intentionally compiles only the bridge and the fixed-point
# / cell / gate dependencies it uses, so it is independent of other lanes that
# may be mid-edit in the full tree. Build integration (Makefile) compiles the
# whole src/v111 tree.
SRCS="src/v111/abi/contract.c src/v111/fp/arena.c src/v111/fp/clock.c src/v111/fp/handle.c src/v111/fp/judge.c src/v111/kernel/cell/cell_core.c src/v111/kernel/cell/fault_log.c src/v111/kernel/cell/gate.c"
for f in src/v111/kernel/bridge/*.c; do SRCS="$SRCS $f"; done
OBJS=""
for f in $SRCS; do
  o="$V/obj/$(echo "$f" | sed 's|/|_|g; s|\.c$|.o|')"
  OBJS="$OBJS $o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
    echo "CC $f" >> "$LOG"
    gcc $CFLAGS -c "$f" -o "$o" >> "$LOG" 2>&1 || { echo "COMPILE FAIL $f" >&2; tail -80 "$LOG" >&2; exit 1; }
  fi
done
rm -f "$V/liblvmps_v111.a"
ar rcs "$V/liblvmps_v111.a" $OBJS >> "$LOG" 2>&1
# external CIC is not required by the M7 bridge slice; keep an empty archive so
# link lines stay uniform with build integration.
rm -f "$V/libcic.a"
ar rcs "$V/libcic.a" >> "$LOG" 2>&1
if [ "$LIB_ONLY" = 1 ]; then
  echo "[m7] lib built: $V/liblvmps_v111.a"
  exit 0
fi
# C business example (.so resolves lvmps_bridge_value_* from host at load)
gcc -std=c17 -O2 -g -Wall -Wextra -Werror -fPIC -shared -Iinclude -Isrc/v111 \
  examples/v111/python/c_business.c -o "$V/examples/c_business.so" >> "$LOG" 2>&1 || { echo "COMPILE FAIL c_business" >&2; tail -80 "$LOG" >&2; exit 1; }
LINK="-Wl,--whole-archive $V/liblvmps_v111.a $V/libcic.a -Wl,--no-whole-archive -rdynamic $PYEMBED -ldl -lm -pthread"
DEFS="-DLVMPS_V111_BUILD_DIR=\"$V\" -DLVMPS_V111_KPLUG_DIR=\"$V/kplug\""
EX=""
[ -d examples/v111/python ] && EX="$(cd examples/v111/python && pwd)"
DEFS="$DEFS -DLVMPS_M7_EXAMPLE_DIR=\"$EX\""
run_tests() {
  suite="$1"; shift
  for f in "$@"; do
    [ -f "$f" ] || continue
    name="$(basename "$f" .c)"
    gcc $TESTCFLAGS $DEFS "$f" $LINK -o "$V/tests/$suite/$name" >> "$LOG" 2>&1 || { echo "COMPILE FAIL $f" >&2; tail -80 "$LOG" >&2; exit 1; }
  done
}
run_tests unit tests/v111/unit/m7_bridge_*.c
run_tests negative tests/v111/negative/neg_m7_bridge_*.c
run_tests adversarial tests/v111/adversarial/adv_m7_bridge_*.c
# independent probes (own runner; compiled here)
mkdir -p "$V/independent"
for f in tests/v111/independent/m7/probes/m7v_*.c; do
  [ -f "$f" ] || continue
  name="$(basename "$f" .c)"
  gcc $TESTCFLAGS $DEFS "$f" $LINK -o "$V/independent/$name" >> "$LOG" 2>&1 || { echo "COMPILE FAIL $f" >&2; tail -80 "$LOG" >&2; exit 1; }
done
echo "[m7] standalone build complete: $BUILD"
