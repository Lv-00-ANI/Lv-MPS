#!/usr/bin/env bash
# Enforce ASCII-only and LF-only for build files, public headers and the v111
# harness/source files. Documentation (*.md) and the Chinese report are exempt.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
fail=0
checked=0

list_files() {
    [ -f Makefile ] && printf '%s\n' Makefile
    [ -d scripts ] && find scripts -maxdepth 1 -type f \( -name '*.sh' -o -name '*.mk' -o -name '*.py' \) -print
    [ -d include/lvmps ] && find include/lvmps -type f -name '*.h' -print
    [ -d src/v111 ] && find src/v111 -type f -name '*.c' -print
    [ -d tests/v111/harness ] && find tests/v111/harness -type f \( -name '*.sh' -o -name '*.c' -o -name '*.py' \) -print
}

while IFS= read -r f; do
    [ -n "$f" ] || continue
    checked=$((checked + 1))
    if LC_ALL=C grep -nP '[^\x00-\x7F]' "$f" >/dev/null 2>&1; then
        echo "NON-ASCII: $f"
        LC_ALL=C grep -nP '[^\x00-\x7F]' "$f" | head -n 5
        fail=1
    fi
    if LC_ALL=C grep -q $'\r' "$f" 2>/dev/null; then
        echo "CRLF: $f"
        fail=1
    fi
done < <(list_files | sort -u)

if [ "$fail" -eq 0 ]; then
    echo "OK ascii: $checked files (Makefile, scripts, include/lvmps/*.h, src/v111/**/*.c, tests/v111/harness)"
fi
exit "$fail"
