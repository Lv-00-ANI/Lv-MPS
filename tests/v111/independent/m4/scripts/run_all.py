#!/usr/bin/env python3
"""M4 independent verification runner and evidence writer (task-45).

Backends:
  real-abi   build the real v111 library/plugins in a private BUILD, compile the
             M4 probes against public headers only, run them, write append-only
             evidence under audit/verification/v111/M4/runs/<run-id>/.
  planning   harness self-check only (M4-P12/P13): validates the independent
             runner, static surface and scope honesty while M4 implementation is
             still in progress. NEVER counts as acceptance.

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
M4_INDEP = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(M4_INDEP)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m4v_common as C  # noqa: E402

M4_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M4")
RUNS_DIR = os.path.join(M4_AUDIT, "runs")

EU_MAP = {
    "EU1 内核默认模型 P/T/B/L 与签发不越权": ["M4-P01"],
    "EU2 多来源委托/独立、父不可借用、独立可超父": ["M4-P02"],
    "EU3 撤销/到期/响应期限/策略版本/决策计划": ["M4-P03"],
    "EU4 跨对象修改与无隐式特权": ["M4-P04"],
    "EU5 关键绑定规范字节/状态/显式默认/恢复不升级": ["M4-P05", "M4-P06"],
    "EU6 用户授权插件绑定/失败关闭/内核边界/strict-hot": ["M4-P06", "M4-P07"],
    "EU7 模式授予/权威/禁自授/受限父/跨模式/恢复同模式/模式!=信任": ["M4-P08", "M4-P09", "M4-P10"],
    "EU8 生命周期与独立授权": ["M4-P11"],
    "EU9 静态面、独立性与范围诚实": ["M4-P12", "M4-P13"],
}

MPS_SLICE = {
    "MPS-33 每项授权不越签发者权限/子域独立授权/内核边界": ["M4-P01", "M4-P02", "M4-P06", "M4-P07", "M4-P11"],
    "MPS-34 所有权有主/转移无双主（授权连续性切片）": ["M4-P04", "M4-P11"],
    "MPS-39 授权插件绑定与内核授权边界": ["M4-P05", "M4-P06", "M4-P07"],
    "MPS-40 多来源独立授权与跨对象修改": ["M4-P01", "M4-P02", "M4-P03", "M4-P04", "M4-P11"],
    "MPS-46 生命周期所有权与独立授权": ["M4-P02", "M4-P03", "M4-P11"],
    "MPS-51 受限/非受限两模式与显式授予": ["M4-P08", "M4-P09", "M4-P10"],
    "MPS-54 关键绑定持久化与存储降级（记录层/恢复不升级切片）": ["M4-P05", "M4-P06"],
}

UNCOVERED = [
    "M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据；不关闭任何 MPS 整项或 G3/G4/G5 门。",
    "Key-binding durable storage (git structure repo/segments/fsync/power-loss), crash recovery orchestration and storage downgrade (M6b) are not covered; M4 covers the structure-record codec/validate/state layer, provider binding host and same-binding/no-auto-upgrade semantics.",
    "Full M3 lifecycle/handover/retire-guard/user-plugin-loader orchestration is not assumed passed; where M3 is not on disk, integration points (real unload hold, real user plugin symbol resolution, parent-stop/transfer orchestration) are recorded blocked/uncovered while M4 verifies the auth/mode consumption semantics and public-ABI observable combinations.",
    "Effect settlement/outbox/response-deadline convergence execution (M6a), real user plugin loading/bridge/trust placement (M7), cross-process/isolation/trust anchor/performance/fast allocation-syscall instrumentation (M8), kernel update/self-bootstrap (M6c) are external to M4.",
    "Ownership dimensions beyond the authorization-continuity slice, transfer dual-confirmation and five-dimension ownership records belong to M3/M5/M6b; M4 does not close MPS-34.",
    "Mode != trust/isolation is verified only as observable non-implication (no trust API/field, no automatic rights from mode); untrusted native isolation requires real process/OS rights (M8).",
    "Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M4 evidence and counts.",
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
    path = os.path.join(M4_INDEP, "config", "probes.conf")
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
                or entry["start_error"]):
            entry["verdict"] = "fail"
            entry.setdefault("post_check", "invalid pass summary")
    return entry


def synthetic_blocked(pid, name, detail, backend):
    rec = {"probe": pid, "case": "blocked_pending_implementation_or_lane_freeze",
           "status": "blocked", "expected": 1, "checked": 0, "detail": detail}
    return {"id": pid, "name": name, "verdict": "blocked", "backend": backend,
            "expected": 1, "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
            "count_formula_ok": True, "exit_code": None, "signal": None,
            "timed_out": False, "start_error": False, "duration_ms": 0,
            "raw": None, "cases": [rec]}


def run_python_probe(row, run_dir, info, backend="real-abi"):
    src = os.path.join(M4_INDEP, row["source"])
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


def python_embed_ldflags():
    r = sh(["python3-config", "--embed", "--ldflags"], timeout=15)
    if r["rc"] != 0 or not r["stdout"]:
        return []
    return r["stdout"].split()


def compile_c_probe(row, lib, build_root, env):
    libcic = os.path.join(os.path.dirname(lib), "libcic.a")
    src = os.path.join(M4_INDEP, row["source"])
    bdir = os.path.join(build_root, "probes")
    os.makedirs(bdir, exist_ok=True)
    binp = os.path.join(bdir, row["id"] + "_probe")
    cmd = ["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
           "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
           "-I" + os.path.join(ROOT, "include"),
           "-I" + os.path.join(M4_INDEP, "probes"),
           src]
    for extra in ("m4_fixture.c", "m4_helpers.c", "m4_model.c",
                  "m4_user_providers.c", "m4_binding_oracle.c", "m4_probe_common.c"):
        ep = os.path.join(M4_INDEP, "probes", extra)
        if os.path.isfile(ep):
            cmd.append(ep)
    whole = [lib]
    if os.path.isfile(libcic):
        whole.append(libcic)
    cmd += ["-Wl,--whole-archive"] + whole + ["-Wl,--no-whole-archive",
            "-rdynamic", "-pthread", "-ldl", "-lm"]
    # The whole-archive v111 library includes the M7 CPython bridge objects, so
    # probes must link CPython embed libs (same as the top-level Makefile).
    cmd += python_embed_ldflags()
    cmd += ["-o", binp]
    r = sh(cmd, cwd=ROOT, env=env, timeout=120)
    return r, binp, cmd


def run_real(args, run_dir, info):
    rows = load_registry()
    probes = []
    env = {"TMPDIR": "/var/tmp"}
    if getattr(args, "skip_build", False):
        libbuild = os.path.join(args.build_root, "lib")
        lib = os.path.join(libbuild, "v111", "liblvmps_v111.a")
        build_r = {"rc": 0 if os.path.isfile(lib) else 1}
        info["build_skipped"] = True
    else:
        build_r, lib, libbuild = build_library(args, run_dir, env)
        info["build_skipped"] = False
    info["lib_path"] = lib
    info["lib_sha256"] = C.sha256_file(lib) if os.path.isfile(lib) else None
    info["build_rc"] = build_r["rc"]
    kplug_dir = os.path.join(libbuild, "v111", "kplug")
    info["kplug_dir"] = kplug_dir
    info["kplug_present"] = os.path.isdir(kplug_dir)
    env = {"TMPDIR": "/var/tmp",
           "LVMPS_V111_KPLUG_DIR": kplug_dir,
           "LVMPS_M4_PLUGIN_DIR": kplug_dir}
    for row in rows:
        src = os.path.join(M4_INDEP, row["source"])
        if not os.path.isfile(src):
            probes.append(synthetic_blocked(row["id"], row["name"],
                "probe source not on disk yet (pending M4 implementation/frozen snapshot)", "real-abi"))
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
        f"# M4 independent verification summary - {version['run_id']}",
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
    lines += ["", "## M4 acceptance units (EU1-EU9)", "", "| unit | status |", "|---|---|"]
    for k, v in eu.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## MPS slice mapping (M4 slice only; no item closed)", "", "| MPS | M4 slice status |", "|---|---|"]
    for k, v in mps.items():
        lines.append(f"| {k} | {v} |")
    lines += ["", "## verdict", ""]
    if version["backend"] == "planning":
        lines += ["- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M4 实现证据。",
                  "- M4 实现验收：**未执行/未完成**。"]
    else:
        bad = [p["id"] for p in probes if p["verdict"] in ("fail", "error")]
        blk = [p["id"] for p in probes if p["verdict"] == "blocked"]
        if bad:
            lines.append(f"- **M4 未通过（实现缺陷/失败）**：{bad}。见 result.json cases 与 raw 日志。")
        elif blk:
            lines.append(f"- **M4 阻断/未完成**：{blk} 未执行或待对接；未阻断单元见上表。不得宣称 M4 通过。")
        else:
            lines.append("- **M4 在声明范围内通过（M4 slice）**：EU1–EU9 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G3/G4/G5 门。")
    lines += ["", "## uncovered", ""]
    lines += [f"- {u}" for u in UNCOVERED]
    lines += ["", "## notes", "",
              "- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.",
              "- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。",
              "- Model/planning runs never count as acceptance evidence."]
    return "\n".join(lines) + "\n"


def env_text(info):
    lines = [
        "# M4 independent verification environment",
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
        f"- kplug_dir: {info.get('kplug_dir')}",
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
        "- Oracle: D13 v1.11 (6.1-6.7/7/8/9.5/10.4/10.6/12.1/12.5/19.1-19.4, Appendix C),",
        "  P-013 D3/D4/D7/D9, T5 MPS-33/34/39/40/46/51/54, architecture report 6/8/10/18,",
        "  frozen M4 five headers + v111-m4-contract-review.md rulings, and",
        "  audit/verification/v111/M4/oracle/O1-O10.",
        "- No implementation expected table, implementation test assertion, tests/negative/expected.json",
        "  or old 309 result is used as oracle. Probes use public headers/loader/resolve and the public",
        "  bind_provider ABI with probe-local user provider ops; no src/v111/internal include.",
        "- Scope: M4 slice only (MPS-33/34/39/40/46/51/54 M4 slice); planning/self-check runs never count as acceptance.",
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
        "",
    ]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="real-abi")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m4v")
    ap.add_argument("--runs-dir", default=RUNS_DIR)
    ap.add_argument("--skip-build", action="store_true",
                    help="diagnostic only: reuse an already-built lib under --build-root instead of running make; not valid for signoff")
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
        "command": "python3 tests/v111/independent/m4/scripts/run_all.py " + " ".join(sys.argv[1:]),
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
                   "build_dir": info["build_dir"], "kplug_dir": info.get("kplug_dir"),
                   "build_skipped": bool(info.get("build_skipped"))},
        "environment": {"host": platform.platform(), "python": sys.version.split()[0],
                        "gcc": info["gcc"], "make": info["make"], "git": info["git_version"]},
        "probes": probes,
        "exit_criteria": eu,
        "mps_slice": mps,
        "legacy_309_counted": False,
        "legacy_309_note": "Old v1.2 slice (27 unit + 234 negative + 48 adversarial) is excluded from v1.11/M4 evidence and counts.",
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
