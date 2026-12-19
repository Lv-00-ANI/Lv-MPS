#!/usr/bin/env bash
# Wrapper: run the M7V independent runner (same as run_all.py).
# Usage: run_all.sh [--backend planning|real-abi] [--build-root DIR] [extra args]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
exec python3 "$ROOT/tests/v111/independent/m7v/scripts/run_all.py" "$@"
