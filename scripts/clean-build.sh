#!/usr/bin/env bash
# Remove exactly the requested BUILD directory. Safety rules:
#   - BUILD must be non-empty.
#   - Never remove /, HOME, the repository root, an ancestor of the repository
#     or HOME, or common system directories.
#   - A path inside the repository must be under build/ (the build tree).
#   - Never remove .buildlock.
#   - Missing target is not an error (idempotent clean).
# Usage: clean-build.sh <BUILD>
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${1:-}"

reject() {
    echo "[clean] refusing: $*" >&2
    exit 2
}

[ -n "$BUILD" ] || reject "BUILD is empty"
case "$BUILD" in
    /*) target="$BUILD" ;;
    *) target="$ROOT/$BUILD" ;;
esac
target="$(realpath -m -- "$target" 2>/dev/null)" || reject "cannot resolve BUILD: $BUILD"
root_real="$(realpath -m -- "$ROOT")"
home_real="$(realpath -m -- "${HOME:-/}")"

[ "$target" != "/" ] || reject "refusing to remove /"
[ "$target" != "$root_real" ] || reject "refusing to remove repository root: $target"
[ "$target" != "$home_real" ] || reject "refusing to remove HOME: $target"

case "$root_real/" in
    "$target"/*) reject "refusing to remove an ancestor of the repository: $target" ;;
esac
case "$home_real/" in
    "$target"/*) reject "refusing to remove an ancestor of HOME: $target" ;;
esac

for p in /tmp /var /var/tmp /home /root /usr /etc /mnt /opt /srv /bin /sbin /lib /lib64 /boot /dev /proc /sys; do
    if [ "$target" = "$p" ]; then
        reject "refusing to remove system directory: $target"
    fi
done

case "$target/" in
    "$root_real"/build/*) ;;
    "$root_real"/build/) ;;
    "$root_real"/*) reject "path inside the repository must be under build/: $target" ;;
esac
case "$target" in
    "$root_real"/.buildlock|"$root_real"/.buildlock/*) reject "refusing to remove the build lock" ;;
esac

if [ ! -e "$target" ] && [ ! -L "$target" ]; then
    echo "[clean] nothing to clean: $target"
    exit 0
fi

echo "[clean] removing $target"
rm -rf -- "$target"
