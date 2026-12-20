#!/usr/bin/env python3
"""Verify a freeze SHA-256 manifest against frozen files and a fresh build dir."""
import hashlib, os, sys
def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''):
            h.update(c)
    return h.hexdigest()
def main():
    if len(sys.argv) != 3:
        print('usage: verify_freeze.py <manifest> <fresh-v111-dir>'); return 2
    manifest, fresh = sys.argv[1], sys.argv[2]
    frozen_ok = fresh_ok = total = 0
    for line in open(manifest, encoding='utf-8'):
        line = line.strip()
        if not line or line.startswith('#'): continue
        exp, path = line.split(None, 1)
        path = path.strip()
        total += 1
        fsha = sha(path) if os.path.isfile(path) else None
        rel = path.split('/v111/', 1)[1] if '/v111/' in path else None
        lpath = os.path.join(fresh, rel) if rel else None
        lsha = sha(lpath) if lpath and os.path.isfile(lpath) else None
        fm = fsha == exp; lm = lsha == exp
        frozen_ok += 1 if fm else 0; fresh_ok += 1 if lm else 0
        if not (fm and lm):
            print('MISMATCH %s expected=%s frozen=%s match=%s fresh=%s match=%s' % (path, exp, fsha, fm, lsha, lm))
    print('freeze_verify total=%d frozen_match=%d fresh_match=%d' % (total, frozen_ok, fresh_ok))
    return 0 if frozen_ok == total and fresh_ok == total else 1
if __name__ == '__main__':
    sys.exit(main())
