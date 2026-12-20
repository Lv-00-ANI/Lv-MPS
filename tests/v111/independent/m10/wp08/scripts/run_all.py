#!/usr/bin/env python3
"""M10 WP-08 independent verification runner (V lane, task-92).

Real-ABI runs compile the six WP-08 public-ABI probes against a private BUILD
of the source tree (optionally a snapshot passed via --source-root) and write
append-only evidence under audit/verification/v111/M10/wp08/runs/<run-id>/.
Probes use only include/lvmps/** public headers, probe-local files and the
existing independent verification-lane M4 fixture (public headers only).
No implementation test, expected table, tests/negative/expected.json or old
309 result is read or counted.

Backend planning only runs the static surface check and NEVER counts as
acceptance evidence.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP_DIR = os.path.dirname(SCRIPT_DIR)
INDEP_M10 = os.path.dirname(WP_DIR)
INDEP_DIR = os.path.dirname(INDEP_M10)
V111_TESTS = os.path.dirname(INDEP_DIR)
TESTS_DIR = os.path.dirname(V111_TESTS)
ROOT = os.path.dirname(TESTS_DIR)

PROBES = [
    ("M10-WP08-P01", "default verifier real services + reports + stage8/9 positive", "wp08_p01_default_verify.c", 180),
    ("M10-WP08-P02", "default verifier state/negative matrix (TYPE/AUTH/DISPOSAL/MODE/CONSTRAINT)", "wp08_p02_default_negative.c", 240),
    ("M10-WP08-P03", "stage9 all-ready zero partial publish, old version retained, rollback", "wp08_p03_stage9_atomic.c", 180),
    ("M10-WP08-P04", "explicit verifier + lying report normalization + error propagation", "wp08_p04_explicit_verifier.c", 180),
    ("M10-WP08-P05", "explicit verifier configure validation", "wp08_p05_verifier_config.c", 120),
    ("M10-WP08-P06", "old M3-style legacy request compatibility + slot publish", "wp08_p06_m3_compat.c", 120),
]
M4_FIXTURE_SOURCES = ["m4_fixture.c", "m4_helpers.c", "m4_model.c",
                      "m4_user_providers.c", "m4_probe_common.c"]
FORBIDDEN = ["src/v111", "internal/", "tests/v111/unit", "tests/v111/negative",
             "expected.json", "m10_assembly_test", "old 309", "lvmps_binding_store_"]


def sh(cmd, cwd=None, env=None, timeout=300):
    started = datetime.now(timezone.utc)
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True, timeout=timeout)
        return {"cmd": cmd, "rc": p.returncode, "stdout": p.stdout,
                "stderr": p.stderr, "timed_out": False, "start_error": False,
                "elapsed": (datetime.now(timezone.utc) - started).total_seconds()}
    except subprocess.TimeoutExpired as ex:
        return {"cmd": cmd, "rc": None, "stdout": ex.stdout or "",
                "stderr": ex.stderr or "", "timed_out": True,
                "start_error": False,
                "elapsed": (datetime.now(timezone.utc) - started).total_seconds()}
    except Exception as ex:  # start failure is never a successful rejection
        return {"cmd": cmd, "rc": None, "stdout": "", "stderr": str(ex),
                "timed_out": False, "start_error": True, "elapsed": 0.0}


def sha256_file(path):
    try:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


def sha256_text(text):
    return hashlib.sha256(text.encode("utf-8", "replace")).hexdigest()


def verify_freeze(list_path, fresh_v111, frozen_v111):
    """Verify a freeze SHA list (sha256sum -c style) against fresh and frozen builds."""
    entries = []
    try:
        with open(list_path, encoding="utf-8") as f:
            for ln in f:
                s = ln.strip()
                if not s or s.startswith("#"):
                    continue
                parts = s.split()
                if len(parts) < 2:
                    continue
                entries.append({"sha256": parts[0].lower(), "path": parts[1],
                                "basename": os.path.basename(parts[1])})
    except OSError as ex:
        return {"ok": False, "error": "freeze list unreadable: %s" % ex,
                "entry_count": 0, "list_path": list_path}

    def check_build(root):
        out = {"root": root, "matched": 0, "all_match": True,
               "mismatched": [], "missing": []}
        for e in entries:
            base = e["basename"]
            if base in ("liblvmps_v111.a", "libcic.a"):
                p = os.path.join(root, base)
            else:
                p = os.path.join(root, "kplug", base)
            got = sha256_file(p)
            if got is None:
                out["all_match"] = False
                out["missing"].append({"basename": base, "expected": e["sha256"]})
            elif got != e["sha256"]:
                out["all_match"] = False
                out["mismatched"].append({"basename": base, "expected": e["sha256"], "got": got})
            else:
                out["matched"] += 1
        return out

    fresh = check_build(fresh_v111)
    frozen = check_build(frozen_v111) if frozen_v111 else None
    ok = (len(entries) == 25 and fresh["all_match"]
          and (frozen is None or frozen["all_match"]))
    return {"ok": ok, "entry_count": len(entries), "list_path": list_path,
            "list_sha256": sha256_file(list_path),
            "fresh_build": fresh, "frozen_build": frozen}


def write_log(run_dir, name, res):
    p = os.path.join(run_dir, "raw", name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    cmd = res.get("cmd", [])
    cmd_s = " ".join(str(x) for x in cmd) if isinstance(cmd, list) else str(cmd)
    with open(p, "w", encoding="utf-8") as f:
        f.write("# command: " + cmd_s + "\n")
        f.write("# rc=%s timed_out=%s start_error=%s elapsed=%.2fs\n" % (
            res.get("rc"), res.get("timed_out"), res.get("start_error"),
            res.get("elapsed", 0.0)))
        f.write("--- stdout ---\n" + (res.get("stdout") or ""))
        f.write("\n--- stderr ---\n" + (res.get("stderr") or "") + "\n")
    return p


def parse_jsonl(text):
    cases, summary = [], None
    for line in (text or "").splitlines():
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


def probe_entry(pid, name, res, raw, binary_sha):
    cases, summary = parse_jsonl(res.get("stdout"))
    if summary is None:
        summary = {"expected": 0, "checked": 0, "passes": 0, "failures": 0,
                   "blocked": 0, "count_formula_ok": False, "verdict": "error"}
        verdict = "error"
    else:
        verdict = summary.get("verdict", "error")
    entry = {
        "id": pid, "name": name, "backend": "real-abi",
        "verdict": verdict,
        "expected": summary.get("expected", 0),
        "checked": summary.get("checked", 0),
        "passes": summary.get("passes", 0),
        "failures": summary.get("failures", 0),
        "blocked": summary.get("blocked", 0),
        "count_formula_ok": summary.get("count_formula_ok"),
        "exit_code": res.get("rc"),
        "timed_out": bool(res.get("timed_out")),
        "start_error": bool(res.get("start_error")),
        "signal": bool(res.get("rc") is not None and res.get("rc", 0) < 0),
        "duration_ms": int(res.get("elapsed", 0.0) * 1000),
        "raw": raw, "binary_sha256": binary_sha, "cases": cases,
    }
    ok = (verdict == "pass" and entry["expected"] > 0 and entry["checked"] > 0
          and entry["count_formula_ok"] is True and entry["failures"] == 0
          and entry["blocked"] == 0 and entry["exit_code"] == 0
          and not entry["timed_out"] and not entry["start_error"])
    if verdict == "pass" and not ok:
        entry["verdict"] = "fail"
        entry["post_check"] = "invalid pass summary"
    return entry


def static_surface():
    files = []
    for n in sorted(os.listdir(os.path.join(WP_DIR, "probes"))):
        if n.endswith(".c") or n.endswith(".h"):
            files.append(os.path.join(WP_DIR, "probes", n))
    m4 = os.path.join(ROOT, "tests", "v111", "independent", "m4", "probes")
    for n in M4_FIXTURE_SOURCES + ["m4_fixture.h", "m4_helpers.h", "m4_user_providers.h", "m4_probe_common.h"]:
        p = os.path.join(m4, n)
        if os.path.isfile(p):
            files.append(p)
    hits = []
    for p in files:
        try:
            with open(p, encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError as ex:
            hits.append({"file": p, "error": str(ex)})
            continue
        for pat in FORBIDDEN:
            if pat in text:
                hits.append({"file": os.path.relpath(p, ROOT), "pattern": pat})
    # all WP-08 probe source includes must be public or probe-local/M4 fixture
    inc_bad = []
    for p in files:
        if not os.path.abspath(p).startswith(os.path.join(WP_DIR, "probes")):
            continue
        try:
            with open(p, encoding="utf-8", errors="replace") as f:
                for ln in f:
                    s = ln.strip()
                    if s.startswith("#include") and '"' in s:
                        name = s.split('"')[1]
                        if not (os.path.isfile(os.path.join(WP_DIR, "probes", name))
                                or name.startswith("m4_")):
                            inc_bad.append({"file": os.path.relpath(p, ROOT), "include": name})
        except OSError:
            pass
    return {"ok": len(hits) == 0 and len(inc_bad) == 0,
            "files": [os.path.relpath(p, ROOT) for p in files],
            "forbidden_hits": hits, "non_public_local_includes": inc_bad}


def git_info(path):
    r1 = sh(["git", "-c", "safe.directory=*", "-C", path, "rev-parse", "HEAD"], timeout=60)
    r2 = sh(["git", "-c", "safe.directory=*", "-C", path, "status", "--porcelain"], timeout=180)
    commit = r1["stdout"].strip() if r1["rc"] == 0 else None
    status = r2["stdout"] if r2["rc"] == 0 else ""
    return {"commit": commit, "status_rc": r2["rc"],
            "status_timed_out": bool(r2.get("timed_out")),
            "dirty": (bool(status.strip()) if r2["rc"] == 0 else None),
            "status_sha256": sha256_text(status) if r2["rc"] == 0 else None,
            "status_lines": len(status.splitlines()) if r2["rc"] == 0 else None}


def tree_digest(root):
    """Deterministic digest of source inputs used by the build (no build/audit)."""
    h = hashlib.sha256()
    roots = ["include", "src", "external", "tests/v111/independent", "scripts"]
    files = []
    for rel in roots:
        base = os.path.join(root, rel)
        if not os.path.isdir(base):
            continue
        for dp, dns, fns in os.walk(base):
            dns.sort()
            if "__pycache__" in dns:
                dns.remove("__pycache__")
            for fn in sorted(fns):
                p = os.path.join(dp, fn)
                files.append((os.path.relpath(p, root).replace(os.sep, "/"), p))
    for rel in ["Makefile", "PROJECT.md"]:
        p = os.path.join(root, rel)
        if os.path.isfile(p):
            files.append((rel, p))
    files.sort()
    for rel, p in files:
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        d = sha256_file(p)
        h.update((d or "missing").encode("ascii"))
        h.update(b"\n")
    return {"sha256": h.hexdigest(), "file_count": len(files)}


def compile_probe(probe_src, out_bin, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    r = sh(["python3-config", "--embed", "--ldflags"], timeout=20)
    pyflags = r["stdout"].split() if r["rc"] == 0 and r["stdout"] else []
    cmd = ["gcc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(WP_DIR, "probes"),
           "-I" + os.path.join(ROOT, "tests", "v111", "independent", "m4", "probes"),
           probe_src, os.path.join(WP_DIR, "probes", "wp08_common.c"),
           os.path.join(WP_DIR, "probes", "wp08_env.c")]
    m4 = os.path.join(ROOT, "tests", "v111", "independent", "m4", "probes")
    for n in M4_FIXTURE_SOURCES:
        cmd.append(os.path.join(m4, n))
    whole = [lib] + ([libcic] if os.path.isfile(libcic) else [])
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm"] + pyflags + ["-o", out_bin]
    res = sh(cmd, cwd=ROOT, env=env, timeout=300)
    return res, cmd


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="real-abi")
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m10-wp08-build-run")
    ap.add_argument("--source-root", default=ROOT)
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--runs-dir", default=os.path.join(ROOT, "audit", "verification", "v111", "M10", "wp08", "runs"))
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--freeze-list", default=None,
                    help="sha256sum-style freeze list to verify against fresh/frozen builds")
    ap.add_argument("--frozen-build", default=None,
                    help="lead frozen v111 build dir to verify against the freeze list")
    args = ap.parse_args()
    started = datetime.now(timezone.utc)
    run_id = args.run_id or (started.strftime("%Y%m%d-%H%M%SZ") + "-wp08")
    run_dir = os.path.join(args.runs_dir, run_id)
    if os.path.exists(run_dir):
        print("run-id already exists: " + run_dir, file=sys.stderr)
        return 3
    os.makedirs(os.path.join(run_dir, "raw"))
    os.makedirs(args.build_root, exist_ok=True)

    static = static_surface()
    info = {
        "run_id": run_id, "backend": args.backend,
        "started_utc": started.isoformat(),
        "host_platform": platform.platform(),
        "repo_root": ROOT, "source_root": args.source_root,
        "build_root": args.build_root,
        "git": git_info(ROOT),
        "source_git": git_info(args.source_root) if os.path.isdir(os.path.join(args.source_root, ".git")) else None,
        "source_tree": tree_digest(args.source_root),
        "python": sys.version.split()[0],
    }
    uname = sh(["uname", "-a"], timeout=10)
    gccv = sh(["gcc", "--version"], timeout=10)
    info["uname"] = uname["stdout"].strip()
    info["gcc"] = gccv["stdout"].splitlines()[0] if gccv["stdout"] else ""
    info["static_surface"] = static

    result = {"run_id": run_id, "backend": args.backend,
              "started_utc": info["started_utc"], "info": info,
              "probes": [], "compat_notes": {}}

    if args.backend == "planning":
        result["verdict"] = "planning-only (not acceptance evidence)"
        result["static_surface"] = static
        with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2, ensure_ascii=False)
        print("planning-only run written to " + run_dir)
        return 0

    env = dict(os.environ)
    env["TMPDIR"] = "/var/tmp"
    libbuild = os.path.join(args.build_root, "lib")
    lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
    if args.skip_build:
        build_res = {"cmd": ["skip-build"], "rc": 0 if os.path.isfile(lib) else 1,
                     "stdout": "", "stderr": "", "timed_out": False,
                     "start_error": False, "elapsed": 0.0}
        info["build_skipped"] = True
    else:
        info["build_skipped"] = False
        cmd = ["make", "-s", "-j8", "BUILD=" + libbuild, "v111-build",
               "v111-cic", "v111-plugins"]
        build_res = sh(cmd, cwd=args.source_root, env=env, timeout=1200)
        write_log(run_dir, "build-v111.log", build_res)
    info["build_rc"] = build_res["rc"]
    info["lib_sha256"] = sha256_file(lib)
    kplug_dir = os.path.join(libbuild, "v111", "kplug")
    kplug_sha = {}
    if os.path.isdir(kplug_dir):
        for n in sorted(os.listdir(kplug_dir)):
            if n.endswith(".so"):
                kplug_sha[n] = sha256_file(os.path.join(kplug_dir, n))
    info["kplug_sha256"] = kplug_sha
    info["kplug_dir"] = kplug_dir
    env["LVMPS_V111_KPLUG_DIR"] = kplug_dir
    env["LVMPS_M4_PLUGIN_DIR"] = kplug_dir
    env["LVMPS_M3_PLUGIN_DIR"] = kplug_dir

    freeze = None
    if args.freeze_list:
        freeze = verify_freeze(args.freeze_list, os.path.join(libbuild, "v111"),
                               args.frozen_build)
        result["freeze_verification"] = freeze
        info["freeze_verification"] = freeze

    if build_res["rc"] != 0 or not os.path.isfile(lib):
        for pid, name, src, timeout in PROBES:
            result["probes"].append({"id": pid, "name": name, "verdict": "blocked",
                                     "expected": 0, "checked": 0, "passes": 0,
                                     "failures": 0, "blocked": 0, "cases": [],
                                     "detail": "library build failed rc=%s; see raw/build-v111.log" % build_res["rc"]})
        result["verdict"] = "blocked (build failed)"
        write_result(run_dir, result)
        return 2

    bdir = os.path.join(args.build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    for pid, name, src, timeout in PROBES:
        probe_src = os.path.join(WP_DIR, "probes", src)
        out_bin = os.path.join(bdir, pid + "_probe")
        cres, ccmd = compile_probe(probe_src, out_bin, lib, args.build_root, env)
        if cres["rc"] != 0 or not os.path.isfile(out_bin):
            write_log(run_dir, pid + ".compile.log", cres)
            result["probes"].append({"id": pid, "name": name, "verdict": "blocked",
                                     "expected": 0, "checked": 0, "passes": 0,
                                     "failures": 0, "blocked": 0, "cases": [],
                                     "detail": "probe compile failed; see raw/%s.compile.log" % pid})
            continue
        rres = sh([out_bin], cwd=args.source_root, env=env, timeout=timeout)
        write_log(run_dir, pid + ".log", rres)
        entry = probe_entry(pid, name, rres, "raw/" + pid + ".log", sha256_file(out_bin))
        entry["source"] = os.path.relpath(probe_src, ROOT)
        entry["source_sha256"] = sha256_file(probe_src)
        result["probes"].append(entry)

    # Existing unmodified M3 independent assembly probe as compatibility note
    # (not part of the WP-08 verdict; its stale setup lacks the new D-5 parent
    # auth observation and is reported separately).
    m3dir = os.path.join(args.source_root, "tests", "v111", "independent", "m3")
    m3build = os.path.join(args.build_root, "m3probes")
    m3bin = os.path.join(m3build, "m3_p03_assembly")
    if os.path.isdir(m3dir):
        mkm = sh(["make", "-s", "-C", m3dir, "BUILD=" + m3build,
                  "REAL_LIB=" + lib, "CIC_LIB=" + os.path.join(os.path.dirname(lib), "libcic.a"),
                  m3bin], cwd=args.source_root, env=env, timeout=600)
        if mkm["rc"] == 0 and os.path.isfile(m3bin):
            m3r = sh([m3bin], cwd=args.source_root, env=env, timeout=180)
            write_log(run_dir, "M3-INDEPENDENT-P03.log", m3r)
            cases, summ = parse_jsonl(m3r["stdout"])
            result["compat_notes"]["m3_independent_p03_unmodified"] = {
                "source": os.path.relpath(os.path.join(m3dir, "probes", "m3_p03_assembly.c"), ROOT),
                "summary": summ, "failed_cases": [c for c in cases if c.get("status") != "pass"],
                "raw": "raw/M3-INDEPENDENT-P03.log",
                "note": ("Informational: unmodified old M3 independent probe setup does not install the "
                         "new D-5 explicit authorization snapshot for its assembly parent Cell, so stage 3 "
                         "governance observation fails closed (E_NOT_READY/assembly.binding, AUTH missing). "
                         "Old M3-style requests with the parent auth snapshot installed pass in M10-WP08-P06."),
            }
        else:
            result["compat_notes"]["m3_independent_p03_unmodified"] = {
                "build_rc": mkm["rc"], "error": "compile failed", "raw": "raw/M3-INDEPENDENT-P03.log"}
            write_log(run_dir, "M3-INDEPENDENT-P03.log", mkm)

    verdicts = [p["verdict"] for p in result["probes"]]
    if any(v in ("fail", "error") for v in verdicts):
        result["verdict"] = "fail"
    elif any(v == "blocked" for v in verdicts):
        result["verdict"] = "blocked"
    elif not static["ok"]:
        result["verdict"] = "fail (static surface)"
    elif freeze is not None and not freeze.get("ok", False):
        result["verdict"] = "fail (freeze SHA verification)"
    elif all(v == "pass" for v in verdicts) and len(verdicts) == len(PROBES):
        result["verdict"] = "pass (WP-08 preflight/signoff scope only; no MPS item closed here)"
    else:
        result["verdict"] = "fail (missing probes)"
    result["finished_utc"] = datetime.now(timezone.utc).isoformat()
    write_result(run_dir, result)
    write_env(run_dir, info, args)
    print(json.dumps({"run_id": run_id, "verdict": result["verdict"],
                      "probes": [{"id": p["id"], "verdict": p["verdict"],
                                  "passes": p.get("passes"), "failures": p.get("failures"),
                                  "blocked": p.get("blocked")} for p in result["probes"]]}))
    if result["verdict"].startswith("pass"):
        return 0
    if result["verdict"] == "blocked":
        return 2
    return 1


def write_result(run_dir, result):
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2, ensure_ascii=False)
    lines = ["# M10 WP-08 independent run " + result["run_id"], "",
             "- backend: **%s**" % result["backend"],
             "- verdict: **%s**" % result.get("verdict"),
             "- source_root: " + str(result["info"].get("source_root")),
             "- repo git: %s dirty=%s" % (result["info"]["git"].get("commit"), result["info"]["git"].get("dirty")),
             "- lib sha256: " + str(result["info"].get("lib_sha256")),
             "- static surface ok: " + str(result["info"]["static_surface"].get("ok")), "",
             "- freeze verification: " + (str(result.get("freeze_verification", {}).get("ok")) if result.get("freeze_verification") else "not requested"),
             "| probe | verdict | expected/checked | pass/fail/blocked | failed or blocked cases |",
             "|---|---|---|---|---|"]
    for p in result.get("probes", []):
        bad = [c.get("case") for c in p.get("cases", []) if c.get("status") != "pass"]
        lines.append("| %s | %s | %s/%s | %s/%s/%s | %s |" % (
            p["id"], p["verdict"], p.get("expected", 0), p.get("checked", 0),
            p.get("passes", 0), p.get("failures", 0), p.get("blocked", 0),
            "; ".join(bad[:8]) if bad else p.get("detail", "")))
    if result.get("compat_notes"):
        lines += ["", "## compatibility notes (not part of WP-08 verdict)", ""]
        for k, v in result["compat_notes"].items():
            s = v.get("summary") or {}
            lines.append("- %s: verdict=%s passes=%s failures=%s raw=%s" % (
                k, s.get("verdict"), s.get("passes"), s.get("failures"), v.get("raw")))
            if v.get("note"):
                lines.append("  - " + v["note"])
            for c in (v.get("failed_cases") or [])[:4]:
                lines.append("  - failed case %s: %s" % (c.get("case"), str(c.get("detail"))[:240]))
    lines += ["", "Evidence is append-only under this run directory; raw logs and binary/SHA data are in result.json and raw/."]
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def write_env(run_dir, info, args):
    lines = ["# M10 WP-08 environment", "",
             "- run_id: " + info["run_id"],
             "- backend: " + info["backend"],
             "- started_utc: " + info["started_utc"],
             "- host: " + info["host_platform"],
             "- repo_root: " + info["repo_root"],
             "- source_root: " + info["source_root"],
             "- build_root: " + info["build_root"],
             "- git_commit: " + str(info["git"].get("commit")),
             "- worktree_dirty: " + str(info["git"].get("dirty")),
             "- git_status_sha256: " + str(info["git"].get("status_sha256")),
             "- source_tree_sha256: %s files=%s" % (info.get("source_tree", {}).get("sha256"), info.get("source_tree", {}).get("file_count")),
             "- lib_sha256: " + str(info.get("lib_sha256")),
             "- kplug_dir: " + str(info.get("kplug_dir")),
             "- build_skipped: " + str(info.get("build_skipped")),
             "- freeze_list: " + str((info.get("freeze_verification") or {}).get("list_path"))
             + " ok=" + str((info.get("freeze_verification") or {}).get("ok"))
             + " entries=" + str((info.get("freeze_verification") or {}).get("entry_count")),
             "- python: " + info["python"], "",
             "~~~text", info.get("uname", ""), info.get("gcc", ""), "~~~", "",
             "Command:", "", "~~~sh", " ".join(sys.argv), "~~~", "",
             "Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,",
             "v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.",
             "No implementation expected table/test/old evidence is used as oracle."]
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    sys.exit(main())