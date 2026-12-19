#!/usr/bin/env bash
# Syntax-check M1 probe sources and user-plugin fixtures against public headers.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M1="$ROOT/tests/v111/independent/m1"
CC="${CC:-cc}"
CFLAGS="-std=c17 -fsyntax-only -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M1/probes -I$M1/fixtures"
fail=0
for f in "$M1"/probes/m1_p*.c "$M1"/probes/m1_fixture.c "$M1"/probes/m1_helpers.c "$M1"/probes/m1_model.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
for f in "$M1"/fixtures/m1_user_business.c "$M1"/fixtures/m1_user_checker.c "$M1"/fixtures/m1_user_nocall.c "$M1"/fixtures/m1_user_badabi.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
if [ "$fail" -eq 0 ]; then echo "M1 syntax check OK"; fi
exit "$fail"
