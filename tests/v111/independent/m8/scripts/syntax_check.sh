#!/usr/bin/env bash
# M8 verification source syntax check only (NOT acceptance).
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
cd "$ROOT" || exit 1
rc=0
for f in tests/v111/independent/m8/scripts/*.py; do python3 -m py_compile "$f" || rc=1; done
for f in tests/v111/independent/m8/probes/*.c; do
  if ! cc -std=c17 -fsyntax-only -Wall -Wextra -Werror -Iinclude -Itests/v111/independent/m8/probes -Isrc/v111 -Itests/v111/independent/m1/probes "$f"; then echo "[syntax] FAIL $f"; rc=1; fi
done
bash -n tests/v111/independent/m8/scripts/build_probe.sh || rc=1
echo "[syntax] rc=$rc"
exit $rc
