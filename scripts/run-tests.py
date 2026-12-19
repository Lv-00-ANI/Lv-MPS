"""Run compiled legacy suites; a crash or setup error is never a passing negative.

Legacy v1.2 oracle: these suites are historical regression only and are NOT
v1.11 evidence. The repository root is resolved from this script's location so
the runner works from any working directory; test binaries are still located
under the caller-supplied BUILD directory.
"""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main() -> int:
    if len(sys.argv) != 3:
        sys.exit('usage: run-tests.py <BUILD> <suite>')
    build, suite = sys.argv[1:]
    expected = json.loads(
        (ROOT / 'tests/negative/expected.json').read_text(encoding='utf-8')
    )
    if set(expected) != {p.stem for p in (ROOT / 'tests/negative').glob('neg_*.c')}:
        sys.exit('negative cases and expected diagnostics differ')
    failed = 0
    for group, pattern in [('unit', '*.c'), ('negative', 'neg_*.c'), ('adversarial', 'adv_*.c')]:
        if suite not in ('test', group):
            continue
        sources = sorted((ROOT / 'tests' / group).glob(pattern))
        if not sources:
            sys.exit('empty suite: ' + group)
        for source in sources:
            binary = Path(build) / source.relative_to(ROOT).with_suffix('')
            try:
                p = subprocess.run(
                    [str(binary)],
                    cwd=str(ROOT),
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    timeout=90,
                )
            except (OSError, subprocess.TimeoutExpired) as exc:
                print('ERROR', source, exc)
                failed += 1
                continue
            text = p.stdout.decode(errors='replace').strip()
            ok = p.returncode == int(group == 'negative')
            if group == 'negative':
                ok = ok and text == expected[source.stem] and bool(text)
            print('PASS' if ok else 'ERROR', source.stem, p.returncode, text, flush=True)
            failed += not ok
        print(group, len(sources))
    print('failures:', failed)
    return int(bool(failed))


if __name__ == '__main__':
    sys.exit(main())
