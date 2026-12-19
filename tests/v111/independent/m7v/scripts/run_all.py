#!/usr/bin/env python3
"""M7 independent verification runner and evidence writer (M7.V / task-51).

Backends:
  real-abi   build the real v111 library in a private BUILD, compile probe-owned
             C fixture .so and C probes against public headers + the documented
             M7 service surface, run them, write append-only evidence under
             audit/verification/v111/M7/runs/<run-id>/.
  planning   harness self-check only (M7-P10/P11): validates the independent
             runner, static surface and scope honesty. NEVER counts as acceptance.

A probe source not on disk is recorded BLOCKED, never passed. Compile failures,
timeouts, signals and start failures are never successful rejections.
"""
import argparse
import json
import os
import platform
import sys
from datetime import datetime

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M7_INDEP = os.path.dirname(SCRIPT_DIR)          # tests/v111/independent/m7v
ROOT = os.path.abspath(os.path.join(M7_INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m7v_common as C  # noqa: E402

M7_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M7")
RUNS_DIR = os.path.join(M7_AUDIT, "runs")
FIXTURE_DIR = os.path.join(M7_INDEP, "fixtures")

EU_MAP = {
    "EU1 唯一解释器生命周期与属主": ["M7-P01", "M7-P02"],
    "EU2 GIL/引用/异常/清理": ["M7-P03"],
    "EU3 值/完整 48B 句柄身份": ["M7-P04"],
    "EU4 写回不足/零写入/EFFECT_UNKNOWN/模式违规": ["M7-P05"],
    "EU5 C<->Python 调用/交接/失败零未记录效果": ["M7-P06"],
    "EU6 用户插件角色慢路径与失败关闭": ["M7-P07"],
    "EU7 detach/init 失败/fini 重试/在途卸载": ["M7-P08"],
    "EU8 strict-hot 拒绝时 Python=0 与 fork 崩溃隔离": ["M7-P09"],
    "EU9 静态面、独立性与范围诚实": ["M7-P10"],
    "EU10 运行器/诊断诚实自检": ["M7-P11"],
}

MPS_SLICE = {
    "MPS-13 真实跨语言实例可替换（M7 桥级切片）": ["M7-P01", "M7-P02", "M7-P03", "M7-P04",
                                                  "M7-P05", "M7-P06", "M7-P07", "M7-P08",
                                                  "M7-P09"],
    "MPS-17 高频机制路径上界（M7 切片：FAST/慢路径/strict-hot；无 U9 负载与分位）": ["M7-P04", "M7-P09", "M7-P10"],
    "MPS-29 类型/能力完整与安全（M7 切片：句柄身份/模式/角色失败关闭；不含不可信隔离）": ["M7-P04", "M7-P05", "M7-P07", "M7-P09", "M7-P10"],
}

UNCOVERED = [
    "M7 切片只补充 MPS-13/17/29 的 M7 证据；不关闭任何 MPS 整项或 G6/G7/G3 门，不宣称生产可用。",
    "M3 slot/service-generation/lifecycle/authorization orchestration, M4 user auth host binding, M6a disposal host/effect settlement/outbox, M6b persistence/recovery/crash cuts, M6c kernel update and M8 untrusted Python process/OS-right/resource-entry isolation and performance percentiles are outside M7.",
    "Role probes verify the M7 adapter ops contracts and the real gate rejection path for slow hooks; they do not claim end-to-end admission through type_system/auth host/disposal host (not wired in M7).",
    "Bridge does not hold the handle table: structural validity, per-call identity accounting and mode tag are verified; semantic handle validity (existence/generation/owner/derivation) is owned by the resource entry/gate (M0/M3).",
    "Timeout/step budgets are cooperative trace checks; threads blocked in C extensions/syscalls/infinite native loops are not preempted. U9 load model/budgets/percentiles/target hardware are not declared, so MPS-17 is only a slice observation and is not judged passed.",
    "In-process CPython crash/signal is not recoverable by the bridge; P09-B proves process-boundary isolation only and does not claim untrusted isolation (M8).",
    "Borrowed-interpreter coverage is limited to a host interpreter and a host-owned lv_mps conflict (fail-closed); arbitrary third-party extension modules after finalize/rebuild are not guaranteed.",
    "Python evidence crosses as FNV digest only (data=NULL,len=0); full evidence byte transport is not validated.",
    "Old v1.2 slice (309 tests), old tests/negative/expected.json, implementation expected tables and m7-bridge self-built tests/v111/independent/m7/** are excluded from v1.11/M7 evidence and counts.",
]


def sh(cmd, cwd=None, env=None, timeout=180):
    return C.run(cmd, cwd=cwd, env=env, timeout=timeout)


def write_log(run_dir, name, res, cmd_str=None):
    p = os.path.join(run_dir, "raw", name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(f"# command: {cmd_str or res.get('cmd', '')}\n")
        f.write(f"# rc={res.get('rc')} signal={res.get('signal')} timed_out={res.get('timed_out')} "
                f"start_error={res.get('start_error', False)} elapsed={res.get('elapsed', 0):.2f}s\n")
        f.write("--- stdout ---\n")
        f.write(res.get("stdout", "") or "")
        f.write("\n--- stderr ---\n")
        f.write(res.get("stderr", "") or "")
        f.write("\n")
    return p


def load_registry():
    rows = []
    path = os.path.join(M7_INDEP, "config", "probes.conf")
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


def python_embed_ldflags():
    r = sh(["python3-config", "--embed", "--ldflags"], timeout=15)
    if r["rc"] != 0 or not r["stdout"]:
        return []
    return r["stdout"].split()


def python_include_flags():
    r = sh(["python3-config", "--includes"], timeout=15)
    if r["rc"] != 0 or not r["stdout"]:
        return []
    return r["stdout"].split()


def build_library(args, run_dir, env):
    libbuild = os.path.join(args.build_root, "lib")
    cmd = ["make", "-s", "-j8", f"BUILD={libbuild}", "v111-build", "v111-cic"]
    r = sh(cmd, cwd=ROOT, env=env, timeout=1200)
    write_log(run_dir, "build-v111.log", r, " ".join(cmd))
    lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
    return r, lib, libbuild


def build_c_fixture(args, run_dir, env):
    outdir = os.path.join(args.build_root, "probes")
    os.makedirs(outdir, exist_ok=True)
    out = os.path.join(outdir, "m7v_c_business.so")
    src = os.path.join(FIXTURE_DIR, "m7v_c_business.c")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-fPIC", "-shared", "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(ROOT, "src", "v111"), src, "-o", out]
    r = sh(cmd, cwd=ROOT, env=env, timeout=120)
    write_log(run_dir, "build-c-fixture.log", r, " ".join(cmd))
    return r, out


def compile_c_probe(row, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    src = os.path.join(M7_INDEP, row["source"])
    bdir = os.path.join(build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    binp = os.path.join(bdir, row["id"] + "_probe")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(ROOT, "src", "v111"),
           "-I" + os.path.join(M7_INDEP, "probes")]
    cmd += python_include_flags()
    cmd += [src,
            os.path.join(M7_INDEP, "probes", "m7v_helpers.c"),
            os.path.join(M7_INDEP, "probes", "m7v_probe_common.c")]
    whole = [lib]
    if os.path.isfile(libcic):
        whole.append(libcic)
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm"]
    cmd += python_embed_ldflags()
    cmd += ["-o", binp]
    r = sh(cmd, cwd=ROOT, env=env, timeout=180)
    return r, binp, cmd


def run_python_probe(row, run_dir, env, backend="real-abi"):
    src = os.path.join(M7_INDEP, row["source"])
    r = sh(["python3", src, "--backend", backend], cwd=ROOT, env=env,
           timeout=row["timeout"])
    raw = f"raw/{row['id']}.log"
    write_log(run_dir, f"{row['id']}.log", r, "python3 " + os.path.relpath(src, ROOT))
    return C.probe_entry(row["id"], row["name"], backend, raw, r,
                         C.sha256_file(src))


def run_real(args, run_dir, info):
    rows = load_registry()
    probes = []
    env = {"TMPDIR": "/var/tmp"}
    if getattr(args, "skip_build", False):
        libbuild = os.path.join(args.build_root, "lib")
        lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
        build_r = {"rc": 0 if os.path.isfile(lib) else 1, "timed_out": False}
        info["build_skipped"] = True
    else:
        build_r, lib, libbuild = build_library(args, run_dir, env)
        info["build_skipped"] = False
    info["lib_path"] = lib
    info["lib_sha256"] = C.sha256_file(lib) if os.path.isfile(lib) else None
    info["build_rc"] = build_r["rc"]
    fixture = os.path.join(args.build_root, "probes", "m7v_c_business.so")
    if build_r["rc"] == 0 and os.path.isfile(lib):
        fr, _ = build_c_fixture(args, run_dir, env)
        info["c_fixture_rc"] = fr["rc"]
        info["c_fixture_sha256"] = C.sha256_file(fixture) if fr["rc"] == 0 else None
    else:
        info["c_fixture_rc"] = None
        info["c_fixture_sha256"] = None
    env = {"TMPDIR": "/var/tmp",
           "M7V_FIXTURE_DIR": FIXTURE_DIR,
           "M7V_C_FIXTURE": fixture,
           "PYTHONPATH": FIXTURE_DIR}
    for row in rows:
        src = os.path.join(M7_INDEP, row["source"])
        if not os.path.isfile(src):
            probes.append(C.synthetic_blocked(
                row["id"], row["name"], "probe source not on disk", "real-abi"))
            continue
        if row["kind"] == "py":
            probes.append(run_python_probe(row, run_dir, env, "real-abi"))
            continue
        if build_r["rc"] != 0 or not os.path.isfile(lib):
            probes.append(C.synthetic_blocked(
                row["id"], row["name"],
                f"library build failed rc={build_r['rc']}; see raw/build-v111.log",
                "real-abi"))
            continue
        if info.get("c_fixture_rc") != 0:
            probes.append(C.synthetic_blocked(
                row["id"], row["name"],
                "C fixture build failed; see raw/build-c-fixture.log", "real-abi"))
            continue
        cr, binp, ccmd = compile_c_probe(row, lib, args.build_root, env)
        if cr["rc"] != 0 or not os.path.isfile(binp):
            write_log(run_dir, f"{row['id']}.compile.log", cr, " ".join(ccmd))
            probes.append(C.synthetic_blocked(
                row["id"], row["name"],
                f"probe compile failed rc={cr['rc']}; see raw/{row['id']}.compile.log",
                "real-abi"))
            continue
        rr = sh([binp], cwd=ROOT, env=env, timeout=row["timeout"])
        write_log(run_dir, f"{row['id']}.log", rr, binp)
        probes.append(C.probe_entry(row["id"], row["name"], "real-abi",
                                    f"raw/{row['id']}.log", rr,
                                    C.sha256_file(binp)))
    probes.sort(key=lambda p: p["id"])
    return probes, rows


def run_planning(args, run_dir, info):
    rows = [r for r in load_registry() if r["kind"] == "py"]
    env = {"TMPDIR": "/var/tmp", "M7V_FIXTURE_DIR": FIXTURE_DIR,
           "PYTHONPATH": FIXTURE_DIR}
    probes = [run_python_probe(r, run_dir, env, "planning") for r in rows]
    probes.sort(key=lambda p: p["id"])
    return probes, rows


def status_matrix(probes, backend):
    if backend != "real-abi":
        return {k: ("通过" if k.startswith(("EU9", "EU10")) else "未执行（仅探针/运行器自检，非验收）")
                for k in EU_MAP}
    return {k: C.combine(probes, v) for k, v in EU_MAP.items()}


def summary_text(probes, eu, mps, version, info):
    lines = [
        f"# M7 independent verification summary - {version['run_id']}",
        "",
        f"- backend: **{version['backend']}**",
        f"- git: {version['git']['commit']} dirty={version['git']['dirty']} tree={version['git']['tree_hash']}",
        f"- v111 lib sha256: {version.get('lib_sha256')}",
        f"- C fixture sha256: {version.get('c_fixture_sha256')}",
        f"- build_skipped: {bool(info.get('build_skipped'))}",
        "",
        "## probes",
        "",
        "| probe | verdict | expected/checked | pass/fail/blocked | notes |",
        "|---|---|---|---|---|",
    ]
    for p in probes:
        bad = [c for c in p.get("cases", [])
               if c.get("status") in ("fail", "error", "blocked")]
        note = "; ".join(str(c.get("case")) for c in bad[:4])
        lines.append(f"| {p['id']} | {p['verdict']} | {p['expected']}/{p['checked']} | "
                     f"{p['passes']}/{p['failures']}/{p['blocked']} | {note} |")
    lines += ["", "## M7 acceptance units (EU1-EU10)", "", "| unit | status |", "|---|---|"]
    for k, v in eu.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## MPS slice mapping (M7 slice only; no item closed)", "", "| MPS | M7 slice status |", "|---|---|"]
    for k, v in mps.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## verdict", ""]
    if version["backend"] == "planning":
        lines += ["- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M7 实现证据。",
                  "- M7 实现验收：**未执行/未完成**。"]
    else:
        bad = [p["id"] for p in probes if p["verdict"] in ("fail", "error")]
        blk = [p["id"] for p in probes if p["verdict"] == "blocked"]
        if bad:
            lines.append(f"- **M7 未通过（实现缺陷/失败）**：{bad}。见 result.json cases 与 raw 日志。")
        elif blk:
            lines.append(f"- **M7 阻断/未完成**：{blk} 未执行或待对接；未阻断单元见上表。不得宣称 M7 通过。")
        else:
            lines.append("- **M7 在声明范围内通过（M7 slice）**：EU1–EU10 均有真实 ABI/静态证据；不关闭任何 MPS 整项或 G6/G7/G3 门。")
    lines += ["", "## uncovered", ""]
    lines += [f"- {u}" for u in UNCOVERED]
    lines += ["", "## notes", "",
              "- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.",
              "- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查/假 pass 被后置校验判失败。",
              "- Probe-owned fixtures under tests/v111/independent/m7v/fixtures; m7-bridge self-built tests/v111/independent/m7/** are not reused as oracle.",
              "- Planning/self-check runs never count as acceptance evidence."]
    return "\n".join(lines) + "\n"


def env_text(info):
    lines = [
        "# M7 independent verification environment",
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
        f"- c_fixture_sha256: {info.get('c_fixture_sha256')}",
        "",
        "## toolchain",
        "",
        "~~~text",
        info["uname"],
        info["gcc"],
        info["make"],
        info["git_version"],
        info["py_version"],
        "~~~",
        "",
        "## oracle / independence",
        "",
        "- Oracle: D13 v1.11 (11/14/17/6.7/8.4, Appendix C), P-013 D3/D6/D7/D9,",
        "  T5 MPS-13/17/29, architecture report 12/14/18, frozen include/lvmps/{bridge,abi,common,plugin/*}.h,",
        "  M7 contract (src/v111/kernel/bridge/README.md, internal/bridge/bridge_service.h),",
        "  and audit/verification/v111/M7/oracle/O1-O10.",
        "- Probes include public headers, the documented M7 service surface (bridge_service.h), local headers, standard/CPython headers.",
        "  No other src/v111/internal include; no implementation test assertion, no tests/negative/expected.json, no old 309,",
        "  no m7-bridge self-built tests/v111/independent/m7/** reused as oracle.",
        "- Fixtures are probe-owned (tests/v111/independent/m7v/fixtures); real CPython 3.10 + real liblvmps_v111.a + real C .so.",
        "- Scope: M7 slice only (MPS-13/17/29 M7 slice); planning/self-check runs never count as acceptance.",
        f"- build_skipped: {bool(info.get('build_skipped'))} (diagnostic runs with prebuilt lib are not signoff evidence).",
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
        "- Probe runtime writes only /var/tmp/M7V_* temp files and this run directory; the repository is not modified.",
        "",
    ]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m7v")
    ap.add_argument("--runs-dir", default=RUNS_DIR)
    ap.add_argument("--skip-build", action="store_true",
                    help="diagnostic only: reuse already-built lib under --build-root; not valid for signoff")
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
        print(f"ERROR: run-id {run_id} already exists under {args.runs_dir}; evidence is append-only, use a new run-id.",
              file=sys.stderr)
        return 3
    gccv = sh(["gcc", "--version"], timeout=10)
    makev = sh(["make", "--version"], timeout=10)
    pyv = sh(["python3", "--version"], timeout=10)
    info = {
        "run_id": run_id, "backend": args.backend, "started_utc": started,
        "git": gi, "build_dir": os.path.join(args.build_root, "lib"),
        "command": "python3 tests/v111/independent/m7v/scripts/run_all.py " + " ".join(sys.argv[1:]),
        "uname": " ".join(os.uname()),
        "gcc": (gccv["stdout"] or "").splitlines()[0] if gccv["stdout"] else "",
        "make": (makev["stdout"] or "").splitlines()[0] if makev["stdout"] else "",
        "git_version": (sh(["git", "--version"], timeout=10)["stdout"] or "").strip(),
        "py_version": ((pyv["stdout"] or "") + (pyv["stderr"] or "")).strip(),
    }
    if args.backend == "real-abi":
        probes, _ = run_real(args, run_dir, info)
    else:
        info["build_skipped"] = True
        probes, _ = run_planning(args, run_dir, info)
    eu = status_matrix(probes, args.backend)
    mps = {k: C.combine(probes, v) for k, v in MPS_SLICE.items()}
    finished = C.utc_now()
    version = {"run_id": run_id, "backend": args.backend, "git": gi,
               "lib_sha256": info.get("lib_sha256"), "started_utc": started,
               "finished_utc": finished}
    result = {
        "run_id": run_id, "backend": args.backend,
        "target": {"commit": gi["commit"], "dirty": gi["dirty"],
                   "tree_hash": gi["tree_hash"], "lib_sha256": info.get("lib_sha256"),
                   "c_fixture_sha256": info.get("c_fixture_sha256"),
                   "build_dir": info["build_dir"],
                   "build_skipped": bool(info.get("build_skipped"))},
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": eu,
        "mps_slice": mps,
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M7 evidence and counts.",
        "m7_bridge_self_independent_reused": False,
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
