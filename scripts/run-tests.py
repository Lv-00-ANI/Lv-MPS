"""Run compiled suites; a crash or setup error is never a passing negative."""
import json
import subprocess
import sys
from pathlib import Path

build, suite = sys.argv[1:]
expected = json.loads(Path('tests/negative/expected.json').read_text(encoding='utf-8'))
if set(expected) != {p.stem for p in Path('tests/negative').glob('neg_*.c')}:
    sys.exit('negative cases and expected diagnostics differ')
failed =0
for group, pattern in [('unit', '*.c'), ('negative', 'neg_*.c'), ('adversarial', 'adv_*.c')]:
    if suite not in ('test', group):
        continue
    sources = sorted((Path('tests') / group).glob(pattern))
    if not sources:
        sys.exit('empty suite: ' + group)
    for source in sources:
        binary = Path(build) / source.with_suffix('')
        try:
            p = subprocess.run([binary], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
        except (OSError, subprocess.TimeoutExpired) as exc:
            print('ERROR', source, exc)
            failed +=1
            continue
        text = p.stdout.decode(errors='replace').strip()
        ok = p.returncode == int(group == 'negative')
        if group == 'negative':
            ok = ok and text == expected[source.stem] and bool(text)
        print('PASS' if ok else 'ERROR', source.stem, p.returncode, text, flush=True)
        failed += not ok
    print(group, len(sources))
print('failures:', failed)
sys.exit(int(bool(failed)))
