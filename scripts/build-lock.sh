#!/usr/bin/env bash
# Build lock for lv-MPS (Linux-only; uses flock).
#
# Every build entry point that touches BUILD must run through this script:
#   bash scripts/build-lock.sh run -- <command> [args...]
#
# The lock is held by the build-lock process for the whole command tree and is
# released automatically by the kernel when that process exits (including
# crash/kill). Metadata (owner, pid, started, cmd) is written to
# .buildlock/meta; the lock file .buildlock/lock is persistent (never removed)
# so flock inode semantics stay sound. The lock lives outside BUILD so clean
# cannot remove it.
#
# Nested invocations (recursive make / harness) inherit LV_MPS_LOCK_HELD=1 and
# the locked fd 9; run detects the valid inherited lock and executes directly.
#
# Usage:
#   build-lock.sh run [--] <command> [args...]
#   build-lock.sh status     # exit 0; prints free or holder metadata
#   build-lock.sh check      # exit 0 if free, 1 if held
#
# Environment: LOCK_SECS (default 180) bounds the wait for the lock.
# There is deliberately no cross-process acquire/release: flock is tied to an
# open file description and cannot be held by a short-lived helper process.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCK_DIR="$ROOT/.buildlock"
LOCK_FILE="$LOCK_DIR/lock"
META="$LOCK_DIR/meta"
LOCK_SECS="${LOCK_SECS:-180}"

mkdir -p "$LOCK_DIR" || { echo "[lock] cannot create $LOCK_DIR" >&2; exit 1; }

meta_desc() {
    local owner pid started cmd
    owner="unknown"; pid="unknown"; started="unknown"; cmd="unknown"
    if [ -f "$META" ]; then
        owner="$(sed -n 's/^owner=//p' "$META" | head -n 1)"
        pid="$(sed -n 's/^pid=//p' "$META" | head -n 1)"
        started="$(sed -n 's/^started=//p' "$META" | head -n 1)"
        cmd="$(sed -n 's/^cmd=//p' "$META" | head -n 1)"
    fi
    [ -n "$owner" ] || owner="unknown"
    [ -n "$pid" ] || pid="unknown"
    [ -n "$started" ] || started="unknown"
    [ -n "$cmd" ] || cmd="unknown"
    printf 'held by pid %s owner=%s started=%s cmd=%s\n' "$pid" "$owner" "$started" "$cmd"
}

meta_line() {
    printf '[lock] %s\n' "$(meta_desc)"
}

cmd_run() {
    if [ "${1:-}" = "--" ]; then shift; fi
    if [ "$#" -eq 0 ]; then
        echo "usage: $0 run [--] <command> [args...]" >&2
        exit 2
    fi

    # Reentrant call from inside a locked tree: the inherited fd 9 still holds
    # the lock (same open file description). If the env was set without a real
    # inherited lock, fall through and acquire normally.
    if [ "${LV_MPS_LOCK_HELD:-0}" = "1" ] && [ "${LV_MPS_LOCK_FD:-}" = "9" ]; then
        if flock -n 9 true 2>/dev/null; then
            exec "$@"
        fi
    fi

    exec 9>"$LOCK_FILE" || { echo "[lock] cannot open $LOCK_FILE" >&2; exit 1; }
    if ! flock -n 9; then
        echo "[lock] waiting: $(meta_desc)"
        if ! flock -w "$LOCK_SECS" 9; then
            echo "[lock] timeout after ${LOCK_SECS}s" >&2
            exit 1
        fi
    fi

    local owner started cmd tmp rc
    owner="${USER:-$(id -un 2>/dev/null || echo unknown)}"
    started="$(date +%s)"
    cmd="$*"
    tmp="$META.tmp.$$"
    printf 'owner=%s\npid=%s\nstarted=%s\ncmd=%s\n' "$owner" "$$" "$started" "$cmd" > "$tmp" \
        && mv -f "$tmp" "$META"
    export LV_MPS_LOCK_HELD=1
    export LV_MPS_LOCK_FD=9

    "$@"
    rc=$?
    rm -f "$META"
    exit "$rc"
}

cmd_status() {
    exec 9>"$LOCK_FILE" || { echo "[lock] cannot open $LOCK_FILE" >&2; exit 1; }
    if flock -n 9; then
        rm -f "$META" 2>/dev/null || true
        echo "[lock] free"
    else
        meta_line
    fi
    exit 0
}

cmd_check() {
    exec 9>"$LOCK_FILE" || { echo "[lock] cannot open $LOCK_FILE" >&2; exit 1; }
    if flock -n 9; then
        rm -f "$META" 2>/dev/null || true
        echo "[lock] free"
        exit 0
    fi
    meta_line
    exit 1
}

case "${1:-status}" in
    run) shift; cmd_run "$@" ;;
    status) cmd_status ;;
    check) cmd_check ;;
    -h|--help|help)
        sed -n '2,29p' "${BASH_SOURCE[0]}" | sed 's/^# {0,1}//'
        exit 0
        ;;
    *)
        echo "usage: $0 run [--] <command> [args...] | status | check" >&2
        exit 2
        ;;
esac
