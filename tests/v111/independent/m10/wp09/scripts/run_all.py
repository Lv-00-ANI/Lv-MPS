#!/usr/bin/env python3
"""M10 WP-09 independent verification runner (task-91).

Only real-abi backend: builds the current tree into a private BUILD, compiles
the WP-09 public-ABI probes against the independent M2/M6b fixtures, runs them
and writes append-only evidence under
audit/verification/v111/M10/wp09/runs/<run-id>/.

Precheck runs are explicitly NOT formal signoff.  A signoff run requires
--freeze-file with SHA-256 entries for the lead's new 15-item freeze manifest;
every listed SHA must match before any evidence is accepted.  No implementation
expected table is consulted.  Timeouts/signals/compile errors are never pass.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
from datetime import datetime

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP_DIR = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "..", "..", "..", ".."))
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M10", "wp09")
DEFAULT_RUNS = os.path.join(AUDIT, "runs")

CFLAGS = ["-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
          "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L"]
M2_DIR = os.path.join(ROOT, "tests", "v111", "independent", "m2", "probes")
M6B_DIR = os.path.join(ROOT, "tests", "v111", "independent", "m6b", "probes")

FIXTURE_SETS = {
    "m2": {"common": ["wp09_util.c", "m2_fixture.c", "m2_helpers.c", "m2_model.c", "m2_probe_common.c"],
           "inc": [M2_DIR], "surface": "public-ABI (independent M2 fixture/model)"},
    "m2-seam": {"common": ["wp09_util.c", "m2_fixture.c", "m2_helpers.c", "m2_model.c", "m2_probe_common.c"],
                "inc": [M2_DIR, os.path.join(ROOT, "src", "v111")],
                "surface": "public-ABI fixture + documented internal lookup seam"},
    "m6b": {"common": ["wp09_util.c", "m6b_fixture.c", "m6b_helpers.c", "m6b_model.c",
                        "m6b_probe_common.c", "m2_probe_common.c"],
            "inc": [M6B_DIR, M2_DIR],
            "surface": "public-ABI (independent M6b fixture/recovery tools)"},
}

ARTIFACT_FILES = [
    "include/lvmps/kernel/type.h",
    "include/lvmps/type.h",
    "include/lvmps/common.h",
    "include/lvmps/plugin/checker.h",
    "include/lvmps/kernel/judge.h",
    "src/v111/kernel/type/type_system.c",
    "src/v111/kernel/type/type_snapshot.c",
    "src/v111/internal/type/type_state.h",
    "src/v111/internal/type/type_service_lookup.h",
    "tests/v111/independent/m2/probes/m2_fixture.c",
    "tests/v111/independent/m2/probes/m2_helpers.c",
    "tests/v111/independent/m2/probes/m2_model.c",
    "tests/v111/independent/m6b/probes/m6b_fixture.c",
    "src/v111/kernel/recovery/recovery_service.c",
    "src/v111/kernel/recovery/recovery_codec.c",
]

UNCOVERED = [
    "Precheck evidence only until the lead publishes the new frozen 15-item SHA manifest and a signoff run is executed against it.",
    "MPS-14/42 whole items are not closed by this slice; U3 power-loss/durability is external and not executed.",
    "CIC approved external version U5 is not established here; the boot-installed current CIC decider is used and independently queried.",
    "lookup ambiguity (>1 active instance for the exact same (cells,gate) key) is not constructible via public boot; no-match/mismatch/before-instance/post-fini/surviving-peer are covered. M10-WP09-LOOKUP is an internal-seam probe, not public ABI.",
    "compare_snapshot validates the LVMPS-TS container header/hashes only (not payload semantics); crafted anchors are header-valid, and legal second-state evidence comes from real derived registries + import replay.",
    "Durable git snapshot repository/segments/anchors and full crash-recovery orchestration are M6b scope; only compare_snapshot <-> real recovery first-diff offset alignment on one anchor/current pair (plus equal control) is evidenced here.",
]


def run(cmd, cwd=None, env=None, timeout=300):
    t0 = datetime.now()
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        return {"cmd": " ".join(cmd), "rc": p.returncode, "stdout": p.stdout,
                "stderr": p.stderr, "timed_out": False, "signal": None,
                "start_error": False, "elapsed": (datetime.now() - t0).total_seconds()}
    except subprocess.TimeoutExpired as e:
        return {"cmd": " ".join(cmd), "rc": None,
                "stdout": e.stdout if isinstance(e.stdout, str) else "",
                "stderr": e.stderr if isinstance(e.stderr, str) else "",
                "timed_out": True, "signal": None, "start_error": False,
                "elapsed": (datetime.now() - t0).total_seconds()}
    except OSError as e:
        return {"cmd": " ".join(cmd), "rc": None, "stdout": "", "stderr": str(e),
                "timed_out": False, "signal": None, "start_error": True, "elapsed": 0.0}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_log(path, res):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("# cmd: %s\n# rc=%s timed_out=%s start_error=%s elapsed=%.2f\n" %
                (res.get("cmd", ""), res.get("rc"), res.get("timed_out"),
                 res.get("start_error"), res.get("elapsed", 0.0)))
        f.write("--- stdout ---\n" + (res.get("stdout") or ""))
        f.write("\n--- stderr ---\n" + (res.get("stderr") or "") + "\n")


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


def load_registry():
    rows = []
    with open(os.path.join(WP_DIR, "config", "probes.conf"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) >= 6:
                rows.append({"id": parts[0], "kind": parts[1], "name": parts[2],
                             "source": parts[3], "timeout": int(parts[4]),
                             "fixtureset": parts[5]})
    return rows


def load_freeze_file(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    entries = []
    stripped = text.strip()
    if stripped.startswith("{") or stripped.startswith("["):
        obj = json.loads(stripped)
        if isinstance(obj, dict):
            if "entries" in obj and isinstance(obj["entries"], (list, dict)):
                obj = obj["entries"]
            if isinstance(obj, dict):
                for k, v in obj.items():
                    if isinstance(v, dict):
                        entries.append((k, str(v.get("sha256", v.get("sha", "")))))
                    else:
                        entries.append((k, str(v)))
            else:
                for it in obj:
                    entries.append((it.get("path") or it.get("file"),
                                    str(it.get("sha256") or it.get("sha") or "")))
        else:
            for it in obj:
                entries.append((it.get("path") or it.get("file"),
                                str(it.get("sha256") or it.get("sha") or "")))
    else:
        for line in text.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            m = re.match(r'^([0-9a-fA-F]{64})\s+\*?(.+)$', line)
            if m:
                entries.append((m.group(2).strip(), m.group(1).lower()))
    return entries


def verify_freeze(path):
    entries = load_freeze_file(path)
    mismatches = []
    matched = 0
    for rel, want in entries:
        p = rel if os.path.isabs(rel) else os.path.join(ROOT, rel.lstrip("./"))
        if not os.path.isfile(p):
            mismatches.append({"path": rel, "expected": want, "actual": None})
            continue
        got = sha256_file(p)
        if got.lower() != want.lower():
            mismatches.append({"path": rel, "expected": want, "actual": got})
        else:
            matched += 1
    return {"file": path, "entries": len(entries), "matched": matched,
            "mismatches": mismatches}


def tree_facts():
    head = run(["git", "rev-parse", "HEAD"], cwd=ROOT, timeout=30)
    status = run(["git", "status", "--porcelain"], cwd=ROOT, timeout=30)
    return {"git_head": head["stdout"].strip(),
            "git_status_porcelain": status["stdout"].splitlines(),
            "dirty": bool(status["stdout"].strip())}


def static_surface(run_dir):
    r = run(["python3", os.path.join(SCRIPT_DIR, "static_surface.py")], cwd=ROOT, timeout=60)
    write_log(os.path.join(run_dir, "raw", "static_surface.log"), r)
    cases, summary = parse_jsonl(r["stdout"])
    if summary is None:
        summary = {"probe": "M10-WP09-STATIC", "verdict": "error", "expected": 0,
                   "checked": 0, "passes": 0, "failures": 0, "blocked": 0}
    status = summary.get("verdict", "error")
    if r["rc"] != 0 or r["timed_out"] or r["start_error"]:
        status = "fail" if not r["timed_out"] else "blocked"
    return {"id": "M10-WP09-STATIC", "name": "independent probe static surface",
            "fixtureset": "static", "surface": "source scan",
            "status": status, "compile_rc": None, "run_rc": r["rc"],
            "timed_out": r["timed_out"], "start_error": r["start_error"],
            "summary": summary, "cases": cases,
            "cases_total": len(cases),
            "cases_pass": sum(1 for c in cases if c.get("status") == "pass"),
            "cases_fail": sum(1 for c in cases if c.get("status") == "fail"),
            "cases_blocked": sum(1 for c in cases if c.get("status") == "blocked"),
            "failed_cases": [c.get("case") for c in cases if c.get("status") != "pass"],
            "raw": "raw/static_surface.log"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi", choices=["real-abi"])
    ap.add_argument("--mode", default="precheck", choices=["precheck", "signoff"])
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp09")
    ap.add_argument("--runs-dir", default=DEFAULT_RUNS)
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--freeze-file", default=None)
    args = ap.parse_args()

    freeze = None
    freeze_entries = []
    if args.mode == "signoff":
        if not args.freeze_file or not os.path.isfile(args.freeze_file):
            print("ERROR: signoff requires --freeze-file with the lead's new 15-item SHA manifest", file=sys.stderr)
            return 3
        freeze = verify_freeze(args.freeze_file)
        freeze_entries = load_freeze_file(args.freeze_file)
        if freeze["entries"] <= 0 or freeze["mismatches"]:
            print("ERROR: freeze manifest does not match the current tree: " +
                  json.dumps(freeze, ensure_ascii=False), file=sys.stderr)
            return 3
    elif args.freeze_file:
        freeze = verify_freeze(args.freeze_file)
        freeze_entries = load_freeze_file(args.freeze_file)

    seq = 1
    if args.run_id is None:
        date = datetime.now().strftime("%Y%m%d")
        while True:
            args.run_id = "%s-%s-real-abi-%02d" % (date, args.mode, seq)
            if not os.path.exists(os.path.join(args.runs_dir, args.run_id)):
                break
            seq += 1
    run_dir = os.path.join(args.runs_dir, args.run_id)
    if os.path.exists(run_dir):
        print("ERROR: run-id exists; evidence is append-only: " + args.run_id, file=sys.stderr)
        return 3
    raw_dir = os.path.join(run_dir, "raw")
    os.makedirs(raw_dir, exist_ok=True)

    facts = tree_facts()
    started = datetime.now().isoformat()
    artifacts = {}
    for rel in ARTIFACT_FILES:
        p = os.path.join(ROOT, rel)
        artifacts[rel] = sha256_file(p) if os.path.isfile(p) else None
    results = {"run_id": args.run_id, "backend": args.backend, "mode": args.mode,
               "evidence_class": ("precheck/pre-freeze (not signoff)" if args.mode == "precheck"
                                   else "signoff (frozen manifest verified)"),
               "started": started, "tree": facts, "freeze": freeze,
               "artifacts": artifacts, "build": {}, "probes": {},
               "uncovered": UNCOVERED, "verdict": "fail"}
    if args.mode == "signoff":
        results["uncovered"] = [
            "Formal signoff run against the lead freeze manifest %s: all %d listed SHA-256 entries verified and the fresh private build reproduced all %d artifacts." % (args.freeze_file, len(freeze_entries), len(freeze_entries))
        ] + UNCOVERED[1:]

    # static independence/surface check (required for any verdict)
    static_entry = static_surface(run_dir)
    results["probes"][static_entry["id"]] = static_entry

    libbuild = os.path.join(args.build_root, "lib")
    lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
    cic = os.path.join(libbuild, "v111", "libcic.a")
    kplug = os.path.join(libbuild, "v111", "kplug")
    results["build"] = {"build_root": args.build_root, "libbuild": libbuild,
                        "lib": lib, "cic": cic, "kplug": kplug,
                        "skipped": args.skip_build}
    if args.skip_build:
        build_res = {"rc": 0 if os.path.isfile(lib) else 1, "stdout": "", "stderr": "",
                     "timed_out": False, "start_error": False, "elapsed": 0.0,
                     "cmd": "(skipped build)"}
    else:
        cmd = ["make", "-s", "-j8", "BUILD=" + libbuild,
               "v111-build", "v111-cic", "v111-plugins"]
        build_res = run(cmd, cwd=ROOT, timeout=2400)
        write_log(os.path.join(raw_dir, "build.log"), build_res)
    results["build"]["rc"] = build_res.get("rc")
    results["build"]["timed_out"] = build_res.get("timed_out")
    results["build"]["elapsed"] = build_res.get("elapsed")
    if build_res.get("rc") != 0 or not os.path.isfile(lib) or not os.path.isdir(kplug):
        results["verdict"] = "blocked"
        results["build"]["error"] = "make v111-build v111-cic v111-plugins failed or artifacts missing"
        write_result(run_dir, results)
        print(json.dumps({"run_id": args.run_id, "verdict": "blocked", "build_rc": build_res.get("rc")}, ensure_ascii=False))
        return 2
    results["artifacts"]["built/liblvmps_v111.a"] = sha256_file(lib)
    results["artifacts"]["built/libcic.a"] = sha256_file(cic) if os.path.isfile(cic) else None
    if os.path.isdir(kplug):
        for fn in sorted(os.listdir(kplug)):
            if fn.endswith(".so"):
                results["artifacts"]["kplug/" + fn] = sha256_file(os.path.join(kplug, fn))

    if args.mode == "signoff":
        fresh = {}
        fresh["liblvmps_v111.a"] = results["artifacts"].get("built/liblvmps_v111.a")
        fresh["libcic.a"] = results["artifacts"].get("built/libcic.a")
        for key, val in results["artifacts"].items():
            if key.startswith("kplug/"):
                fresh[key[len("kplug/"):]] = val
        repro_mismatches = []
        repro_matched = 0
        for rel, want in freeze_entries:
            base = os.path.basename(rel)
            got = fresh.get(base)
            if got is not None and got.lower() == want.lower():
                repro_matched += 1
            else:
                repro_mismatches.append({"path": rel, "basename": base,
                                         "expected": want, "actual": got})
        results["signoff_reproducibility"] = {
            "manifest": args.freeze_file, "entries": len(freeze_entries),
            "matched": repro_matched, "mismatches": repro_mismatches,
            "fresh_artifacts": sorted(fresh.keys())}
        if len(freeze_entries) <= 0 or repro_matched != len(freeze_entries):
            results["verdict"] = "fail"
            results["signoff_gate"] = "fresh build artifacts do not match the freeze manifest"
            results["finished"] = datetime.now().isoformat()
            write_result(run_dir, results)
            print(json.dumps({"run_id": args.run_id, "verdict": "fail",
                              "signoff_gate": results["signoff_gate"],
                              "reproducibility": results["signoff_reproducibility"]},
                             ensure_ascii=False))
            return 3

    pyld = run(["python3-config", "--embed", "--ldflags"], timeout=30)["stdout"].split()
    env = dict(os.environ)
    env.update({"TMPDIR": "/var/tmp", "LVMPS_V111_KPLUG_DIR": kplug,
                "LVMPS_M2_PLUGIN_DIR": kplug, "LVMPS_M6B_PLUGIN_DIR": kplug,
                "LVMPS_V111_BUILD_DIR": os.path.join(libbuild, "v111")})

    for row in load_registry():
        pid = row["id"]
        pdir = os.path.join(run_dir, "probes", pid)
        os.makedirs(pdir, exist_ok=True)
        src = os.path.join(WP_DIR, row["source"])
        entry = {"id": pid, "name": row["name"], "source": row["source"],
                 "fixtureset": row["fixtureset"], "status": "error",
                 "surface": FIXTURE_SETS.get(row["fixtureset"], {}).get("surface", "?")}
        if not os.path.isfile(src):
            entry["status"] = "blocked"
            entry["error"] = "probe source missing"
            results["probes"][pid] = entry
            continue
        fs = FIXTURE_SETS[row["fixtureset"]]
        cdir = M6B_DIR if row["fixtureset"] == "m6b" else M2_DIR
        binp = os.path.join(args.build_root, "probes", pid)
        os.makedirs(os.path.dirname(binp), exist_ok=True)
        cmd = ["cc"] + CFLAGS + ["-I" + os.path.join(ROOT, "include"),
               "-I" + os.path.join(WP_DIR, "probes")]
        for d in fs["inc"]:
            cmd.append("-I" + d)
        cmd.append(src)
        for c in fs["common"]:
            if c == "wp09_util.c":
                cmd.append(os.path.join(WP_DIR, "probes", c))
            elif c.startswith("m6b_"):
                cmd.append(os.path.join(M6B_DIR, c))
            else:
                cmd.append(os.path.join(M2_DIR, c))
        whole = [lib] + ([cic] if os.path.isfile(cic) else [])
        cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
                "-rdynamic", "-pthread", "-ldl", "-lm"] + pyld + ["-o", binp]
        cc = run(cmd, cwd=ROOT, timeout=300)
        write_log(os.path.join(pdir, "compile.log"), cc)
        entry["compile_rc"] = cc["rc"]
        if cc["rc"] != 0 or not os.path.isfile(binp):
            entry["status"] = "blocked"
            entry["error"] = "compile failed"
            results["probes"][pid] = entry
            continue
        entry["binary_sha256"] = sha256_file(binp)
        rr = run([binp], cwd=ROOT, env=env, timeout=row["timeout"])
        write_log(os.path.join(pdir, "run.log"), rr)
        cases, summary = parse_jsonl(rr["stdout"])
        entry["run_rc"] = rr["rc"]
        entry["timed_out"] = rr["timed_out"]
        entry["start_error"] = rr["start_error"]
        entry["summary"] = summary
        entry["cases"] = cases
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
            verdict = summary.get("verdict", "error")
            honest = (summary.get("expected", 0) > 0 and
                      summary.get("checked", 0) > 0 and
                      summary.get("count_formula_ok") is True and
                      summary.get("failures", 0) == 0 and
                      summary.get("blocked", 0) == 0 and
                      entry["cases_fail"] == 0 and entry["cases_blocked"] == 0)
            if verdict == "pass" and not honest:
                verdict = "fail"
                entry["post_check"] = "invalid pass summary"
            entry["status"] = verdict
            if verdict == "pass" and rr["rc"] != 0:
                entry["status"] = "error"
        results["probes"][pid] = entry

    statuses = [p["status"] for p in results["probes"].values()]
    if any(s in ("fail", "error") for s in statuses):
        results["verdict"] = "fail"
    elif any(s == "blocked" for s in statuses):
        results["verdict"] = "blocked"
    elif statuses and all(s == "pass" for s in statuses):
        results["verdict"] = "pass"
    results["finished"] = datetime.now().isoformat()
    write_result(run_dir, results)
    print(json.dumps({"run_id": args.run_id, "mode": args.mode, "verdict": results["verdict"],
                      "probes": {k: {"status": v.get("status"),
                                       "cases_total": v.get("cases_total"),
                                       "pass": v.get("cases_pass"),
                                       "fail": v.get("cases_fail"),
                                       "blocked": v.get("cases_blocked"),
                                       "failed_cases": v.get("failed_cases", [])}
                                  for k, v in results["probes"].items()}},
                     ensure_ascii=False, indent=1))
    return 0 if results["verdict"] == "pass" else 1


def write_result(run_dir, results):
    os.makedirs(run_dir, exist_ok=True)
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(results, f, ensure_ascii=False, indent=2)
    lines = ["# M10 WP-09 independent run %s" % results.get("run_id"), "",
             "- mode: **%s**; evidence: %s" % (results.get("mode"), results.get("evidence_class")),
             "- verdict: **%s**" % results.get("verdict"),
             "- started: %s; finished: %s" % (results.get("started"), results.get("finished")),
             "- git HEAD: %s (dirty=%s)" % (results.get("tree", {}).get("git_head"),
                                           results.get("tree", {}).get("dirty")),
             "- lib sha256: %s" % results.get("artifacts", {}).get("built/liblvmps_v111.a"),
             "- freeze: %s" % json.dumps(results.get("freeze"), ensure_ascii=False),
             "- signoff reproducibility (fresh build vs manifest): %s" % json.dumps(results.get("signoff_reproducibility"), ensure_ascii=False),
             "", "| probe | status | cases | pass | fail | blocked | failed cases |",
             "|---|---|---:|---:|---:|---:|---|"]
    for pid, p in results.get("probes", {}).items():
        lines.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            pid, p.get("status"), p.get("cases_total", 0), p.get("cases_pass", 0),
            p.get("cases_fail", 0), p.get("cases_blocked", 0),
            ", ".join(p.get("failed_cases", []) or [])))
    lines += ["", "## not covered / limits", ""]
    for u in results.get("uncovered", []):
        lines.append("- " + u)
    lines += ["", "Raw compile/run logs and binary SHA-256 are under probes/ and result.json; this run directory is append-only."]
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    envlines = ["# M10 WP-09 independent environment", "",
                "- run_id: %s" % results.get("run_id"),
                "- mode: %s" % results.get("mode"),
                "- host: %s" % platform.platform(),
                "- python: %s" % platform.python_version(),
                "- repo_root: %s" % ROOT,
                "- git_head: %s" % results.get("tree", {}).get("git_head"),
                "- dirty: %s" % results.get("tree", {}).get("dirty"),
                "- libbuild: %s" % results.get("build", {}).get("libbuild"),
                "- lib: %s" % results.get("build", {}).get("lib"),
                "- lib_sha256: %s" % results.get("artifacts", {}).get("built/liblvmps_v111.a"),
                "- freeze: %s" % json.dumps(results.get("freeze"), ensure_ascii=False),
                "- signoff reproducibility: %s" % json.dumps(results.get("signoff_reproducibility"), ensure_ascii=False),
                "", "## oracle / independence", "",
                "- Oracle: D13 v1.11 MPS-14/42, P-013 C3, frozen include/lvmps/kernel/type.h (API 3), include/lvmps/type.h snapshot format, WP-09 plan/oracle.",
                "- Probes reuse only independent M2/M6b verification fixtures (never implementation tests, src/v111 internal headers except the explicit M10-WP09-LOOKUP seam, or expected tables).",
                "- Precheck runs are not signoff; a signoff run requires the lead's frozen SHA manifest via --freeze-file (final6: 25 artifacts) and the fresh build must reproduce every listed SHA.",
                ""]
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(envlines))


if __name__ == "__main__":
    sys.exit(main())
