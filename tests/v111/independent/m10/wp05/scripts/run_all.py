#!/usr/bin/env python3
"""WP-05 MPS-16 independent verification runner (task-76).

Builds the v1.11 library in a private fresh BUILD, compiles public-ABI probes
against public headers only, runs them plus the runner self-tests, and writes an
append-only run directory under
  audit/verification/v111/M10/wp05/runs/<run-id>/
with result.json carrying the unified MPS-16 count envelope (formula, overflow,
unknowns, warnings, exit-code semantics).

Never reads implementation expectation tables or implementation unit tests.
"""
import argparse
import hashlib
import json
import os
import platform
import sys
import time
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP05_INDEP = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
RUNNER_DIR = os.path.join(WP05_INDEP, "runner")
ROOT = os.path.abspath(os.path.join(WP05_INDEP, "..", "..", "..", "..", ".."))
AUDIT_DIR = os.path.join(ROOT, "audit", "verification", "v111", "M10", "wp05")
RUNS_DIR = os.path.join(AUDIT_DIR, "runs")
sys.path.insert(0, RUNNER_DIR)
import wp05_runner as R  # noqa: E402
import wp05_selftest as ST  # noqa: E402

T5_NAMES = [
    "pos_legal_empty", "pos_count_formula", "ctrl_expected_positive_checked_zero",
    "neg_empty_pass", "neg_overflow", "neg_crash_as_reject", "fault_checker_missing",
]

REAL_PROBES = [
    ("wp05-diag", "wp05_diag_probe",
     "judge/decider diagnostics: missing checker, fail-closed, evidence envelope"),
    ("wp05-fault", "wp05_fault_evidence_probe",
     "fault facts evidence integrity, duplicates/missing/tamper, report projection, minimal projection, observation invariance"),
    ("wp05-effect", "wp05_effect_evidence_probe",
     "effect contribution evidence integrity, idempotent/conflict, observation invariance"),
]

GAPS = [
    "MPS-16 主门验证侧探针仅在本 WP-05 run 内成立；不关闭 G5，不关闭其他 MPS。",
    "既有 M0-M9 suite runner（m0v_common.py 等）把 expected==0 一律判 fail，且无 unknowns/overflow 字段；本任务不改旧 runner/旧证据，统一迁移见 runner-integration.md（WP-19 集成）。",
    "D-3 gate-origin 全字段故障 observer 尚未落地（WP-06/C1）；本 WP 只验证 M0 minimal -> M6a MINIMAL_PROJECTION 有损投影被显式标记。",
    "断电/介质耐久 U3、真实外部服务 U8 不在本 WP 范围；整项签收受 U1/U10 约束。",
    "预检 run 仅代表当时工作树；正式 signoff 仅在 result.json.freeze 存在且 25 项清单 all_match=true 时成立。",
]


def utc_now():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def sh_trim(cmd):
    r = R.run_process(cmd, timeout=15)
    return (r.get("stdout") or "").strip()


def sh_trim_retry(cmd, timeout=60.0, attempts=3):
    """Return (stdout, error). Never silently report an empty result on failure."""
    last = None
    for _ in range(attempts):
        r = R.run_process(cmd, timeout=timeout)
        if not r.get("timed_out") and not r.get("start_error") and r.get("rc") == 0:
            return (r.get("stdout") or "").strip(), None
        last = {"rc": r.get("rc"), "timed_out": bool(r.get("timed_out")),
                "start_error": bool(r.get("start_error")),
                "stderr": (r.get("stderr") or "")[-300:]}
    return "", last


def git_info(root):
    commit, e_commit = sh_trim_retry(["git", "-C", root, "rev-parse", "HEAD"])
    status, e_status = sh_trim_retry(["git", "-C", root, "status", "--porcelain"])
    diff, e_diff = sh_trim_retry(["git", "-C", root, "diff", "--binary"], timeout=90.0)
    h = hashlib.sha256()
    h.update(status.encode())
    h.update(diff.encode())
    ok = e_status is None and e_diff is None
    return {"commit": commit, "commit_error": e_commit,
            "dirty": (bool(status) if e_status is None else True),
            "dirty_unknown_due_to_error": e_status is not None,
            "status_lines": status.splitlines(),
            "status_error": e_status, "diff_error": e_diff,
            "tree_hash": h.hexdigest()[:16] if ok else None,
            "tree_hash_valid": ok}


def sha256_file(path):
    h = hashlib.sha256()
    try:
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


def write_text(path, text):
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def log_process(path, header, res):
    lines = ["# " + header,
             "rc=%r signal=%r timed_out=%r start_error=%r elapsed=%.3f" % (
                 res.get("rc"), res.get("signal"), res.get("timed_out"),
                 res.get("start_error"), res.get("elapsed", 0.0)),
             "--- stdout ---", res.get("stdout", "") or "",
             "--- stderr ---", res.get("stderr", "") or ""]
    write_text(path, "\n".join(lines) + "\n")


def verify_freeze(manifest_path, fresh_v111_dir):
    """Verify every manifest item against the fresh BUILD and the lead artifact."""
    out = {"provided": True, "manifest": manifest_path, "all_match": False,
           "lead_artifacts_all_match": False, "entries": [], "checked": 0,
           "expected_entries": 0, "mismatches": [], "lead_mismatches": [],
           "fresh_v111_dir": fresh_v111_dir}
    try:
        with open(manifest_path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError as ex:
        out["error"] = "manifest_unreadable:" + str(ex)
        return out
    out["manifest_sha256"] = sha256_file(manifest_path)
    for line in lines:
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        parts = s.split()
        if len(parts) < 2:
            continue
        want = parts[0].lower()
        path = parts[1]
        norm = path.replace("\\", "/")
        rel = norm.split("/v111/", 1)[1] if "/v111/" in norm else os.path.basename(norm)
        fresh = os.path.join(fresh_v111_dir, rel)
        got_fresh = sha256_file(fresh)
        got_lead = sha256_file(path)
        e = {"manifest_path": path, "rel": rel, "expected_sha256": want,
             "fresh_path": fresh, "fresh_sha256": got_fresh,
             "fresh_match": got_fresh == want,
             "lead_sha256": got_lead, "lead_match": got_lead == want}
        out["entries"].append(e)
        if not e["fresh_match"]:
            out["mismatches"].append(e)
        if not e["lead_match"]:
            out["lead_mismatches"].append(e)
    out["checked"] = len(out["entries"])
    out["expected_entries"] = len(out["entries"])
    out["all_match"] = bool(out["entries"]) and not out["mismatches"]
    out["lead_artifacts_all_match"] = bool(out["entries"]) and not out["lead_mismatches"]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning-selftest"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp05")
    ap.add_argument("--runs-dir", default=RUNS_DIR)
    ap.add_argument("--probe-timeout", type=float, default=120.0)
    ap.add_argument("--v111-build-dir", default=None,
                    help="use an existing v111 BUILD dir (prebuilt snapshot precheck only; never for freeze signoff)")
    ap.add_argument("--label", default=None, help="optional run-id label")
    ap.add_argument("--freeze-sha", default=None,
                    help="freeze manifest (sha256 + path lines); builds lib+cic+plugins and verifies every item")
    args = ap.parse_args()

    started = utc_now()
    gi = git_info(ROOT)
    os.makedirs(args.build_root, exist_ok=True)
    if args.run_id:
        run_id = args.run_id
    else:
        date = datetime.now().strftime("%Y%m%d")
        dirty = "-dirty-" + gi["tree_hash"][:8] if gi["dirty"] else ""
        seq = 1
        while True:
            tag = args.backend + (("-" + args.label) if args.label else "")
            run_id = "%s-%s%s-%s-%02d" % (date, gi["commit"][:12], dirty, tag, seq)
            if not os.path.exists(os.path.join(args.runs_dir, run_id)):
                break
            seq += 1
    run_dir = os.path.join(args.runs_dir, run_id)
    os.makedirs(args.runs_dir, exist_ok=True)
    try:
        os.mkdir(run_dir)
    except FileExistsError:
        print("ERROR: run-id %s already exists under %s; evidence is append-only." % (
            run_id, args.runs_dir), file=sys.stderr)
        return 3
    raw_dir = os.path.join(run_dir, "raw")
    os.makedirs(raw_dir, exist_ok=True)

    build_dir = os.path.join(args.build_root, run_id)
    os.makedirs(build_dir, exist_ok=True)
    bin_dir = os.path.join(build_dir, "bin")
    v111_lib_dir = (os.path.abspath(args.v111_build_dir) if args.v111_build_dir
                    else os.path.join(build_dir, "v111"))
    lib = os.path.join(v111_lib_dir, "liblvmps_v111.a")

    probes = []
    selftest_entry = None
    selftest_cases = []
    build_ok = False
    compile_ok = False
    lib_sha = None
    probe_shas = {}
    freeze = None

    if args.backend == "real-abi":
        if args.v111_build_dir:
            build_ok = os.path.exists(lib)
            write_text(os.path.join(raw_dir, "build-v111.log"),
                       "# prebuilt snapshot: %s (skipped fresh v111-build; NOT freeze signoff)\n" % lib)
        else:
            targets = (["v111-build", "v111-cic", "v111-plugins"]
                       if args.freeze_sha else ["v111-build"])
            build_cmd = ["make", "-C", ROOT, "BUILD=" + build_dir] + targets
            bres = R.run_process(build_cmd, timeout=900.0, env={"LOCK_SECS": "600"})
            build_ok = bres.get("rc") == 0 and os.path.exists(lib)
            if args.freeze_sha:
                build_ok = build_ok and os.path.exists(os.path.join(v111_lib_dir, "libcic.a"))
            log_process(os.path.join(raw_dir, "build-v111.log"), " ".join(build_cmd), bres)
        if args.freeze_sha:
            freeze = verify_freeze(args.freeze_sha, v111_lib_dir)
            R.write_json(os.path.join(raw_dir, "freeze-verify.json"), freeze)
        if build_ok:
            lib_sha = sha256_file(lib)
            compile_cmd = ["make", "-C", WP05_INDEP, "BUILD=" + bin_dir,
                           "V111_BUILD_DIR=" + v111_lib_dir, "all"]
            cres = R.run_process(compile_cmd, timeout=300.0)
            compile_ok = cres.get("rc") == 0
            log_process(os.path.join(raw_dir, "build-probes.log"), " ".join(compile_cmd), cres)
        else:
            write_text(os.path.join(raw_dir, "build-probes.log"),
                       "skipped: v111 library unavailable at %s\n" % lib)

    child_bin = os.path.join(bin_dir, "wp05_child")

    if args.backend == "real-abi" and build_ok and compile_ok:
        for pid, bname, desc in REAL_PROBES:
            binary = os.path.join(bin_dir, bname)
            if not os.path.exists(binary):
                probes.append({"id": pid, "kind": "probe", "name": desc,
                               "backend": args.backend, "binary": bname,
                               "raw": None, "classification": "cannot_start",
                               "cases": [], "envelope": None,
                               "reasons": ["compiled_binary_missing"]})
                continue
            res = R.run_process([binary], timeout=args.probe_timeout)
            cls = R.classify_child(res)
            raw_rel = "raw/%s.log" % bname
            log_process(os.path.join(run_dir, raw_rel), binary, res)
            probe_shas[bname] = sha256_file(binary)
            probes.append({
                "id": pid, "kind": "probe", "name": desc, "backend": args.backend,
                "binary": bname, "raw": raw_rel, "binary_sha256": probe_shas[bname],
                "command": binary, "rc": cls["rc"], "signal": cls["signal"],
                "timed_out": cls["timed_out"], "start_error": cls["start_error"],
                "elapsed": cls["elapsed"], "classification": cls["classification"],
                "reasons": cls["reasons"], "cases": cls["cases"],
                "envelope": cls["envelope"], "reported_summary": cls["reported_summary"],
                "malformed_lines": cls["malformed_lines"],
            })
    else:
        reason = "build_failed" if not build_ok else ("compile_failed" if not compile_ok else "backend_planning")
        for pid, bname, desc in REAL_PROBES:
            probes.append({"id": pid, "kind": "probe", "name": desc,
                           "backend": args.backend, "binary": bname, "raw": None,
                           "classification": "cannot_start" if reason != "backend_planning" else "not_executed",
                           "cases": [], "envelope": None, "reasons": [reason]})

    # ---- runner self-tests (MPS-16 main-gate evidence names) -----------------
    try:
        if args.backend == "real-abi" and not (build_ok and compile_ok and os.path.exists(child_bin)):
            selftest_cases = []
            selftest_entry = {"id": "wp05-runner-selftest", "kind": "runner-selftest",
                              "backend": args.backend, "classification": "cannot_start",
                              "cases": [], "envelope": None,
                              "reasons": ["child_fixture_missing_or_build_failed"],
                              "raw": "raw/runner_selftest.log"}
            write_text(os.path.join(run_dir, "raw", "runner_selftest.log"),
                       "skipped: build/compile failed or child fixture missing\n")
        else:
            tmp_dir = os.path.join(build_dir, "selftest-tmp")
            selftest_cases = ST.run_selftests(child_bin, tmp_dir)
            st_env = R.evaluate_cases("wp05-runner-selftest", selftest_cases)
            selftest_entry = {"id": "wp05-runner-selftest", "kind": "runner-selftest",
                              "backend": args.backend,
                              "classification": ("pass" if st_env["verdict"] == "pass" else
                                                 ("unknown_outcome" if st_env["verdict"] == "blocked"
                                                  else "assertion_failure")),
                              "reasons": st_env["reasons"], "cases": selftest_cases,
                              "envelope": st_env, "raw": "raw/runner_selftest.log"}
            with open(os.path.join(run_dir, "raw", "runner_selftest.log"), "w", encoding="utf-8") as f:
                for cs in selftest_cases:
                    f.write(json.dumps(cs, ensure_ascii=False) + "\n")
                f.write(json.dumps(dict(st_env, summary=True), ensure_ascii=False) + "\n")
    except Exception as ex:
        import traceback
        tb = traceback.format_exc()
        write_text(os.path.join(run_dir, "raw", "runner_selftest.log"), tb)
        selftest_cases = []
        selftest_entry = {"id": "wp05-runner-selftest", "kind": "runner-selftest",
                          "backend": args.backend, "classification": "assertion_failure",
                          "cases": [], "envelope": None,
                          "reasons": ["selftest_exception:" + type(ex).__name__ + ":" + str(ex)[:200]],
                          "raw": "raw/runner_selftest.log"}

    # ---- aggregate suite envelope --------------------------------------------
    all_cases = []
    for e in probes:
        env = e.get("envelope")
        if env is not None and e["classification"] in ("pass", "assertion_failure", "unknown_outcome") \
                and not env.get("summary_mismatch"):
            all_cases.extend(e["cases"])
        else:
            status = "unknown" if e["classification"] == "unknown_outcome" else "fail"
            all_cases.append(R.make_case(
                e["id"] + ".process", status, expected=1, checked=1,
                reason=e["classification"], disposition=("block" if status == "unknown" else "fail"),
                object="probe.process", domain=e["id"],
                expected_source="T5:MPS-16:process-classification", target="public-abi",
                detail=";".join(e.get("reasons", []))[:300], probe="wp05-suite"))
    if selftest_entry is not None:
        if selftest_entry.get("envelope") is not None and selftest_cases:
            all_cases.extend(selftest_cases)
        elif not selftest_cases:
            all_cases.append(R.make_case(
                "wp05-runner-selftest.process", "fail", expected=1, checked=1,
                reason=selftest_entry["classification"],
                disposition="fail", object="probe.process", domain="runner",
                expected_source="T5:MPS-16:process-classification", target="local:runner",
                detail=";".join(selftest_entry.get("reasons", []))[:300],
                probe="wp05-suite"))
    suite_env = R.evaluate_cases("wp05-suite", all_cases)

    evidence_map = {name: [] for name in T5_NAMES}
    for cs in all_cases:
        nm = cs.get("case")
        if nm in evidence_map:
            evidence_map[nm].append({"probe": cs.get("probe"), "status": cs.get("status"),
                                     "reason": cs.get("reason"),
                                     "expected_source": cs.get("expected_source")})

    finished = utc_now()
    gccv = sh_trim(["gcc", "--version"]).splitlines()
    mk_s = sh_trim(["make", "--version"]).splitlines()
    info = {
        "run_id": run_id, "wp": "WP-05", "task": "task-76", "mps": ["MPS-16"],
        "backend": args.backend,
        "status_basis": "MPS-16 main-gate independent slice; not a G5/MPS whole-item signoff",
        "target": {
            "commit": gi["commit"], "dirty": gi["dirty"], "tree_hash": gi["tree_hash"],
            "tree_hash_valid": gi["tree_hash_valid"],
            "status_error": gi["status_error"], "diff_error": gi["diff_error"],
            "status_lines": gi["status_lines"],
            "lib_path": lib if args.backend == "real-abi" else None,
            "lib_sha256": lib_sha,
            "probe_binaries_sha256": probe_shas,
            "build_dir": build_dir,
        },
        "environment": {
            "host": platform.platform(), "uname": " ".join(os.uname()),
            "python": sys.version.split()[0],
            "gcc": gccv[0] if gccv else "",
            "make": mk_s[0] if mk_s else "",
            "git": sh_trim(["git", "--version"]),
        },
        "command": "python3 tests/v111/independent/m10/wp05/scripts/run_all.py " + " ".join(sys.argv[1:]),
        "build": {"ok": build_ok, "compile_ok": compile_ok,
                  "mode": "prebuilt-snapshot" if args.v111_build_dir else "fresh-in-private-build",
                  "build_dir": build_dir, "v111_lib_dir": v111_lib_dir,
                  "log": "raw/build-v111.log", "probe_build_log": "raw/build-probes.log"},
        "freeze": freeze,
        "probes": probes,
        "runner_selftest": selftest_entry,
        "suite": suite_env,
        "evidence_map": evidence_map,
        "controls": {
            "legal_empty_proven": any(
                c.get("case") == "pos_legal_empty" and c.get("status") == "pass" for c in all_cases),
            "expected_positive_checked_zero_rejected": any(
                c.get("case") == "ctrl_expected_positive_checked_zero" and c.get("status") == "pass"
                for c in all_cases),
            "crash_timeout_not_negative_pass": any(
                c.get("case") == "neg_crash_as_reject" and c.get("status") == "pass" for c in all_cases),
        },
        "evidence_scope": [
            "Only this run's public-ABI probes and runner self-tests count as WP-05 MPS-16 slice evidence.",
            "M0 P10/P11 pre-verification is NOT used as MPS-16 evidence; M9 REV1.0 MPS-16 partial is superseded only per lead review.",
            "Legacy 309 tests, implementation unit/negative/adversarial tests and their expected tables are excluded.",
            "Precheck runs have freeze=null; a signoff run requires result.json.freeze.checked==25 and all_match==true against the lead freeze manifest.",
        ],
        "gaps": GAPS + ([
            "PRECHECK SNAPSHOT: v111 library was built earlier in %s and reused (build.mode=prebuilt-snapshot); the working tree may have changed since. Not freeze/signoff evidence." % v111_lib_dir
        ] if args.v111_build_dir else []),
        "started_utc": started, "finished_utc": finished,
    }

    R.write_json(os.path.join(run_dir, "result.json"), info)

    env_lines = [
        "# WP-05 MPS-16 run environment",
        "",
        "- run_id: '%s'" % run_id,
        "- backend: '%s'" % args.backend,
        "- repo commit: '%s' dirty=%s tree_hash='%s'" % (gi["commit"], gi["dirty"], gi["tree_hash"]),
        "- build dir: '%s'" % build_dir,
        "- lib: '%s' sha256='%s'" % (lib, lib_sha),
        "- freeze: %s" % ("manifest=%s checked=%s all_match=%s lead_all_match=%s" % (
            freeze.get("manifest"), freeze.get("checked"), freeze.get("all_match"),
            freeze.get("lead_artifacts_all_match")) if freeze else "none"),
        "- uname: '%s'" % " ".join(os.uname()),
        "- python: '%s'" % sys.version.split()[0],
        "- gcc: '%s'" % (gccv[0] if gccv else ""),
        "- command: '%s'" % info["command"],
        "- started/finished UTC: %s / %s" % (started, finished),
        "",
    ]
    write_text(os.path.join(run_dir, "env.md"), "\n".join(env_lines))

    s = suite_env
    sm = [
        "# WP-05 MPS-16 run %s" % run_id,
        "",
        "- backend: '%s'; build_ok=%s compile_ok=%s mode=%s" % (args.backend, build_ok, compile_ok, info["build"]["mode"]),
        "- target: commit '%s' dirty=%s tree_hash='%s' lib_sha256='%s'" % (
            gi["commit"], gi["dirty"], gi["tree_hash"], lib_sha),
        "- suite verdict: **%s** (exit_code=%s)" % (s["verdict"], s["exit_code"]),
        "- counts: expected=%s checked=%s passes=%s failures=%s unknowns=%s blocked=%s" % (
            s["expected"], s["checked"], s["passes"], s["failures"], s["unknowns"], s["blocked"]),
        "- count_formula_ok=%s overflow=%s overflow_fields=%s" % (
            s["count_formula_ok"], s["overflow"], s["overflow_fields"]),
        "- warnings=%d; reasons=%s" % (len(s["warnings"]), s["reasons"]),
        "- freeze: %s" % ("checked=%s expected=%s all_match=%s lead_all_match=%s manifest_sha256=%s" % (
            freeze.get("checked"), freeze.get("expected_entries"), freeze.get("all_match"),
            freeze.get("lead_artifacts_all_match"), freeze.get("manifest_sha256")) if freeze else "none (precheck)"),
        "",
        "## Probes",
        "",
        "| probe | kind | classification | envelope verdict | expected/checked/p/f/u/b |",
        "|---|---|---|---|---|",
    ]
    for e in probes:
        env = e.get("envelope") or {}
        sm.append("| %s | %s | %s | %s | %s/%s/%s/%s/%s/%s |" % (
            e["id"], e["kind"], e.get("classification"), env.get("verdict"),
            env.get("expected"), env.get("checked"), env.get("passes"),
            env.get("failures"), env.get("unknowns"), env.get("blocked")))
    if selftest_entry is not None:
        env = selftest_entry.get("envelope") or {}
        sm.append("| wp05-runner-selftest | runner-selftest | %s | %s | %s/%s/%s/%s/%s/%s |" % (
            selftest_entry.get("classification"), env.get("verdict"),
            env.get("expected"), env.get("checked"), env.get("passes"),
            env.get("failures"), env.get("unknowns"), env.get("blocked")))
    sm += ["", "## T5 evidence map", ""]
    for name in T5_NAMES:
        rows = evidence_map[name]
        sm.append("- '%s': %s" % (name, ", ".join(
            "%s=%s" % (r["probe"], r["status"]) for r in rows) if rows else "MISSING"))
    sm += ["", "## Gaps", ""] + ["- " + g for g in GAPS] + [""]
    write_text(os.path.join(run_dir, "summary.md"), "\n".join(sm))

    try:
        with open(os.path.join(run_dir, "result.json"), encoding="utf-8") as f:
            doc = json.load(f)
        errs = R.validate_result_document(doc)
    except Exception as ex:
        errs = ["result_readback_error:" + str(ex)]
    print("run_dir:", run_dir)
    print("suite:", json.dumps({k: s[k] for k in (
        "expected", "checked", "passes", "failures", "unknowns", "blocked",
        "count_formula_ok", "overflow", "verdict", "exit_code", "reasons")}, ensure_ascii=False))
    for e in probes:
        print("  %s: %s" % (e["id"], e.get("classification")))
    print("  wp05-runner-selftest:", selftest_entry.get("classification") if selftest_entry else None)
    if freeze is not None:
        print("freeze: checked=%s expected=%s all_match=%s lead_all_match=%s" % (
            freeze.get("checked"), freeze.get("expected_entries"),
            freeze.get("all_match"), freeze.get("lead_artifacts_all_match")))
        for m in (freeze.get("mismatches") or []):
            print("  FRESH MISMATCH:", m.get("rel"), "got", m.get("fresh_sha256"), "want", m.get("expected_sha256"), file=sys.stderr)
        for m in (freeze.get("lead_mismatches") or []):
            print("  LEAD MISMATCH:", m.get("manifest_path"), "got", m.get("lead_sha256"), "want", m.get("expected_sha256"), file=sys.stderr)
    if errs:
        print("RESULT VALIDATION ERRORS:", errs, file=sys.stderr)
        return 1
    if freeze is not None and not (freeze.get("all_match") and freeze.get("lead_artifacts_all_match")):
        print("FREEZE SHA VERIFICATION FAILED", file=sys.stderr)
        return 1
    return s["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
