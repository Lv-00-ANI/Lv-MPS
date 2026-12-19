#!/usr/bin/env python3
"""M3 independent verification runner and evidence writer (task-41).

Backends:
  real-abi   build the real v111 library + M3 kernel plugins in a private
             BUILD, compile the M3 probes against public headers only, run
             them, write append-only evidence under
             audit/verification/v111/M3/runs/<run-id>/.
  planning   harness self-check only (M3-P09/P10): validates the independent
             runner, static surface and scope honesty while the M3
             implementation is still landing. NEVER counts as acceptance.

A probe source that is not on disk yet is recorded BLOCKED, never passed.
Compile failures, timeouts, signals and start failures are never counted as
successful rejections.
"""
import argparse
import json
import os
import platform
import sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M3_INDEP = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(M3_INDEP)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m3v_common as C  # noqa: E402

M3_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M3")
RUNS_DIR = os.path.join(M3_AUDIT, "runs")

EU_MAP = {
    "EU1 协议定义/内容身份/兼容性/模块组谓词": ["M3-P01", "M3-P09"],
    "EU2 实例/系统/域表/元协议治理": ["M3-P02", "M3-P09"],
    "EU3 装配九阶段/四段来源/逆序撤回": ["M3-P03", "M3-P09"],
    "EU4 槽位五态/lease/稳定代理/身份敏感": ["M3-P04", "M3-P09"],
    "EU5 交接全程/fence/commit 重验/普通 vs 受控": ["M3-P05", "M3-P09"],
    "EU6 生命周期 stop/drain/END/移交/服务权分离": ["M3-P06", "M3-P09"],
    "EU7 retire tombstone/引用拒绝/base 不退休/不复活": ["M3-P07", "M3-P09"],
    "EU8 MPS-21 单元/原子/层号/可达集/环/层号不作优先级": ["M3-P08", "M3-P09"],
    "EU9 静态面/独立性/无假通过/运行器自检": ["M3-P09", "M3-P10"],
}

MPS_SLICE = {
    "MPS-01 任务与固化插件共享契约": ["M3-P06", "M3-P09"],
    "MPS-04 协议先于实现，配置可追溯": ["M3-P01", "M3-P02", "M3-P03", "M3-P09"],
    "MPS-10 依赖视图在退出期间可追溯": ["M3-P04", "M3-P05", "M3-P06", "M3-P07", "M3-P09"],
    "MPS-11 交接只有一个有效准入代": ["M3-P04", "M3-P05", "M3-P09"],
    "MPS-21 原子性与引用深度分别计算": ["M3-P08", "M3-P09"],
    "MPS-25 协议实例可独立组合和替换": ["M3-P01", "M3-P02", "M3-P04", "M3-P05", "M3-P09"],
    "MPS-26 协议系统与模块组职责分离": ["M3-P01", "M3-P02", "M3-P04", "M3-P09"],
    "MPS-27 元协议作用于协议本身": ["M3-P02", "M3-P09"],
    "MPS-30 除固定点外内核由 C 插件组成": ["M3-P03", "M3-P09"],
    "MPS-45 统一生命周期与内核/半内核角色": ["M3-P06", "M3-P07", "M3-P09"],
    "MPS-47 交接中的类型/检查/授权兼容": ["M3-P05", "M3-P07", "M3-P09"],
}

UNCOVERED = [
    "M3 切片只补充 MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 证据；不关闭任何 MPS 整项或 G 门。",
    "Crash/durability/recovery orchestration, persistent tombstones/retirement records and structure-layer recovery (M6b/M6c) are not covered; M3 retire evidence is in-memory tombstone semantics within the public retire extension.",
    "Dependency-view D/R/V, incremental refresh and service-resolution strategies (M5); user authorization plugins/multi-source/unrestricted modes (M4); Python bridge (M7); cross-process/isolation/real race stress/performance/TSan (M8) are not covered.",
    "install_meta A0-A3 actual validation/evidence is M6c; M3 records checks bits and verifies old/current control rules, candidate non-self-validation and audit.",
    "TRIAL_ONLY is verified only as a slot binding flag exposed at fence and cleared at commit; enforcement on external effects belongs to M6a/callers and is not claimed here.",
    "Handover revalidation is verified fail-closed against the configured public revalidate hook; the real type/checker/auth binding semantics behind that hook belong to M2/M4.",
    "M3 service wiring was verified through the public kernel-plugin loader and public configure/instance binding as documented; cross-service assembly stage 8/9 effects are asserted only when the implementation wiring is observable (otherwise recorded BLOCKED, never passed).",
    "Concurrency is limited to single-process deterministic ordering/interleaving checks; no stress/race/thread-sanitizer coverage.",
    "Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M3 evidence and counts.",
    "Internal recursion termination is not proven by unit structure analysis (limitations flags asserted); face behavior (root not inlining domain rules, faces not replicating selection) is observed structurally/behaviorally only as far as public records expose it.",
    "Power-loss durability, real release/signing, GPU/Lean and untrusted isolation deployment are external/future (U1-U10).",
]


def sh(cmd, cwd=None, env=None, timeout=180):
    return C.run(cmd, cwd=cwd, env=env, timeout=timeout)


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


def load_registry():
    rows = []
    path = os.path.join(M3_INDEP, "config", "probes.conf")
    with open(path, encoding="utf-8") as f:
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


def probe_entry(pid, name, backend, raw, res, binary_sha=None):
    cases, summary = parse_jsonl(res.get("stdout", ""))
    if summary is None:
        summary = {"probe": pid, "verdict": "error", "expected": 0, "checked": 0,
                   "passes": 0, "failures": 0, "blocked": 0}
        cases = []
    entry = {
        "id": pid, "name": name, "verdict": summary.get("verdict"),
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
        "raw": raw,
        "cases": cases,
    }
    if binary_sha:
        entry["binary_sha256"] = binary_sha
    if entry["verdict"] == "pass":
        if (entry["expected"] <= 0 or entry["checked"] <= 0
                or entry["count_formula_ok"] is not True
                or entry["failures"] != 0 or entry["blocked"] != 0
                or entry["timed_out"] or entry["signal"] is not None
                or entry["start_error"] or entry["exit_code"] != 0):
            entry["verdict"] = "fail"
            entry.setdefault("post_check", "invalid pass summary")
    return entry


def synthetic_blocked(pid, name, detail, backend):
    rec = {"probe": pid, "case": "blocked_pending_implementation", "status": "blocked",
           "expected": 1, "checked": 0, "detail": detail}
    return {"id": pid, "name": name, "verdict": "blocked", "backend": backend,
            "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
            "count_formula_ok": True, "exit_code": None, "signal": None,
            "timed_out": False, "start_error": False, "duration_ms": 0,
            "raw": None, "cases": [rec]}


def run_python_probe(row, run_dir, info, backend="real-abi"):
    src = os.path.join(M3_INDEP, row["source"])
    r = sh(["python3", src, "--backend", backend], cwd=ROOT, timeout=row["timeout"])
    raw = f"raw/{row['id']}.log"
    write_log(run_dir, f"{row['id']}.log", r, f"python3 {os.path.relpath(src, ROOT)}")
    return probe_entry(row["id"], row["name"], backend, raw, r, C.sha256_file(src))


def build_library(args, run_dir, env):
    libbuild = os.path.join(args.build_root, "lib")
    cmd = ["make", "-s", "-j8", f"BUILD={libbuild}", "v111-build", "v111-cic", "v111-plugins"]
    r = sh(cmd, cwd=ROOT, env=env, timeout=900)
    write_log(run_dir, "build-v111.log", r, " ".join(cmd))
    kplug_dir = os.path.join(libbuild, "v111", "kplug")
    if r["rc"] != 0 or not os.path.isdir(kplug_dir):
        cmd2 = ["make", "-s", "-j8", f"BUILD={libbuild}", "v111-build", "v111-cic"]
        r2 = sh(cmd2, cwd=ROOT, env=env, timeout=600)
        write_log(run_dir, "build-v111-lib-only.log", r2, " ".join(cmd2))
        if r2["rc"] == 0:
            r = r2
    lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
    return r, lib, libbuild


def build_user_fixtures(args, run_dir, env):
    fdir = os.path.join(args.build_root, "user_fixtures")
    script = os.path.join(SCRIPT_DIR, "build_fixtures.sh")
    cmd = ["bash", script, fdir]
    r = sh(cmd, cwd=ROOT, env=env, timeout=180)
    write_log(run_dir, "build-user-fixtures.log", r, " ".join(cmd))
    return r, fdir


def py_embed_ldflags():
    r = sh(["python3-config", "--embed", "--ldflags"], timeout=10)
    if r["rc"] != 0:
        return []
    return (r["stdout"] or "").split()


def compile_c_probe(row, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    src = os.path.join(M3_INDEP, row["source"])
    bdir = os.path.join(build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    binp = os.path.join(bdir, row["id"] + "_probe")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(M3_INDEP, "probes"),
           src]
    for extra in ("m3_fixture.c", "m3_helpers.c", "m3_model.c", "m3_probe_common.c",
                  "m3_build.c", "m3_services.c", "m3_proto_model.c", "m3_unit_model.c"):
        ep = os.path.join(M3_INDEP, "probes", extra)
        if os.path.isfile(ep):
            cmd.append(ep)
    whole = [lib]
    if os.path.isfile(libcic):
        whole.append(libcic)
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm"] + py_embed_ldflags() + ["-o", binp]
    r = sh(cmd, cwd=ROOT, env=env, timeout=120)
    return r, binp, cmd


def run_real(args, run_dir, info):
    rows = load_registry()
    probes = []
    env = {"TMPDIR": "/var/tmp"}
    build_r, lib, libbuild = build_library(args, run_dir, env)
    info["lib_path"] = lib
    info["lib_sha256"] = C.sha256_file(lib) if os.path.isfile(lib) else None
    info["build_rc"] = build_r["rc"]
    kplug_dir = os.path.join(libbuild, "v111", "kplug")
    fix_r, fix_dir = build_user_fixtures(args, run_dir, env)
    info["kplug_dir"] = kplug_dir
    info["kplug_present"] = os.path.isdir(kplug_dir)
    info["user_fixtures_dir"] = fix_dir
    info["fixtures_build_rc"] = fix_r["rc"]
    kplugs = {}
    for nm in ("kplug_protocol_system.so", "kplug_slots_handover.so", "kplug_lifecycle.so",
               "kplug_meta_loader.so", "kplug_type_system.so"):
        kp = os.path.join(kplug_dir, nm)
        kplugs[nm] = C.sha256_file(kp) if os.path.isfile(kp) else None
    info["kplug_sha256"] = kplugs
    env = {"TMPDIR": "/var/tmp",
           "LVMPS_V111_KPLUG_DIR": kplug_dir,
           "LVMPS_M3_PLUGIN_DIR": kplug_dir,
           "LVMPS_M3_USER_FIXTURE_DIR": fix_dir}

    for row in rows:
        src = os.path.join(M3_INDEP, row["source"])
        if not os.path.isfile(src):
            probes.append(synthetic_blocked(row["id"], row["name"],
                "probe source not on disk yet (pending implementation)", "real-abi"))
            continue
        if row["kind"] == "py":
            probes.append(run_python_probe(row, run_dir, info))
            continue
        if build_r["rc"] != 0 or not os.path.isfile(lib):
            probes.append(synthetic_blocked(row["id"], row["name"],
                f"library build failed rc={build_r['rc']}; see raw/build-v111.log", "real-abi"))
            continue
        cr, binp, ccmd = compile_c_probe(row, lib, args.build_root, env)
        if cr["rc"] != 0 or not os.path.isfile(binp):
            write_log(run_dir, f"{row['id']}.compile.log", cr, " ".join(ccmd))
            probes.append(synthetic_blocked(row["id"], row["name"],
                f"probe compile failed rc={cr['rc']}; see raw/{row['id']}.compile.log", "real-abi"))
            continue
        rr = sh([binp], cwd=ROOT, env=env, timeout=row["timeout"])
        write_log(run_dir, f"{row['id']}.log", rr, binp)
        probes.append(probe_entry(row["id"], row["name"], "real-abi",
                                  f"raw/{row['id']}.log", rr, C.sha256_file(binp)))

    probes.sort(key=lambda p: p["id"])
    return probes, rows


def run_planning(args, run_dir, info):
    rows = [r for r in load_registry() if r["kind"] == "py"]
    probes = [run_python_probe(r, run_dir, info, "planning") for r in rows]
    probes.sort(key=lambda p: p["id"])
    return probes, rows


def combine(probes, ids):
    by = {p["id"]: p for p in probes}
    vals = [by[i]["verdict"] for i in ids if i in by]
    if not vals:
        return "未执行"
    if any(v in ("fail", "error") for v in vals):
        return "失败"
    if any(v == "blocked" for v in vals):
        return "阻断"
    return "通过"


def status_matrix(probes, backend):
    if backend != "real-abi":
        return {k: "未执行（仅探针/运行器自检，非验收）" for k in EU_MAP}
    return {k: combine(probes, v) for k, v in EU_MAP.items()}


def summary_text(probes, eu, mps, version, info):
    lines = [
        f"# M3 independent verification summary - {version['run_id']}",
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
        bad = [c for c in p.get("cases", []) if c.get("status") in ("fail", "error", "blocked")]
        note = "; ".join(str(c.get("case")) for c in bad[:4])
        lines.append(f"| {p['id']} | {p['verdict']} | {p['expected']}/{p['checked']} | {p['passes']}/{p['failures']}/{p['blocked']} | {note} |")
    lines += ["", "## M3 acceptance units (EU1-EU9)", "", "| unit | status |", "|---|---|"]
    for k, v in eu.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## MPS slice mapping (M3 slice only; no item closed)", "", "| MPS | M3 slice status |", "|---|---|"]
    for k, v in mps.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## verdict", ""]
    if version["backend"] == "planning":
        lines += ["- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M3 实现证据。",
                  "- M3 实现验收：**未执行/未完成**。"]
    else:
        bad = [p["id"] for p in probes if p["verdict"] in ("fail", "error")]
        blk = [p["id"] for p in probes if p["verdict"] == "blocked"]
        if bad:
            lines.append(f"- **M3 未通过（实现缺陷/失败）**：{bad}。见 result.json cases 与 raw 日志。")
        elif blk:
            lines.append(f"- **M3 阻断/未完成**：{blk} 未执行或待对接；未阻断单元见上表。不得宣称 M3 通过。")
        else:
            lines.append("- **M3 在声明范围内通过（M3 切片）**：EU1–EU9 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G 门。")
    lines += ["", "## uncovered", ""]
    lines += [f"- {u}" for u in UNCOVERED]
    lines += ["", "## notes", "",
              "- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.",
              "- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。",
              "- Model/planning runs never count as acceptance evidence."]
    return "\n".join(lines) + "\n"


def env_text(info):
    kp = info.get("kplug_sha256") or {}
    kplines = "\n".join(f"  - {k}: {v}" for k, v in kp.items())
    lines = [
        "# M3 independent verification environment",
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
        "- kplug_sha256:",
        kplines,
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
        "- Oracle: D13 v1.11 (3.2/5.1-5.4/6.1/8.2/9.1-9.5/10.2-10.5/17.4/18.2, Appendix A.4/B/C),",
        "  P-013 (D1/D3/D6/D8/D9), T5 MPS-01/04/10/11/21/25/26/27/30/45/47, frozen M3/M1/M2 public",
        "  headers and contract review, and audit/verification/v111/M3/oracle/O1-O9.",
        "- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.",
        "- Scope: M3 slice only; planning/self-check runs never count as acceptance.",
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
        "- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.",
        "",
    ]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m3v")
    ap.add_argument("--runs-dir", default=RUNS_DIR)
    args = ap.parse_args()
    started = C.utc_now()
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
        "git": gi, "build_dir": os.path.join(args.build_root, "lib"),
        "command": "python3 tests/v111/independent/m3/scripts/run_all.py " + " ".join(sys.argv[1:]),
        "uname": " ".join(os.uname()),
        "gcc": (gccv["stdout"] or "").splitlines()[0] if gccv["stdout"] else "",
        "make": (makev["stdout"] or "").splitlines()[0] if makev["stdout"] else "",
        "git_version": (sh(["git", "--version"], timeout=10)["stdout"] or "").strip(),
    }
    if args.backend == "real-abi":
        probes, _ = run_real(args, run_dir, info)
    else:
        probes, _ = run_planning(args, run_dir, info)
    eu = status_matrix(probes, args.backend)
    mps = {k: combine(probes, v) for k, v in MPS_SLICE.items()}
    finished = C.utc_now()
    version = {"run_id": run_id, "backend": args.backend, "git": gi,
               "lib_sha256": info.get("lib_sha256"), "started_utc": started,
               "finished_utc": finished}
    result = {
        "run_id": run_id, "backend": args.backend,
        "target": {"commit": gi["commit"], "dirty": gi["dirty"],
                   "tree_hash": gi["tree_hash"], "lib_sha256": info.get("lib_sha256"),
                   "kplug_sha256": info.get("kplug_sha256"),
                   "build_dir": info["build_dir"]},
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": eu,
        "mps_slice": mps,
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M3 evidence and counts.",
        "uncovered": UNCOVERED,
        "started_utc": started,
        "finished_utc": finished,
    }
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write(env_text(info))
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write(summary_text(probes, eu, mps, version, info))
    print(f"run_dir: {run_dir}")
    for p in probes:
        print(f"  {p['id']}: {p['verdict']} ({p['passes']}/{p['failures']}/{p['blocked']}) {p['name']}")
    print("exit criteria:", "; ".join(f"{k}={v}" for k, v in eu.items()))
    if any(p["verdict"] in ("fail", "error") for p in probes):
        return 1
    if any(p["verdict"] == "blocked" for p in probes):
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
