#!/usr/bin/env bash
# Makefile 与 src 必须 ASCII-only（GBK 尾字节 0x5C 会破坏 make/sh 续行）
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0
for f in "$ROOT/Makefile"; do
  [ -f "$f" ] || continue
  if LC_ALL=C grep -n '[^\x00-\x7F]' "$f" >/dev/null 2>&1; then
    echo "NON-ASCII: $f"
    LC_ALL=C grep -n '[^\x00-\x7F]' "$f" | head -5
    fail=1
  else
    echo "OK ascii: $f"
  fi
done
exit $fail
