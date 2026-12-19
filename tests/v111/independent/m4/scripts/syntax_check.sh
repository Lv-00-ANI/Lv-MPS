#!/usr/bin/env bash
# Syntax-check M4 probe sources against public headers.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M4="$ROOT/tests/v111/independent/m4"
CC="${CC:-cc}"
CFLAGS="-std=c17 -fsyntax-only -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M4/probes"
fail=0
for f in "$M4"/probes/*.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
if [ "$fail" -eq 0 ]; then echo "M4 syntax check OK"; fi
exit "$fail"
