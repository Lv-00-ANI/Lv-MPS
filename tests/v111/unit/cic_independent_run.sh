#!/usr/bin/env bash
# Independent build and test for the lv-MPS CIC front end / decider (M1.2).
#
# This script deliberately does NOT use the repository Makefile or libcic.a:
# it copies the read-only external CIC sources into a private build directory
# under /var/tmp, compiles the 20 CIC production sources with CIC's own C11
# flags, compiles the only lv-MPS objects the adapter needs (contract helpers,
# arena, clock, judge) plus src/v111/cic/*.c, and then builds and runs:
#
#   tests/v111/unit/cic_*_test.c            (unit; exit 0 = pass)
#   tests/v111/negative/neg_cic_*.c         (negative protocol; exact code/reason)
#   tests/v111/adversarial/adv_cic_*.c      (adversarial; exit 0 = no counterexample)
#
# It never writes to external/ and never invokes git in external/. The CIC
# kernel stays read-only; only the /var/tmp copy is compiled.
#
# Usage:  bash tests/v111/unit/cic_independent_run.sh
#         BUILD=/var/tmp/my-dir bash tests/v111/unit/cic_independent_run.sh
# Exit:   0 all passed; 1 failure; 2 configuration/setup error.
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD="${BUILD:-/var/tmp/lv-mps-cic-independent}"
CC="${CC:-gcc}"
CIC_SRC="$REPO/external/level-cic-kernel/src"
TIMEOUT="${CIC_TEST_TIMEOUT:-60}"

if [ ! -d "$CIC_SRC" ] || [ ! -f "$CIC_SRC/term.c" ]; then
    echo "[cic-indep] ERROR: external CIC sources not found at $CIC_SRC" >&2
    exit 2
fi
if ! command -v "$CC" >/dev/null 2>&1; then
    echo "[cic-indep] ERROR: compiler $CC not found" >&2
    exit 2
fi

rm -rf "$BUILD"
mkdir -p "$BUILD/cic-src" "$BUILD/obj" "$BUILD/v111" "$BUILD/tests"
# Read-only copy of the user-maintained CIC sources (production sources only).
cp -a "$CIC_SRC/." "$BUILD/cic-src/"

CIC_CFLAGS="-std=c11 -O2 -g -Wall -Wextra -Werror -pedantic -I$BUILD/cic-src"
V111_CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -I$REPO/include -I$REPO/src/v111 -I$REPO/tests/v111 -I$BUILD/cic-src"

echo "[cic-indep] repo=$REPO"
echo "[cic-indep] build=$BUILD"
echo "[cic-indep] cc=$($CC --version | head -1)"
echo "[cic-indep] CIC sources: $(ls "$BUILD/cic-src"/*.c | wc -l) (copied read-only from external/)"

# 1. CIC production sources (C11, no LZ2_TEST_BUILD, no POSIX macro needed).
for f in "$BUILD/cic-src"/*.c; do
    "$CC" $CIC_CFLAGS -c "$f" -o "$BUILD/obj/cic_$(basename "$f" .c).o" || exit 2
done

# 2. lv-MPS objects needed by the adapter/tests (fixed point + contract helpers).
for f in abi/contract.c fp/arena.c fp/clock.c fp/judge.c; do
    "$CC" $V111_CFLAGS -c "$REPO/src/v111/$f" -o "$BUILD/v111/$(basename "$f" .c).o" || exit 2
done
for f in "$REPO"/src/v111/cic/*.c; do
    "$CC" $V111_CFLAGS -c "$f" -o "$BUILD/v111/$(basename "$f" .c).o" || exit 2
done

LIBS="$BUILD/v111/cic_*.o $BUILD/v111/contract.o $BUILD/v111/arena.o $BUILD/v111/clock.o $BUILD/v111/judge.o $BUILD/obj/cic_*.o"

pass=0
fail=0
total=0

build_test() { # $1 = source path, $2 = output path
    "$CC" $V111_CFLAGS -c "$1" -o "$2.o" 2>"$2.cerr" || return 1
    "$CC" -pthread -o "$2" "$2.o" $LIBS -lm 2>>"$2.cerr" || return 1
    return 0
}

for t in "$REPO"/tests/v111/unit/cic_*_test.c; do
    [ -f "$t" ] || continue
    total=$((total + 1))
    name=$(basename "$t" .c)
    if ! build_test "$t" "$BUILD/tests/$name"; then
        echo "FAIL unit/$name (compile/link)"; head -5 "$BUILD/tests/$name.cerr"; fail=$((fail + 1)); continue
    fi
    if timeout "$TIMEOUT" "$BUILD/tests/$name" >"$BUILD/tests/$name.out" 2>&1; then
        echo "PASS unit/$name"; pass=$((pass + 1))
    else
        echo "FAIL unit/$name"; tail -5 "$BUILD/tests/$name.out"; fail=$((fail + 1))
    fi
done

for t in "$REPO"/tests/v111/negative/neg_cic_*.c; do
    [ -f "$t" ] || continue
    total=$((total + 1))
    name=$(basename "$t" .c)
    if ! build_test "$t" "$BUILD/tests/$name"; then
        echo "FAIL negative/$name (compile/link)"; head -5 "$BUILD/tests/$name.cerr"; fail=$((fail + 1)); continue
    fi
    out=$(timeout "$TIMEOUT" "$BUILD/tests/$name" 2>&1); rc=$?
    expect=$(head -1 "$t" | sed -n 's/.*reason=\([A-Z_0-9]*\).*/\1/p')
    line=$(printf '%s\n' "$out" | grep '^LVMPS-NEG-RESULT ' || true)
    if [ "$rc" = "1" ] && [ -n "$expect" ] && [ "$line" = "LVMPS-NEG-RESULT exit=1 reason=$expect side_effect=0" ]; then
        echo "PASS negative/$name (exit=1 reason=$expect)"
        pass=$((pass + 1))
    else
        echo "FAIL negative/$name (rc=$rc expect=$expect)"
        printf '%s\n' "$out" | tail -5
        fail=$((fail + 1))
    fi
done

for t in "$REPO"/tests/v111/adversarial/adv_cic_*.c; do
    [ -f "$t" ] || continue
    total=$((total + 1))
    name=$(basename "$t" .c)
    if ! build_test "$t" "$BUILD/tests/$name"; then
        echo "FAIL adversarial/$name (compile/link)"; head -5 "$BUILD/tests/$name.cerr"; fail=$((fail + 1)); continue
    fi
    if timeout "$TIMEOUT" "$BUILD/tests/$name" >"$BUILD/tests/$name.out" 2>&1; then
        echo "PASS adversarial/$name"; pass=$((pass + 1))
    else
        echo "FAIL adversarial/$name"; tail -6 "$BUILD/tests/$name.out"; fail=$((fail + 1))
    fi
done

echo "[cic-indep] summary total=$total passed=$pass failed=$fail"
if [ "$total" -eq 0 ]; then
    echo "[cic-indep] ERROR: no tests discovered" >&2
    exit 2
fi
[ "$fail" -eq 0 ] || exit 1
exit 0
