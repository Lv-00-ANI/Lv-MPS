#!/usr/bin/env python3
"""M10 WP-07 independent verification runner (kernel plugin manifest/snapshot).

Runs from Linux/WSL. Builds the current tree into a fresh private BUILD,
compiles independent public-ABI probes + hostile fixtures, runs them and
writes append-only evidence under audit/verification/v111/M10/wp07/runs/<id>/.
Precheck runs are NOT formal signoff. A signoff run requires --freeze-file
with the lead's frozen final6 SHA manifest; every entry must match.
"""
import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys

HERE = os.path.abspath(__file__)
WP = os.path.dirname(os.path.dirname(HERE))
REPO = os.path.abspath(os.path.join(os.path.dirname(HERE), "..", "..", "..", "..", "..", ".."))
AUDIT = os.path.join(REPO, "audit", "verification", "v111", "M10", "wp07")

PROBES = [
    ("M10-WP07-P01", "wp07_p01_manifest", "declared 25-entry manifest oracle: flags/classes/ids/hashes/artifacts/ops/dependencies, M1 catalogue unchanged, artifact presence"),
    ("M10-WP07-P02", "wp07_p02_snapshot", "real loader records: empty/full/unload/reload/duplicate/failed/missing/mismatch/unlisted/NULL identity/capacity/read-only/multi-loader snapshot+manifest_check matrix"),
    ("M10-WP07-P03", "wp07_p03_newwrappers", "nine new wrappers: direct dlopen descriptor/symbols/init/fini lifecycle; real loader load/resolve; effects+revocation; bridge/bridge_python shared symbol"),
    ("M10-WP07-P04", "wp07_p04_oldwrappers", "old fourteen wrappers still load active and resolve valid ops tables through the real loader"),
]

INPUTS = [
    "include/lvmps/kernel/initial.h",
    "include/lvmps/kernel/plugin.h",
    "include/lvmps/bridge.h",
    "include/lvmps/kernel/effect.h",
    "include/lvmps/kernel/revocation.h",
    "include/lvmps/kernel/outbox.h",
    "include/lvmps/kernel/fault.h",
    "include/lvmps/kernel/store.h",
    "include/lvmps/kernel/recovery.h",
    "include/lvmps/kernel/artifact.h",
    "include/lvmps/kernel/ownership.h",
    "src/v111/kernel/initial/kernel_plugin_manifest.c",
    "src/v111/kernel/initial/kernel_plugin_snapshot.c",
    "src/v111/kernel/initial/initial_host_ops.c",
    "src/v111/internal/initial/initial_host_ops.h",
    "src/v111/internal/initial/initial_loader_internal.h",
    "src/v111/internal/initial/initial_manifest_internal.h",
    "src/v111/boot/plugin_loader.c",
    "src/v111/plugins/initial/kplug_effects.c",
    "src/v111/plugins/initial/kplug_outbox.c",
    "src/v111/plugins/initial/kplug_faults.c",
    "src/v111/plugins/initial/kplug_store.c",
    "src/v111/plugins/initial/kplug_recovery.c",
    "src/v111/plugins/initial/kplug_artifact.c",
    "src/v111/plugins/initial/kplug_diag.c",
    "src/v111/plugins/initial/kplug_bridge.c",
    "src/v111/plugins/initial/kplug_bridge_python.c",
    "src/v111/plugins/initial/kplug_resource.c",
    "src/v111/plugins/initial/kplug_lifecycle.c",
    "src/v111/plugins/initial/kplug_meta_loader.c",
    "src/v111/initial/initial_plan.c",
]

UNCOVERED = [
    "Precheck evidence only; formal signoff requires the lead's final6 frozen SHA manifest and a signoff run.",
    "MPS-30/53 whole items are not closed by this WP-07 slice; residual MPS-30 fixed-point/implicit-privilege/replacement and MPS-53 outbox items require the lead's T5 matrix and other WPs.",
    "resource is AVAILABLE-only and scheduler/verify_hooks are declaration-only: their artifacts are absent by contract; verify_hooks was exercised only through an independent hostile/optional fixture, not a product artifact.",
    "Same wrapper .so supports one active loaded instance per process mapping (duplicate direct init returns NOT_READY); simultaneous loading of the same wrapper into two independent loader instances is not covered as a supported deployment.",
    "The M1 seven-material boot group seal/commit was not re-run here; this WP checks the unchanged M1 catalogue and real-loader loading of the old wrappers. M1 group evidence is maintained by WP-03/M1.",
    "bridge/bridge_python share LVMPS_BRIDGE_SYMBOL; per-handle RTLD_LOCAL resolution and both host-owned table pointers are verified. Other language bridges, interpreter lifecycle and cross-process bridge paths are out of WP-07 scope.",
    "U3 power-loss durability, real multi-process/kernel isolation (U6), GPU/Lean (U7) and external evidence are out of scope for this slice.",
    "No implementation tests, implementation expected tables or internal headers were used by the independent probes; the probes use public ABI only.",
]


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def run_capture(cmd, cwd=REPO, env=None, timeout=600):
    t0 = datetime.datetime.now()
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                           errors="replace")
        return {"cmd": cmd, "rc": p.returncode, "stdout": p.stdout, "stderr": p.stderr,
                "timed_out": False, "start_error": False,
                "elapsed": (datetime.datetime.now() - t0).total_seconds()}
    except subprocess.TimeoutExpired as exc:
        return {"cmd": cmd, "rc": None, "stdout": exc.stdout or "", "stderr": exc.stderr or "",
                "timed_out": True, "start_error": False,
                "elapsed": (datetime.datetime.now() - t0).total_seconds()}
    except OSError as exc:
        return {"cmd": cmd, "rc": None, "stdout": "", "stderr": str(exc),
                "timed_out": False, "start_error": True, "elapsed": 0.0}


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def write_capture_log(path, res):
    write_text(path, "# cmd: %s\n# rc=%s timed_out=%s start_error=%s elapsed=%.2f\n--- stdout ---\n%s\n--- stderr ---\n%s\n" % (
        " ".join(res.get("cmd", [])), res.get("rc"), res.get("timed_out"),
        res.get("start_error"), res.get("elapsed", 0.0),
        res.get("stdout") or "", res.get("stderr") or ""))


def parse_freeze_file(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    entries = []
    stripped = text.strip()
    if stripped.startswith("{") or stripped.startswith("["):
        try:
            obj = json.loads(stripped)
        except Exception:
            obj = None
        if isinstance(obj, dict):
            raw = obj.get("entries", obj.get("files", obj))
            if isinstance(raw, dict):
                for k, v in raw.items():
                    entries.append((k, str(v.get("sha256", v.get("sha", ""))) if isinstance(v, dict) else str(v)))
            elif isinstance(raw, list):
                for it in raw:
                    entries.append((it.get("path") or it.get("file"), str(it.get("sha256") or it.get("sha") or "")))
        elif isinstance(obj, list):
            for it in obj:
                entries.append((it.get("path") or it.get("file"), str(it.get("sha256") or it.get("sha") or "")))
    if not entries:
        for line in text.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
            if m:
                entries.append((m.group(2).strip().strip('"'), m.group(1).lower()))
                continue
            m = re.match(r"^(.+?)\s*[:=]\s*([0-9a-fA-F]{64})$", line)
            if m:
                entries.append((m.group(1).strip().strip('"'), m.group(2).lower()))
    return entries


def resolve_path(rel, repo, build_root, libbuild):
    rel = rel.strip().strip('"')
    v111dir = os.path.join(libbuild, "v111")
    if os.path.isabs(rel):
        # A freeze manifest may name the lead's artifact absolute paths. The
        # fresh signoff build must reproduce the same artifacts, so map any
        # '/v111/<tail>' freeze path onto this run's freshly built v111 dir.
        norm = rel.replace("\\", "/")
        marker = "/v111/"
        if marker in norm:
            tail = norm.split(marker, 1)[1]
            fresh = os.path.join(v111dir, tail)
            if os.path.isfile(fresh):
                return os.path.abspath(fresh)
        return os.path.abspath(rel) if os.path.isfile(rel) else None
    rel_clean = rel[2:] if rel.startswith("./") else rel
    candidates = [
        os.path.join(repo, rel_clean),
        os.path.join(build_root, rel_clean),
        os.path.join(libbuild, rel_clean),
        os.path.join(v111dir, rel_clean),
        os.path.join(v111dir, "kplug", os.path.basename(rel_clean)),
        os.path.join(libbuild, "kplug", os.path.basename(rel_clean)),
        os.path.join(build_root, os.path.basename(rel_clean)),
        os.path.join(v111dir, os.path.basename(rel_clean)),
    ]
    for c in candidates:
        if os.path.isfile(c):
            return os.path.abspath(c)
    return None


def verify_freeze(path, repo, build_root, libbuild):
    entries = parse_freeze_file(path)
    rows = []
    matched = 0
    for rel, want in entries:
        resolved = resolve_path(rel, repo, build_root, libbuild)
        got = sha256_file(resolved) if resolved else None
        source_path = None
        source_got = None
        source_missing = False
        if os.path.isabs(rel):
            if os.path.isfile(rel):
                source_path = os.path.abspath(rel)
                source_got = sha256_file(source_path)
            else:
                source_missing = True
        ok = bool(got and want and got.lower() == want.lower())
        if source_path is not None and (source_got is None or source_got.lower() != want.lower()):
            ok = False
        if source_missing:
            ok = False
        if ok:
            matched += 1
        rows.append({"path": rel, "expected": want, "resolved": resolved, "actual": got,
                     "source_path": source_path, "source_sha256": source_got,
                     "source_missing": source_missing, "match": ok})
    return {"file": path, "entries": len(entries), "matched": matched,
            "mismatches": [r for r in rows if not r["match"]], "rows": rows}


def parse_probe_output(text):
    cases, summaries = [], []
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except Exception:
            continue
        if obj.get("summary"):
            summaries.append(obj)
        elif "case" in obj:
            cases.append(obj)
    return cases, (summaries[-1] if summaries else None)


def summarize_entries(pid, cases, summary, rc, timed_out, start_error, raw_path, meta):
    passes = sum(1 for c in cases if c.get("status") == "pass")
    fails = sum(1 for c in cases if c.get("status") == "fail")
    blocked_cases = sum(1 for c in cases if c.get("status") not in ("pass", "fail"))
    consistent = (summary is not None and summary.get("expected", 0) > 0 and
                  summary.get("checked") == len(cases) and
                  summary.get("expected") == summary.get("checked") and
                  summary.get("passes") == passes and summary.get("failures") == fails and
                  summary.get("blocked") == blocked_cases and
                  summary.get("count_formula_ok") is True)
    entry = {"id": pid, "binary": meta.get("binary"), "coverage": meta.get("coverage", []),
             "exit_code": rc, "timed_out": timed_out, "start_error": start_error,
             "summary": summary, "counts_consistent": consistent,
             "cases_total": len(cases), "passes": passes, "failures": fails,
             "blocked": blocked_cases,
             "failed_cases": [{"case": c.get("case"), "detail": c.get("detail", "")} for c in cases if c.get("status") == "fail"],
             "log": raw_path}
    if timed_out or start_error:
        entry["status"] = "blocked"
        entry["error"] = "timeout" if timed_out else "start error"
    elif summary is None or not consistent:
        entry["status"] = "fail"
        entry["error"] = "missing or inconsistent summary / case accounting"
    elif fails > 0 or rc != 0:
        entry["status"] = "fail"
        if rc != (1 if fails > 0 else 0):
            entry["error"] = "exit code %s inconsistent with failures=%d" % (rc, fails)
    else:
        entry["status"] = "pass"
    return entry


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["precheck", "preflight", "signoff"], default="precheck")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp07-build")
    ap.add_argument("--repo-root", default=REPO)
    ap.add_argument("--freeze-file", default=None)
    ap.add_argument("--skip-build", action="store_true")
    args = ap.parse_args()
    mode = "precheck" if args.mode == "preflight" else args.mode
    repo = os.path.abspath(args.repo_root)
    audit_root = os.path.join(repo, "audit", "verification", "v111", "M10", "wp07", "runs")
    run_id = args.run_id
    if run_id is None:
        date = datetime.datetime.now().strftime("%Y%m%d")
        seq = 1
        while True:
            run_id = "%s-wp07-%s-%02d" % (date, mode, seq)
            if not os.path.exists(os.path.join(audit_root, run_id)):
                break
            seq += 1
    run_dir = os.path.join(audit_root, run_id)
    if os.path.exists(run_dir):
        print("ERROR: run-id exists; evidence is append-only: %s" % run_id, file=sys.stderr)
        return 3
    build_root = os.path.abspath(args.build_root)
    libbuild = os.path.join(build_root, "lib")
    v111dir = os.path.join(libbuild, "v111")
    kplug = os.path.join(v111dir, "kplug")
    probes_dir = os.path.join(build_root, "probes")
    fixture_dir = os.path.join(build_root, "fixtures")
    lib = os.path.join(v111dir, "liblvmps_v111.a")
    cic = os.path.join(v111dir, "libcic.a")

    # Signoff gate: lead-provided frozen final6 SHA manifest must exist and match.
    freeze = None
    if args.freeze_file:
        if not os.path.isfile(args.freeze_file):
            print("ERROR: freeze file not found: %s" % args.freeze_file, file=sys.stderr)
            return 3
        freeze = verify_freeze(args.freeze_file, repo, build_root, libbuild)
        if mode == "signoff" and (freeze["entries"] < 15 or freeze["mismatches"]):
            print("ERROR: signoff refused: frozen manifest entries=%d matched=%d mismatches=%s" % (
                freeze["entries"], freeze["matched"], json.dumps(freeze["mismatches"], ensure_ascii=False)), file=sys.stderr)
            return 3
    elif mode == "signoff":
        print("ERROR: signoff requires --freeze-file with the lead's frozen final6 SHA manifest", file=sys.stderr)
        return 3

    os.makedirs(os.path.join(run_dir, "raw"), exist_ok=True)
    raw_dir = os.path.join(run_dir, "raw")
    started = datetime.datetime.now().isoformat()
    notes = []
    if mode == "precheck":
        notes.append("precheck mode: working tree may be dirty; NOT a signoff")
    else:
        notes.append("signoff mode: frozen manifest verified (%d/%d entries)" % (freeze["matched"], freeze["entries"]))

    git_head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=repo, capture_output=True, text=True).stdout.strip()
    git_status = subprocess.run(["git", "status", "--porcelain=v1"], cwd=repo, capture_output=True, text=True).stdout
    inputs = []
    for rel in INPUTS:
        fp = os.path.join(repo, rel)
        inputs.append({"path": rel, "present": os.path.isfile(fp), "sha256": sha256_file(fp) if os.path.isfile(fp) else None})

    env = os.environ.copy()
    env["TMPDIR"] = "/var/tmp"
    env["LVMPS_V111_KPLUG_DIR"] = kplug
    env["LVMPS_WP07_FIXTURE_DIR"] = fixture_dir

    result = {"run_id": run_id, "mode": mode,
              "evidence_class": "precheck (not signoff)" if mode == "precheck" else "signoff (frozen SHA manifest verified)",
              "started": started, "repo_root": repo, "build_root": build_root, "libbuild": libbuild,
              "git_head": git_head, "git_dirty": bool(git_status.strip()),
              "freeze": freeze, "inputs_sha256": inputs, "notes": notes,
              "environment": {"platform": platform.platform(), "python": platform.python_version(),
                              "cc": subprocess.run(["cc", "--version"], capture_output=True, text=True).stdout.splitlines()[:1]},
              "build": {}, "static": None, "probes": [], "uncovered": UNCOVERED, "overall": "blocked"}

    jobs = str(max(1, min(8, os.cpu_count() or 1)))
    if args.skip_build:
        build_res = {"cmd": ["(skipped build)"], "rc": 0, "stdout": "", "stderr": "", "timed_out": False, "start_error": False, "elapsed": 0.0}
        write_capture_log(os.path.join(raw_dir, "build-v111.log"), build_res)
    else:
        build_res = run_capture(["make", "-s", "-j" + jobs, "BUILD=" + libbuild, "LV_MPS_INTERNAL=1",
                                 "_v111_lib", "_v111_cic", "_v111_plugins"], cwd=repo, timeout=2400)
        write_capture_log(os.path.join(raw_dir, "build-v111.log"), build_res)
    result["build"] = {"rc": build_res["rc"], "timed_out": build_res["timed_out"],
                         "elapsed": build_res["elapsed"]}
    build_ok = build_res["rc"] == 0 and os.path.isfile(lib) and os.path.isfile(cic) and os.path.isdir(kplug)
    if not build_ok:
        notes.append("v111 build failed or required artifacts missing rc=%s" % build_res["rc"])
        result["overall"] = "blocked"
        finish_evidence(result, run_dir, inputs, freeze, git_head, git_status, started)
        print(json.dumps({"run_id": run_id, "mode": mode, "overall": "blocked", "reason": "build failed"}))
        return 2

    artifacts = {"lib/v111/liblvmps_v111.a": sha256_file(lib), "lib/v111/libcic.a": sha256_file(cic)}
    for fn in sorted(os.listdir(kplug)):
        if fn.endswith(".so"):
            artifacts["lib/v111/kplug/" + fn] = sha256_file(os.path.join(kplug, fn))
    if mode == "signoff" and args.freeze_file:
        post = verify_freeze(args.freeze_file, repo, build_root, libbuild)
        result["freeze"] = post
        freeze = post
        if post["entries"] < 15 or post["mismatches"]:
            notes.append("signoff refused after fresh build: entries=%d matched=%d mismatches=%s" % (
                post["entries"], post["matched"], json.dumps(post["mismatches"], ensure_ascii=False)))
            result["overall"] = "blocked"
            finish_evidence(result, run_dir, inputs, post, git_head, git_status, started)
            print(json.dumps({"run_id": run_id, "mode": mode, "overall": "blocked", "reason": "fresh build does not match frozen SHA manifest", "freeze": {"entries": post["entries"], "matched": post["matched"]}}))
            return 3
        notes.append("fresh signoff build artifacts match all %d frozen SHA entries (fresh + freeze source both checked)" % post["entries"])
    result["artifacts_sha256"] = artifacts
    write_text(os.path.join(run_dir, "observed-artifacts-sha256.txt"),
               "# observed build artifacts for %s (NOT a lead freeze manifest)\n" % run_id +
               "\n".join("%s  %s" % (v, k) for k, v in sorted(artifacts.items())) + "\n")

    probes_res = []
    if os.path.isdir(fixture_dir):
        shutil.rmtree(fixture_dir)
    if os.path.isdir(probes_dir):
        shutil.rmtree(probes_dir)
    br = run_capture(["bash", os.path.join(repo, "tests/v111/independent/m10/wp07/scripts/build_probes.sh"),
                      repo, v111dir, probes_dir, fixture_dir], cwd=repo, timeout=600)
    write_capture_log(os.path.join(raw_dir, "build-probes.log"), br)
    result["build"]["probes_rc"] = br["rc"]
    if br["rc"] != 0:
        notes.append("probe/fixture compilation failed rc=%s" % br["rc"])
        result["overall"] = "blocked"
        finish_evidence(result, run_dir, inputs, freeze, git_head, git_status, started)
        print(json.dumps({"run_id": run_id, "mode": mode, "overall": "blocked", "reason": "probe build failed"}))
        return 2

    sr = run_capture(["python3", os.path.join(repo, "tests/v111/independent/m10/wp07/scripts/static_surface.py"),
                      kplug, fixture_dir, repo], cwd=repo, timeout=120)
    write_capture_log(os.path.join(raw_dir, "static_surface.log"), sr)
    scases, ssummary = parse_probe_output(sr["stdout"])
    sentry = summarize_entries("M10-WP07-STATIC", scases, ssummary, sr["rc"], sr["timed_out"],
                               sr["start_error"], "raw/static_surface.log",
                               {"binary": "static_surface.py", "coverage": ["exported lvmps_* symbol sets of real .so artifacts; exact 23 kplug artifacts; six independent fixtures"]})
    result["static"] = sentry

    for pid, binary, coverage in PROBES:
        binpath = os.path.join(probes_dir, binary)
        raw_rel = "raw/%s.log" % pid
        if not os.path.isfile(binpath):
            probes_res.append({"id": pid, "binary": binary, "coverage": [coverage], "status": "blocked",
                               "error": "probe binary missing", "cases_total": 0, "passes": 0, "failures": 0,
                               "blocked": 0, "exit_code": None, "timed_out": False, "start_error": True,
                               "summary": None, "counts_consistent": False, "failed_cases": [], "log": raw_rel})
            continue
        rr = run_capture([binpath], cwd=repo, env=env, timeout=180)
        write_capture_log(os.path.join(run_dir, raw_rel), rr)
        cases, summary = parse_probe_output(rr["stdout"])
        entry = summarize_entries(pid, cases, summary, rr["rc"], rr["timed_out"], rr["start_error"],
                                  raw_rel, {"binary": binary, "coverage": [coverage]})
        entry["binary_sha256"] = sha256_file(binpath)
        probes_res.append(entry)
    result["probes"] = probes_res

    entries = ([sentry] if sentry else []) + probes_res
    totals = {"cases": sum(e.get("cases_total", 0) for e in entries),
              "passes": sum(e.get("passes", 0) for e in entries),
              "failures": sum(e.get("failures", 0) for e in entries),
              "blocked": sum(e.get("blocked", 0) for e in entries)}
    result["totals"] = totals
    statuses = [e.get("status") for e in entries]
    if any(s == "fail" for s in statuses):
        result["overall"] = "fail"
    elif any(s != "pass" for s in statuses):
        result["overall"] = "blocked"
    else:
        result["overall"] = "pass"
    finish_evidence(result, run_dir, inputs, freeze, git_head, git_status, started)
    print(json.dumps({"run_id": run_id, "mode": mode, "overall": result["overall"], "totals": totals,
                      "audit": run_dir,
                      "entries": {e["id"]: {"status": e.get("status"), "cases": e.get("cases_total"),
                                                  "pass": e.get("passes"), "fail": e.get("failures"),
                                                  "failed_cases": [c["case"] for c in e.get("failed_cases", [])]}
                                  for e in entries}}, ensure_ascii=False))
    if totals["failures"] > 0 or result["overall"] == "fail":
        return 1
    if result["overall"] != "pass":
        return 2
    return 0


def finish_evidence(result, run_dir, inputs, freeze, git_head, git_status, started):
    result["finished"] = datetime.datetime.now().isoformat()
    os.makedirs(run_dir, exist_ok=True)
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    entries = ([result["static"]] if result.get("static") else []) + result.get("probes", [])
    lines = ["# M10 WP-07 independent run %s" % result.get("run_id"), "",
             "- mode: **%s**; evidence: %s" % (result.get("mode"), result.get("evidence_class")),
             "- overall: **%s**" % result.get("overall"),
             "- started: %s; finished: %s" % (result.get("started"), result.get("finished")),
             "- git HEAD: %s (dirty=%s)" % (result.get("git_head"), result.get("git_dirty")),
             "- build: %s" % json.dumps(result.get("build"), ensure_ascii=False),
             "- freeze: %s" % ("none (precheck)" if freeze is None else json.dumps({k: freeze[k] for k in ("file", "entries", "matched", "mismatches")}, ensure_ascii=False)),
             "- totals: %s" % json.dumps(result.get("totals", {}), ensure_ascii=False),
             "- notes: " + "; ".join(result.get("notes", [])), "",
             "| entry | status | cases | pass | fail | blocked | failed cases |",
             "|---|---|---:|---:|---:|---:|---|"]
    for e in entries:
        lines.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            e.get("id"), e.get("status"), e.get("cases_total", 0), e.get("passes", 0),
            e.get("failures", 0), e.get("blocked", 0),
            ", ".join(c["case"] for c in e.get("failed_cases", []) or [])))
    failures = [c for e in entries for c in e.get("failed_cases", []) or []]
    if failures:
        lines += ["", "## failures", ""]
        for c in failures:
            lines.append("- FAIL `%s`: %s" % (c.get("case"), c.get("detail", "")))
    lines += ["", "## not covered / limits", ""]
    for u in result.get("uncovered", []):
        lines.append("- " + u)
    lines += ["", "Raw build/compile/run logs: `raw/`. Observed artifact SHA-256: `observed-artifacts-sha256.txt` (not a lead freeze manifest)."]
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    envlines = ["# M10 WP-07 independent environment", "",
                "- run_id: %s" % result.get("run_id"),
                "- mode: %s" % result.get("mode"),
                "- host: %s" % platform.platform(),
                "- python: %s" % platform.python_version(),
                "- repo_root: %s" % result.get("repo_root"),
                "- build_root: %s" % result.get("build_root"),
                "- libbuild: %s" % result.get("libbuild"),
                "- git_head: %s" % git_head,
                "- dirty: %s" % bool(git_status.strip()),
                "- cc: %s" % (result.get("environment", {}).get("cc") or [""]),
                "- freeze: %s" % ("none" if freeze is None else json.dumps({k: freeze[k] for k in ("file", "entries", "matched", "mismatches")}, ensure_ascii=False)),
                "", "## oracle / independence", "",
                "- Oracle: P-013 D1, frozen include/lvmps/kernel/initial.h (M10 C6 / D-9), public ops headers, plugin.h loader contract.",
                "- Probes use public ABI only; no implementation tests, no implementation expected tables, no internal headers.",
                "- Hostile fixtures under tests/v111/independent/m10/wp07/fixtures are verification-side only.",
                "", "## commands", "",
                "```",
                "make -s -j8 BUILD=%s LV_MPS_INTERNAL=1 _v111_lib _v111_cic _v111_plugins" % result.get("libbuild"),
                "bash tests/v111/independent/m10/wp07/scripts/build_probes.sh %s %s/v111 %s %s" % (result.get("repo_root"), result.get("libbuild"), os.path.join(result.get("build_root", ""), "probes"), os.path.join(result.get("build_root", ""), "fixtures")),
                "python3 tests/v111/independent/m10/wp07/scripts/static_surface.py %s/v111/kplug %s %s" % (result.get("libbuild"), os.path.join(result.get("build_root", ""), "fixtures"), result.get("repo_root")),
                "probes/wp07_p01_manifest .. wp07_p04_oldwrappers (env LVMPS_V111_KPLUG_DIR, LVMPS_WP07_FIXTURE_DIR)",
                "```", "", "## input SHA-256 (observed, not a lead freeze manifest)", "",
                "| path | present | sha256 |", "|---|---|---|"]
    for it in inputs:
        envlines.append("| %s | %s | `%s` |" % (it["path"], it["present"], it["sha256"]))
    envlines += ["", "## git status --porcelain (truncated to 8000 chars)", "", "```", git_status[:8000], "```", ""]
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(envlines))


if __name__ == "__main__":
    sys.exit(main())