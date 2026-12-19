#!/usr/bin/env bash
# Syntax-check M2 probe sources and user-plugin fixtures against public headers.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M2="$ROOT/tests/v111/independent/m2"
CC="${CC:-cc}"
CFLAGS="-std=c17 -fsyntax-only -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M2/probes -I$M2/fixtures"
fail=0
for f in "$M2"/probes/m2_p*.c "$M2"/probes/m2_fixture.c "$M2"/probes/m2_helpers.c "$M2"/probes/m2_model.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
for f in "$M2"/fixtures/m2_user_business.c "$M2"/fixtures/m2_user_checker.c "$M2"/fixtures/m2_user_nocall.c "$M2"/fixtures/m2_user_badabi.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
if [ "$fail" -eq 0 ]; then echo "M2 syntax check OK"; fi
exit "$fail"
