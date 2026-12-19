#!/usr/bin/env bash
# Build independent C user-plugin fixtures for M3 probes.
# Usage: build_fixtures.sh <out-dir> [repo-root]
set -euo pipefail
OUT="${1:?out dir required}"
ROOT="${2:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)}"
FIX="$ROOT/tests/v111/independent/m3/fixtures"
CC="${CC:-cc}"
CFLAGS="-std=c17 -O2 -g -fPIC -shared -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I$ROOT/include -I$FIX"
mkdir -p "$OUT"
build() {
    local src="$1" out="$2"; shift 2
    "$CC" $CFLAGS "$@" -o "$OUT/$out" "$FIX/$src"
}
build m3_user_business.c m3_user_business.so
build m3_user_business.c m3_user_privclaim.so -DM3V_PLUGIN_ID='"kplug.privileged"'
build m3_user_checker.c m3_user_checker.so
build m3_user_nocall.c m3_user_nocall.so
build m3_user_badabi.c m3_user_badabi.so
echo "fixtures built: $OUT"
