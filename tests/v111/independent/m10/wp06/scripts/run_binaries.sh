#!/usr/bin/env bash
set -uo pipefail
BIN="${1:-/var/tmp/wp06v-bin}"
OUT="${2:-/var/tmp}"
for p in wp06_p01_gate_observer wp06_p02_bridge_capacity wp06_p03_hotpath; do
  echo "==== $p"
  timeout 120 "$BIN/$p" > "$OUT/wp06v-$p.log" 2>&1
  echo "RC=$?"
  grep -E '"status": "fail"|"status": "blocked"|summary' "$OUT/wp06v-$p.log" | tail -25 || true
done
