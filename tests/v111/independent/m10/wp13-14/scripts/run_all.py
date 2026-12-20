#!/usr/bin/env python3
"""M10 WP-13/14 independent verification runner (task-78).

Only backend: real-abi. Builds the current tree into a private BUILD in WSL,
compiles the three public-ABI probes against the independently-owned m3/m4
fixtures and runs them. Writes append-only evidence under
audit/verification/v111/M10/wp13-14/runs/<run-id>/.

Precheck/pre-freeze runs are explicitly NOT formal signoff. A failed probe,
timeout, compile error or missing observation is recorded as fail/blocked and
never counted as pass. No implementation expected table is consulted.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import time
from datetime import datetime

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP_DIR = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "..", "..", "..", ".."))
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M10", "wp13-14")
DEFAULT_RUNS = os.path.join(AUDIT, "runs")

CFLAGS = ["-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-Wswitch-enum",
          "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L"]
M4_COMMON = ["m4_fixture.c", "m4_helpers.c", "m4_model.c", "m4_user_providers.c",
             "m4_binding_oracle.c", "m4_probe_common.c"]
M3_COMMON = ["m3_fixture.c", "m3_helpers.c", "m3_model.c", "m3_build.c", "m3_services.c",
             "m3_proto_model.c", "m3_unit_model.c", "m3_probe_common.c"]


def run(cmd, cwd=None, env=None, timeout=300):
    t0 = datetime.now()
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        return {"cmd": " ".join(cmd), "rc": p.returncode, "stdout": p.stdout,
                "stderr": p.stderr, "timed_out": False, "elapsed": (datetime.now() - t0).total_seconds()}
    except subprocess.TimeoutExpired as e:
        return {"cmd": " ".join(cmd), "rc": None, "stdout": (e.stdout or "") if isinstance(e.stdout, str) else "",
                "stderr": (e.stderr or "") if isinstance(e.stderr, str) else "",
                "timed_out": True, "elapsed": (datetime.now() - t0).total_seconds()}
    except OSError as e:
        return {"cmd": " ".join(cmd), "rc": None, "stdout": "", "stderr": str(e),
                "timed_out": False, "start_error": True, "elapsed": 0.0}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def tree_facts():
    head = run(["git", "rev-parse", "HEAD"], cwd=ROOT, timeout=30)
    status = {"rc": None, "stdout": "", "stderr": ""}
    for _ in range(4):
        status = run(["git", "status", "--porcelain"], cwd=ROOT, timeout=60)
        if status.get("rc") == 0:
            break
        time.sleep(0.5)
    return {"git_head": head["stdout"].strip(), "git_status_porcelain": status["stdout"].splitlines(),
            "git_status_rc": status.get("rc"),
            "git_status_stderr": (status.get("stderr") or "")[:500],
            "dirty": bool(status["stdout"].strip())}


def build_real(build_root, log_path):
    r = run(["make", "-j8", "BUILD=" + build_root, "v111-build", "v111-cic", "v111-plugins"],
            cwd=ROOT, timeout=2400)
    with open(log_path, "w", encoding="utf-8") as f:
        f.write("# cmd: %s\n# rc=%s timed_out=%s elapsed=%.1f\n" % (r["cmd"], r["rc"], r["timed_out"], r["elapsed"]))
        f.write("--- stdout ---\n" + r["stdout"] + "\n--- stderr ---\n" + r["stderr"] + "\n")
    lib = os.path.join(build_root, "v111", "liblvmps_v111.a")
    kplug = os.path.join(build_root, "v111", "kplug")
    return r, lib, kplug


def compile_probe(pid, source, common_srcs, common_dir, lib, cic_lib, out_bin, extra_inc, log_path):
    pyflags = run(["python3-config", "--embed", "--ldflags"], timeout=30)["stdout"].split()
    cmd = ["cc"] + CFLAGS + ["-I" + os.path.join(ROOT, "include"), "-I" + os.path.join(WP_DIR, "probes"),
                            "-I" + common_dir, source] + [os.path.join(common_dir, c) for c in common_srcs]
    cmd += ["-Wl,--whole-archive", lib, cic_lib, "-Wl,--no-whole-archive", "-rdynamic",
            "-pthread", "-ldl", "-lm"] + pyflags + ["-o", out_bin]
    r = run(cmd, timeout=300)
    with open(log_path, "w", encoding="utf-8") as f:
        f.write("# cmd: %s\n# rc=%s timed_out=%s elapsed=%.1f\n" % (r["cmd"], r["rc"], r["timed_out"], r["elapsed"]))
        f.write("--- stdout ---\n" + r["stdout"] + "\n--- stderr ---\n" + r["stderr"] + "\n")
    return r


def verify_freeze(manifest_path):
    """Independently recompute SHA-256 of every line in the freeze manifest."""
    entries, mismatches = [], []
    with open(manifest_path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(None, 1)
            if len(parts) != 2:
                mismatches.append(line); continue
            expected, path = parts[0].lower(), parts[1].strip()
            actual = sha256_file(path) if os.path.exists(path) else None
            ok = actual == expected
            entries.append({"path": path, "expected": expected, "actual": actual, "match": ok})
            if not ok:
                mismatches.append(path)
    return {"manifest": manifest_path, "checked": len(entries),
            "matches": len(entries) - len(mismatches), "all_match": len(entries) > 0 and not mismatches,
            "mismatches": mismatches, "entries": entries}


def parse_jsonl(text):
    cases, summary = [], None
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except Exception:
            continue
        if obj.get("summary"):
            summary = obj
        elif "case" in obj:
            cases.append(obj)
    return cases, summary


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi", choices=["real-abi"])
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp1314")
    ap.add_argument("--runs-dir", default=DEFAULT_RUNS)
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--frozen-build", default=None,
                    help="path to frozen v111 dir (liblvmps_v111.a + kplug/); skips build and uses it read-only")
    ap.add_argument("--freeze-sha", default=None, help="freeze SHA-256 manifest to verify (all entries)")
    ap.add_argument("--probe-out", default=None, help="directory for compiled probe binaries")
    ap.add_argument("--signoff", action="store_true", help="mark this run as formal signoff (frozen build + manifest)")
    args = ap.parse_args()

    if args.run_id is None:
        args.run_id = datetime.now().strftime("%Y%m%d-") + "precheck-real-abi-01"
    run_dir = os.path.join(args.runs_dir, args.run_id)
    raw_dir = os.path.join(run_dir, "raw")
    os.makedirs(raw_dir, exist_ok=True)

    facts = tree_facts()
    env_info = {"platform": platform.platform(), "python": platform.python_version(),
                "kernel": platform.release(), "datetime": datetime.now().isoformat(),
                "note": "pre-freeze precheck evidence; not formal signoff"}

    build_log = os.path.join(raw_dir, "build.log")
    frozen = bool(args.frozen_build)
    if frozen:
        args.skip_build = True
        build_res = {"rc": 0, "skipped": True, "frozen_build": args.frozen_build}
        lib = os.path.join(args.frozen_build, "liblvmps_v111.a")
        kplug = os.path.join(args.frozen_build, "kplug")
    elif args.skip_build:
        build_res = {"rc": 0, "skipped": True, "stdout": "", "stderr": ""}
        lib = os.path.join(args.build_root, "v111", "liblvmps_v111.a")
        kplug = os.path.join(args.build_root, "v111", "kplug")
    else:
        build_res, lib, kplug = build_real(args.build_root, build_log)
    cic_lib = os.path.join(os.path.dirname(lib), "libcic.a")
    probe_out = args.probe_out or os.path.join(args.build_root, "probes")
    env_info["note"] = ("formal signoff over frozen build" if args.signoff else "precheck/pre-freeze evidence; not formal signoff")
    if frozen: env_info["frozen_build"] = args.frozen_build

    registry = []
    with open(os.path.join(WP_DIR, "config", "probes.conf"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) >= 5:
                registry.append({"id": parts[0], "kind": parts[1], "name": parts[2],
                                 "source": parts[3], "timeout": int(parts[4])})

    results = {"run_id": args.run_id, "backend": args.backend,
               "evidence_class": ("formal signoff (frozen build)" if args.signoff else "precheck/pre-freeze (not signoff)"),
               "signoff": bool(args.signoff), "frozen_build": args.frozen_build,
               "env": env_info, "tree": facts, "build": {"rc": build_res.get("rc"), "skipped": args.skip_build,
                                                         "lib": lib, "kplug": kplug},
               "artifacts": {}, "probes": {}, "cases": {}, "verdict": "fail", "uncovered": []}

    for rel in ["include/lvmps/kernel/auth.h", "include/lvmps/kernel/unit.h", "include/lvmps/kernel/effect.h",
                "include/lvmps/kernel/gate.h", "include/lvmps/kernel/slots.h"]:
        p = os.path.join(ROOT, rel)
        if os.path.exists(p):
            results["artifacts"][rel] = sha256_file(p)

    if build_res.get("rc") != 0:
        results["verdict"] = "blocked"
        results["build"]["error"] = "make v111-build v111-cic v111-plugins failed"
        write_result(run_dir, results)
        return 2

    results["artifacts"]["liblvmps_v111.a"] = sha256_file(lib) if os.path.exists(lib) else None
    for extra in (cic_lib, os.path.join(kplug, "kplug_kernel_auth.so"),
                  os.path.join(kplug, "kplug_meta_loader.so"), os.path.join(kplug, "kplug_slots_handover.so")):
        if os.path.exists(extra): results["artifacts"][os.path.basename(extra)] = sha256_file(extra)
    if args.freeze_sha:
        results["freeze"] = verify_freeze(args.freeze_sha)
        with open(os.path.join(run_dir, "freeze-verify.json"), "w", encoding="utf-8") as f:
            json.dump(results["freeze"], f, ensure_ascii=False, indent=2)
        if not results["freeze"]["all_match"]:
            results["verdict"] = "fail"
            results["build"]["error"] = "freeze SHA-256 manifest mismatch"
            write_result(run_dir, results)
            print(json.dumps({"run_id": args.run_id, "verdict": "fail", "freeze": {k: results["freeze"][k] for k in ("checked", "matches", "all_match", "mismatches")}}, ensure_ascii=False, indent=1))
            return 1
    elif args.signoff:
        results["build"]["error"] = "formal signoff requires --freeze-sha"
        results["verdict"] = "blocked"
        write_result(run_dir, results)
        return 2

    env = dict(os.environ)
    env["LVMPS_V111_KPLUG_DIR"] = kplug
    env["LVMPS_V111_BUILD_DIR"] = args.frozen_build if frozen else os.path.join(args.build_root, "v111")
    env["LVMPS_M3_PLUGIN_DIR"] = kplug

    for row in registry:
        pid = row["id"]
        src = os.path.join(WP_DIR, row["source"])
        binp = os.path.join(probe_out, pid)
        os.makedirs(os.path.dirname(binp), exist_ok=True)
        pdir = os.path.join(run_dir, "probes", pid)
        os.makedirs(pdir, exist_ok=True)
        entry = {"id": pid, "name": row["name"], "source": row["source"], "status": "error"}
        if not os.path.exists(src):
            entry["status"] = "blocked"; entry["error"] = "probe source missing"
            results["probes"][pid] = entry
            continue
        if pid == "M10-WP13-AUTH":
            common = M4_COMMON; cdir = os.path.join(ROOT, "tests", "v111", "independent", "m4", "probes")
        else:
            common = M3_COMMON; cdir = os.path.join(ROOT, "tests", "v111", "independent", "m3", "probes")
        cc = compile_probe(pid, src, common, cdir, lib, cic_lib, binp, cdir,
                           os.path.join(pdir, "compile.log"))
        entry["compile_rc"] = cc["rc"]
        if cc["rc"] != 0 or not os.path.exists(binp):
            entry["status"] = "blocked"; entry["error"] = "compile failed"
            results["probes"][pid] = entry
            continue
        rr = run([binp], cwd=ROOT, env=env, timeout=row["timeout"])
        with open(os.path.join(pdir, "run.log"), "w", encoding="utf-8") as f:
            f.write("# cmd: %s\n# rc=%s timed_out=%s elapsed=%.2f\n" % (rr["cmd"], rr["rc"], rr["timed_out"], rr["elapsed"]))
            f.write("--- stdout ---\n" + rr["stdout"] + "\n--- stderr ---\n" + rr["stderr"] + "\n")
        cases, summary = parse_jsonl(rr["stdout"])
        results["cases"][pid] = cases
        entry["run_rc"] = rr["rc"]; entry["timed_out"] = rr["timed_out"]
        entry["summary"] = summary
        entry["cases_total"] = len(cases)
        entry["cases_pass"] = sum(1 for c in cases if c.get("status") == "pass")
        entry["cases_fail"] = sum(1 for c in cases if c.get("status") == "fail")
        entry["cases_blocked"] = sum(1 for c in cases if c.get("status") == "blocked")
        entry["failed_cases"] = [c.get("case") for c in cases if c.get("status") != "pass"]
        if rr["timed_out"] or rr.get("start_error"):
            entry["status"] = "blocked" if rr["timed_out"] else "error"
        elif summary is None:
            entry["status"] = "error"
        else:
            entry["status"] = summary.get("verdict", "error")
        results["probes"][pid] = entry

    statuses = [p["status"] for p in results["probes"].values()]
    if any(s in ("fail", "error") for s in statuses):
        results["verdict"] = "fail"
    elif any(s in ("blocked",) for s in statuses):
        results["verdict"] = "blocked"
    elif statuses and all(s == "pass" for s in statuses):
        results["verdict"] = "pass"
    results["uncovered"] = [
        ("Formal signoff run over the frozen build and freeze SHA manifest; crash case remains blocked (WP-17)." if args.signoff else "Precheck run; formal signoff waits for the lead freeze; precheck runs are not signoff."),
        "MPS-20: reference cycle at authorization layer is structurally impossible via the issued-grant API; the probe asserts a descendant-parent supersede cycle attempt is rejected; structural cycle chain is covered by WP13-UNIT.",
        "MPS-20 expiry/response-deadline fault injection is not executed here (WP-17 lifespan/recovery scope); mid-chain revoke and parent supersede are covered.",
        "MPS-21 internal recursion termination is explicitly unchecked by the public analyzer (LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED); only bounded cross-unit depth 64/65 is evidenced; no proof of internal recursion termination is claimed.",
        "MPS-24 crash-after-success-before-publish is blocked: requires durable store/crash-restart integration (M6b/WP-17); cancel race is a bounded probe-level model only, not a kernel guarantee.",
        "MPS-24 oracle verdicts are probe-oracle judgments over a fixed common observation basis; they are not a public compatibility API or a proof of behavioural equivalence.",
    ]
    write_result(run_dir, results)
    print(json.dumps({"run_id": args.run_id, "verdict": results["verdict"],
                      "probes": {k: {"status": v["status"], "cases_total": v.get("cases_total"),
                                     "pass": v.get("cases_pass"), "fail": v.get("cases_fail"),
                                     "blocked": v.get("cases_blocked"),
                                     "failed_cases": v.get("failed_cases", [])}
                                 for k, v in results["probes"].items()}},
                     ensure_ascii=False, indent=1))
    return 0 if results["verdict"] == "pass" else 1


def write_result(run_dir, results):
    os.makedirs(run_dir, exist_ok=True)
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(results, f, ensure_ascii=False, indent=2)
    lines = ["# M10 WP13-14 independent run %s" % results.get("run_id"), "",
             "- 状态: **%s**（%s）" % (results.get("verdict"), ("formal signoff；冻结构建" if results.get("signoff") else "precheck/pre-freeze；非正式 signoff")),
             "- 时间: %s" % results.get("env", {}).get("datetime"),
             "- git HEAD: %s (dirty=%s)" % (results.get("tree", {}).get("git_head"), results.get("tree", {}).get("dirty")),
             "- lib sha256: %s" % results.get("artifacts", {}).get("liblvmps_v111.a"),
             "- frozen_build: %s" % results.get("frozen_build"),
             "", "| 探针 | 状态 | 用例 | 通过 | 失败 | 阻塞 | 失败用例 |", "|---|---|---:|---:|---:|---:|---|"]
    for pid, p in results.get("probes", {}).items():
        lines.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            pid, p.get("status"), p.get("cases_total", 0), p.get("cases_pass", 0),
            p.get("cases_fail", 0), p.get("cases_blocked", 0), ", ".join(p.get("failed_cases", []) or [])))
    lines += ["", "未覆盖/限制:"]
    for u in results.get("uncovered", []):
        lines.append("- " + u)
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    sys.exit(main())
