#!/usr/bin/env bash
# Enforce ASCII-only for Makefile: GBK trailing byte 0x5C breaks make/sh line
# continuation. Uses od (portable) instead of grep hex escapes.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0
for f in "$ROOT/Makefile"; do
  [ -f "$f" ] || continue
  if LC_ALL=C od -An -tu1 "$f" | tr -s ' ' '\n' | awk 'NF && $1 > 127 { found=1 } END { exit !found }'; then
    echo "NON-ASCII: $f"
    fail=1
  else
    echo "OK ascii: $f"
  fi
done
exit $fail
