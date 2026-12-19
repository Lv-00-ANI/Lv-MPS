#!/usr/bin/env bash
# Syntax-check M3 probe sources and user-plugin fixtures against public headers.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
M3="$ROOT/tests/v111/independent/m3"
CC="${CC:-cc}"
CFLAGS="-std=c17 -fsyntax-only -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$M3/probes -I$M3/fixtures"
fail=0
for f in "$M3"/probes/m3_p*.c "$M3"/probes/m3_fixture.c "$M3"/probes/m3_helpers.c "$M3"/probes/m3_model.c "$M3"/probes/m3_build.c "$M3"/probes/m3_services.c "$M3"/probes/m3_proto_model.c "$M3"/probes/m3_unit_model.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
for f in "$M3"/fixtures/m3_user_business.c "$M3"/fixtures/m3_user_checker.c "$M3"/fixtures/m3_user_nocall.c "$M3"/fixtures/m3_user_badabi.c; do
    "$CC" $CFLAGS "$f" || { echo "SYNTAX_FAIL: $f"; fail=1; }
done
if [ "$fail" -eq 0 ]; then echo "M3 syntax check OK"; fi
exit "$fail"
