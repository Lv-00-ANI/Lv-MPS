#!/usr/bin/env bash
# Informational write-scope check. Reports changed paths and flags paths that
# are single-writer (L0/lead) by convention. It cannot know who edited a file;
# real scope enforcement is the task board + lead review.
# Usage: check-ownership.sh [--strict]
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

STRICT=0
[ "${1:-}" = "--strict" ] && STRICT=1

# Single-writer paths (L0/lead): public ABI, build, scripts, effective docs,
# proposal register and the v111 planning/contract reports.
is_shared() {
    case "$1" in
        Makefile|.gitignore|PROJECT.md|README.md|AGENTS.md) return 0 ;;
        include/lvmps/*|scripts/*) return 0 ;;
        docs/design/*|docs/theory/*|docs/proposals/register.md|docs/README.md) return 0 ;;
        audit/implementation/v111-*.md) return 0 ;;
        *) return 1 ;;
    esac
}

changed="$(git status --porcelain=v1 -z 2>/dev/null | tr '\0' '\n' | sed '/^$/d' | cut -c4-)"
if [ -z "$changed" ]; then
    echo "[ownership] working tree clean"
    exit 0
fi

total=0
bad=0
while IFS= read -r f; do
    [ -n "$f" ] || continue
    total=$((total + 1))
    if is_shared "$f"; then
        echo "[shared change] $f (expected to be L0/lead-owned; confirm)"
        bad=$((bad + 1))
    fi
done <<< "$changed"

if [ "$bad" -eq 0 ]; then
    echo "[ownership] no shared-path changes among $total changed paths"
else
    echo "[ownership] $bad shared-path change(s) among $total changed paths"
    [ "$STRICT" -eq 1 ] && exit 1
fi
exit 0
