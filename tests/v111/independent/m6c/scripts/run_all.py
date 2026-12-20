#!/usr/bin/env python3
"""M6c independent verification runner (task-65).

Backends:
  planning   static surface + runner self-test only; accepts NOTHING as evidence.
  real-abi   builds v111 in a private BUILD, compiles public-header-only probes,
             runs them, writes append-only evidence under
             audit/verification/v111/M6c/runs/<run-id>/.
"""
import argparse
import json
import os
import platform
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M6C_INDEP = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(M6C_INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m6cv_common as C  # noqa: E402

AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M6c")
RUNS_DIR = os.path.join(AUDIT, "runs")

EU_MAP = {
    "EU1 trust/isolation two axes, no signature verification, actual enforcement": ["M6c-P01", "M6c-P07"],
    "EU2 xproc channel / SCM_RIGHTS / send != execute": ["M6c-P02", "M6c-P07"],
    "EU3 remote four states / minimal proof / shm": ["M6c-P05", "M6c-P07"],
    "EU4 control generation uniqueness / handover 6 / rebuild 6": ["M6c-P05", "M6c-P06", "M6c-P07"],
    "EU5 A0-A3 / A2 old contract / no self-approval": ["M6c-P03", "M6c-P07"],
    "EU6 commit CAS / old retention / rollback new gen / retire hold release": ["M6c-P03", "M6c-P07"],
    "EU7 compatible bootstrap decided by actual dependencies": ["M6c-P03", "M6c-P07"],
    "EU8 Stage-0 supervision / unique control gen / restart fence / spawn refusal": ["M6c-P04", "M6c-P07"],
    "EU9 static surface / independence / no false pass / runner self-test": ["M6c-P07", "M6c-P08"],
    "EU10 evidence and dependencies (MPS-18/49 slice)": ["M6c-P07"],
}
MPS_MAP = {
    "MPS-12 control process separable from instances (M6c slice)": ["M6c-P04", "M6c-P05", "M6c-P06"],
    "MPS-19 bootstrap checked by old rules, no self-approval (M6c slice)": ["M6c-P03"],
    "MPS-31 any compatible version bootstrap (M6c slice)": ["M6c-P03"],
    "MPS-48 meta-process rebuild and recovery binding (M6c slice)": ["M6c-P05", "M6c-P06"],
    "MPS-49 startup order / default fault handling / plugin replace (M6c slice)": ["M6c-P01", "M6c-P04"],
    "MPS-51 restricted/unrestricted modes and explicit grants (M6c slice)": ["M6c-P01", "M6c-P04"],
}

def load_registry():
    rows = []
    with open(os.path.join(M6C_INDEP, "config", "probes.conf"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) < 5:
                continue
            rows.append({"id": parts[0], "kind": parts[1], "name": parts[2],
                         "source": parts[3], "timeout": int(parts[4])})
    return rows

def sh(cmd, cwd=None, env=None, timeout=180):
    return C.run(cmd, cwd=cwd, env=env, timeout=timeout)

def git_info():
    import hashlib
    head = sh(["git", "rev-parse", "HEAD"], cwd=ROOT, timeout=20)
    status = sh(["git", "status", "--porcelain"], cwd=ROOT, timeout=20)
    diff = sh(["git", "diff", "--binary"], cwd=ROOT, timeout=30)
    head_s = (head.get("stdout") or "").strip() if head.get("rc") == 0 else "unknown"
    st = status.get("stdout") or ""
    h = hashlib.sha256()
    h.update(st.encode("utf-8", "replace"))
    h.update((diff.get("stdout") or "").encode("utf-8", "replace"))
    return head_s, st, h.hexdigest()[:16]

def run_id_for(backend, head, status, explicit=None):
    if explicit:
        return explicit
    import hashlib
    from datetime import datetime, timezone
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
    dirty = hashlib.sha256(status.encode("utf-8", "replace")).hexdigest()[:8]
    base = "%s-%s-%s-%s" % (stamp, head[:7], dirty, backend)
    os.makedirs(RUNS_DIR, exist_ok=True)
    n = 1
    while True:
        cand = "%s-%02d" % (base, n)
        if not os.path.exists(os.path.join(RUNS_DIR, cand)):
            return cand
        n += 1

def run_py_probe(row, run_dir, env):
    src = os.path.join(M6C_INDEP, row["source"])
    if not os.path.isfile(src):
        return C.probe_from_summary(row["id"], row["name"], "py", None,
                                    {"start_error": True, "stderr": "source missing", "stdout": ""})
    res = sh([sys.executable, src, ROOT], cwd=ROOT, env=env, timeout=row["timeout"])
    raw = C.write_log(run_dir, row["id"].lower() + ".log", res, "python3 " + row["source"])
    return C.probe_from_summary(row["id"], row["name"], "py", os.path.relpath(raw, run_dir), res)

def run_c_probe(row, run_dir, build_root, env):
    src = os.path.join(M6C_INDEP, row["source"])
    if not os.path.isfile(src):
        blk = {"id": row["id"], "name": row["name"], "kind": "probe", "backend": "c",
               "raw": None, "rc": None, "signal": None, "timed_out": False, "start_error": False,
               "elapsed": 0.0, "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
               "count_formula_ok": True, "verdict": "blocked",
               "reasons": ["probe source not implemented (documented uncovered; never pass)"],
               "binary_sha256": None, "cases": []}
        return blk, None, True
    lib = os.path.join(build_root, "lib", "v111", "liblvmps_v111.a")
    libcic = os.path.join(build_root, "lib", "v111", "libcic.a")
    bindir = os.path.join(build_root, "bin")
    os.makedirs(bindir, exist_ok=True)
    name = os.path.splitext(os.path.basename(row["source"]))[0]
    binp = os.path.join(bindir, name)
    pylib = sh("python3-config --embed --ldflags", cwd=ROOT, timeout=20).get("stdout", "").split()
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes"),
           src,
           os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes", "m6cv_model.c"),
           os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes", "m6cv_fixture.c"),
           os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes", "m6cv_bootfx.c"),
           os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes", "m6cv_bind.c"),
           "-Wl,--whole-archive", lib, libcic, "-Wl,--no-whole-archive",
           "-rdynamic", "-ldl", "-lm", "-pthread"] + pylib + ["-o", binp]
    comp = sh(cmd, cwd=ROOT, env=env, timeout=300)
    C.write_log(run_dir, row["id"].lower() + "-compile.log", comp, " ".join(cmd))
    if comp.get("rc") != 0 or not os.path.isfile(binp):
        return C.probe_from_summary(row["id"], row["name"], "c", None,
                                    {"start_error": True, "stderr": (comp.get("stderr") or "")[:4000], "stdout": ""}), None, False
    try:
        os.chmod(binp, 0o755)
    except OSError:
        pass
    res = sh([binp], cwd=ROOT, env=env, timeout=row["timeout"])
    raw = C.write_log(run_dir, row["id"].lower() + ".log", res)
    return C.probe_from_summary(row["id"], row["name"], "c", os.path.relpath(raw, run_dir), res,
                                C.sha256_file(binp)), binp, False

def gate(probes, ids):
    rel = [p for p in probes if p["id"] in ids]
    if not rel:
        return "not_executed"
    if any(p["verdict"] == "fail" or p.get("reasons") for p in rel if p["verdict"] == "error"):
        return "fail"
    if any(p["verdict"] == "fail" for p in rel):
        return "fail"
    if any(p["verdict"] == "blocked" for p in rel):
        return "blocked"
    if all(p["verdict"] == "pass" for p in rel):
        return "pass"
    return "not_executed"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["planning", "real-abi"], default="planning")
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m6cv")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--freeze-sha", default=None, help="file: <sha256>  <relative path> per line")
    ap.add_argument("--dry", action="store_true", help="real-abi dry run: never signoff/acceptance")
    args = ap.parse_args()
    acceptance = (args.backend == "real-abi")
    signoff = acceptance and not args.dry
    head, status, tree_hash = git_info()
    run_id = run_id_for(args.backend, head, status, args.run_id)
    run_dir = os.path.join(RUNS_DIR, run_id)
    os.makedirs(os.path.join(run_dir, "raw"), exist_ok=True)
    env = dict(os.environ)
    kplug_dir = os.path.join(args.build_root, "lib", "v111", "kplug")
    env["LVMPS_M6CV_KPLUG_DIR"] = kplug_dir
    bindir0 = os.path.join(args.build_root, "bin")
    os.makedirs(bindir0, exist_ok=True)
    env["LVMPS_M6CV_CANDIDATE_PLUGIN"] = os.path.join(bindir0, "m6cv_candidate_entry.so")
    reg = load_registry()
    build_res = None
    build_ok = True
    if acceptance:
        cmd = ["make", "-s", "-j8", "BUILD=" + os.path.join(args.build_root, "lib"),
               "v111-build", "v111-cic", "v111-plugins"]
        build_res = sh(cmd, cwd=ROOT, env=env, timeout=1200)
        C.write_log(run_dir, "build-v111.log", build_res, " ".join(cmd))
        build_ok = (build_res.get("rc") == 0)
        cand_src = os.path.join(ROOT, "tests", "v111", "independent", "m6c", "probes", "m6cv_candidate_plugin.c")
        cand_out = os.path.join(bindir0, "m6cv_candidate_entry.so")
        ccmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared", "-I" + os.path.join(ROOT, "include"), cand_src, "-o", cand_out]
        cres = sh(ccmd, cwd=ROOT, env=env, timeout=120)
        C.write_log(run_dir, "candidate-plugin-build.log", cres, " ".join(ccmd))
        if cres.get("rc") != 0:
            build_ok = False
    probes = []
    for row in reg:
        if args.backend == "planning":
            if row["kind"] == "py":
                probes.append(run_py_probe(row, run_dir, env))
            else:
                probes.append({"id": row["id"], "name": row["name"], "kind": "probe",
                               "backend": "planning", "verdict": "not_run", "acceptance": False,
                               "expected": 0, "checked": 0, "passes": 0, "failures": 0,
                               "blocked": 0, "cases": [], "reasons": ["planning backend: not executed"]})
            continue
        if not build_ok:
            probes.append(C.probe_from_summary(row["id"], row["name"], "c", None,
                                               {"start_error": True, "stdout": "", "stderr": "build failed"}))
        elif row["kind"] == "py":
            probes.append(run_py_probe(row, run_dir, env))
        else:
            p, _bin, _missing = run_c_probe(row, run_dir, args.build_root, env)
            probes.append(p)

    # hashes and optional freeze comparison
    hashes = {}
    if acceptance:
        for relp in ["lib/v111/liblvmps_v111.a", "lib/v111/libcic.a"] + [
                "lib/v111/kplug/" + n for n in sorted(os.listdir(kplug_dir)) if n.endswith(".so")]:
            hashes[relp] = C.sha256_file(os.path.join(args.build_root, relp))
    freeze = {"provided": False, "all_match": None, "mismatches": [], "checked": 0}
    if args.freeze_sha:
        freeze["provided"] = True
        freeze["all_match"] = True
        try:
            with open(args.freeze_sha, encoding="utf-8") as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith("#"):
                        continue
                    parts = line.split()
                    if len(parts) < 2:
                        continue
                    want, relp = parts[0].lower(), parts[1]
                    got = hashes.get(relp) or C.sha256_file(os.path.join(args.build_root, relp))
                    freeze["checked"] += 1
                    if got != want:
                        freeze["all_match"] = False
                        freeze["mismatches"].append({"path": relp, "want": want, "got": got})
        except OSError as e:
            freeze["all_match"] = False
            freeze["mismatches"].append({"path": args.freeze_sha, "error": str(e)})

    eu = {k: gate(probes, v) for k, v in EU_MAP.items()}
    mps = {k: gate(probes, v) for k, v in MPS_MAP.items()}
    ALLOWED_BLOCKED = {"M6c-P06"}
    if acceptance:
        ok_probes = all(p["verdict"] == "pass" or (p["id"] in ALLOWED_BLOCKED and p["verdict"] == "blocked") for p in probes)
        all_pass = bool(build_ok and ok_probes and freeze["all_match"] in (None, True))
    else:
        all_pass = all(p["verdict"] == "pass" for p in probes if p["id"] in ("M6c-P07", "M6c-P08"))

    uname = platform.platform()
    try:
        with open("/proc/version") as f:
            uname = f.read().strip()
    except OSError:
        pass
    env_md = ["# M6c run %s" % run_id, "",
              "- date_utc: %s" % C.now_utc(),
              "- backend: %s" % args.backend,
              "- acceptance: %s" % (("true (signoff)" if signoff else ("**false (real-abi dry run, not acceptance)**" if acceptance else "**false (not acceptance)**"))),
              "- git_head: %s" % head,
              "- tree_hash: %s (sha256(git status --porcelain || git diff --binary)[:16], same convention as M6b runs)" % tree_hash,
              "- dirty: %s" % ("yes" if status.strip() else "no"),
              "- kernel: %s" % uname,
              "- python: %s" % sys.version.replace("\n", " "),
              "- build_root: %s" % args.build_root,
              "- build_rc: %s" % (build_res.get("rc") if build_res else "n/a"),
              "", "## artifact sha256", ""]
    for k, v in hashes.items():
        env_md.append("- %s  %s" % (v, k))
    if args.freeze_sha:
        env_md.append("")
        env_md.append("## freeze comparison")
        env_md.append("- file: %s; checked=%d all_match=%s" % (args.freeze_sha, freeze["checked"], freeze["all_match"]))
        for m in freeze["mismatches"]:
            env_md.append("- MISMATCH %s want=%s got=%s" % (m.get("path"), m.get("want"), m.get("got")))
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(env_md) + "\n")

    result = {"run_id": run_id, "backend": args.backend, "acceptance": signoff, "dry": bool(args.dry),
              "date_utc": C.now_utc(), "git_head": head, "tree_hash": tree_hash, "dirty": bool(status.strip()),
              "build_ok": build_ok, "artifact_sha256": hashes, "freeze": freeze,
              "probes": probes, "eu": eu, "mps": mps,
              "exit_criteria": {"all_pass": all_pass,
                                "legacy_309_counted": False,
                                "closes_any_mps_or_gate": False}}
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=1)

    lines = ["# M6c run summary %s" % run_id, "",
             "- backend: %s; signoff_acceptance: %s; all_pass: %s" % (args.backend, signoff, all_pass),
             "- git_head: %s; tree_hash: %s; dirty: %s" % (head, tree_hash, bool(status.strip())),
             "", "| probe | verdict | expected | checked | passes | failures | blocked |", "|---|---|---|---|---|---|---|"]
    for p in probes:
        lines.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            p["id"], p["verdict"], p.get("expected", 0), p.get("checked", 0), p.get("passes", 0),
            p.get("failures", 0), p.get("blocked", 0)))
    lines += ["", "## EU"] + ["- %s: %s" % (k, v) for k, v in eu.items()]
    lines += ["", "## MPS slices (M6c only; no MPS item or G gate is closed)"] + [
        "- %s: %s" % (k, v) for k, v in mps.items()]
    if acceptance and freeze["provided"]:
        lines += ["", "freeze_sha: all_match=%s checked=%d mismatches=%d" % (
            freeze["all_match"], freeze["checked"], len(freeze["mismatches"]))]
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")

    print("run_id=%s backend=%s signoff=%s dry=%s all_pass=%s build_ok=%s" % (
        run_id, args.backend, signoff, args.dry, all_pass, build_ok))
    for p in probes:
        print("  %s: %s expected=%s checked=%s passes=%s failures=%s blocked=%s %s" % (
            p["id"], p["verdict"], p.get("expected", 0), p.get("checked", 0), p.get("passes", 0),
            p.get("failures", 0), p.get("blocked", 0), (" ".join(p.get("reasons") or []))[:160]))
    return 0 if all_pass else 1

if __name__ == "__main__":
    sys.exit(main())