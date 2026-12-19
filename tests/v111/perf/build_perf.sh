#!/usr/bin/env bash
# Build the M8.B perf harness against an existing v1.11 build directory.
# Usage: build_perf.sh [BUILD_DIR]   (default /var/tmp/lv-mps-m8b)
# Does not modify Makefile; uses the already-built liblvmps_v111.a/libcic.a.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$ROOT"
BUILD="${1:-/var/tmp/lv-mps-m8b}"
V="$BUILD/v111"
OUT="$V/perf"
[ -f "$V/liblvmps_v111.a" ] || { echo "missing $V/liblvmps_v111.a (run make v111-plugins first)" >&2; exit 1; }
[ -f "$V/libcic.a" ] || { echo "missing $V/libcic.a" >&2; exit 1; }
mkdir -p "$OUT"
PYINC="$(python3-config --includes)"
PYEMBED="$(python3-config --embed --ldflags)"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Itests/v111 -Iexternal/level-cic-kernel/src $PYINC"
LINK="-Wl,--whole-archive $V/liblvmps_v111.a $V/libcic.a -Wl,--no-whole-archive -rdynamic $PYEMBED -ldl -lm -pthread"
OBS_WRAP="-Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free -Wl,--wrap=aligned_alloc -Wl,--wrap=posix_memalign -Wl,--wrap=strdup -Wl,--wrap=strndup -Wl,--wrap=clock_gettime -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_mutex_unlock"
gcc $CFLAGS tests/v111/perf/m8_perf_bench.c $LINK -o "$OUT/m8_perf_bench_lat"
gcc $CFLAGS -DM8_OBSERVER tests/v111/perf/m8_perf_bench.c tests/v111/perf/m8_perf_obs.c $OBS_WRAP $LINK -o "$OUT/m8_perf_bench_obs"
echo "[perf] built: $OUT/m8_perf_bench_lat $OUT/m8_perf_bench_obs"
