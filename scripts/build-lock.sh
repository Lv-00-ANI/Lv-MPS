#!/usr/bin/env bash
# Build lock for lv-MPS. Kept as a script, not a Makefile macro:
# make expands $$ inside variable values twice, which mangles $owner/$i/$(( )).
#
# Usage: build-lock.sh acquire|release|status
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCK="$ROOT/.buildlock"
LOCK_SECS="${LOCK_SECS:-180}"
# Owner PID: the caller must pass its own shell PID as $2.
# Writing $ here would record this short-lived script's PID, which exits
# immediately -> every later acquire would see a dead owner and take over,
# making the lock non-mutual.
OWNER_PID="${2:-$}"

case "${1:-status}" in
  acquire)
    if ! mkdir "$LOCK" 2>/dev/null; then
      echo "[lock] waiting"
      i=0
      while ! mkdir "$LOCK" 2>/dev/null; do
        i=$((i+1))
        if [ -f "$LOCK/pid" ]; then
          owner=$(cat "$LOCK/pid" 2>/dev/null || true)
          case "$owner" in
            ''|*[!0-9]*)
              # Empty or non-numeric owner: the previous holder never recorded a
              # usable pid (e.g. a killed shell, or a caller that passed a literal $).
              # Treat it as stale instead of waiting for the timeout.
              echo "[lock] stale lock (bad owner '$owner'), taking over"
              rm -rf "$LOCK" 2>/dev/null || true
              continue
              ;;
          esac
          if ! kill -0 "$owner" 2>/dev/null; then
            echo "[lock] stale lock from dead pid $owner, taking over"
            rm -rf "$LOCK" 2>/dev/null || true
            continue
          fi
        fi
        if [ "$i" -gt "$LOCK_SECS" ]; then
          echo "[lock] timeout after ${LOCK_SECS}s"
          exit 1
        fi
        sleep 1
      done
    fi
    echo "$OWNER_PID" > "$LOCK/pid"
    ;;
  release)
    # rm -rf, not rmdir: the lock dir holds a pid file, rmdir only removes empties.
    rm -rf "$LOCK" 2>/dev/null || true
    ;;
  status)
    if [ -d "$LOCK" ]; then
      owner=$(cat "$LOCK/pid" 2>/dev/null || echo unknown)
      echo "[lock] held by pid $owner"
    else
      echo "[lock] free"
    fi
    ;;
  *) echo "usage: $0 acquire|release|status"; exit 2 ;;
esac
