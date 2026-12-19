#!/usr/bin/env bash
# M6c independent verification syntax/static self-check (NOT acceptance).
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
fail=0
echo "[syntax] bash -n"
for f in "$ROOT"/tests/v111/independent/m6c/scripts/*.sh; do
  bash -n "$f" || { echo "FAIL bash syntax: $f"; fail=1; }
done
echo "[syntax] python compile"
for f in "$ROOT"/tests/v111/independent/m6c/scripts/*.py; do
  python3 -m py_compile "$f" || { echo "FAIL py compile: $f"; fail=1; }
done
echo "[syntax] forbidden internal includes in probe sources"
if grep -R -n -E '#[[:space:]]*include[[:space:]]*"(internal/|src/|tests/)' "$ROOT/tests/v111/independent/m6c/probes" 2>/dev/null; then
  echo "FAIL internal include found"; fail=1
fi
echo "[syntax] probes only include public/local/std headers"
python3 - "$ROOT" <<'PYEOF'
import os, re, sys
root = sys.argv[1]
pdir = os.path.join(root, "tests", "v111", "independent", "m6c", "probes")
std = {"stdio.h","stdlib.h","string.h","stdint.h","stdarg.h","stddef.h","stdbool.h","unistd.h",
       "signal.h","errno.h","dirent.h","dlfcn.h","pthread.h","time.h","fcntl.h","limits.h",
       "sys/stat.h","sys/types.h","sys/wait.h"}
bad = []
for f in os.listdir(pdir):
    if not f.endswith((".c", ".h")): continue
    t = open(os.path.join(pdir, f), encoding="utf-8", errors="replace").read()
    for m in re.finditer(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', t, re.M):
        h = m.group(2)
        if h.startswith("lvmps/") or h.startswith("m6cv_") or h in std: continue
        bad.append(f + ":" + h)
if bad:
    print("FAIL disallowed include:", bad); sys.exit(1)
print("OK includes")
PYEOF
[ $? -ne 0 ] && fail=1
if [ $fail -eq 0 ]; then echo "M6c syntax check: PASS (not acceptance)"; else echo "M6c syntax check: FAIL"; fi
exit $fail
