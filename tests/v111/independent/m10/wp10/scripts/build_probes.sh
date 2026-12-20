#!/usr/bin/env bash
# Build the M10 WP-10 independent probes against a built v111 archive.
# Usage: build_probes.sh <repo-root> <lib-build-dir> <probe-out-dir> [probe ...]
set -euo pipefail
ROOT="$1"; LIBDIR="$2"; OUT="$3"; shift 3 || true
W="$ROOT/tests/v111/independent/m10/wp10"
mkdir -p "$OUT"
PROBES=("$@")
if [ "${#PROBES[@]}" -eq 0 ]; then
  PROBES=(wp10_p01_dims wp10_p02_transfer_end wp10_p03_persist wp10_p04_race wp10_p05_kplug)
fi
for p in "${PROBES[@]}"; do
  echo "==== $p"
  cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -I"$W/probes" "$W/probes/$p.c" "$W/probes/wp10_fx.c" \
    "$W/probes/wp10_helpers.c" "$W/probes/wp10_probe_common.c" \
    -Wl,--whole-archive "$LIBDIR/liblvmps_v111.a" "$LIBDIR/libcic.a" -Wl,--no-whole-archive \
    -rdynamic -pthread -ldl -lm $(python3-config --embed --ldflags) -o "$OUT/$p"
done
echo built
