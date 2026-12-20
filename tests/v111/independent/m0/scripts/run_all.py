#!/usr/bin/env python3
"""M0 independent verification runner and evidence writer (M10.4 refreshed copy).

M10.4: self-contained M0 verification tree under tests/v111/independent/m0/.
Probe logic/oracle is unchanged except for final4 static-tree facts (source
list excludes kplug wrapper sources built as .so; broad-discovery regex does
not misclassify external CIC $(CIC_ROOT)/src/*.c; allowed non-mutating fault
symbol lvmps_fault_action_from_disposition; build-lock completion budgets for
the larger final4 tree). This version also verifies the final6 25-item
freeze-sha manifest (or any supplied manifest, all entries) against the same
fresh private BUILD.

Backends:
  real-abi        build v1.11 in a fresh independent BUILD; run public-contract,
                  static-surface, build-lock, tree-isolation, legacy-exclusion
                  and runner self-test probes. Mechanism probes P01-P05 are
                  reported blocked until the A-lane mechanisms + real adapter
                  exist (model runs are never acceptance evidence).
  model-selftest  build the independent reference model probes and run the
                  normal + mutation-control matrix (probe validity only).

Evidence is written append-only under audit/verification/v111/M0/runs/<run-id>/:
  env.md, result.json, summary.md, raw/<probe>.log
An existing run-id is never overwritten.
"""
import argparse
import json
import os
import platform
import re
import sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
INDEP_DIR = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m0v_common as C  # noqa: E402

M0_DIR = os.path.join(ROOT, "audit", "verification", "v111", "M0")
RUNS_DIR = os.path.join(M0_DIR, "runs")

MECH_PROBES = [
    ("M0-P01", "arena fixed point (bounded/align/rewind/no heap fallback)", "probes/arena_probe.c"),
    ("M0-P02", "handle table (generation/ABA/mode/type/capacity)", "probes/handle_probe.c"),
    ("M0-P03", "gate (deny zero callback, atomic check+reserve, no-lock callback, one-shot ticket)", "probes/gate_probe.c"),
    ("M0-P04", "fault facts (append-only, full fail-closed, no delete)", "probes/fault_probe.c"),
    ("M0-P05", "synthetic kernel plugin load/failure cleanup", "probes/loader_probe.c"),
]


def sh(cmd, cwd=None, env=None, timeout=180):
    return C.run(cmd, cwd=cwd, env=env, timeout=timeout)


def parse_jsonl(text):
    cases = []
    summary = None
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


def probe_from_log(pid, name, backend, log_path, res, expected_sha=None, raw=None):
    cases, summary = parse_jsonl(res.get("stdout", ""))
    if summary is None:
        verdict = "error"
        summary = {"probe": pid, "verdict": "error", "expected": 0, "checked": 0,
                   "passes": 0, "failures": 0, "blocked": 0, "backend": backend}
        cases = []
    entry = {
        "id": pid,
        "name": name,
        "verdict": summary.get("verdict"),
        "backend": summary.get("backend", backend),
        "expected": summary.get("expected", 0),
        "checked": summary.get("checked", 0),
        "passes": summary.get("passes", 0),
        "failures": summary.get("failures", 0),
        "blocked": summary.get("blocked", 0),
        "count_formula_ok": summary.get("count_formula_ok"),
        "exit_code": res.get("rc"),
        "signal": res.get("signal"),
        "timed_out": res.get("timed_out"),
        "start_error": bool(res.get("start_error")),
        "duration_ms": int(res.get("elapsed", 0) * 1000),
        "raw": raw or f"raw/{pid}.log",
        "cases": cases,
    }
    if expected_sha:
        entry["binary_sha256"] = expected_sha
    return entry


def write_log(run_dir, name, res, cmd_str=None):
    p = os.path.join(run_dir, "raw", name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(f"# command: {cmd_str or res.get('cmd', '')}\n")
        f.write(f"# rc={res.get('rc')} signal={res.get('signal')} timed_out={res.get('timed_out')} start_error={res.get('start_error', False)} elapsed={res.get('elapsed', 0):.2f}s\n")
        f.write("--- stdout ---\n")
        f.write(res.get("stdout", "") or "")
        f.write("\n--- stderr ---\n")
        f.write(res.get("stderr", "") or "")
        f.write("\n")
    return p


def env_text(info):
    lines = [
        "# M0 independent verification environment",
        "",
        f"- run_id: {info['run_id']}",
        f"- backend: {info['backend']}",
        f"- started_utc: {info['started_utc']}",
        f"- host: {platform.platform()}",
        f"- repo_root: {ROOT}",
        f"- git_commit: {info['git']['commit']}",
        f"- worktree_dirty: {info['git']['dirty']}",
        f"- tree_hash: {info['git']['tree_hash']}",
        f"- python: {sys.version.split()[0]}",
        f"- build_dir: {info['build_dir']}",
        f"- v111_lib: {info.get('lib_path')}",
        f"- v111_lib_sha256: {info.get('lib_sha256')}",
        "",
        "## toolchain",
        "",
        "~~~text",
        info["uname"],
        info["gcc"],
        info["make"],
        info["git_version"],
        "~~~",
        "",
        "## oracle / independence",
        "",
        "- Oracle: D13 v1.11 (Appendix B/C, 14/16/17-19), P-013 D1-D4/D9, architecture 3.4/18/19,",
        "  T5 G0/G1 and the independent oracles in audit/verification/v111/M0/oracle/.",
        "- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.",
        "- Model-backed P01-P05 runs are probe self-tests/mutation controls only and are never counted as acceptance.",
        "",
        "## commands",
        "",
        "~~~sh",
        info["command"],
        "~~~",
        "",
        "## evidence policy",
        "",
        "- Evidence is append-only; this run directory was created exclusively and will not be overwritten.",
        "- Probe binaries/scripts SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.",
        "",
    ]
    fr = info.get("freeze") or {}
    if fr.get("provided"):
        lines += ["## freeze-sha (all manifest entries; final6 = 25)", "",
                  f"- manifest: {fr.get('file')}",
                  f"- checked={fr.get('checked')} expected_entries={fr.get('expected_entries')} all_match={fr.get('all_match')} mismatches={len(fr.get('mismatches', []))}"]
        for e in fr.get("entries", []):
            lines.append(f"- {'MATCH' if e.get('match') else 'MISMATCH'} {e.get('got')} {e.get('path')}")
        for m in fr.get("mismatches", []):
            lines.append(f"- MISMATCH {m.get('path')} want={m.get('want')} got={m.get('got')}")
        lines.append("")
    return "\n".join(lines)


def add_synthetic_blocked(run_dir, probes, pid, name, detail, backend):
    rec = {"probe": pid, "case": "blocked_pending_mechanism_adapter", "status": "blocked",
           "expected": 1, "checked": 0, "detail": detail}
    summary = {"probe": pid, "summary": True, "backend": backend, "expected": 1, "checked": 0,
               "passes": 0, "failures": 0, "blocked": 1, "verdict": "blocked"}
    text = json.dumps(rec, ensure_ascii=False) + "\n" + json.dumps(summary, ensure_ascii=False) + "\n"
    raw = f"raw/{pid}.log"
    with open(os.path.join(run_dir, raw), "w", encoding="utf-8") as f:
        f.write("# synthetic blocked record: mechanism implementation / real adapter pending\n" + text)
    probes.append({"id": pid, "name": name, "verdict": "blocked", "backend": backend,
                   "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
                   "exit_code": None, "signal": None, "timed_out": False, "start_error": False,
                   "duration_ms": 0, "raw": raw,
                   "cases": [{"probe": pid, "case": "blocked_pending_mechanism_adapter", "status": "blocked",
                              "expected": 1, "checked": 0, "detail": detail}]})


def ec_status(probes, backend="real-abi"):
    by = {p["id"]: p for p in probes}

    def combine(ids):
        vals = [by[i]["verdict"] for i in ids if i in by]
        if not vals:
            return "未执行"
        if any(v in ("fail", "error") for v in vals):
            return "失败"
        if any(v == "blocked" for v in vals):
            return "阻断"
        return "通过"

    if backend == "model-selftest":
        # Model runs validate probe logic/mutations only; they NEVER close an
        # implementation acceptance unit.
        p09 = by.get("M0-P09", {}).get("verdict")
        return {
            "EC1 固定点": "未执行（仅模型自检，非验收）",
            "EC2 调用门": "未执行（仅模型自检，非验收）",
            "EC3 故障事实": "未执行（仅模型自检，非验收）",
            "EC4 构建锁与树隔离": "未执行",
            "EC5 合成内核插件装载": "未执行（仅模型自检，非验收）",
            "EC6 旧 309 不计": "未执行（构建/证据探针未运行）",
            "EC7 诊断/证据自检": "通过" if p09 == "pass" else ("失败" if p09 == "fail" else "未执行"),
        }

    # Direct public-ABI probes P12-P15 are the primary real evidence for the
    # mechanism exit criteria; adapter-backed P01-P04 are the port cross-check
    # (P05 adapter is model-only and blocked; direct P15 covers the real loader).
    return {
        "EC1 固定点": combine(["M0-P12"]),
        "EC2 调用门": combine(["M0-P14"]),
        "EC3 故障事实": combine(["M0-P13", "M0-P14"]),
        "EC4 构建锁与树隔离": combine(["M0-P06", "M0-P07", "M0-P08"]),
        "EC5 合成内核插件装载": combine(["M0-P15", "M0-P16", "M0-P10"]),
        "EC6 旧 309 不计": combine(["M0-P08", "M0-P09"]),
        "EC7 诊断/证据自检": combine(["M0-P09"]),
    }


def summary_text(probes, ec, version, extra):
    lines = [
        f"# M0 independent verification summary - {version['run_id']}",
        "",
        f"- backend: **{version['backend']}**",
        f"- git: {version['git']['commit']} dirty={version['git']['dirty']} tree={version['git']['tree_hash']}",
        f"- v111 lib sha256: {version.get('lib_sha256')}",
        "",
        "## probes",
        "",
        "| probe | verdict | expected/checked | pass/fail/blocked | notes |",
        "|---|---|---|---|---|",
    ]
    for p in probes:
        note = ""
        bad = [c for c in p.get("cases", []) if c.get("status") in ("fail", "error", "blocked")]
        if bad:
            note = "; ".join(str(c.get("case")) for c in bad[:4])
        lines.append(f"| {p['id']} | {p['verdict']} | {p['expected']}/{p['checked']} | {p['passes']}/{p['failures']}/{p['blocked']} | {note} |")
    lines += ["", "## M0 exit criteria", "", "| unit | status |", "|---|---|"]
    for k, v in ec.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## verdict", ""]
    if version["backend"] == "model-selftest":
        lines = lines[:-1] + ["- **M0: 未执行/未完成**。本次为模型自检与变异对照（证明探针逻辑有效），**不是** v1.11 机制内核验收证据。"]
    elif any(v == "失败" for v in ec.values()):
        lines.append("- **M0: 失败**（存在探针失败；见 raw 日志）。")
    elif any(v in ("阻断", "未执行") for v in ec.values()):
        lines.append("- **M0: 未完成（阻断/未执行）**。真实机制探针仍待 A lane 实现和公共 ABI 适配；不得宣称 M0 通过。")
    else:
        lines.append("- **M0: 全部验收单元通过**（仍需 lead 复跑与用户审批；不自动等于 MPS 整项通过）。")
    if version.get("freeze", {}).get("provided"):
        fr = version["freeze"]
        lines += ["", "## freeze-sha", "",
                  f"- manifest: {fr.get('file')}",
                  f"- checked={fr.get('checked')} expected_entries={fr.get('expected_entries')} all_match={fr.get('all_match')} mismatches={len(fr.get('mismatches', []))}"]
    if extra.get("uncovered"):
        lines += ["", "## uncovered", ""] + [f"- {u}" for u in extra["uncovered"]]
    return "\n".join(lines) + "\n"


def run_real(args, run_dir, info):
    build_root = os.path.join(args.build_root, "real")
    os.makedirs(build_root, exist_ok=True)
    vbuild = os.path.join(build_root, "build")
    pb = os.path.join(build_root, "probes")
    probes = []

    r = sh(["make", "-s", "-j8", "-C", ROOT, f"BUILD={vbuild}", "v111-build", "v111-cic", "v111-plugins"], cwd=ROOT, env={"LOCK_SECS": "180"}, timeout=900)
    write_log(run_dir, "build-v111.log", r, f"make -s -j8 -C {ROOT} BUILD={vbuild} v111-build v111-cic v111-plugins")
    lib = os.path.join(vbuild, "v111", "liblvmps_v111.a")
    info["lib_path"] = lib
    info["lib_sha256"] = C.sha256_file(lib)
    info["build_built"] = r["rc"] == 0 and os.path.exists(lib)
    info["freeze"] = check_freeze(getattr(args, "freeze_sha", None), vbuild)

    if info["build_built"]:
        c = sh(["make", "-s", "-C", INDEP_DIR, "contract", f"V111_LIB={lib}", f"BUILD={pb}"], cwd=ROOT, timeout=180)
        write_log(run_dir, "M0-P11.log", c, f"make -C tests/v111/independent contract V111_LIB={lib} BUILD={pb}")
        cprobe = os.path.join(pb, "real-contract", "contract_probe")
        probes.append(probe_from_log("M0-P11", "public contract helpers (real ABI, M0.1)", "real-abi-contract",
                                     "raw/M0-P11.log", c, C.sha256_file(cprobe)))
    else:
        add_synthetic_blocked(run_dir, probes, "M0-P11", "public contract helpers (real ABI, M0.1)",
                              f"v111-build failed (rc={r['rc']}); see raw/build-v111.log", "real-abi")

    external = [
        ("M0-P06", "build lock (all entries/owner-PID/custom BUILD/stale)",
         ["python3", os.path.join(SCRIPT_DIR, "build_lock_probe.py"), "--repo-root", ROOT,
          "--config", os.path.join(INDEP_DIR, "config", "entrypoints.conf"),
          "--build-root", os.path.join(build_root, "locktmp"), "--backend", "external-process"], 5400),
        ("M0-P07", "old-tree isolation / v111 not mixed with legacy",
         ["python3", os.path.join(SCRIPT_DIR, "tree_isolation_probe.py"), "--repo-root", ROOT,
          "--build-root", os.path.join(build_root, "treetmp"), "--backend", "external-process"], 300),
        ("M0-P10", "public surface / fixed points / fault immutability (static)",
         ["python3", os.path.join(SCRIPT_DIR, "static_surface_probe.py"), "--repo-root", ROOT,
          "--build-root", os.path.join(build_root, "statictmp"), "--backend", "external-process",
          "--lib", lib], 300),
        ("M0-P08", "legacy 309 exclusion / evidence accounting",
         ["python3", os.path.join(SCRIPT_DIR, "legacy_exclusion_probe.py"), "--repo-root", ROOT,
          "--backend", "external-process"], 60),
        ("M0-P09", "runner/diagnostic honesty self-test",
         ["python3", os.path.join(SCRIPT_DIR, "runner_selftest.py"), "--backend", "external-process"], 60),
    ]
    for pid, name, cmd, tmo in external:
        env = {"USER": "m0v-probe-owner", "LOCK_SECS": "180"}
        res = sh(cmd, cwd=ROOT, env=env, timeout=tmo)
        write_log(run_dir, f"{pid}.log", res, " ".join(cmd))
        probes.append(probe_from_log(pid, name, "external-process", f"raw/{pid}.log", res,
                                     C.sha256_file(cmd[1]) if len(cmd) > 1 else None))

    # --- direct public-ABI probes P12-P15 (primary real evidence) ---------
    # Build fixtures through the public negative suite target (setup only; its
    # test verdict is NOT used as an oracle here).
    setup = sh(["make", "-C", ROOT, f"BUILD={vbuild}", "v111-negative"], cwd=ROOT,
               env={"LOCK_SECS": "180"}, timeout=300)
    write_log(run_dir, "setup-fixtures.log", setup, f"make -C {ROOT} BUILD={vbuild} v111-negative")
    fixdir = os.path.join(vbuild, "v111", "tests", "fixtures")
    direct = [
        ("M0-P12", "real adaptive fixed points: arena + handle/identity table",
         "probes/real_fp_probe.c", 120),
        ("M0-P13", "real fault-fact log (append-only, reserved slots, full fail-closed)",
         "probes/real_fault_probe.c", 120),
        ("M0-P14", "real gate (admit/invoke/finish, hooks, versions, no-lock callback, fault full)",
         "probes/real_gate_probe.c", 180),
        ("M0-P15", "real kernel plugin loader (fixtures, FAILED cleanup, unload, capacity)",
         "probes/real_loader_probe.c", 120),
        ("M0-P16", "real Stage-0 boot A0 (trusted commit, dev/release profile, initial load/cleanup, commit/abort)",
         "probes/real_boot_probe.c", 120),
    ]
    inc_public = "-I" + os.path.join(ROOT, "include")
    inc_port = "-I" + os.path.join(INDEP_DIR, "port")
    inc_probes = "-I" + os.path.join(INDEP_DIR, "probes")
    for pid, name, src, tmo in direct:
        binp = os.path.join(build_root, f"{pid}_probe")
        ccmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
                inc_public, inc_port, inc_probes,
                os.path.join(INDEP_DIR, src),
                os.path.join(INDEP_DIR, "probes", "probe_common.c"),
                os.path.join(INDEP_DIR, "port", "contract_backend.c"),
                lib, "-pthread", "-ldl", "-lm", "-o", binp]
        ccr = sh(ccmd, cwd=ROOT, timeout=120)
        if ccr["rc"] != 0 or not os.path.exists(binp):
            write_log(run_dir, f"{pid}.compile.log", ccr, " ".join(ccmd))
            add_synthetic_blocked(run_dir, probes, pid, name,
                                  f"compile failed rc={ccr['rc']}; see raw/{pid}.compile.log", "real-abi")
            continue
        rr = sh([binp], cwd=ROOT, env={"LVMPS_V111_FIXTURE_DIR": fixdir}, timeout=tmo)
        write_log(run_dir, f"{pid}.log", rr,
                  f"LVMPS_V111_FIXTURE_DIR={fixdir} {binp}")
        probes.append(probe_from_log(pid, name, "real-abi", f"raw/{pid}.log", rr, C.sha256_file(binp)))

    # --- adapter-backed abstract probes P01-P05 (port cross-check) --------
    make_real = sh(["make", "-s", "-C", INDEP_DIR, "real", f"REAL_LIB={lib}",
                    f"BUILD={pb}"], cwd=ROOT, timeout=180)
    write_log(run_dir, "build-real-adapters.log", make_real,
              f"make -C tests/v111/independent real REAL_LIB={lib} BUILD={pb}")
    adir = os.path.join(pb, "probes")
    for pid, name, src in MECH_PROBES:
        b = os.path.join(adir, os.path.basename(src).replace(".c", ""))
        if make_real["rc"] == 0 and os.path.exists(b):
            rr = sh([b], cwd=ROOT, env={"LVMPS_V111_FIXTURE_DIR": fixdir}, timeout=120)
            write_log(run_dir, f"{pid}.log", rr, f"LVMPS_V111_FIXTURE_DIR={fixdir} {b}")
            probes.append(probe_from_log(pid, name + " [real-adapter port cross-check]",
                                         "real-abi", f"raw/{pid}.log", rr, C.sha256_file(b)))
        else:
            add_synthetic_blocked(run_dir, probes, pid, name + " [real-adapter port cross-check]",
                                  f"adapter build unavailable rc={make_real['rc']}; see raw/build-real-adapters.log",
                                  "real-abi")

    probes.sort(key=lambda p: p["id"])
    return probes


def run_model(args, run_dir, info):
    pb = os.path.join(args.build_root, "probes")
    probes = []
    m = sh(["make", "-s", "-C", INDEP_DIR, "model", f"BUILD={pb}"], cwd=ROOT, timeout=180)
    write_log(run_dir, "build-model-probes.log", m, f"make -C tests/v111/independent model BUILD={pb}")
    c = sh(["bash", os.path.join(SCRIPT_DIR, "check_model.sh"), pb], cwd=ROOT, timeout=240)
    write_log(run_dir, "model-selfcheck.log", c, f"bash tests/v111/independent/scripts/check_model.sh {pb}")
    grouped = {}
    for line in (c["stdout"] or "").splitlines():
        mm = re.match(r"(PASS|FAIL)\s+probe=(\w+)\s+mutation=(\S+)\s+rc=(-?\d+)\s+verdict=(\S*)", line)
        if not mm:
            continue
        status, probe, mut, rc, verdict = mm.groups()
        pid_map = {"arena": "M0-P01", "handle": "M0-P02", "gate": "M0-P03",
                   "fault": "M0-P04", "loader": "M0-P05"}
        pid = pid_map.get(probe, f"M0-{probe}")
        grouped.setdefault(pid, []).append({
            "probe": pid, "case": f"selfcheck_{mut}", "status": "pass" if status == "PASS" else "fail",
            "expected": 1, "checked": 1,
            "detail": f"mutation={mut} rc={rc} verdict={verdict}",
        })
    names = {p[0]: p[1] for p in MECH_PROBES}
    for pid in sorted(grouped):
        cs = grouped[pid]
        fails = sum(1 for x in cs if x["status"] == "fail")
        passes = len(cs) - fails
        verdict = "pass" if fails == 0 and len(cs) > 0 else "fail"
        probes.append({
            "id": pid, "name": names.get(pid, pid) + " [model self-test + mutation controls]",
            "verdict": verdict, "backend": "model-selftest",
            "expected": len(cs), "checked": len(cs), "passes": passes, "failures": fails,
            "blocked": 0, "count_formula_ok": True, "exit_code": 0 if verdict == "pass" else 1,
            "signal": None, "timed_out": False, "start_error": False, "duration_ms": 0,
            "raw": "raw/model-selfcheck.log", "cases": cs,
        })
    r = sh(["python3", os.path.join(SCRIPT_DIR, "runner_selftest.py"), "--backend", "model-selftest"], cwd=ROOT, timeout=60)
    write_log(run_dir, "M0-P09.log", r, "python3 tests/v111/independent/scripts/runner_selftest.py --backend model-selftest")
    probes.append(probe_from_log("M0-P09", "runner/diagnostic honesty self-test", "model-selftest",
                                 "raw/M0-P09.log", r, C.sha256_file(os.path.join(SCRIPT_DIR, "runner_selftest.py"))))
    probes.sort(key=lambda p: p["id"])
    return probes


def check_freeze(manifest_path, vbuild):
    """Compare every freeze-manifest artifact against the fresh BUILD.

    Manifest paths may be private-BUILD-relative (final4 lib/v111/...) or
    absolute under a lead BUILD (final6 /var/tmp/.../v111/...); M0's fresh
    v111 build lives at <build-root>/real/build/v111, so the path suffix after
    "/v111/" is always resolved under that fresh v111 build directory.
    """
    freeze = {"provided": False, "file": manifest_path, "checked": 0,
              "expected_entries": None, "all_match": None, "entries": [],
              "mismatches": []}
    if not manifest_path:
        return freeze
    freeze["provided"] = True
    freeze["all_match"] = True
    try:
        with open(manifest_path, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                parts = line.split()
                if len(parts) < 2:
                    continue
                want, relp = parts[0].lower(), parts[1]
                tail = relp.split("/v111/", 1)[1] if "/v111/" in relp else relp
                path = os.path.join(vbuild, "v111", tail)
                got = C.sha256_file(path)
                match = got == want
                freeze["entries"].append({"path": relp, "want": want, "got": got, "match": match})
                freeze["checked"] += 1
                if not match:
                    freeze["all_match"] = False
                    freeze["mismatches"].append({"path": relp, "want": want, "got": got})
    except OSError as e:
        freeze["all_match"] = False
        freeze["mismatches"].append({"path": manifest_path, "error": str(e)})
    # final6: manifest has 25 entries (2 libs + 23 kplug); verify every entry.
    freeze["expected_entries"] = freeze["checked"]
    if freeze["checked"] == 0:
        freeze["all_match"] = False
        freeze["mismatches"].append({"error": "manifest has no entries"})
    return freeze


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "model-selftest"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m0v")
    ap.add_argument("--runs-dir", default=RUNS_DIR)
    ap.add_argument("--freeze-sha", default=None, help="freeze manifest: <sha256>  <path containing /v111/>; all entries verified")
    args = ap.parse_args()
    started = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    os.makedirs(args.build_root, exist_ok=True)
    gi = C.git_info(ROOT)
    seq = 1
    if args.run_id:
        run_id = args.run_id
    else:
        date = datetime.now().strftime("%Y%m%d")
        dirty = f"-dirty-{gi['tree_hash'][:8]}" if gi["dirty"] else ""
        while True:
            run_id = f"{date}-{gi['commit'][:12]}{dirty}-{args.backend}-{seq:02d}"
            if not os.path.exists(os.path.join(args.runs_dir, run_id)):
                break
            seq += 1
    try:
        run_dir = C.ensure_new_run_dir(args.runs_dir, run_id)
    except FileExistsError:
        print(f"ERROR: run-id {run_id} already exists under {args.runs_dir}; evidence is append-only, use a new run-id.", file=sys.stderr)
        return 3
    gccv = sh(["gcc", "--version"], timeout=10)
    makev = sh(["make", "--version"], timeout=10)
    info = {
        "run_id": run_id, "backend": args.backend, "started_utc": started,
        "git": gi, "build_dir": os.path.join(args.build_root, args.backend),
        "command": "python3 tests/v111/independent/scripts/run_all.py " + " ".join(sys.argv[1:]),
        "uname": " ".join(os.uname()),
        "gcc": (gccv["stdout"] or "").splitlines()[0] if gccv["stdout"] else "",
        "make": (makev["stdout"] or "").splitlines()[0] if makev["stdout"] else "",
        "git_version": (sh(["git", "--version"], timeout=10)["stdout"] or "").strip(),
    }
    if args.backend == "real-abi":
        probes = run_real(args, run_dir, info)
    else:
        probes = run_model(args, run_dir, info)
    ec = ec_status(probes, args.backend)
    uncovered = [
        "Stage-0 A1-A3 candidate checks, old-generation retention/rollback/roll-forward, and meta-process rebuild are M6c (not M0); P16 verifies the M0 A0 boot attempt only (select/verify/load_initial/commit/abort, trusted commit, dev/release profile consistency, no signature verification).",
        "physical power-loss durability (fault log is M0 in-memory; durable reporting is M6a), multi-process Stage-0 supervision, git supply primitive/write path and full kernel-plugin ABI matrix are outside this M0 probe scope.",
        "MPS-16/17/29/30/35/44/50/51/52 only receive M0-level pre-verification here; none is a full pass.",
        "model-selftest runs are probe logic/mutation controls only and never count as implementation evidence.",
        "Adapter-backed P05 is a model-only abstract-port probe and is reported blocked; real loader evidence is the direct public-ABI probe M0-P15.",
        "The abstract-port gate adapter invokes the target callback directly after admit (it does not exercise lvmps_gate_invoke's callback path); M0-P14 direct probe exercises the real invoke path, hooks, version revalidation and finish semantics.",
    ]
    version = {"run_id": run_id, "backend": args.backend, "git": gi,
               "lib_sha256": info.get("lib_sha256"),
               "freeze": info.get("freeze"),
               "started_utc": started,
               "finished_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")}
    result = {
        "run_id": run_id, "backend": args.backend, "target": {
            "commit": gi["commit"], "dirty": gi["dirty"], "tree_hash": gi["tree_hash"],
            "lib_sha256": info.get("lib_sha256"), "build_dir": info["build_dir"],
        },
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": ec,
        "freeze": info.get("freeze"),
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M0 evidence and counts.",
        "uncovered": uncovered,
        "started_utc": started,
        "finished_utc": version["finished_utc"],
    }
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write(env_text(info))
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write(summary_text(probes, ec, version, {"uncovered": uncovered}))
    print(f"run_dir: {run_dir}")
    for p in probes:
        print(f"  {p['id']}: {p['verdict']} ({p['passes']}/{p['failures']}/{p['blocked']}) {p['name']}")
    print("exit criteria:", "; ".join(f"{k}={v}" for k, v in ec.items()))
    if any(p["verdict"] in ("fail", "error") for p in probes):
        return 1
    fr = info.get("freeze") or {}
    if fr.get("provided") and fr.get("all_match") is not True:
        print("ERROR: freeze-sha mismatch; see result.json freeze section", file=sys.stderr)
        return 1
    if any(p["verdict"] == "blocked" for p in probes):
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())