#!/usr/bin/env python3
"""M8 independent verification runner (task-69).
 * Backends: planning (py self-tests only; accepts NOTHING as evidence),
 * real-abi (builds v111 + independent probes in a private BUILD, runs them,
 * writes append-only evidence under audit/verification/v111/M8/runs/<run-id>/).
 * MPS-17 budget is NOT declared (lead ruling U9): observations only, never pass.
 * MPS-12/48 are not closed (M6c P06 / U-REBUILD-FULL blocked)."""
import argparse, hashlib, json, os, platform, sys
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M8_INDEP = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(M8_INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m8v_common as C

AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M8")
RUNS_DIR = os.path.join(AUDIT, "runs")
C_PROBES = ["M8-P01", "M8-P02", "M8-P03", "M8-P04", "M8-P05"]
EU_MAP = {
 "EU1 real OS isolation admission and actual enforcement (O1)": ["M8-P01"],
 "EU2 untrusted cannot bypass / no silent downgrade / mode-trust axes (O1/O3)": ["M8-P01", "M8-P02"],
 "EU3 hot-path runtime cost observation (alloc/syscall/lock/clock/latency) (O2)": ["M8-P03", "M8-P06"],
 "EU4 N/10N meta-domain increment and boundary control (MPS-02/17)": ["M8-P03", "M8-P04"],
 "EU5 slow path cost / strict-hot / type service slow checker (O2.6)": ["M8-P03"],
 "EU6 observability zero-alloc/disableable/bounded/no decision change (O2.5)": ["M8-P04", "M8-P03"],
 "EU7 static reachability and applicability honesty (O2.3/O2.7)": ["M8-P06"],
 "EU8 real multiprocess control vs isolated worker slice (O3.2)": ["M8-P05"],
 "EU9 evidence/dependencies/runner self-test/independence (MPS-18 slice)": ["M8-P06", "M8-P07"],
}
MPS_MAP = {
 "MPS-02 meta system does not carry per-task business decisions (M8 slice)": ["M8-P03", "M8-P04"],
 "MPS-07 revocation semantics (M8 slice: real isolation as resource-entry fence evidence only)": ["M8-P01", "M8-P02"],
 "MPS-12 control process separable from instances (M8 slice)": ["M8-P05"],
 "MPS-17 high-frequency mechanism path has checkable upper bound (observations only; budget undeclared)": ["M8-P03", "M8-P04", "M8-P06"],
 "MPS-48 meta-process rebuild and recovery binding (not covered in M8; M6c P06 blocked)": [],
 "MPS-51 restricted/unrestricted modes and explicit grants (M8 slice: trust/isolation axes)": ["M8-P01", "M8-P02"],
}

# Case-level EU/MPS mapping: a failing strict-hot criterion (P03.T09/T10, P06.S05)
# must not turn unrelated slices (N/10N meta increment, observability, evidence)
# into failures. Prefix matching over probe JSONL case ids.
EU_CASES = {
 "EU1 real OS isolation admission and actual enforcement (O1)": ["P01."],
 "EU2 untrusted cannot bypass / no silent downgrade / mode-trust axes (O1/O3)": ["P01.", "P02."],
 "EU3 hot-path runtime cost observation (alloc/syscall/lock/clock/latency) (O2)": ["P03.C00", "P03.C01", "P03.T01", "P03.T02", "P03.T03", "P03.T04", "P03.T05", "P03.T06", "P03.T07", "P03.T08", "P03.T09", "P03.T10", "P06.S04", "P06.S05", "P06.S07", "P06.S08", "P06.S09"],
 "EU4 N/10N meta-domain increment and boundary control (MPS-02/17)": ["P03.T15", "P03.T16", "P04."],
 "EU5 slow path cost / strict-hot / type service slow checker (O2.6)": ["P03.T11", "P03.T12", "P03.T13", "P03.T14"],
 "EU6 observability zero-alloc/disableable/bounded/no decision change (O2.5)": ["P04.", "P03.T17"],
 "EU7 static reachability and applicability honesty (O2.3/O2.7)": ["P06.S01", "P06.S02", "P06.S03", "P06.S04", "P06.S05", "P06.S06", "P06.S10"],
 "EU8 real multiprocess control vs isolated worker slice (O3.2)": ["P05."],
 "EU9 evidence/dependencies/runner self-test/independence (MPS-18 slice)": ["P06.S01", "P06.S02", "P06.S03", "P06.S04", "P06.S06", "P06.S07", "P06.S08", "P06.S09", "P06.S10", "P07."],
}
MPS_CASES = {
 "MPS-02 meta system does not carry per-task business decisions (M8 slice)": ["P03.T15", "P03.T16", "P04."],
 "MPS-07 revocation semantics (M8 slice: real isolation as resource-entry fence evidence only)": ["P01.", "P02."],
 "MPS-12 control process separable from instances (M8 slice)": ["P05."],
 "MPS-48 meta-process rebuild and recovery binding (not covered in M8; M6c P06 blocked)": [],
 "MPS-51 restricted/unrestricted modes and explicit grants (M8 slice: trust/isolation axes)": ["P01.", "P02."],
}

def load_registry():
    rows = []
    with open(os.path.join(M8_INDEP, "config", "probes.conf"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"): continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) < 5: continue
            rows.append({"id": parts[0], "kind": parts[1], "name": parts[2], "source": parts[3], "timeout": int(parts[4])})
    return rows

def sh(cmd, cwd=None, env=None, timeout=180):
    return C.run(cmd, cwd=cwd, env=env, timeout=timeout)

def git_info():
    head = sh(["git", "rev-parse", "HEAD"], cwd=ROOT, timeout=20)
    status = sh(["git", "status", "--porcelain"], cwd=ROOT, timeout=20)
    diff = sh(["git", "diff", "--binary"], cwd=ROOT, timeout=60)
    head_s = (head.get("stdout") or "").strip() if head.get("rc") == 0 else "unknown"
    st = status.get("stdout") or ""
    h = hashlib.sha256(); h.update(st.encode("utf-8", "replace")); h.update((diff.get("stdout") or "").encode("utf-8", "replace"))
    return head_s, st, h.hexdigest()[:16]

def run_id_for(backend, head, status, explicit=None):
    if explicit: return explicit
    from datetime import datetime, timezone
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
    dirty = hashlib.sha256(status.encode("utf-8", "replace")).hexdigest()[:8]
    base = "%s-%s-%s-%s" % (stamp, head[:7], dirty, backend)
    os.makedirs(RUNS_DIR, exist_ok=True)
    n = 1
    while True:
        cand = "%s-%02d" % (base, n)
        if not os.path.exists(os.path.join(RUNS_DIR, cand)): return cand
        n += 1

def run_py_probe(row, run_dir, env):
    src = os.path.join(M8_INDEP, row["source"])
    if not os.path.isfile(src):
        return C.probe_from_summary(row["id"], row["name"], "py", None,
                                    {"start_error": True, "stderr": "source missing", "stdout": ""})
    res = sh([sys.executable, src, ROOT], cwd=ROOT, env=env, timeout=row["timeout"])
    raw = C.write_log(run_dir, row["id"].lower() + ".log", res, "python3 " + row["source"])
    return C.probe_from_summary(row["id"], row["name"], "py", os.path.relpath(raw, run_dir), res)

def run_c_probe(row, run_dir, build_root, env):
    binp = os.path.join(build_root, "bin", os.path.splitext(os.path.basename(row["source"]))[0])
    if not os.path.isfile(binp):
        blk = {"id": row["id"], "name": row["name"], "kind": "probe", "backend": "c", "raw": None, "rc": None,
               "signal": None, "timed_out": False, "start_error": False, "elapsed": 0.0, "expected": 1, "checked": 0,
               "passes": 0, "failures": 0, "blocked": 1, "count_formula_ok": True, "verdict": "blocked",
               "reasons": ["probe binary not built"], "binary_sha256": None, "cases": [], "observes": []}
        return blk
    res = sh([binp], cwd=ROOT, env=env, timeout=row["timeout"])
    raw = C.write_log(run_dir, row["id"].lower() + ".log", res)
    return C.probe_from_summary(row["id"], row["name"], "c", os.path.relpath(raw, run_dir), res, C.sha256_file(binp))

def gate(probes, ids):
    rel = [p for p in probes if p["id"] in ids]
    if not rel: return "not_executed"
    if any(p["verdict"] == "fail" for p in rel): return "fail"
    if any(p["verdict"] == "blocked" for p in rel): return "blocked"
    if all(p["verdict"] == "pass" for p in rel): return "pass"
    return "not_executed"

def case_status(probes, prefixes):
    cases = [c for p in probes for c in (p.get("cases") or [])]
    sel = [c for c in cases if any(str(c.get("case", "")).startswith(x) for x in prefixes)]
    if not sel: return "not_executed"
    if any(c.get("blocked") for c in sel): return "blocked"
    if any(not c.get("ok") for c in sel): return "fail"
    return "pass"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["planning", "real-abi"], default="planning")
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m8v")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--freeze-sha", default=None)
    ap.add_argument("--dry", action="store_true")
    args = ap.parse_args()
    acceptance = (args.backend == "real-abi")
    signoff = acceptance and not args.dry
    head, status, tree_hash = git_info()
    run_id = run_id_for(args.backend, head, status, args.run_id)
    run_dir = os.path.join(RUNS_DIR, run_id)
    os.makedirs(os.path.join(run_dir, "raw"), exist_ok=True)
    kplug_dir = os.path.join(args.build_root, "lib", "v111", "kplug")
    bin_dir = os.path.join(args.build_root, "bin")
    env = dict(os.environ)
    env["LVMPS_V111_KPLUG_DIR"] = kplug_dir
    env["LVMPS_M1_PLUGIN_DIR"] = kplug_dir
    env["M8V_BUILD_ROOT"] = args.build_root
    env["M8V_BIN_DIR"] = bin_dir
    env["M8V_RAW_DIR"] = os.path.join(run_dir, "raw")
    env["M8V_CHILD_PATH"] = os.path.join(bin_dir, "m8v_child")
    reg = load_registry()
    build_ok = True
    if acceptance:
        cmd = ["make", "-s", "-j8", "BUILD=" + os.path.join(args.build_root, "lib"), "v111-build", "v111-cic", "v111-plugins"]
        br = sh(cmd, cwd=ROOT, env=env, timeout=1200)
        C.write_log(run_dir, "build-v111.log", br, " ".join(cmd))
        build_ok = (br.get("rc") == 0)
        cnames = ["m8v_p01_isolation", "m8v_p02_admission", "m8v_p03_hotpath", "m8v_p04_obs", "m8v_p05_multiproc"]
        bc = sh(["bash", os.path.join(SCRIPT_DIR, "build_probe.sh"), os.path.join(args.build_root, "lib"), bin_dir] + cnames,
                cwd=ROOT, env=env, timeout=300)
        C.write_log(run_dir, "build-probes.log", bc, "bash build_probe.sh ...")
        if bc.get("rc") != 0: build_ok = False
    cenv = dict(env)
    cenv["LD_PRELOAD"] = os.path.join(bin_dir, "libm8v_obs.so")
    probes = []
    for row in reg:
        if args.backend == "planning":
            if row["kind"] == "py": probes.append(run_py_probe(row, run_dir, env))
            else:
                probes.append({"id": row["id"], "name": row["name"], "kind": "probe", "backend": "planning", "verdict": "not_run",
                               "acceptance": False, "expected": 0, "checked": 0, "passes": 0, "failures": 0, "blocked": 0,
                               "cases": [], "reasons": ["planning backend: not executed"]})
            continue
        if not build_ok:
            probes.append(C.probe_from_summary(row["id"], row["name"], "c" if row["kind"] == "c" else "py", None,
                                               {"start_error": True, "stdout": "", "stderr": "build failed"}))
        elif row["kind"] == "py":
            probes.append(run_py_probe(row, run_dir, env))
        else:
            p = run_c_probe(row, run_dir, args.build_root, cenv)
            if row["id"] == "M8-P03":
                clean = os.path.join(bin_dir, "m8v_p03_clean")
                if os.path.isfile(clean):
                    cres = sh([clean, "latency"], cwd=ROOT, env=env, timeout=row["timeout"])
                    craw = C.write_log(run_dir, "m8-p03-clean-latency.log", cres)
                    p["clean_latency_raw"] = os.path.relpath(craw, run_dir)
                    p["clean_latency_rc"] = cres.get("rc")
                    p["clean_latency_observes"] = [l for l in (cres.get("stdout") or "").splitlines() if "P03.clean_latency" in l]
            probes.append(p)

    hashes = {}
    freeze = {"provided": False, "all_match": None, "mismatches": [], "checked": 0}
    if acceptance:
        rels = ["lib/v111/liblvmps_v111.a", "lib/v111/libcic.a"]
        try:
            rels += ["lib/v111/kplug/" + n for n in sorted(os.listdir(kplug_dir)) if n.endswith(".so")]
        except OSError: pass
        for relp in rels:
            hashes[relp] = C.sha256_file(os.path.join(args.build_root, relp))
    if args.freeze_sha:
        freeze["provided"] = True; freeze["all_match"] = True
        try:
            with open(args.freeze_sha, encoding="utf-8") as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith("#"): continue
                    parts = line.split()
                    if len(parts) < 2: continue
                    want, relp = parts[0].lower(), parts[1]
                    got = hashes.get(relp) or C.sha256_file(os.path.join(args.build_root, relp))
                    freeze["checked"] += 1
                    if got != want:
                        freeze["all_match"] = False; freeze["mismatches"].append({"path": relp, "want": want, "got": got})
        except OSError as e:
            freeze["all_match"] = False; freeze["mismatches"].append({"path": args.freeze_sha, "error": str(e)})

    eu = {k: (case_status(probes, EU_CASES[k]) if k in EU_CASES else gate(probes, v)) for k, v in EU_MAP.items()}
    mps_slice = {k: (case_status(probes, MPS_CASES[k]) if k in MPS_CASES else gate(probes, v)) for k, v in MPS_MAP.items()}
    # U9: no lead/user budget/model/target hardware declared -> MPS-17 is never pass.
    budget_declared = False
    mps17_pass = False
    mps_slice_effective = dict(mps_slice)
    for k in mps_slice_effective:
        if k.startswith("MPS-17"): mps_slice_effective[k] = "observations_only (budget undeclared: U9; not pass)"
    allowed_blocked = set()
    if acceptance:
        probe_ok = all(p["verdict"] == "pass" or (p["id"] in allowed_blocked and p["verdict"] == "blocked") for p in probes)
        all_pass = bool(build_ok and probe_ok and freeze["all_match"] in (None, True))
        all_executed = all(p["verdict"] != "not_executed" for p in probes)
    else:
        probe_ok = all(p["verdict"] == "pass" for p in probes if p["id"] == "M8-P07")
        all_pass = bool(probe_ok and not any(p["verdict"] == "fail" for p in probes))
        all_executed = True

    uname = platform.platform()
    try:
        with open("/proc/version") as f: uname = f.read().strip()
    except OSError: pass
    env_md = ["# M8 run %s" % run_id, "",
              "- date_utc: %s" % C.now_utc(),
              "- backend: %s" % args.backend,
              "- acceptance: %s" % ("true (signoff)" if signoff else ("**false (real-abi dry run, not acceptance)**" if acceptance else "**false (not acceptance)**")),
              "- git_head: %s" % head,
              "- tree_hash: %s (sha256(git status --porcelain || git diff --binary)[:16])" % tree_hash,
              "- dirty: %s" % ("yes" if status.strip() else "no"),
              "- kernel: %s" % uname,
              "- python: %s" % sys.version.replace("\n", " "),
              "- build_root: %s" % args.build_root,
              "- budget_declared: %s (U9: observations only; MPS-17 not pass)" % budget_declared,
              "- closes_any_mps_or_gate: false (MPS-12/48 partial/blocked; MPS-17 budget undeclared)",
              "", "## artifact sha256", ""]
    for k, v in hashes.items(): env_md.append("- %s  %s" % (v, k))
    if args.freeze_sha:
        env_md += ["", "## freeze comparison", "- file: %s; checked=%d all_match=%s" % (args.freeze_sha, freeze["checked"], freeze["all_match"])]
        for m in freeze["mismatches"]: env_md.append("- MISMATCH %s want=%s got=%s" % (m.get("path"), m.get("want"), m.get("got")))
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f: f.write("\n".join(env_md) + "\n")
    result = {"run_id": run_id, "backend": args.backend, "acceptance": signoff, "dry": bool(args.dry),
              "date_utc": C.now_utc(), "git_head": head, "tree_hash": tree_hash, "dirty": bool(status.strip()),
              "build_ok": build_ok, "artifact_sha256": hashes, "freeze": freeze, "probes": probes,
              "eu": eu, "mps_slice": mps_slice_effective, "mps_raw_gate": mps_slice,
              "exit_criteria": {"all_pass": all_pass, "all_executed": all_executed,
                                 "budget_declared": budget_declared, "mps17_pass": mps17_pass,
                                 "closes_any_mps_or_gate": False, "legacy_309_counted": False}}
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f: json.dump(result, f, ensure_ascii=False, indent=1)
    lines = ["# M8 run summary %s" % run_id, "",
             "- backend: %s; signoff_acceptance: %s; all_pass: %s; build_ok: %s" % (args.backend, signoff, all_pass, build_ok),
             "- git_head: %s; tree_hash: %s; dirty: %s" % (head, tree_hash, bool(status.strip())),
             "- budget_declared: false (U9) -> MPS-17 observations only, NOT pass; MPS-12/48 not closed",
             "", "| probe | verdict | expected | checked | passes | failures | blocked |", "|---|---|---|---|---|---|---|"]
    for p in probes:
        lines.append("| %s | %s | %s | %s | %s | %s | %s |" % (p["id"], p["verdict"], p.get("expected", 0), p.get("checked", 0), p.get("passes", 0), p.get("failures", 0), p.get("blocked", 0)))
    lines += ["", "## EU"] + ["- %s: %s" % (k, v) for k, v in eu.items()]
    lines += ["", "## MPS slices (M8 only; no MPS item/gate closed)"] + ["- %s: %s" % (k, v) for k, v in mps_slice_effective.items()]
    if acceptance and freeze["provided"]:
        lines += ["", "freeze_sha: all_match=%s checked=%d mismatches=%d" % (freeze["all_match"], freeze["checked"], len(freeze["mismatches"]))]
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f: f.write("\n".join(lines) + "\n")
    print("run_id=%s backend=%s signoff=%s dry=%s all_pass=%s build_ok=%s" % (run_id, args.backend, signoff, args.dry, all_pass, build_ok))
    for p in probes:
        print("  %s: %s expected=%s checked=%s passes=%s failures=%s blocked=%s %s" % (
            p["id"], p["verdict"], p.get("expected", 0), p.get("checked", 0), p.get("passes", 0),
            p.get("failures", 0), p.get("blocked", 0), (" ".join(p.get("reasons") or []))[:160]))
    return 0 if all_pass else 1

if __name__ == "__main__":
    sys.exit(main())
