#!/usr/bin/env python3
"""M2 independent verification runner and evidence writer (task-19).

Backends:
  real-abi   build the real v111 library in a private BUILD, compile the M2
             probes against public headers only, run them, write append-only
             evidence under audit/verification/v111/M2/runs/<run-id>/.
  planning   harness self-check only (M2-P10/P11): validates the independent
             runner, static surface and scope honesty while the M2 contract /
             implementation are still pending. NEVER counts as acceptance.

A probe source that is not on disk yet is recorded BLOCKED ("pending frozen M1
contract / implementation"), never passed. Compile failures, timeouts, signals
and start failures are never counted as successful rejections.
"""
import argparse
import json
import os
import platform
import re
import sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M2_INDEP = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(M2_INDEP)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m2v_common as C  # noqa: E402

M2_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M2")
RUNS_DIR = os.path.join(M2_AUDIT, "runs")

EU_MAP = {
    "EU1 类型注册绑定、检查链根/无环/构成对应/自证拒绝": ["M2-P01", "M2-P10"],
    "EU2 所有权描述与基础类型目录": ["M2-P02"],
    "EU3 版本化/supersede 与旧实例固定": ["M2-P02", "M2-P08"],
    "EU4 检查器预算/依赖/失败关闭/fast-slow": ["M2-P03"],
    "EU5 类型快照导出/导入/恢复同绑定/不可伪造/不可复活": ["M2-P04", "M2-P09"],
    "EU6 编译检查视图/重验/缓存失效/view_epoch/gate 版本拒绝": ["M2-P05", "M2-P09"],
    "EU7 CIC IND/CONSTRUCT/CASE/FIX、判定池/缓存/失效/三态": ["M2-P06", "M2-P07"],
    "EU8 生命周期/半内核角色、静态面与无假通过": ["M2-P08", "M2-P10", "M2-P11"],
}

MPS_SLICE = {
    "MPS-41 类型注册绑定 CIC 模型+检查插件": ["M2-P01", "M2-P02", "M2-P03", "M2-P06", "M2-P10"],
    "MPS-42 类型模型/检查插件/构成/依赖版本化与恢复": ["M2-P02", "M2-P04", "M2-P05", "M2-P07", "M2-P09"],
    "MPS-43 检查插件半内核拦截、最小资源与依赖对应": ["M2-P03", "M2-P06", "M2-P07", "M2-P10"],
    "MPS-45 统一生命周期与内核/半内核角色": ["M2-P02", "M2-P08"],
    "MPS-47 交接中的类型/检查/授权兼容": ["M2-P02", "M2-P05", "M2-P09"],
}

UNCOVERED = [
    "M2 切片只补充 MPS-41/42/43/45/47 的 M2 证据；不关闭任何 MPS 整项或 G2/G3/G4/G6 门。",
    "Durable git type-snapshot repository/segments/anchors, crash-recovery orchestration (M6b) are not covered; M2 snapshot evidence is canonical bytes/export/import/restore within the public type-system contract.",
    "Real handover/dual-admission (M3/M6c), user authorization plugins/multi-source/unrestricted mode (M4), protocols/dependency views/withdrawal (M3/M5), Python bridge (M7), cross-process/isolation/performance/TSan (M8) are not covered.",
    "Kernel update/rollback/A1-A3 self-bootstrap and real CIC version rotation need owner/external inputs (CIC-001/M6c); M2 covers only what the frozen M2 contract exposes.",
    "M2-observed checker fast-path allocation/syscall instrumention, real performance percentiles and CIC kernel feature gaps (Fix/indexed) that the CIC owner has not implemented are recorded as unsupported fail-closed or uncovered, never as pass.",
    "Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M2 evidence and counts.",
    "Power-loss durability, real release/signing, GPU/Lean and untrusted isolation deployment are external/future (U1-U10) and not covered.",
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
    path = os.path.join(M2_INDEP, "config", "probes.conf")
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
    # Never let a probe with zero criteria or inconsistent counts pass.
    if entry["verdict"] == "pass":
        if (entry["expected"] <= 0 or entry["checked"] <= 0
                or entry["count_formula_ok"] is not True
                or entry["failures"] != 0 or entry["blocked"] != 0
                or entry["timed_out"] or entry["signal"] is not None
                or entry["start_error"]):
            entry["verdict"] = "fail"
            entry.setdefault("post_check", "invalid pass summary")
    return entry


def synthetic_blocked(pid, name, detail, backend):
    rec = {"probe": pid, "case": "blocked_pending_contract_or_implementation",
           "status": "blocked", "expected": 1, "checked": 0, "detail": detail}
    summ = {"probe": pid, "summary": True, "backend": backend, "expected": 1,
            "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
            "count_formula_ok": True, "verdict": "blocked"}
    return {"id": pid, "name": name, "verdict": "blocked", "backend": backend,
            "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
            "count_formula_ok": True, "exit_code": None, "signal": None,
            "timed_out": False, "start_error": False, "duration_ms": 0,
            "raw": None, "cases": [rec]}


def run_python_probe(row, run_dir, info, backend="real-abi"):
    src = os.path.join(M2_INDEP, row["source"])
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
        # Fallback: library + CIC only (initial-material plugins target not ready).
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


def compile_c_probe(row, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    src = os.path.join(M2_INDEP, row["source"])
    bdir = os.path.join(build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    binp = os.path.join(bdir, row["id"] + "_probe")
    common = os.path.join(M2_INDEP, "probes", "m2_probe_common.c")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(M2_INDEP, "probes"),
           src]
    for extra in ("m2_fixture.c", "m2_helpers.c", "m2_model.c", "m2_probe_common.c"):
        ep = os.path.join(M2_INDEP, "probes", extra)
        if os.path.isfile(ep):
            cmd.append(ep)
    whole = [lib]
    if os.path.isfile(libcic):
        whole.append(libcic)
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm", "-o", binp]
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
    env = {"TMPDIR": "/var/tmp",
           "LVMPS_V111_KPLUG_DIR": kplug_dir,
           "LVMPS_M2_PLUGIN_DIR": kplug_dir,
           "LVMPS_M2_USER_FIXTURE_DIR": fix_dir}

    c_rows = [r for r in rows if r["kind"] == "c"]
    for row in rows:
        src = os.path.join(M2_INDEP, row["source"])
        if not os.path.isfile(src):
            probes.append(synthetic_blocked(row["id"], row["name"],
                "probe source not on disk yet (pending frozen M2 public contract / implementation)", "real-abi"))
            continue
        if row["kind"] == "py":
            probes.append(run_python_probe(row, run_dir, info))
            continue
        # C probe: requires a built library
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
        return {k: "未执行（仅探针/运行器自检，非验收）" if k != "EU8 故障事实/默认处置/无假通过"
                else ("仅自检；非验收" if any(p["id"] in ("M2-P10", "M2-P11") for p in probes) else "未执行")
                for k in EU_MAP}
    return {k: combine(probes, v) for k, v in EU_MAP.items()}


def summary_text(probes, eu, mps, version, info):
    lines = [
        f"# M2 independent verification summary - {version['run_id']}",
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
    lines += ["", "## M2 acceptance units (EU1-EU8)", "", "| unit | status |", "|---|---|"]
    for k, v in eu.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## MPS slice mapping (M2 slice only; no item closed)", "", "| MPS | M2 slice status |", "|---|---|"]
    for k, v in mps.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## verdict", ""]
    if version["backend"] == "planning":
        lines += ["- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M2 实现证据。",
                  "- M2 实现验收：**未执行/未完成**。"]
    else:
        bad = [p["id"] for p in probes if p["verdict"] in ("fail", "error")]
        blk = [p["id"] for p in probes if p["verdict"] == "blocked"]
        if bad:
            lines.append(f"- **M2 未通过（实现缺陷/失败）**：{bad}。见 result.json cases 与 raw 日志。")
        elif blk:
            lines.append(f"- **M2 阻断/未完成**：{blk} 未执行或待对接；未阻断单元见上表。不得宣称 M2 通过。")
        else:
            lines.append("- **M2 在声明范围内通过（M2 slice）**：EU1–EU8 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G2/G3 门。")
    lines += ["", "## uncovered", ""]
    lines += [f"- {u}" for u in UNCOVERED]
    lines += ["", "## notes", "",
              "- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.",
              "- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。",
              "- Model/planning runs never count as acceptance evidence."]
    return "\n".join(lines) + "\n"


def env_text(info):
    lines = [
        "# M2 independent verification environment",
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
        "- Oracle: D13 v1.11 (5.1/5.4/6.3/6.5/7/9.5/11/12/17/19/20, Appendix B/C), P-013 D2/D3/D7/D9,",
        "  T5 MPS-41/42/43/45/47 and section 1-2, architecture report section 7/11, frozen M2 public",
        "  headers/contract (L0-04..07 + L0-M2-01/02), and audit/verification/v111/M2/oracle/O1-O10.",
        "- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.",
        "- Scope: M2 slice only (MPS-41/42/43/45/47 M2 slice); planning/self-check runs never count as acceptance.",
        "- P04 fresh fixtures: kplug dirs copied to /var/tmp and booted independently (M2 decider is single-instance",
        "  per .so mapping); equivalent to a fresh process loading the same plugin path for snapshot/binding logic,",
        "  NOT a claim of product cross-process recovery (M6b/M8); no repository build artifact is modified.",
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
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m2v")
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
        "command": "python3 tests/v111/independent/m2/scripts/run_all.py " + " ".join(sys.argv[1:]),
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
                   "build_dir": info["build_dir"]},
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": eu,
        "mps_slice": mps,
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M2 evidence and counts.",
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