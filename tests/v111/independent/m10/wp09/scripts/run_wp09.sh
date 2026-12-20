#!/usr/bin/env bash
# WP-09 runner wrapper (quotes-safe when invoked via wsl.exe -- bash <path>).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../../../../.." && pwd)"
cd "$ROOT"
exec python3 tests/v111/independent/m10/wp09/scripts/run_all.py "$@"
