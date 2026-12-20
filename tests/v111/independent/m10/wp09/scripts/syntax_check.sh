#!/usr/bin/env bash
# WP-09 probe syntax check only (NOT acceptance).  Run in WSL from repo root.
set -u
ROOT="$(cd "$(dirname "$0")/../../../../../.." && pwd)"
WP="$ROOT/tests/v111/independent/m10/wp09"
CFLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L"
rc=0
for f in wp09_util.c wp09_derived.c wp09_snapshot.c wp09_compat.c wp09_lookup.c wp09_recovery_align.c; do
  incs="-I$ROOT/include -I$ROOT/tests/v111/independent/m2/probes -I$ROOT/tests/v111/independent/m6b/probes -I$WP/probes"
  if [ "$f" = "wp09_lookup.c" ]; then incs="$incs -I$ROOT/src/v111"; fi
  if [ "$f" = "wp09_util.c" ] || [ "$f" = "wp09_derived.c" ] || [ "$f" = "wp09_snapshot.c" ] || [ "$f" = "wp09_compat.c" ] || [ "$f" = "wp09_lookup.c" ]; then
    # syntax check only; the recovery probe needs the m6b/m2 probe include dirs too
    :
  fi
  # shellcheck disable=SC2086
  if ! cc $CFLAGS $incs -fsyntax-only "$WP/probes/$f"; then echo "SYNTAX FAIL $f"; rc=1; else echo "SYNTAX OK $f"; fi
done
exit $rc
