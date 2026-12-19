#!/usr/bin/env bash
# M6b independent probe syntax self-check (task-50). Read-only.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
INDEP="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$INDEP/../../../.." && pwd)"
cd "$ROOT" || exit 1
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L"
fail=0
for f in "$INDEP"/probes/*.c; do
  echo "== ${f#$ROOT/}"
  if ! gcc $CFLAGS -Iinclude -I"$INDEP/probes" -fsyntax-only "$f"; then
    fail=1
  fi
done
if [ "$fail" -ne 0 ]; then
  echo "SYNTAX_FAIL"
  exit 1
fi
echo "SYNTAX_OK"
