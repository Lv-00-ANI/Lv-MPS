#!/usr/bin/env bash
# Usage: run_probe.sh <probe-name> <probe-bin-dir> <kplug-dir> <log-file>
set -uo pipefail
P="$1"; B="$2"; K="$3"; L="$4"
export LVMPS_V111_KPLUG_DIR="$K"
timeout 120 "$B/$P" > "$L" 2>&1
RC=$?
echo "PROBE=$P RC=$RC LOG=$L"
grep -E "\"status\":\"fail\"|\"status\":\"blocked\"|\"summary\"" "$L" || true
