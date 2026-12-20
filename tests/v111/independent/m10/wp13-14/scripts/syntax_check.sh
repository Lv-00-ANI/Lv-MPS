#!/usr/bin/env bash
set -euo pipefail
cd /mnt/c/Users/xingg/Desktop/lv-MPS
CFLAGS='-std=c17 -O0 -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L'
for f in tests/v111/independent/m10/wp13-14/probes/wp13_auth_nested.c; do
  gcc $CFLAGS -Iinclude -Itests/v111/independent/m4/probes -fsyntax-only "$f"
  echo OK:$f
done
for f in tests/v111/independent/m10/wp13-14/probes/wp13_unit_boundary.c tests/v111/independent/m10/wp13-14/probes/wp13_cycle_chain.c tests/v111/independent/m10/wp13-14/probes/wp14_behavior_substitutability.c; do
  gcc $CFLAGS -Iinclude -Itests/v111/independent/m3/probes -fsyntax-only "$f"
  echo OK:$f
done
