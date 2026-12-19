#!/usr/bin/env bash
# Build M8 independent probes against a v111 library in a private BUILD.
# Usage: build_probe.sh <lib-build-root> <out-dir> <probe-basename>...
#   <lib-build-root> is the directory containing v111/liblvmps_v111.a (e.g. /var/tmp/lv-mps-m8v/lib).
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
BUILD="${1:-/var/tmp/lv-mps-m8v/lib}"
OUT="${2:-/var/tmp/lv-mps-m8v/bin}"
shift 2 || true
PROBES="$ROOT/tests/v111/independent/m8/probes"
M1P="$ROOT/tests/v111/independent/m1/probes"
mkdir -p "$OUT"
PYLIB="$(python3-config --embed --ldflags 2>/dev/null || true)"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror"
rc=0
cc $CFLAGS -I"$ROOT/include" -I"$PROBES" "$PROBES/m8v_child.c" -o "$OUT/m8v_child" || { echo "[build] FAIL m8v_child"; exit 1; }
cc $CFLAGS -I"$ROOT/include" -I"$PROBES" -I"$ROOT/src/v111" -c "$PROBES/m8v_fixture.c" -o "$OUT/m8v_fixture.o" || rc=1
cc $CFLAGS -I"$ROOT/include" -I"$PROBES" -I"$ROOT/src/v111" -c "$PROBES/m8v_model.c" -o "$OUT/m8v_model.o" || rc=1
cc $CFLAGS -shared -fPIC -I"$ROOT/include" -I"$PROBES" "$PROBES/m8v_introspect.c" -ldl -o "$OUT/libm8v_obs.so" || rc=1
need_m1=0
for name in "$@"; do [ "$name" = "m8v_p03_hotpath" ] && need_m1=1; done
if [ "$need_m1" = "1" ]; then
  for f in m1_fixture m1_helpers m1_model m1_probe_common; do
    cc -std=c17 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-error -D_GNU_SOURCE -I"$ROOT/include" -I"$M1P" -c "$M1P/${f}.c" -o "$OUT/${f}.o" || rc=1
  done
fi
for name in "$@"; do
  src="$PROBES/${name}.c"
  out="$OUT/${name}"
  rm -f "$out"
  if [ ! -f "$src" ]; then echo "[build] MISSING $name"; rc=1; continue; fi
  extra=""
  if [ "$name" = "m8v_p03_hotpath" ]; then
    extra="-I$M1P $OUT/m1_fixture.o $OUT/m1_helpers.o $OUT/m1_model.o $OUT/m1_probe_common.o -L$OUT -lm8v_obs -Wl,-rpath,$OUT"
  elif [ "$name" = "m8v_p04_obs" ]; then
    extra="-L$OUT -lm8v_obs -Wl,-rpath,$OUT"
  fi
  if ! cc $CFLAGS -I"$ROOT/include" -I"$PROBES" -I"$ROOT/src/v111" \
      "$src" "$OUT/m8v_fixture.o" "$OUT/m8v_model.o" $extra \
      -Wl,--whole-archive "$BUILD/v111/liblvmps_v111.a" "$BUILD/v111/libcic.a" -Wl,--no-whole-archive \
      -rdynamic -ldl -lm -pthread $PYLIB -o "$out"; then
    echo "[build] FAIL $name"; rc=1; continue
  fi
  chmod +x "$out" 2>/dev/null || true
  echo "[build] OK $name"
done
if [ -f "$PROBES/m8v_p03_hotpath.c" ] && [ "$need_m1" = "1" ]; then
  if cc $CFLAGS -DM8V_NO_OBS -I"$ROOT/include" -I"$PROBES" -I"$ROOT/src/v111" -I"$M1P" \
      "$PROBES/m8v_p03_hotpath.c" "$OUT/m8v_fixture.o" "$OUT/m8v_model.o" \
      "$OUT/m1_fixture.o" "$OUT/m1_helpers.o" "$OUT/m1_model.o" "$OUT/m1_probe_common.o" \
      -Wl,--whole-archive "$BUILD/v111/liblvmps_v111.a" "$BUILD/v111/libcic.a" -Wl,--no-whole-archive \
      -rdynamic -ldl -lm -pthread $PYLIB -o "$OUT/m8v_p03_clean"; then
    echo "[build] OK m8v_p03_clean";
  else
    echo "[build] FAIL m8v_p03_clean"; rc=1;
  fi
fi
exit $rc
