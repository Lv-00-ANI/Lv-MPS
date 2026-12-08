#!/usr/bin/env bash
# 验证构建锁真的互斥。
# 做法：A 持锁 2 秒；B 在 A 持锁期间启动，必须等待到 A 释放后才能拿到。
# 判据：B 的持锁开始时间不早于 A 的释放时间。
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

rm -rf .buildlock
TMP="${TMPDIR:-/tmp}/lv-lock-test-$$"
mkdir -p "$TMP"

# A: 持锁 2 秒
( sh scripts/build-lock.sh acquire $$; date +%s%N > "$TMP/a-start"; sleep 2; date +%s%N > "$TMP/a-end"; sh scripts/build-lock.sh release ) &

sleep 0.4
# B: 在 A 持锁期间尝试
sh scripts/build-lock.sh acquire $$
date +%s%N > "$TMP/b-start"
sh scripts/build-lock.sh release

wait

a_end=$(cat "$TMP/a-end")
b_start=$(cat "$TMP/b-start")
echo "A end   : $a_end"
echo "B start : $b_start"

if [ "$b_start" -ge "$a_end" ]; then
  echo "[lock-test] PASS: B 在 A 释放后才拿到锁（互斥成立）"
  rm -rf "$TMP"
  exit 0
else
  echo "[lock-test] FAIL: B 在 A 释放前就拿到了锁（锁不互斥）"
  rm -rf "$TMP"
  exit 1
fi
