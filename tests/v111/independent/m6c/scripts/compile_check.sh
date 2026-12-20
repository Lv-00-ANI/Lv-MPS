#!/usr/bin/env bash
# M6c independent probe compile check against public headers + a private BUILD.
# Usage: compile_check.sh [build-root]   (default /var/tmp/lv-mps-m6cv/lib)
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
BUILD="${1:-/var/tmp/lv-mps-m6cv/lib}"
OUT="${2:-/var/tmp/lv-mps-m6cv/bin}"
bash "$ROOT/tests/v111/independent/m6c/scripts/build_probe.sh" "$BUILD" "$OUT" \
  m6cv_p01_trust m6cv_p02_xproc m6cv_p03_update m6cv_p04_host m6cv_p05_control m6cv_p06_rebuild