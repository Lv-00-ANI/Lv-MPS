#!/usr/bin/env bash
# Build the M10 WP-11/12 independent probes against the current v111 archive.
# Usage: build_probes.sh <repo-root> <lib-build-dir> <probe-out-dir>
set -euo pipefail
ROOT="$1"
LIBDIR="$2"
OUT="$3"
W="$ROOT/tests/v111/independent/m10/wp11-12"
mkdir -p "$OUT"
for p in m10_mps28_probe m10_mps22_probe; do
  echo "==== $p"
  cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -I"$W/probes" "$W/probes/$p.c" "$W/probes/m10_fx.c" "$W/probes/m10_probe_common.c" \
    -Wl,--whole-archive "$LIBDIR/liblvmps_v111.a" "$LIBDIR/libcic.a" -Wl,--no-whole-archive \
    -rdynamic -pthread -ldl -lm $(python3-config --embed --ldflags) -o "$OUT/$p"
done
echo built
