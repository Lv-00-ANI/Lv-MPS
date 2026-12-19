#!/usr/bin/env bash
# Verify that the external level-cic-kernel checkout is present and non-empty.
# Read-only: this script never writes to external/ or CIC_ROOT.
# Usage: cic-check.sh [CIC_ROOT]   (default: external/level-cic-kernel)
# Exit 0 if $(CIC_ROOT)/src contains *.c; exit 2 with a CIC-001 pointer otherwise.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CIC_ROOT="${1:-external/level-cic-kernel}"
case "$CIC_ROOT" in
    /*) src="$CIC_ROOT/src" ;;
    *) src="$ROOT/$CIC_ROOT/src" ;;
esac

if [ ! -d "$src" ]; then
    echo "[cic] ERROR: CIC sources not found: $src" >&2
    echo "[cic] external/level-cic-kernel is a read-only external dependency (CIC-001)." >&2
    echo "[cic] See docs/proposals/CIC-001-cic-kernel-requirements.md; provide the pinned checkout or override CIC_ROOT=<path>." >&2
    echo "[cic] The build never modifies external/ or CIC_ROOT." >&2
    exit 2
fi

count="$(find "$src" -maxdepth 1 -type f -name '*.c' | wc -l | tr -d ' ')"
if [ -z "$count" ] || [ "$count" -eq 0 ]; then
    echo "[cic] ERROR: no CIC sources (*.c) under: $src" >&2
    echo "[cic] external/level-cic-kernel is a read-only external dependency (CIC-001)." >&2
    echo "[cic] See docs/proposals/CIC-001-cic-kernel-requirements.md; provide the pinned checkout or override CIC_ROOT=<path>." >&2
    exit 2
fi
exit 0
