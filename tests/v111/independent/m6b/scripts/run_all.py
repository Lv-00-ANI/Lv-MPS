#!/usr/bin/env python3
"""M6b independent verification runner and evidence writer (task-50).

Backends:
  real-abi   build the real v111 library + kplug initial materials in a private
             BUILD, compile the M6b probes against public headers only, run
             them, write append-only evidence under
             audit/verification/v111/M6b/runs/<run-id>/.
  planning   harness/static self-check only (M6b-P09/P10): validates the
             independent runner, static surface and scope honesty while the
             M6b implementation is still landing. NEVER counts as acceptance.

A probe source not on disk is recorded BLOCKED, never passed. Compile failures,
timeouts, signals and start failures are never counted as successful
rejections.
"""
import argparse
import json
import os
import platform
import sys
from datetime import datetime, timezone

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M6B_INDEP = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(M6B_INDEP)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m6bv_common as C  # noqa: E402

M6B_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M6b")
RUNS_DIR = os.path.join(M6B_AUDIT, "runs")

EU_MAP = {
    "EU1 三平面/耐久AT0-AT4/显式降级/写结果不变量": ["M6b-P01", "M6b-P08", "M6b-P09"],
    "EU2 对象/分段日志撕裂尾与中段损坏/缓存/归档": ["M6b-P02", "M6b-P08", "M6b-P09"],
    "EU3 类型快照/缓存/关键绑定持久化": ["M6b-P03", "M6b-P09"],
    "EU4 真实git写入/CAS/tag/回滚/段归档/Continues-From/段链": ["M6b-P04", "M6b-P09"],
    "EU5 ProgramImage/制品/LVMPS-RM/可复现/签名引用不验签/发布": ["M6b-P05", "M6b-P09"],
    "EU6 恢复先决/历史/快照锚点/绑定/实例/缓存/tombstone": ["M6b-P06", "M6b-P09"],
    "EU7 待定/2x2探测/回填/对账/责任移交/未持久不完成": ["M6b-P07", "M6b-P09"],
    "EU8 存储故障注入/只读/git前提移除/依赖登记": ["M6b-P08", "M6b-P09"],
    "EU9 静态面/独立性/无假通过/运行器自检": ["M6b-P09", "M6b-P10"],
}

MPS_SLICE = {
    "MPS-12 控制进程与实例可分离（恢复分类/不重授/登记核验）": ["M6b-P06", "M6b-P07", "M6b-P09"],
    "MPS-14 恢复依据独立于缓存（快照+登记权威/首差异/不复活授权）": ["M6b-P03", "M6b-P06", "M6b-P07", "M6b-P09"],
    "MPS-15 未确认外发不得盲目重放（待定/2x2/回填/移交）": ["M6b-P07", "M6b-P08", "M6b-P09"],
    "MPS-18 外部依赖必须有出处（git/fsync/WSL/U2-U4登记）": ["M6b-P08", "M6b-P09"],
    "MPS-32 git程序版本与发布/开发规则（历史/段锚/可复现/不验签）": ["M6b-P04", "M6b-P05", "M6b-P08", "M6b-P09"],
    "MPS-54 关键绑定持久化与存储降级（显式默认/同绑定/显式降级）": ["M6b-P01", "M6b-P02", "M6b-P03", "M6b-P06", "M6b-P07", "M6b-P08", "M6b-P09"],
}

UNCOVERED = [
    "M6b 切片只补充 MPS-12/14/15/18/32/54 的 M6b 证据；不关闭任何 MPS 整项或 G 门，不宣称生产可用。",
    "真实多进程/控制进程 SIGKILL/唯一控制代/存活实例上下文与见证（M6c/M8）不在 M6b；M6b 恢复通过公开 ABI 与真实 store/type_system/artifact 验证决策、分类与报告，不替代元进程重建联调。",
    "真实 outbox/外发适配/外部收据/五故障切面与实际外部效果（M6a）不在 M6b；M6b 验证待定账本/2x2 矩阵/只读探测/回填/对账/责任移交的恢复侧契约，不验证发送与外部效果计数。",
    "真实 GitHub Releases/独立制品区承载与发布流程（U2）、签名形式/密钥/信任锚与真实验签（U4）不在本地验证范围：M6b 只验证签名引用形状/摘要一致与“底层不验签、存在签名不等于信任”。",
    "断电/介质耐久（U3）不在 WSL 验证范围：实现声明 POWERLOSS_UNVERIFIED；M6b 覆盖进程内写/同步/提交失败注入、外部撕裂尾/中段损坏与重开，不外推到任意 Linux 断电保证。",
    "M6b 不重新证明 M2 类型语义/CIC 判定与 M4 授权相对权威规则；M6b 验证快照容器字节、恢复导入/重导出比对、绑定 envelope/锚点/代际/状态与恢复同绑定，其余以 M2/M4 证据为准。",
    "D-2/D-3/D-4 内部 codec（缓存材料表示、实例登记、待定账本、retirement record）由实现版本化并登记；探针通过 documented 构造 helper 生成合法输入并独立校验公开规范（LVMPS-RM/LVMPS-BR/绑定/LVMPS-TS），内部 codec 字节布局不作独立 oracle；日志 checksum 规范字节未在公共头固定，仅验证非零/稳定/损坏检测。",
    "D-4 retirement 正例“用户类型 retirement 后不复活”需要可退休非 base 类型；CIC 用户类型注册依赖内部前端，探针未构造；M6b 覆盖 retirement 记录发布/读取、base 类型 retire fail-closed 与冲突不 COMPLETE，其余以 M3/M2 与实现报告为限。",
    "并发/压力/TSan/热路径性能（M8）不在 M6b；探针为单进程确定性黑盒与故障/损坏注入。",
    "旧 309 项、旧 expected.json、实现方测试预期表与实现内部测试不计入 M6b 证据与计数。",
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
    path = os.path.join(M6B_INDEP, "config", "probes.conf")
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
    expected = summary.get("expected", 0)
    checked = summary.get("checked", 0)
    passes = summary.get("passes", 0)
    failures = summary.get("failures", 0)
    blocked = summary.get("blocked", 0)
    verdict = summary.get("verdict", "error")
    reasons = []
    if res.get("timed_out"):
        verdict = "fail"
        reasons.append("probe timed out")
    if res.get("signal") is not None:
        verdict = "fail"
        reasons.append(f"probe died by signal {res.get('signal')}")
    if res.get("start_error"):
        verdict = "fail"
        reasons.append("probe start error")
    if res.get("rc") not in (0, 2) and verdict == "pass":
        verdict = "fail"
        reasons.append(f"probe exit rc={res.get('rc')}")
    formula_ok = (checked == passes + failures) and (expected == checked + blocked)
    if expected == 0 or checked == 0 or not formula_ok:
        verdict = "fail"
        reasons.append("count formula / zero criteria")
    if failures > 0:
        verdict = "fail"
    if verdict == "pass" and res.get("rc") != 0:
        verdict = "fail"
        reasons.append("nonzero exit on pass")
    return {
        "id": pid, "name": name, "kind": "probe", "backend": backend,
        "raw": raw, "rc": res.get("rc"), "signal": res.get("signal"),
        "timed_out": bool(res.get("timed_out")), "start_error": bool(res.get("start_error", False)),
        "elapsed": round(res.get("elapsed", 0.0), 3),
        "expected": expected, "checked": checked, "passes": passes,
        "failures": failures, "blocked": blocked,
        "count_formula_ok": formula_ok, "verdict": verdict,
        "reasons": reasons, "binary_sha256": binary_sha,
        "cases": cases,
    }


def synthetic_blocked(pid, name, detail, backend):
    return {
        "id": pid, "name": name, "kind": "probe", "backend": backend,
        "raw": None, "rc": None, "signal": None, "timed_out": False,
        "start_error": False, "elapsed": 0.0,
        "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
        "count_formula_ok": True, "verdict": "blocked", "reasons": [detail],
        "binary_sha256": None, "cases": [],
    }


def build_library(args, run_dir, env):
    libbuild = os.path.join(args.build_root, "lib")
    cmd = ["make", "-s", "-j8", f"BUILD={libbuild}", "v111-build", "v111-cic", "v111-plugins"]
    r = sh(cmd, cwd=ROOT, env=env, timeout=900)
    write_log(run_dir, "build-v111.log", r, " ".join(cmd))
    kplug_dir = os.path.join(libbuild, "v111", "kplug")
    lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
    return r, lib, libbuild, kplug_dir


def py_embed_ldflags():
    r = sh(["python3-config", "--embed", "--ldflags"], timeout=10)
    if r["rc"] != 0:
        return []
    return (r["stdout"] or "").split()


def compile_c_probe(row, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    src = os.path.join(M6B_INDEP, row["source"])
    bdir = os.path.join(build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    binp = os.path.join(bdir, row["id"] + "_probe")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(M6B_INDEP, "probes"),
           src]
    for extra in ("m6b_fixture.c", "m6b_helpers.c", "m6b_model.c", "m6b_probe_common.c"):
        cmd.append(os.path.join(M6B_INDEP, "probes", extra))
    whole = [lib]
    if os.path.isfile(libcic):
        whole.append(libcic)
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm"] + py_embed_ldflags() + ["-o", binp]
    r = sh(cmd, cwd=ROOT, env=env, timeout=180)
    return r, binp, cmd


def run_python_probe(row, run_dir, info, backend="real-abi"):
    src = os.path.join(M6B_INDEP, row["source"])
    cmd = ["python3", src, "--backend", backend]
    r = sh(cmd, cwd=ROOT, env={"TMPDIR": "/var/tmp"}, timeout=row["timeout"])
    write_log(run_dir, f"{row['id']}.log", r, " ".join(cmd))
    return probe_entry(row["id"], row["name"], backend, f"raw/{row['id']}.log", r,
                       C.sha256_file(src))


def run_real(args, run_dir, info):
    rows = load_registry()
    probes = []
    env = {"TMPDIR": "/var/tmp"}
    build_r, lib, libbuild, kplug_dir = build_library(args, run_dir, env)
    info["lib_path"] = lib
    info["lib_sha256"] = C.sha256_file(lib) if os.path.isfile(lib) else None
    info["build_rc"] = build_r["rc"]
    info["kplug_dir"] = kplug_dir
    info["kplug_present"] = os.path.isdir(kplug_dir)
    kplugs = {}
    for nm in ("kplug_type_system.so", "kplug_base_types.so", "kplug_base_checkers.so",
               "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_constraint.so",
               "kplug_decider_cic.so"):
        kp = os.path.join(kplug_dir, nm)
        kplugs[nm] = C.sha256_file(kp) if os.path.isfile(kp) else None
    info["kplug_sha256"] = kplugs
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    info["libcic_sha256"] = C.sha256_file(libcic) if os.path.isfile(libcic) else None
    env = {"TMPDIR": "/var/tmp",
           "LVMPS_V111_KPLUG_DIR": kplug_dir,
           "LVMPS_M6B_PLUGIN_DIR": kplug_dir}

    for row in rows:
        src = os.path.join(M6B_INDEP, row["source"])
        if not os.path.isfile(src):
            probes.append(synthetic_blocked(row["id"], row["name"],
                "probe source not on disk yet", "real-abi"))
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
    out = {}
    for name, ids in EU_MAP.items():
        vals = []
        by = {p["id"]: p for p in probes}
        for i in ids:
            if i not in by:
                vals.append("未执行")
            else:
                vals.append(by[i]["verdict"])
        if any(v in ("fail", "error") for v in vals):
            st = "失败"
        elif any(v == "blocked" for v in vals):
            st = "阻断"
        elif any(v == "未执行" for v in vals):
            st = "未执行" if all(v == "未执行" for v in vals) else "部分未执行"
        else:
            st = "通过"
        out[name] = st
    return out


def summary_text(probes, eu, mps, version, info):
    lines = [
        f"# M6b 独立验证 run {version['run_id']}",
        "",
        f"- backend: {version['backend']}",
        f"- target: commit={version['git']['commit']} dirty={version['git']['dirty']} tree_hash={version['git']['tree_hash']}",
        f"- lib_sha256: {info.get('lib_sha256')}",
        f"- started: {version['started_utc']}  finished: {version['finished_utc']}",
        "",
    ]
    if version["backend"] == "planning":
        lines += [
            "- **非验收 run**：planning 仅验证独立静态面/运行器/证据机制，不能作为 M6b 实现证据。",
            "- M6b 实现验收：**未执行/未完成**。",
            "",
        ]
    else:
        bad = [p["id"] for p in probes if p["verdict"] in ("fail", "error")]
        blk = [p["id"] for p in probes if p["verdict"] == "blocked"]
        if bad:
            lines.append(f"- **M6b 未通过（实现缺陷/失败）**：{bad}。见 result.json cases 与 raw 日志。")
        elif blk:
            lines.append(f"- **M6b 阻断/未完成**：{blk} 未执行或待对接；未阻断单元见上表。不得宣称 M6b 通过。")
        else:
            lines.append("- **M6b 在声明范围内通过（M6b 切片）**：EU1–EU9 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G 门。")
        lines.append("")
    lines += ["## probes", "", "| probe | verdict | pass/fail/blocked | name |", "|---|---|---|---|"]
    for p in probes:
        lines.append(f"| {p['id']} | {p['verdict']} | {p['passes']}/{p['failures']}/{p['blocked']} | {p['name']} |")
    lines += ["", "## exit criteria (EU)", ""]
    for k, v in eu.items():
        lines.append(f"- {k}: {v}")
    lines += ["", "## MPS slice", ""]
    for k, v in mps.items():
        lines.append(f"- {k}: {v}")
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
        "# M6b independent verification environment",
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
        f"- libcic_sha256: {info.get('libcic_sha256')}",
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
        "- Oracle: D13 v1.11 (10.4/10.6, 11, 12.1-12.5, 15.4, 18, Appendix B/C),",
        "  P-013 (D5/D6/D7/D9), T5 MPS-12/14/15/18/32/54, frozen M6b/M0/M1/M2/M3/M4 public",
        "  headers, lead D-1..D-12 and L0-M6b-01, and audit/verification/v111/M6b/oracle/O1-O9.",
        "- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.",
        "- Independent model: FNV-1a 64, SHA-256, LVMPS-RM, LVMPS-BR, binding canonical bytes,",
        "  LVMPS-TS header/hashes and first-diff are reimplemented in tests/v111/independent/m6b/probes/m6b_model.c.",
        "- D-3/D-4 input records are built through documented helper entries and checked independently",
        "  for public magic/digest/anchoring; internal codecs are not used as oracle.",
        "- Scope: M6b slice only; planning/self-check runs never count as acceptance.",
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
        "- Scratch repositories/stores/artifacts and probe binaries live under /var/tmp; no repo build artifacts are modified.",
        "",
    ]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m6bv")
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
        "command": "python3 tests/v111/independent/m6b/scripts/run_all.py " + " ".join(sys.argv[1:]),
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
                   "libcic_sha256": info.get("libcic_sha256"),
                   "kplug_sha256": info.get("kplug_sha256"),
                   "build_dir": info["build_dir"]},
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": eu,
        "mps_slice": mps,
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M6b evidence and counts.",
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
    if args.backend == "planning":
        return 0 if not any(p["verdict"] in ("fail", "error") for p in probes) else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())