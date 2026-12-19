#!/usr/bin/env bash
# Quick model self-test runner (development smoke only; evidence runner is run_all.py).
set -u
BUILD="${1:-/var/tmp/lv-mps-m0v-probes}"
fail=0
for p in arena handle gate fault loader; do
  echo "=== ${p}"
  "${BUILD}/probes/${p}_probe"
  rc=$?
  echo "exit=${rc}"
  if [ "${rc}" -ne 0 ]; then fail=1; fi
done
exit "${fail}"
