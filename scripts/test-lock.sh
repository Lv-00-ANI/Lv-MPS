#!/usr/bin/env bash
# Black-box mutual-exclusion test for the build lock and Make entry points.
#
# Phase 1: A holds the lock ~2s; B starts while A holds it and must not enter
#          until A releases. Verifies owner/pid metadata and status/check.
# Phase 2: with the legacy library prebuilt, 'make lib-only' must block while
#          another holder owns the lock (elapsed >= 1.5s, waiting message).
# Phase 3: 'make clean' with a custom BUILD must likewise block, then remove
#          exactly that directory.
# Uses bash only (no dash-incompatible assumptions); never rm -rf .buildlock.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
unset LV_MPS_LOCK_HELD LV_MPS_LOCK_FD 2>/dev/null || true
TMP="$(mktemp -d "${TMPDIR:-/tmp}/lv-mps-lock-test.XXXXXX")" || exit 1
HOLDER_PID=""
cleanup() {
    if [ -n "$HOLDER_PID" ]; then kill "$HOLDER_PID" 2>/dev/null || true; fi
    rm -rf -- "$TMP"
}
trap cleanup EXIT
MAKE_BIN="${MAKE:-make}"

wait_for_file() {
    local f="$1" i
    for i in $(seq 1 400); do
        if [ -f "$f" ]; then return 0; fi
        sleep 0.05
    done
    return 1
}

fail() {
    echo "[lock-test] FAIL: $*" >&2
    exit 1
}

# Wait until any external holder releases the lock before starting the test.
bash scripts/build-lock.sh run -- true >/dev/null 2>&1 || fail "could not acquire lock to start test"

# ---------------------------------------------------------------- phase 1
A_START="$TMP/a-start"
A_END="$TMP/a-end"
B_START="$TMP/b-start"

bash scripts/build-lock.sh run -- bash -c 'date +%s%N > "$1"; sleep 2; date +%s%N > "$2"' _ "$A_START" "$A_END" &
HOLDER_PID=$!
wait_for_file "$A_START" || fail "holder did not start"

status="$(bash scripts/build-lock.sh status)"
echo "status: $status"
printf '%s\n' "$status" | grep -Eq 'held by pid [0-9]+ owner=[^ ]+' \
    || fail "status lacks numeric pid and owner"
pid="$(printf '%s\n' "$status" | sed -n 's/.*held by pid \([0-9][0-9]*\).*/\1/p')"
kill -0 "$pid" 2>/dev/null || fail "recorded pid $pid is not alive"
if bash scripts/build-lock.sh check >/dev/null 2>&1; then
    fail "check reported free while lock is held"
fi

bash scripts/build-lock.sh run -- bash -c 'date +%s%N > "$1"' _ "$B_START" || fail "waiter failed"
wait "$HOLDER_PID"
HOLDER_PID=""
a_end="$(cat "$A_END" 2>/dev/null || echo 0)"
b_start="$(cat "$B_START" 2>/dev/null || echo 0)"
echo "A end   : $a_end"
echo "B start : $b_start"
[ "$a_end" -gt 0 ] && [ "$b_start" -ge "$a_end" ] || fail "waiter entered before holder released"
[ "$(bash scripts/build-lock.sh status)" = "[lock] free" ] || fail "lock not free after release"
echo "[lock-test] PASS: lock mutual exclusion, owner/pid metadata, status/check"

# ---------------------------------------------------------------- phase 2
B="$TMP/entry-build"
"$MAKE_BIN" -s LV_MPS_INTERNAL=0 BUILD="$B" lib-only >"$TMP/prebuild.log" 2>&1 \
    || { cat "$TMP/prebuild.log" >&2; fail "prebuild of legacy lib failed"; }

H2_START="$TMP/h2-start"
H2_END="$TMP/h2-end"
bash scripts/build-lock.sh run -- bash -c 'date +%s%N > "$1"; sleep 2; date +%s%N > "$2"' _ "$H2_START" "$H2_END" &
HOLDER_PID=$!
wait_for_file "$H2_START" || fail "phase-2 holder did not start"
t0="$(date +%s%N)"
"$MAKE_BIN" -s LV_MPS_INTERNAL=0 BUILD="$B" lib-only >"$TMP/entry-lib.log" 2>&1
lib_rc=$?
t1="$(date +%s%N)"
wait "$HOLDER_PID"
HOLDER_PID=""
[ "$lib_rc" -eq 0 ] || { cat "$TMP/entry-lib.log" >&2; fail "locked lib-only failed with rc=$lib_rc"; }
grep -q '\[lock\] waiting' "$TMP/entry-lib.log" || fail "lib-only did not report waiting on the lock"
elapsed_ms=$(( (t1 - t0) / 1000000 ))
[ "$elapsed_ms" -ge 1500 ] || fail "lib-only returned after ${elapsed_ms}ms while lock held ~2s"
echo "[lock-test] PASS: make lib-only takes the build lock (waited ${elapsed_ms}ms)"

# ---------------------------------------------------------------- phase 3
C="$TMP/entry-clean"
mkdir -p "$C/sub"
: > "$C/sub/sentinel.o"
H3_START="$TMP/h3-start"
H3_END="$TMP/h3-end"
bash scripts/build-lock.sh run -- bash -c 'date +%s%N > "$1"; sleep 2.5; date +%s%N > "$2"' _ "$H3_START" "$H3_END" &
HOLDER_PID=$!
wait_for_file "$H3_START" || fail "phase-3 holder did not start"
t0="$(date +%s%N)"
"$MAKE_BIN" -s LV_MPS_INTERNAL=0 BUILD="$C" clean >"$TMP/entry-clean.log" 2>&1
clean_rc=$?
t1="$(date +%s%N)"
wait "$HOLDER_PID"
HOLDER_PID=""
[ "$clean_rc" -eq 0 ] || { cat "$TMP/entry-clean.log" >&2; fail "locked clean failed with rc=$clean_rc"; }
grep -q '\[lock\] waiting' "$TMP/entry-clean.log" || fail "clean did not report waiting on the lock"
[ ! -e "$C" ] || fail "custom-BUILD clean did not remove its directory"
elapsed_ms=$(( (t1 - t0) / 1000000 ))
[ "$elapsed_ms" -ge 1000 ] || fail "clean returned after ${elapsed_ms}ms while lock held ~2.5s"
echo "[lock-test] PASS: make clean takes the build lock and removes only its BUILD (${elapsed_ms}ms)"

echo "[lock-test] ALL PASS"
