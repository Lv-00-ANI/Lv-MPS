#!/usr/bin/env python3
"""M10 WP-11/12 independent preflight / signoff runner (MPS-28, MPS-22).

Builds the v111 library + kernel plugin wrappers from the current tree in a
fresh private BUILD under /var/tmp, compiles the independent probes against
public headers only, runs them and writes append-only evidence under
audit/verification/v111/M10/wp11-12/<run-id>/.

A blocked case is not a pass; a compile/start failure is not a rejection.
`--mode signoff` requires a fresh BUILD (refuses --skip-build), and accepts a
dirty/uncommitted tree only when `--freeze-manifest` is given and all listed
artifacts (both frozen files and the fresh build) match their SHA-256 values.
"""
import argparse, hashlib, json, os, platform, shutil, socket, subprocess, sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP_DIR = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(os.path.dirname(WP_DIR))  # tests/v111/independent
ROOT = os.path.abspath(os.path.join(INDEP_DIR, '..', '..', '..'))
AUDIT = os.path.join(ROOT, 'audit', 'verification', 'v111', 'M10', 'wp11-12')

def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()

def parse_freeze_manifest(path):
    items = []
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            parts = line.split(None, 1)
            if len(parts) != 2:
                continue
            items.append({'expected_sha256': parts[0], 'path': parts[1].strip()})
    return items

def map_manifest_to_build(path, build_v111_dir):
    marker = '/v111/'
    idx = path.find(marker)
    if idx < 0:
        return None
    rel = path[idx + len(marker):]
    return os.path.join(build_v111_dir, rel)

def verify_freeze(items, build_v111_dir):
    rows = []
    frozen_all = True
    fresh_all = True
    for it in items:
        p = it['path']
        exp = it['expected_sha256']
        fsha = sha256_file(p) if os.path.isfile(p) else None
        fmatch = (fsha == exp)
        local = map_manifest_to_build(p, build_v111_dir)
        lsha = sha256_file(local) if (local and os.path.isfile(local)) else None
        lmatch = (lsha == exp)
        frozen_all = frozen_all and fmatch
        fresh_all = fresh_all and lmatch
        rows.append({'manifest_path': p, 'expected_sha256': exp,
                     'frozen_artifact_sha256': fsha, 'frozen_artifact_match': fmatch,
                     'fresh_build_path': local, 'fresh_build_sha256': lsha,
                     'fresh_build_match': lmatch})
    return rows, frozen_all, fresh_all

def run(cmd, cwd=None, env=None, timeout=300):
    t0 = datetime.now(timezone.utc)
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, timeout=timeout, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return {'cmd': ' '.join(cmd), 'rc': p.returncode, 'stdout': p.stdout.decode('utf-8', 'replace'), 'stderr': p.stderr.decode('utf-8', 'replace'), 'timed_out': False, 'elapsed_s': round((datetime.now(timezone.utc)-t0).total_seconds(), 2)}
    except subprocess.TimeoutExpired as e:
        return {'cmd': ' '.join(cmd), 'rc': None, 'stdout': (e.stdout or b'').decode('utf-8', 'replace') if isinstance(e.stdout, bytes) else (e.stdout or ''), 'stderr': (e.stderr or b'').decode('utf-8', 'replace') if isinstance(e.stderr, bytes) else (e.stderr or ''), 'timed_out': True, 'elapsed_s': round((datetime.now(timezone.utc)-t0).total_seconds(), 2)}
    except OSError as e:
        return {'cmd': ' '.join(cmd), 'rc': None, 'stdout': '', 'stderr': str(e), 'timed_out': False, 'start_error': True, 'elapsed_s': 0.0}

def write_log(run_dir, name, res):
    p = os.path.join(run_dir, 'raw', name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as f:
        f.write('# command: %s\n' % res.get('cmd', ''))
        f.write('# rc=%s timed_out=%s start_error=%s elapsed=%ss\n' % (res.get('rc'), res.get('timed_out'), res.get('start_error', False), res.get('elapsed_s')))
        f.write('--- stdout ---\n' + (res.get('stdout') or ''))
        f.write('\n--- stderr ---\n' + (res.get('stderr') or '') + '\n')
    return os.path.relpath(p, run_dir)

def parse_jsonl(text):
    cases, summary = [], None
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith('{'):
            continue
        try:
            obj = json.loads(line)
        except Exception:
            continue
        if obj.get('summary'):
            summary = obj
        elif 'case' in obj:
            cases.append(obj)
    return cases, summary

def load_registry():
    rows = []
    with open(os.path.join(WP_DIR, 'config', 'probes.conf'), encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            parts = [x.strip() for x in line.split('|')]
            if len(parts) >= 5:
                rows.append({'id': parts[0], 'name': parts[1], 'source': parts[2], 'mps': parts[3], 'timeout': int(parts[4])})
    return rows

def classify_result(res, cases, summary):
    if res.get('timed_out'):
        return 'failed_timeout'
    if res.get('start_error'):
        return 'failed_start'
    if res.get('rc') != 0:
        if res.get('rc') == 2 and summary is not None and not any(c.get('status') == 'fail' for c in cases):
            return 'blocked'
        return 'failed'
    if summary is None or not cases:
        return 'failed_no_summary'
    pass_n = sum(1 for c in cases if c.get('status') == 'pass')
    fail_n = sum(1 for c in cases if c.get('status') == 'fail')
    blocked_n = sum(1 for c in cases if c.get('status') == 'blocked')
    formula = (summary.get('expected') == len(cases) and summary.get('checked') == pass_n + fail_n
               and summary.get('passes') == pass_n and summary.get('failures') == fail_n
               and summary.get('blocked') == blocked_n and all(c.get('expected', 1) >= 1 for c in cases)
               and all((c.get('checked') == 1) if c.get('status') in ('pass', 'fail') else (c.get('checked') == 0) for c in cases))
    if not formula:
        return 'failed_formula'
    if fail_n:
        return 'failed'
    if blocked_n:
        return 'blocked'
    return 'passed'

def selftest():
    lines = '\n'.join([
        json.dumps({'probe': 'x', 'case': 'a.pass', 'status': 'pass', 'expected': 1, 'checked': 1}),
        json.dumps({'probe': 'x', 'case': 'a.fail', 'status': 'fail', 'expected': 1, 'checked': 1}),
        json.dumps({'probe': 'x', 'case': 'a.blocked', 'status': 'blocked', 'expected': 1, 'checked': 0}),
        json.dumps({'summary': True, 'expected': 3, 'checked': 2, 'passes': 1, 'failures': 1, 'blocked': 1}),
    ])
    cases, summary = parse_jsonl(lines)
    assert len(cases) == 3 and summary is not None
    assert classify_result({'rc': 1}, cases, summary) == 'failed'
    pass_lines = lines.split('\n')[0] + '\n' + json.dumps({'summary': True, 'expected': 1, 'checked': 1, 'passes': 1, 'failures': 0, 'blocked': 0})
    cases2, summary2 = parse_jsonl(pass_lines)
    assert classify_result({'rc': 0}, cases2, summary2) == 'passed'
    bad_formula = pass_lines.replace('"checked": 1', '"checked": 0', 1)
    c3, s3 = parse_jsonl(bad_formula)
    assert classify_result({'rc': 0}, c3, s3) == 'failed_formula'
    assert classify_result({'rc': None, 'timed_out': True}, cases, summary) == 'failed_timeout'
    assert classify_result({'rc': 0}, [], None) == 'failed_no_summary'
    print('runner selftest ok')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run-id', default=None)
    ap.add_argument('--mode', choices=['preflight', 'signoff'], default='preflight')
    ap.add_argument('--build-root', default='/var/tmp/lv-mps-m10-wp1112-preflight')
    ap.add_argument('--skip-build', action='store_true')
    ap.add_argument('--allow-dirty', action='store_true')
    ap.add_argument('--freeze-manifest', default=None)
    ap.add_argument('--reuse-fresh-build', action='store_true', help='signoff may reuse an independently prebuilt fresh build dir (requires --freeze-manifest and --build-log)')
    ap.add_argument('--build-log', default=None)
    ap.add_argument('--selftest', action='store_true')
    args = ap.parse_args()
    if args.selftest:
        selftest(); return 0
    run_id = args.run_id or (datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ') + '-' + args.mode)
    run_dir = os.path.join(AUDIT, run_id)
    if os.path.exists(run_dir):
        print('refusing to overwrite existing run dir: ' + run_dir, file=sys.stderr); return 3
    os.makedirs(os.path.join(run_dir, 'raw'))
    git = run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, timeout=20)
    git_status = run(['git', 'status', '--short'], cwd=ROOT, timeout=180)
    git_status_rc = git_status.get('rc')
    dirty = (git_status_rc != 0) or bool((git_status.get('stdout') or '').strip())
    if args.mode == 'signoff' and args.skip_build and not args.reuse_fresh_build:
        print('signoff refused: --skip-build is not allowed for formal signoff (use --reuse-fresh-build with a provenance log and freeze manifest if the independent fresh build ran separately)', file=sys.stderr); return 4
    if args.reuse_fresh_build and (args.mode != 'signoff' or not args.freeze_manifest or not args.build_log):
        print('--reuse-fresh-build requires --mode signoff --freeze-manifest and --build-log', file=sys.stderr); return 4
    if args.mode == 'signoff' and dirty and not args.freeze_manifest:
        print('signoff refused: working tree is dirty or git status unavailable and no --freeze-manifest was given', file=sys.stderr); return 4
    git_diff = run(['git', 'diff'], cwd=ROOT, timeout=180) if args.mode == 'signoff' else None
    envlog = {
        'run_id': run_id, 'mode': args.mode, 'started_utc': datetime.now(timezone.utc).isoformat(),
        'host': platform.node(), 'platform': platform.platform(), 'python': sys.version,
        'git_head': (git.get('stdout') or '').strip(), 'git_status_rc': git_status_rc, 'dirty': dirty,
        'git_status_lines': (git_status.get('stdout') or '').splitlines(),
        'git_status_count': len([x for x in (git_status.get('stdout') or '').splitlines() if x.strip()]),
        'git_status_stderr': (git_status.get('stderr') or '').strip(),
        'git_diff_sha256': hashlib.sha256((git_diff.get('stdout') or '').encode('utf-8', 'replace')).hexdigest() if git_diff is not None else None,
        'freeze_manifest': os.path.abspath(args.freeze_manifest) if args.freeze_manifest else None,
        'freeze_manifest_sha256': sha256_file(args.freeze_manifest) if args.freeze_manifest and os.path.isfile(args.freeze_manifest) else None,
        'build_root': args.build_root,
    }
    for cmd, key in [(['uname', '-a'], 'uname'), (['gcc', '--version'], 'gcc'), (['make', '--version'], 'make'), (['python3-config', '--embed', '--ldflags'], 'py_ldflags')]:
        r = run(cmd, timeout=20); envlog[key] = (r.get('stdout') or '').splitlines()[:1]
    tracked_headers = ['cell.h','protocol.h','lifecycle.h','effect.h','auth.h','deps.h','gate.h','update.h','assembly.h','initial.h','ownership.h']
    envlog['header_sha256'] = {}
    for h in tracked_headers:
        hp = os.path.join(ROOT, 'include', 'lvmps', 'kernel', h)
        envlog['header_sha256'][h] = sha256_file(hp) if os.path.isfile(hp) else None

    rows = load_registry()
    libbuild = os.path.join(args.build_root, 'lib')
    lib = os.path.join(libbuild, 'v111', 'liblvmps_v111.a')
    libcic = os.path.join(libbuild, 'v111', 'libcic.a')
    kplug_dir = os.path.join(libbuild, 'v111', 'kplug')
    build_rc = None
    envlog['build_mode'] = 'fresh_make'
    if args.reuse_fresh_build:
        envlog['build_mode'] = 'reused_fresh_build'
        shutil.copyfile(args.build_log, os.path.join(run_dir, 'raw', 'build-v111.log'))
        envlog['build_log'] = 'raw/build-v111.log'
        envlog['build_log_source'] = os.path.abspath(args.build_log)
        envlog['build_log_source_sha256'] = sha256_file(args.build_log)
        build_rc = 0
    elif not args.skip_build:
        if os.path.isdir(libbuild):
            shutil.rmtree(libbuild, ignore_errors=True)
        brev = run(['make', '-s', '-j8', 'BUILD=' + libbuild, 'v111-build', 'v111-cic', 'v111-plugins'], cwd=ROOT, timeout=1200)
        envlog['build_log'] = write_log(run_dir, 'build-v111.log', brev)
        build_rc = brev.get('rc')
    envlog['build_rc'] = build_rc
    envlog['lib_sha256'] = sha256_file(lib) if os.path.isfile(lib) else None
    envlog['libcic_sha256'] = sha256_file(libcic) if os.path.isfile(libcic) else None
    envlog['kplug_sha256'] = {}
    if os.path.isdir(kplug_dir):
        for nm in sorted(x for x in os.listdir(kplug_dir) if x.endswith('.so')):
            kp = os.path.join(kplug_dir, nm)
            envlog['kplug_sha256'][nm] = sha256_file(kp)
    envlog['kplug_count'] = len(envlog['kplug_sha256'])
    freeze_rows = []
    freeze_frozen_all = None
    freeze_fresh_all = None
    if args.freeze_manifest:
        if not os.path.isfile(args.freeze_manifest):
            print('freeze manifest not found: ' + args.freeze_manifest, file=sys.stderr); return 4
        items = parse_freeze_manifest(args.freeze_manifest)
        freeze_rows, freeze_frozen_all, freeze_fresh_all = verify_freeze(items, os.path.join(libbuild, 'v111'))
        envlog['freeze_items'] = freeze_rows
        envlog['freeze_item_count'] = len(freeze_rows)
        envlog['freeze_frozen_all_match'] = freeze_frozen_all
        envlog['fresh_build_matches_freeze'] = freeze_fresh_all
        envlog['freeze_mismatches'] = [r['manifest_path'] for r in freeze_rows if not (r['frozen_artifact_match'] and r['fresh_build_match'])]
    freeze_gate_failed = bool(args.mode == 'signoff' and args.freeze_manifest and not (freeze_frozen_all and freeze_fresh_all))
    pl = run(['python3-config', '--embed', '--ldflags'], timeout=20)
    pyflags = (pl.get('stdout') or '').split()
    probe_out = []
    bdir = os.path.join(args.build_root, 'probes')
    os.makedirs(bdir, exist_ok=True)
    for row in rows:
        src = os.path.join(WP_DIR, row['source'])
        entry = {'id': row['id'], 'name': row['name'], 'mps': row['mps'], 'source': row['source'], 'source_sha256': sha256_file(src) if os.path.isfile(src) else None,
                 'status': 'not_executed', 'cases': [], 'summary': None}
        if freeze_gate_failed:
            entry['status'] = 'failed_freeze_mismatch'
            entry['detail'] = 'freeze manifest SHA verification failed; probes not executed'
            probe_out.append(entry); continue
        if build_rc not in (0, None) or not os.path.isfile(lib):
            entry['status'] = 'blocked_build_failed'
            entry['detail'] = 'v111 build failed rc=%s; see raw/build-v111.log' % build_rc
            probe_out.append(entry); continue
        binp = os.path.join(bdir, row['id'] + '_probe')
        cmd = ['cc', '-std=c17', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wswitch-enum', '-Wno-unused-parameter', '-D_POSIX_C_SOURCE=200809L',
               '-I' + os.path.join(ROOT, 'include'), '-I' + os.path.join(WP_DIR, 'probes'), src,
               os.path.join(WP_DIR, 'probes', 'm10_fx.c'), os.path.join(WP_DIR, 'probes', 'm10_probe_common.c'),
               '-Wl,--whole-archive', lib, libcic, '-Wl,--no-whole-archive', '-rdynamic', '-pthread', '-ldl', '-lm'] + pyflags + ['-o', binp]
        cr = run(cmd, cwd=ROOT, timeout=180)
        if cr.get('rc') != 0:
            entry['compile_log'] = write_log(run_dir, row['id'] + '.compile.log', cr)
            entry['status'] = 'blocked_compile_failed'
            entry['detail'] = 'probe compile failed rc=%s' % cr.get('rc')
            probe_out.append(entry); continue
        env = dict(os.environ); env['LVMPS_V111_KPLUG_DIR'] = kplug_dir; env['LVMPS_M10_KPLUG_DIR'] = kplug_dir
        rr = run([binp], cwd=ROOT, env=env, timeout=row['timeout'])
        entry['log'] = write_log(run_dir, row['id'] + '.log', rr)
        entry['probe_sha256'] = sha256_file(binp)
        cases, summary = parse_jsonl(rr.get('stdout') or '')
        entry['cases'] = cases; entry['summary'] = summary
        entry['exit_code'] = rr.get('rc'); entry['timed_out'] = rr.get('timed_out'); entry['elapsed_s'] = rr.get('elapsed_s')
        entry['status'] = classify_result(rr, cases, summary)
        probe_out.append(entry)
    envlog['finished_utc'] = datetime.now(timezone.utc).isoformat()
    overall = 'passed'
    for e in probe_out:
        if e['status'].startswith('failed'):
            overall = 'failed'; break
        if e['status'] != 'passed':
            overall = 'blocked'
    if build_rc not in (0, None):
        overall = 'blocked_build_failed'
    if freeze_gate_failed:
        overall = 'failed_freeze_mismatch'
    signoff_valid = bool(args.mode == 'signoff' and build_rc == 0 and not freeze_gate_failed)
    if args.mode == 'signoff':
        note = ('formal signoff run against freeze manifest; frozen/fresh SHA verified; blocked/failed items are not passes'
                if signoff_valid and args.freeze_manifest else
                ('formal signoff run (no freeze manifest supplied)' if signoff_valid else 'formal signoff NOT valid: build/freeze verification failed'))
    else:
        note = 'preflight only: not formal signoff; blocked/failed items are not passes'
    result = {'run_id': run_id, 'mode': args.mode, 'overall': overall, 'signoff_valid': signoff_valid, 'env': envlog, 'probes': probe_out,
              'note': note}
    with open(os.path.join(run_dir, 'result.json'), 'w', encoding='utf-8') as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    with open(os.path.join(run_dir, 'env.md'), 'w', encoding='utf-8') as f:
        f.write('# env — ' + run_id + '\n\n')
        for k in ['mode','git_head','git_status_rc','dirty','git_status_count','git_diff_sha256','build_mode','build_rc','build_log_source','build_log_source_sha256','lib_sha256','libcic_sha256','kplug_count','freeze_manifest','freeze_manifest_sha256','freeze_item_count','freeze_frozen_all_match','fresh_build_matches_freeze','uname','gcc','make','python']:
            f.write('- %s: %s\n' % (k, envlog.get(k)))
        if args.freeze_manifest:
            f.write('\n## freeze manifest verification\n')
            for r in envlog.get('freeze_items', []):
                f.write('- %s\n  expected=%s\n  frozen=%s match=%s\n  fresh=%s match=%s\n' % (r['manifest_path'], r['expected_sha256'], r['frozen_artifact_sha256'], r['frozen_artifact_match'], r['fresh_build_sha256'], r['fresh_build_match']))
        f.write('\n## header sha256\n')
        for h, v in envlog['header_sha256'].items(): f.write('- %s: %s\n' % (h, v))
        f.write('\n## kplug sha256\n')
        for h, v in envlog['kplug_sha256'].items(): f.write('- %s: %s\n' % (h, v))
        f.write('\n## git status (snapshot at run start)\n')
        for l in envlog['git_status_lines']: f.write('- ' + l + '\n')
    with open(os.path.join(run_dir, 'summary.md'), 'w', encoding='utf-8') as f:
        f.write('# M10 WP-11/12 independent run `' + run_id + '` (' + args.mode + ')\n\n')
        tail = ' — formal signoff' if args.mode == 'signoff' and signoff_valid else (' (preflight is not signoff)' if args.mode != 'signoff' else ' — signoff NOT valid')
        f.write('- overall: **' + overall + '**' + tail + '\n')
        f.write('- git head: `' + str(envlog.get('git_head')) + '`, dirty=' + str(envlog.get('dirty')) + ', status_count=' + str(envlog.get('git_status_count')) + ', diff_sha256=' + str(envlog.get('git_diff_sha256')) + '\n')
        f.write('- build rc: ' + str(build_rc) + '\n')
        if args.freeze_manifest:
            f.write('- freeze manifest: `' + str(envlog.get('freeze_manifest')) + '` sha256=' + str(envlog.get('freeze_manifest_sha256')) + '\n')
            f.write('- freeze SHA: frozen artifacts matched ' + str(envlog.get('freeze_frozen_all_match')) + '; fresh build matched manifest ' + str(envlog.get('fresh_build_matches_freeze')) + ' (' + str(envlog.get('freeze_item_count')) + ' items)\n')
        f.write('\n')
        for e in probe_out:
            f.write('## ' + e['id'] + ' — ' + e['name'] + '\n\n')
            f.write('- status: **' + e['status'] + '**\n')
            if e['summary'] is not None:
                f.write('- counts: ' + json.dumps(e['summary'], ensure_ascii=False) + '\n')
            if e.get('detail'): f.write('- detail: ' + e['detail'] + '\n')
            f.write('\n| case | status | detail |\n|---|---|---|\n')
            for c in e['cases']:
                det = (c.get('detail') or '').replace('|', '/').replace('\n', ' ')[:300]
                f.write('| `' + (c.get('case') or c.get('name') or '') + '` | ' + c.get('status', '') + ' | ' + det + ' |\n')
            f.write('\n')
    print(json.dumps({'run_dir': run_dir, 'overall': overall, 'probes': [(e['id'], e['status']) for e in probe_out]}, ensure_ascii=False))
    return 0 if overall == 'passed' else (2 if overall == 'blocked' else 1)

if __name__ == '__main__':
    sys.exit(main())
