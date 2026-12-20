#!/usr/bin/env bash
# Build the M10 WP-06 independent probes against a built v111 archive.
# Usage: build_probes.sh <repo-root> <lib-build-dir> <probe-out-dir> [probe ...]
set -euo pipefail
ROOT="$1"; LIBDIR="$2"; OUT="$3"; shift 3 || true
W="$ROOT/tests/v111/independent/m10/wp06"
mkdir -p "$OUT"
PROBES=("$@")
if [ "${#PROBES[@]}" -eq 0 ]; then
  PROBES=(wp06_p01_gate_observer wp06_p02_bridge_capacity wp06_p03_hotpath)
fi
COMMON_FLAGS=(-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
  -D_POSIX_C_SOURCE=200809L -I"$ROOT/include" -I"$ROOT/src/v111" -I"$W/probes")
LIBS=(-Wl,--start-group "$LIBDIR/liblvmps_v111.a" -Wl,--end-group -rdynamic -pthread -ldl -lm)
EMBED="$(python3-config --embed --ldflags)"
for p in "${PROBES[@]}"; do
  echo "==== $p"
  SRC=("$W/probes/$p.c" "$W/probes/wp06_fixture.c" "$W/probes/wp06_probe_common.c")
  if [ "$p" = "wp06_p03_hotpath" ]; then
    cc "${COMMON_FLAGS[@]}"       -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=clock_gettime,--wrap=pthread_mutex_lock,--wrap=pthread_mutex_unlock       "${SRC[@]}" "${LIBS[@]}" $EMBED -o "$OUT/$p"
  else
    cc "${COMMON_FLAGS[@]}" "${SRC[@]}" "${LIBS[@]}" $EMBED -o "$OUT/$p"
  fi
done
echo built
