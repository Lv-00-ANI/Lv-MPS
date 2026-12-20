#!/usr/bin/env python3
"""M10 WP-06 independent verification runner (gate-origin full-field faults).

Runs from Linux/WSL. For both preflight and signoff it requires a fresh BUILD
directory, builds v111-build + v111-cic + v111-plugins from the current tree,
compiles and runs the independent probes (P01 gate observer, P02 bridge /
capacity, P03 hot-path differential, P04 static surface) and writes
append-only evidence to audit/verification/v111/M10/wp06/runs/<run-id>/.

In --mode signoff the lead freeze manifest must list exactly 25 artifacts
(liblvmps_v111.a, libcic.a, 23 kplug .so), every frozen file and every fresh
build artifact must match the manifest SHA-256, and every probe must pass.
"""
import argparse, datetime, hashlib, json, os, pathlib, platform, re, shlex, subprocess, sys

HERE = pathlib.Path(__file__).resolve()
WP = HERE.parents[1]
REPO_DEFAULT = HERE.parents[6]
DEFAULT_FREEZE = "audit/verification/v111/M10/freeze-sha-final6.txt"

def now_iso():
    return datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).isoformat(timespec="seconds")

def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

def run_capture(cmd, log_path, cwd, env=None, timeout=1800):
    with open(log_path, "w", encoding="utf-8", errors="replace") as lf:
        lf.write("$ " + " ".join(shlex.quote(str(c)) for c in cmd) + "\n")
        lf.flush()
        try:
            p = subprocess.run([str(c) for c in cmd], cwd=str(cwd), stdout=lf,
                               stderr=subprocess.STDOUT, env=env, timeout=timeout)
            lf.write(f"\n[runner] exit_code={p.returncode}\n")
            return p.returncode
        except subprocess.TimeoutExpired:
            lf.write(f"\n[runner] TIMEOUT after {timeout}s\n")
            return 124
        except Exception as e:
            lf.write(f"\n[runner] EXEC_ERROR {e!r}\n")
            return 125

def cmd_stdout(cmd):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        return (p.stdout + p.stderr).strip()
    except Exception as e:
        return f"<error {e!r}>"

def read_probe_conf(wp):
    entries = []
    p = wp / "config/probes.conf"
    for line in p.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = [x.strip() for x in line.split("|", 3)]
        if len(parts) != 4:
            continue
        entries.append({"id": parts[0], "entry": parts[1], "kind": parts[2], "desc": parts[3]})
    return entries

def parse_probe_log(path, pid):
    cases, summary, bad = [], None, []
    for ln in pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        s = ln.strip()
        if not s.startswith("{"):
            continue
        try:
            obj = json.loads(s)
        except Exception as e:
            bad.append(s[:160])
            continue
        if obj.get("summary"):
            summary = obj
        elif obj.get("probe") == pid:
            cases.append(obj)
    return cases, summary, bad

def parse_freeze(path):
    entries = []
    for ln in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        s = ln.strip()
        if not s or s.startswith("#"):
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+(\S.*)$", s)
        if not m:
            raise ValueError("bad freeze line: " + s[:120])
        entries.append({"sha256": m.group(1).lower(), "path": m.group(2).strip()})
    return entries

def built_rel_from_frozen(frozen_path):
    m = re.search(r"/v111/(liblvmps_v111\.a|libcic\.a|kplug/[^/]+)$", frozen_path)
    if not m:
        return None
    return m.group(1)

def verify_freeze(freeze_path, build_root, mode):
    info = {"manifest": str(freeze_path), "present": False, "entries": [],
            "all_ok": False, "problems": []}
    fp = pathlib.Path(freeze_path)
    if not fp.exists():
        info["problems"].append("freeze manifest missing")
        return info
    info["present"] = True
    try:
        entries = parse_freeze(fp)
    except Exception as e:
        info["problems"].append(f"freeze parse error: {e}")
        return info
    if len(entries) != 25:
        info["problems"].append(f"freeze entries={len(entries)} expected 25")
    bv = pathlib.Path(build_root) / "v111"
    for e in entries:
        rel = built_rel_from_frozen(e["path"])
        frozen_p = pathlib.Path(e["path"])
        built_p = (bv / rel) if rel else None
        rec = {"path": e["path"], "expected_sha256": e["sha256"], "rel": rel,
               "frozen_exists": frozen_p.exists(), "frozen_sha256": None, "frozen_ok": False,
               "built_path": str(built_p) if built_p else None,
               "built_exists": bool(built_p and built_p.exists()), "built_sha256": None,
               "built_ok": False}
        if frozen_p.exists():
            rec["frozen_sha256"] = sha256_file(frozen_p)
            rec["frozen_ok"] = rec["frozen_sha256"] == e["sha256"]
        if built_p and built_p.exists():
            rec["built_sha256"] = sha256_file(built_p)
            rec["built_ok"] = rec["built_sha256"] == e["sha256"]
        if not rec["frozen_ok"]:
            info["problems"].append(f"frozen artifact SHA mismatch/missing: {e['path']}")
        if not rec["built_ok"]:
            info["problems"].append(f"fresh BUILT artifact SHA mismatch/missing: {rel}")
        info["entries"].append(rec)
    if len(entries) == 25 and not info["problems"]:
        info["all_ok"] = True
    return info

def write_md(run_dir, result):
    e = result["env"]
    lines = []
    lines.append(f"# WP-06 run {result['run_id']} ({result['mode']})\n")
    lines.append(f"- time: {result['started_at']}")
    lines.append(f"- repo: {e['repo_root']}")
    lines.append(f"- git HEAD: {e['git_head']} (tracked dirty: {e['git_tracked_dirty']})")
    lines.append(f"- BUILD: {result['build_root']}")
    lines.append(f"- backend: {result['backend']}")
    lines.append(f"- overall pass: {result['overall_pass']}")
    lines.append(f"- freeze manifest: {result['freeze'].get('manifest')} present={result['freeze'].get('present')} all_ok={result['freeze'].get('all_ok')}")
    lines.append("")
    lines.append("## Probes\n")
    lines.append("| id | kind | rc | expected | checked | passes | failures | blocked | verdict |")
    lines.append("|---|---|---:|---:|---:|---:|---:|---:|---|")
    for p in result["probes"]:
        s = p.get("summary") or {}
        lines.append(f"| {p['id']} | {p['kind']} | {p['rc']} | {s.get('expected','-')} | {s.get('checked','-')} | {s.get('passes','-')} | {s.get('failures','-')} | {s.get('blocked','-')} | {p.get('verdict','-')} |")
    lines.append("")
    lines.append("## Artifact SHA-256 (fresh BUILD)\n")
    for k, v in result["artifacts"].items():
        lines.append(f"- `{k}`: `{v}`")
    lines.append("")
    lines.append("## Notes\n")
    for n in result.get("notes", []):
        lines.append(f"- {n}")
    (run_dir / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    env = []
    env.append(f"# WP-06 run environment ({result['run_id']})\n")
    env.append(f"- timestamp: {result['started_at']}")
    env.append(f"- platform: {e['platform']}")
    env.append(f"- uname: {e['uname']}")
    env.append(f"- cc: {e['cc']}")
    env.append(f"- python: {e['python']}")
    env.append(f"- git head: {e['git_head']}")
    env.append(f"- git tracked dirty: {e['git_tracked_dirty']}")
    env.append(f"- git status tracked:\n```\n{e['git_status_tracked']}\n```")
    env.append(f"- build root: {result['build_root']} (fresh: {result['fresh_build_dir']})")
    env.append(f"- freeze manifest: {result['freeze'].get('manifest')}")
    env.append("")
    env.append("## Input SHA-256\n")
    for k, v in result["inputs"].items():
        env.append(f"- `{k}`: `{v}`")
    (run_dir / "env.md").write_text("\n".join(env) + "\n", encoding="utf-8")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["preflight", "signoff"], default="preflight")
    ap.add_argument("--run-id", required=True)
    ap.add_argument("--build-root", required=True)
    ap.add_argument("--repo-root", default=str(REPO_DEFAULT))
    ap.add_argument("--freeze-file", default=None)
    args = ap.parse_args()
    repo = pathlib.Path(args.repo_root).resolve()
    wp = repo / "tests/v111/independent/m10/wp06"
    audit_root = repo / "audit/verification/v111/M10/wp06/runs" / args.run_id
    if audit_root.exists():
        print("[refused] run-id already exists (append-only):", audit_root)
        return 3
    build_root = pathlib.Path(args.build_root).resolve()
    libdir = build_root / "v111"
    if (libdir / "liblvmps_v111.a").exists():
        print("[refused] BUILD is not fresh (liblvmps_v111.a already exists):", libdir)
        return 3
    raw = audit_root / "raw"
    raw.mkdir(parents=True, exist_ok=False)
    freeze_path = args.freeze_file or (repo / DEFAULT_FREEZE)
    if args.mode == "signoff" and not pathlib.Path(freeze_path).exists():
        print("[refused] signoff requires lead freeze manifest:", freeze_path)
        return 3

    started = now_iso()
    notes = []
    result = {"run_id": args.run_id, "mode": args.mode, "started_at": started,
              "repo_root": str(repo), "build_root": str(build_root),
              "backend": "real-abi", "overall_pass": False, "probes": [],
              "artifacts": {}, "inputs": {}, "env": {}, "freeze": {}, "notes": notes,
              "fresh_build_dir": True}

    # environment + input hashes
    git_head = cmd_stdout(["git", "-C", str(repo), "rev-parse", "HEAD"])
    git_status = cmd_stdout(["git", "-C", str(repo), "status", "--porcelain=v1", "--untracked-files=no"])
    env = {"repo_root": str(repo), "git_head": git_head,
           "git_tracked_dirty": bool(git_status.strip()),
           "git_status_tracked": git_status,
           "platform": platform.platform(),
           "uname": cmd_stdout(["uname", "-a"]),
           "cc": cmd_stdout(["cc", "--version"]).splitlines()[0] if cmd_stdout(["cc", "--version"]) else "unknown",
           "python": sys.version.replace("\n", " ")}
    result["env"] = env
    inputs = {}
    for rel in ["include/lvmps/kernel/fault.h", "include/lvmps/kernel/gate.h",
                "src/v111/kernel/cell/gate.c", "src/v111/kernel/fault/fault_service.c",
                "src/v111/kernel/fault/gate_fault_bridge.c",
                "src/v111/internal/fault/fault_internal.h",
                "src/v111/internal/fault/gate_fault_bridge.h",
                "src/v111/internal/cell/gate_internal.h"]:
        p = repo / rel
        if p.exists():
            inputs[rel] = sha256_file(p)
    for p in sorted((wp / "probes").glob("*")):
        if p.is_file():
            inputs[str(p.relative_to(repo))] = sha256_file(p)
    for p in sorted((wp / "scripts").glob("*")):
        if p.is_file() and p.name not in ("fix_stats_details.py",):
            inputs[str(p.relative_to(repo))] = sha256_file(p)
    result["inputs"] = inputs

    # 1. fresh build
    build_env = dict(os.environ)
    build_env["LOCK_SECS"] = "3600"
    b_rc = run_capture(["make", "-j8", f"BUILD={build_root}", "v111-build", "v111-cic", "v111-plugins"],
                       raw / "build.log", repo, env=build_env, timeout=3600)
    result["build_rc"] = b_rc
    if b_rc != 0:
        notes.append(f"fresh build failed rc={b_rc}")
    for rel in ["liblvmps_v111.a", "libcic.a"]:
        p = libdir / rel
        if p.exists():
            result["artifacts"][f"v111/{rel}"] = sha256_file(p)
    if (libdir / "kplug").exists():
        for p in sorted((libdir / "kplug").glob("*.so")):
            result["artifacts"][f"v111/kplug/{p.name}"] = sha256_file(p)

    # 2. freeze manifest verification
    fr = verify_freeze(freeze_path, build_root, args.mode)
    result["freeze"] = fr
    if args.mode == "signoff" and not fr.get("all_ok"):
        notes.append("signoff freeze verification failed: " + "; ".join(fr.get("problems", [])[:8]))
    if args.mode == "preflight" and fr.get("present"):
        notes.append("preflight freeze manifest observed (informational, all_ok=%s)" % fr.get("all_ok"))

    # 3. compile C probes
    probes_conf = read_probe_conf(wp)
    c_entries = [e["entry"] for e in probes_conf if e["kind"].startswith("c-")]
    bin_dir = build_root / "wp06-probes"
    c_rc = 125
    if b_rc == 0 and c_entries:
        c_rc = run_capture(["bash", str(wp / "scripts/build_probes.sh"), str(repo), str(libdir), str(bin_dir)] + c_entries,
                           raw / "build-probes.log", repo, timeout=600)
    result["compile_rc"] = c_rc
    if c_rc != 0:
        notes.append(f"probe compile failed rc={c_rc}")

    # 4. run probes
    any_fail = False
    for pe in probes_conf:
        pid, entry, kind = pe["id"], pe["entry"], pe["kind"]
        log = raw / f"{pid}.log"
        if kind.startswith("c-"):
            cmd = [str(bin_dir / entry)]
            if c_rc != 0 or not (bin_dir / entry).exists():
                log.write_text("[runner] probe binary unavailable (compile failed)\n", encoding="utf-8")
                rc = 125
            else:
                rc = run_capture(cmd, log, repo, timeout=240)
        else:
            cmd = [sys.executable, str(wp / "scripts" / entry), "--repo-root", str(repo), "--lib", str(libdir / "liblvmps_v111.a"), "--backend", "real-abi"]
            rc = run_capture(cmd, log, repo, timeout=240)
        cases, summary, bad = parse_probe_log(log, pid)
        problems = []
        if bad:
            problems.append(f"unparseable JSON lines={len(bad)}")
        if summary is None:
            problems.append("missing summary")
        else:
            exp, chk = summary.get("expected"), summary.get("checked")
            ps, fa, bl = summary.get("passes"), summary.get("failures"), summary.get("blocked")
            if summary.get("verdict") != "pass":
                problems.append("verdict!=pass")
            if summary.get("failures") != 0 or summary.get("blocked") != 0:
                problems.append("failures/blocked nonzero")
            if not exp or not chk or exp != chk or chk != (ps or 0) + (fa or 0) + (bl or 0) or (ps or 0) != len(cases):
                problems.append("count formula/case count mismatch")
            if len(cases) != exp:
                problems.append(f"cases={len(cases)} expected={exp}")
            if any(c.get("status") != "pass" for c in cases):
                problems.append("non-pass case present")
        if rc != 0:
            problems.append(f"process rc={rc}")
        verdict = "pass" if not problems else "fail"
        if verdict != "pass":
            any_fail = True
        result["probes"].append({"id": pid, "entry": entry, "kind": kind, "desc": pe["desc"],
                                 "rc": rc, "verdict": verdict, "problems": problems,
                                 "summary": summary, "cases_total": len(cases),
                                 "cases_failed": [c.get("case") for c in cases if c.get("status") != "pass"],
                                 "log": str(log.relative_to(audit_root))})
        if problems:
            notes.append(f"{pid}: " + "; ".join(problems))

    result["overall_pass"] = (b_rc == 0 and c_rc == 0 and not any_fail and
                              (args.mode != "signoff" or bool(fr.get("all_ok"))))
    result["finished_at"] = now_iso()
    (audit_root / "result.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    write_md(audit_root, result)
    print(json.dumps({"run_id": args.run_id, "mode": args.mode, "overall_pass": result["overall_pass"],
                      "build_rc": b_rc, "compile_rc": c_rc,
                      "freeze_all_ok": fr.get("all_ok"),
                      "probes": [(p["id"], p["verdict"], (p.get("summary") or {}).get("expected")) for p in result["probes"]]},
                     ensure_ascii=False))
    return 0 if result["overall_pass"] else 1

if __name__ == "__main__":
    sys.exit(main())
