#!/usr/bin/env bash
# Standalone M7 test runner (does not depend on Makefile; uses python3-config
# through build_standalone.sh). Builds, runs M7 unit/negative/adversarial tests
# through the real v1.11 runner (restricted to M7 sources via a temporary test
# root of symlinks), runs independent M7 probes, and writes a log.
# Usage: run_standalone.sh [BUILD_DIR]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
cd "$ROOT"
BUILD="${1:-/var/tmp/lv-mps-m7}"
V="$BUILD/v111"
EX="$(pwd)/examples/v111/python"
export LVMPS_M7_EXAMPLE_DIR="$EX"
export LVMPS_V111_BUILD_DIR="$V"
export LVMPS_V111_KPLUG_DIR="$V/kplug"
export LVMPS_V111_FIXTURE_DIR="$V/tests/fixtures"
mkdir -p "$BUILD/logs"
LOG="$BUILD/logs/tests.log"
: > "$LOG"
bash tests/v111/independent/m7/scripts/build_standalone.sh "$BUILD" >> "$LOG" 2>&1 || { echo "BUILD FAILED" >&2; tail -40 "$LOG" >&2; exit 1; }
M7ROOT="$BUILD/m7root"
rm -rf "$M7ROOT"
mkdir -p "$M7ROOT/tests/v111/unit" "$M7ROOT/tests/v111/negative" "$M7ROOT/tests/v111/adversarial"
ln -s "$ROOT/examples" "$M7ROOT/examples"
for f in tests/v111/unit/m7_bridge_*.c; do [ -f "$f" ] && ln -s "$ROOT/$f" "$M7ROOT/tests/v111/unit/$(basename "$f")"; done
for f in tests/v111/negative/neg_m7_bridge_*.c; do [ -f "$f" ] && ln -s "$ROOT/$f" "$M7ROOT/tests/v111/negative/$(basename "$f")"; done
for f in tests/v111/adversarial/adv_m7_bridge_*.c; do [ -f "$f" ] && ln -s "$ROOT/$f" "$M7ROOT/tests/v111/adversarial/$(basename "$f")"; done
rc=0
echo "=== v111 runner (M7 suites) ===" | tee -a "$LOG"
python3 scripts/run-v111-tests.py --suite all --root "$M7ROOT" --build "$V" --timeout 60 2>&1 | tee -a "$LOG" || rc=1
if [ -f tests/v111/independent/m7/scripts/run_all.py ]; then
  echo "=== independent m7 ===" | tee -a "$LOG"
  python3 tests/v111/independent/m7/scripts/run_all.py "$BUILD" 2>&1 | tee -a "$LOG" || rc=1
fi
rm -rf "$ROOT/examples/v111/python/__pycache__" tests/v111/independent/m7/scripts/__pycache__
exit "$rc"
