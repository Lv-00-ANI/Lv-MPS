#!/usr/bin/env bash
# Build M10 WP-07 independent probes and hostile fixtures against a built v111 tree.
# Usage: build_probes.sh <repo-root> <v111-build-dir-with-libs> <probe-out-dir> <fixture-out-dir> [probe ...]
set -euo pipefail
ROOT="$1"; V111DIR="$2"; OUT="$3"; FIX="$4"; shift 4 || true
W="$ROOT/tests/v111/independent/m10/wp07"
mkdir -p "$OUT" "$FIX"
PROBES=("$@")
if [ "${#PROBES[@]}" -eq 0 ]; then
  PROBES=(wp07_p01_manifest wp07_p02_snapshot wp07_p03_newwrappers wp07_p04_oldwrappers)
fi
for p in "${PROBES[@]}"; do
  echo "==== $p"
  cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -I"$W/probes" "$W/probes/$p.c" "$W/probes/wp07_common.c" \
    -Wl,--whole-archive "$V111DIR/liblvmps_v111.a" "$V111DIR/libcic.a" -Wl,--no-whole-archive \
    -rdynamic -pthread -ldl -lm $(python3-config --embed --ldflags) -o "$OUT/$p"
done
# Independent fixtures: variant -> artifact name in the private fixture dir.
build_fixture() {
  local variant="$1" name="$2"
  echo "==== fixture $name (variant $variant)"
  cc -std=c17 -O2 -g -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L \
    -I"$ROOT/include" -fPIC -shared "$W/fixtures/wp07_fixture.c" \
    -DWP07_VARIANT="$variant" -o "$FIX/$name"
}
build_fixture 1 kplug_unlisted_probe.so
build_fixture 2 kplug_verify_hooks.so
build_fixture 3 kplug_effects.so
build_fixture 4 kplug_decider_cic.so
build_fixture 5 kplug_effects_decider.so
build_fixture 6 kplug_store.so
echo "built probes=${#PROBES[@]} fixtures=6"