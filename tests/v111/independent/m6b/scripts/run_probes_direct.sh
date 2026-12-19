#!/usr/bin/env bash
# Developer helper: run already-compiled M6b probes directly from the private
# /var/tmp build (no evidence run directory is written). Usage: run_probes_direct.sh 01 04 ...
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
PROBES="${M6B_PROBE_BIN_DIR:-/var/tmp/lv-mps-m6bv-compile/probes}"
KPLUG="${M6B_KPLUG_DIR:-/var/tmp/lv-mps-m6bv-compile/lib/v111/kplug}"
export TMPDIR=/var/tmp
export LVMPS_V111_KPLUG_DIR="$KPLUG"
export LVMPS_M6B_PLUGIN_DIR="$KPLUG"
for n in "$@"; do
  bin="$(ls "$PROBES"/m6b_p"${n}"_* 2>/dev/null | head -1)"
  echo "===== probe $n: $bin"
  "$bin"
  echo "rc=$?"
done
