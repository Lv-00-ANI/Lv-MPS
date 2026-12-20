#!/usr/bin/env python3
"""M10 WP-10 independent verification runner (ownership / kplug.resource).

Runs from Linux/WSL. Preflight: builds v111 from the current source into a fresh
BUILD dir, compiles the independent probes against that archive, runs them with
the real kplug dir and writes append-only evidence under
audit/verification/v111/M10/wp10/runs/<run-id>/.

Signoff: additionally requires the lead freeze manifest (default
audit/verification/v111/M10/freeze-sha-final6.txt), verifies every listed
artifact SHA-256 (25 items), does a fresh source rebuild and verifies all 25
rebuilt artifacts are byte-identical to the manifest, then runs the probes
against those freshly built artifacts.
"""
import argparse, datetime, hashlib, json, os, pathlib, platform, shutil, subprocess, sys

HERE = pathlib.Path(__file__).resolve()
REPO = HERE.parents[6]
PROBES = [
    ("M10-WP10-P01", "wp10_p01_dims", ["LVMPS-34/35/46/28: five-dimension ownership, acquire/derive, type-declared COATTACHED/NON_TRANSFERABLE, check_write, error mapping, fault facts, queries, capacity"]),
    ("M10-WP10-P02", "wp10_p02_transfer_end", ["LVMPS-34/35/46: two-party transfer with generations, old-owner immediate loss, obligation settle/handover, unknown effect retention, END RELEASE/TRANSFER/POOL and active pool definition"]),
    ("M10-WP10-P03", "wp10_p03_persist", ["LVMPS-34/46: real M6b store journal persistence, replay after crash between begin and confirm, END survival, write/unknown store failure never reports success"]),
    ("M10-WP10-P04", "wp10_p04_race", ["LVMPS-34: pthread races: acquire, same-generation begin, concurrent confirm, END vs late unknown effect, check_write after confirm linearization"]),
    ("M10-WP10-P05", "wp10_p05_kplug", ["LVMPS-34/30/53: real plugin loader load/resolve/unload/reload of kplug_resource.so, manifest entry, multi-instance ops, missing gate/cells/faults/arena fail closed"]),
]
INPUTS = [
    "include/lvmps/kernel/ownership.h",
    "include/lvmps/kernel/initial.h",
    "include/lvmps/kernel/store.h",
    "include/lvmps/kernel/type.h",
    "include/lvmps/kernel/plugin.h",
    "src/v111/internal/ownership/ownership_internal.h",
    "src/v111/kernel/ownership/ownership_codec.h",
    "src/v111/kernel/ownership/ownership_codec.c",
    "src/v111/kernel/ownership/ownership_service.c",
    "src/v111/plugins/initial/kplug_resource.c",
    "src/v111/kernel/initial/kernel_plugin_manifest.c",
    "src/v111/kernel/initial/kernel_plugin_snapshot.c",
    "src/v111/boot/plugin_loader.c",
    "src/v111/kernel/store/store_log.c",
    "src/v111/kernel/type/base_types.c",
]
REQUIRED_FREEZE = ["liblvmps_v111.a", "libcic.a", "kplug_resource.so", "kplug_type_system.so",
                   "kplug_meta_loader.so", "kplug_base_types.so"]

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

def run(cmd, log_path, env=None, timeout=600):
    with open(log_path, "w", encoding="utf-8", errors="replace") as lf:
        try:
            p = subprocess.run(cmd, cwd=str(REPO), stdout=lf, stderr=subprocess.STDOUT, env=env, timeout=timeout)
            return p.returncode
        except subprocess.TimeoutExpired:
            lf.write(f"\n[wp10 runner] TIMEOUT after {timeout}s\n")
            return 124

def parse_probe_log(path, pid):
    cases = []
    summary = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line.startswith("{"):
                continue
            try:
                obj = json.loads(line)
            except Exception:
                continue
            if obj.get("summary"):
                summary = obj
            elif obj.get("probe") == pid:
                cases.append(obj)
    return cases, summary

def parse_freeze(path):
    entries = []
    for raw in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2 or len(parts[0]) != 64:
            raise ValueError(f"bad freeze line: {raw!r}")
        entries.append((parts[0].lower(), parts[1].strip()))
    return entries

def relative_to_v111(p):
    marker = "/v111/"
    i = p.find(marker)
    if i < 0:
        return None
    return p[i + len(marker):]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["preflight", "signoff"], default="preflight")
    ap.add_argument("--run-id", required=True)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp10-build")
    ap.add_argument("--repo-root", default=str(REPO))
    ap.add_argument("--freeze-manifest", default=None,
                    help="lead freeze SHA manifest (signoff mode; default audit/verification/v111/M10/freeze-sha-final6.txt)")
    args = ap.parse_args()
    repo = pathlib.Path(args.repo_root).resolve()
    audit_root = repo / "audit/verification/v111/M10/wp10/runs" / args.run_id
    raw = audit_root / "raw"
    raw.mkdir(parents=True, exist_ok=True)
    wp = repo / "tests/v111/independent/m10/wp10"
    build_root = args.build_root
    libdir = f"{build_root}/v111"
    ok = True
    notes = []
    freeze_manifest = None
    freeze_entries = []
    freeze_checks = []
    freeze_ok = None
    fresh_match = None
    freeze_manifest_sha = None
    if args.mode == "signoff":
        freeze_manifest = pathlib.Path(args.freeze_manifest) if args.freeze_manifest else (repo / "audit/verification/v111/M10/freeze-sha-final6.txt")
        if not freeze_manifest.exists():
            print(f"[signoff refused] missing lead freeze manifest: {freeze_manifest}")
            return 3
        try:
            freeze_entries = parse_freeze(freeze_manifest)
        except Exception as e:
            print(f"[signoff refused] bad freeze manifest: {e}")
            return 3
        freeze_manifest_sha = sha256(freeze_manifest)
        shutil.copyfile(freeze_manifest, raw / "freeze-manifest.txt")
        base_names = {pathlib.Path(p).name for _, p in freeze_entries}
        missing_required = [n for n in REQUIRED_FREEZE if n not in base_names]
        if len(freeze_entries) < 25 or missing_required:
            print(f"[signoff refused] manifest has {len(freeze_entries)} entries; missing required {missing_required}")
            return 3
        for expected, path in freeze_entries:
            fp = pathlib.Path(path)
            actual = sha256(fp) if fp.exists() else None
            good = actual == expected
            freeze_checks.append({"path": path, "expected": expected, "actual": actual, "ok": good})
        freeze_ok = all(c["ok"] for c in freeze_checks)
        if not freeze_ok:
            bad = [c for c in freeze_checks if not c["ok"]]
            print(f"[signoff refused] {len(bad)} frozen artifact(s) missing/mismatched")
            return 3
        notes.append(f"signoff mode: lead freeze manifest {freeze_manifest} sha256={freeze_manifest_sha}; {len(freeze_checks)}/{len(freeze_checks)} artifact SHA-256 match")
    else:
        notes.append("preflight mode: working tree may be dirty; NOT a signoff")

    env = os.environ.copy()
    jobs = str(max(1, min(8, os.cpu_count() or 1)))
    rc = run(["make", f"-j{jobs}", f"BUILD={build_root}", "LV_MPS_INTERNAL=1", "_v111_lib", "_v111_plugins", "_v111_cic"], raw / "build-v111.log")
    if rc != 0:
        ok = False
        notes.append(f"build-v111 failed rc={rc}")
    if ok and args.mode == "signoff":
        fresh_checks = []
        for c in freeze_checks:
            rel = relative_to_v111(c["path"])
            rebuilt = pathlib.Path(build_root) / "v111" / rel if rel else None
            actual = sha256(rebuilt) if rebuilt is not None and rebuilt.exists() else None
            good = actual == c["expected"]
            fresh_checks.append({"path": c["path"], "rel": rel, "expected": c["expected"], "rebuilt_actual": actual, "rebuilt_ok": good})
            c["rebuilt_actual"] = actual
            c["rebuilt_ok"] = good
        fresh_match = all(c["rebuilt_ok"] for c in fresh_checks)
        if not fresh_match:
            ok = False
            notes.append("fresh rebuild artifacts differ from the lead freeze manifest")
        else:
            notes.append(f"fresh rebuild in {build_root} reproduced all {len(fresh_checks)} frozen artifacts byte-for-byte")
    probes_res = []
    if ok:
        rc = run(["bash", str(wp / "scripts/build_probes.sh"), str(repo), libdir, f"{build_root}/probes"], raw / "build-probes.log", timeout=600)
        if rc != 0:
            ok = False
            notes.append(f"build-probes failed rc={rc}")
    if ok:
        for pid, binary, coverage in PROBES:
            log_path = raw / f"{pid}.log"
            penv = env.copy()
            penv["LVMPS_V111_KPLUG_DIR"] = f"{libdir}/kplug"
            with open(log_path, "w", encoding="utf-8", errors="replace") as lf:
                try:
                    p = subprocess.run([f"{build_root}/probes/{binary}"], cwd=str(repo), stdout=lf, stderr=subprocess.STDOUT, env=penv, timeout=180)
                    prc = p.returncode
                except subprocess.TimeoutExpired:
                    lf.write("\n[wp10 runner] TIMEOUT after 180s\n")
                    prc = 124
            cases, summary = parse_probe_log(log_path, pid)
            fails = [c for c in cases if c.get("status") == "fail"]
            blocked = [c for c in cases if c.get("status") == "blocked"]
            passes = [c for c in cases if c.get("status") == "pass"]
            counts_ok = bool(summary) and summary.get("checked") == len(passes) + len(fails) and summary.get("expected") == summary.get("checked") + len(blocked) and summary.get("total_cases") == len(cases)
            if not summary or not counts_ok or prc not in (0, 1, 2):
                ok = False
                notes.append(f"{pid}: missing/inconsistent summary or abnormal exit rc={prc}")
            if summary and summary.get("blocked", 0) > 0:
                ok = False
            probes_res.append({
                "id": pid, "binary": binary, "coverage": coverage, "exit_code": prc,
                "summary": summary, "counts_consistent": counts_ok,
                "cases_total": len(cases), "passes": len(passes), "failures": len(fails), "blocked": len(blocked),
                "failed_cases": [{"case": c["case"], "detail": c.get("detail", "")} for c in fails],
                "blocked_cases": [{"case": c["case"], "detail": c.get("detail", "")} for c in blocked],
                "log": f"raw/{pid}.log",
            })
    totals = {"cases": sum(p["cases_total"] for p in probes_res), "passes": sum(p["passes"] for p in probes_res),
              "failures": sum(p["failures"] for p in probes_res), "blocked": sum(p["blocked"] for p in probes_res)}
    inputs = []
    for rel in INPUTS:
        fp = repo / rel
        inputs.append({"path": rel, "present": fp.exists(), "sha256": sha256(fp) if fp.exists() else None})
    git_head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(repo), capture_output=True, text=True).stdout.strip()
    git_status = subprocess.run(["git", "status", "--porcelain=v1"], cwd=str(repo), capture_output=True, text=True).stdout
    compiler = subprocess.run(["cc", "--version"], capture_output=True, text=True).stdout.splitlines()[:1]
    conditions_ok = ok and totals["failures"] == 0 and totals["blocked"] == 0 and (args.mode != "signoff" or (freeze_ok and fresh_match))
    result = {
        "run_id": args.run_id, "mode": args.mode, "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "repo_root": str(repo), "build_root": build_root, "git_head": git_head,
        "overall": "pass" if conditions_ok else ("fail" if totals["failures"] else "blocked"),
        "notes": notes, "totals": totals, "probes": probes_res, "inputs_sha256": inputs,
        "freeze": {
            "manifest": str(freeze_manifest) if freeze_manifest else None,
            "manifest_sha256": freeze_manifest_sha,
            "entries": len(freeze_entries),
            "artifacts_ok": freeze_ok,
            "fresh_rebuild_reproduces_freeze": fresh_match,
            "checks": freeze_checks,
        } if args.mode == "signoff" else None,
        "environment": {"platform": platform.platform(), "compiler": compiler, "kernel": platform.release()},
        "git_status_porcelain": git_status,
    }
    with open(audit_root / "result.json", "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2, ensure_ascii=False)
        f.write("\n")
    with open(audit_root / "env.md", "w", encoding="utf-8") as f:
        f.write(f"# WP-10 run {args.run_id} environment\n\n")
        f.write(f"- mode: `{args.mode}`\n- timestamp_utc: {result['timestamp_utc']}\n")
        f.write(f"- repo: `{repo}`\n- git HEAD: `{git_head}`\n- build root: `{build_root}`\n")
        f.write(f"- platform: {platform.platform()}\n- kernel: {platform.release()}\n- compiler: {compiler}\n")
        f.write("- kplug dir: `" + libdir + "/kplug`\n")
        if args.mode == "signoff":
            f.write(f"- freeze manifest: `{freeze_manifest}`\n- freeze manifest SHA-256: `{freeze_manifest_sha}`\n")
            f.write(f"- frozen artifacts SHA-256 verified: {sum(1 for c in freeze_checks if c['ok'])}/{len(freeze_checks)}\n")
            f.write(f"- fresh rebuild reproduces all frozen artifacts: {fresh_match}\n\n")
            f.write("## Frozen artifact SHA-256 checks (lead manifest vs frozen files vs fresh rebuild)\n\n")
            f.write("| frozen path | expected | frozen actual | rebuilt actual | ok |\n|---|---|---|---|---|\n")
            for c in freeze_checks:
                f.write(f"| `{c['path']}` | `{c['expected']}` | `{c['actual']}` | `{c.get('rebuilt_actual')}` | {c['ok'] and c.get('rebuilt_ok', False)} |\n")
        f.write("\n## Input source SHA-256 (observed, not a lead freeze manifest)\n\n")
        f.write("| path | present | sha256 |\n|---|---|---|\n")
        for i in inputs:
            f.write(f"| {i['path']} | {i['present']} | `{i['sha256']}` |\n")
        f.write("\n## git status --porcelain (truncated to 8000 chars)\n\n```\n" + git_status[:8000] + "\n```\n")
    with open(audit_root / "summary.md", "w", encoding="utf-8") as f:
        f.write(f"# WP-10 run {args.run_id} summary\n\n")
        f.write(f"- mode: **{args.mode}**\n- overall: **{result['overall']}**\n- totals: {totals}\n")
        f.write("- notes: " + "; ".join(notes) + "\n\n")
        if args.mode == "signoff":
            f.write(f"- freeze manifest: `{freeze_manifest}` (sha256 `{freeze_manifest_sha}`)\n")
            f.write(f"- frozen artifacts verified: {len([c for c in freeze_checks if c['ok']])}/{len(freeze_checks)}; fresh rebuild byte-identical to freeze: {fresh_match}\n\n")
        f.write("| probe | exit | cases | pass | fail | blocked | counts_consistent |\n|---|---:|---:|---:|---:|---:|---|\n")
        for p in probes_res:
            f.write(f"| {p['id']} | {p['exit_code']} | {p['cases_total']} | {p['passes']} | {p['failures']} | {p['blocked']} | {p['counts_consistent']} |\n")
        for p in probes_res:
            if p["failed_cases"] or p["blocked_cases"]:
                f.write(f"\n## {p['id']} failures/blocked\n\n")
                for c in p["failed_cases"]:
                    f.write(f"- FAIL `{c['case']}`: {c['detail']}\n")
                for c in p["blocked_cases"]:
                    f.write(f"- BLOCKED `{c['case']}`: {c['detail']}\n")
    print(json.dumps({"run_id": args.run_id, "mode": args.mode, "overall": result["overall"], "totals": totals,
                      "freeze_artifacts_ok": freeze_ok, "fresh_rebuild_reproduces_freeze": fresh_match,
                      "audit": str(audit_root)}, ensure_ascii=False))
    if totals["failures"] > 0 or (args.mode == "signoff" and not (freeze_ok and fresh_match)):
        return 1
    if totals["blocked"] > 0 or not ok:
        return 2
    return 0

if __name__ == "__main__":
    sys.exit(main())

