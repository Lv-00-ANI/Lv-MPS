#!/usr/bin/env bash
# Build (if needed) and run the port probes against the real ABI adapter.
# Usage: run_real_adapter_probes.sh <build-dir> <v111-lib> <fixture-dir> [probe...]
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
BUILD="${1:-/var/tmp/lv-mps-m0v-real-probes}"
LIB="${2:-/var/tmp/lv-mps-m0v/real/build/v111/liblvmps_v111.a}"
FIX="${3:-/var/tmp/lv-mps-m0v/real/build/v111/tests/fixtures}"
shift 3 2>/dev/null || true
PROBES="${*:-arena handle gate fault loader}"
export LVMPS_V111_FIXTURE_DIR="$FIX"
cd "$ROOT" || exit 1
make -s -C tests/v111/independent real REAL_LIB="$LIB" BUILD="$BUILD" || exit 1
rc=0
for p in $PROBES; do
  echo "=== $p"
  "$BUILD/probes/${p}_probe"
  r=$?
  echo "exit=$r"
  if [ "$r" -ne 0 ]; then rc="$r"; fi
done
exit "$rc"
