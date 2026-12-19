#!/usr/bin/env bash
# Verify CPython build configuration for the v111 M7 bridge (read-only).
# Usage: py-check.sh [PY_CONFIG]      (default: python3-config)
# Checks that PY_CONFIG resolves, emits --includes and --embed --ldflags, and
# that Python.h + structmember.h compile with those includes. Never writes the
# repository or CIC; override with PY_CONFIG=<path> when needed.
set -uo pipefail

PY_CONFIG="${1:-python3-config}"

if ! command -v "$PY_CONFIG" >/dev/null 2>&1; then
    echo "[py] ERROR: CPython config command not found: $PY_CONFIG" >&2
    echo "[py] M7 bridge requires CPython 3.10 development files (python3-config --includes/--embed)." >&2
    echo "[py] Install python3-dev or override PY_CONFIG=<path>; public headers stay Python-free." >&2
    exit 2
fi

inc="$("$PY_CONFIG" --includes 2>/dev/null)" || {
    echo "[py] ERROR: '$PY_CONFIG --includes' failed" >&2
    echo "[py] M7 bridge requires CPython development headers; install python3-dev or override PY_CONFIG=<path>." >&2
    exit 2
}
if [ -z "$inc" ]; then
    echo "[py] ERROR: '$PY_CONFIG --includes' returned no include flags" >&2
    echo "[py] M7 bridge requires CPython development headers; install python3-dev or override PY_CONFIG=<path>." >&2
    exit 2
fi

lib="$("$PY_CONFIG" --embed --ldflags 2>/dev/null)" || {
    echo "[py] ERROR: '$PY_CONFIG --embed --ldflags' failed (CPython 3.8+ embed flags required)" >&2
    echo "[py] M7 bridge links libpython for whole-archive v111 tests/contract_check." >&2
    exit 2
}
if [ -z "$lib" ]; then
    echo "[py] ERROR: '$PY_CONFIG --embed --ldflags' returned no link flags" >&2
    echo "[py] M7 bridge links libpython for whole-archive v111 tests/contract_check." >&2
    exit 2
fi
case "$lib" in
    *-lpython*) : ;;
    *)
        echo "[py] ERROR: '$PY_CONFIG --embed --ldflags' does not mention -lpython: $lib" >&2
        echo "[py] M7 bridge requires an embeddable CPython shared/static library." >&2
        exit 2
        ;;
esac

if ! printf '#include <Python.h>\n#include <structmember.h>\nint main(void){return 0;}\n' \
        | "${CC:-cc}" -std=c17 $inc -fsyntax-only -x c - >/dev/null 2>&1; then
    echo "[py] ERROR: Python.h / structmember.h are not usable with: $PY_CONFIG --includes" >&2
    echo "[py] M7 bridge requires CPython 3.10 headers (PyMemberDef/T_ULONGLONG/READONLY)." >&2
    echo "[py] Install python3-dev or override PY_CONFIG=<path>." >&2
    exit 2
fi
exit 0
