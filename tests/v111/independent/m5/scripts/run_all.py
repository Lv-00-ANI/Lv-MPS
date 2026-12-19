#!/usr/bin/env python3
"""M5 independent verification runner and evidence writer (task-64).

Backends:
  real-abi   build the v111 library + kernel plugin initial materials in a private
             BUILD, compile M5 probes against public headers only, run them, write
             append-only evidence under audit/verification/v111/M5/runs/<run-id>/.
  planning   static/independence + runner self-checks only; real ABI probes are
             recorded blocked. NEVER counts as acceptance.
"""
import argparse
import json
import os
import platform
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M5_INDEP = os.path.dirname(SCRIPT_DIR)
INDEP_DIR = os.path.dirname(M5_INDEP)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m5v_common as C  # noqa: E402

M5_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M5")
RUNS_DIR = os.path.join(M5_AUDIT, "runs")

EU_MAP = {
    "EU1 deps catalog / domain isolation / no bare name / resolution states": ["M5-P01"],
    "EU2 views/epoch/committed freeze/retiring/actual refs/refresh closure/proxy/cycle": ["M5-P02"],
    "EU3 plugin/dependencies extension host boundary": ["M5-P03"],
    "EU4 revocation unit/unique execution right/freeze barrier/independence/shared write": ["M5-P04"],
    "EU5 revocation ordering/pause/compensation/four columns/unknown/export-resume/real deps drain": ["M5-P05"],
    "EU7 optional hook absence fail-closed (compensate/isolate unavailable)": ["M5-P08", "M5-P09"],
    "EU6 static independence / scope honesty / runner self-check": ["M5-P06", "M5-P07"],
}

MPS_SLICE = {
    "MPS-03 服务解析保持域隔离": ["M5-P01", "M5-P02"],
    "MPS-09 只撤销指定贡献": ["M5-P04", "M5-P05", "M5-P08", "M5-P09"],
    "MPS-10 依赖视图在退出期间可追溯": ["M5-P02", "M5-P05"],
    "MPS-36 执行域视图/epoch 与子域视图隔离": ["M5-P01", "M5-P02"],
    "MPS-37 增量依赖刷新与身份敏感解析": ["M5-P01", "M5-P02"],
    "MPS-38 贡献记录与选择性撤销": ["M5-P04", "M5-P05", "M5-P08", "M5-P09"],
}

UNCOVERED = [
    "M5 仅为 MPS-03/09/10/36/37/38 的 M5 切片证据；不关闭任何 MPS 整项或 G 门，不宣称生产可用。",
    "M6a 效果记录/影子/逆/补偿本体由 M6a 独立验证承担；P04/P05 使用探针 effect 边界替身，不替代 M6a，不构成真实 effect 服务端到端证据。",
    "真实 lifecycle/outbox 集成、真实崩溃/断电/跨进程恢复、TSan/压力、M6c 多进程/隔离/更新不在本切片。",
    "resume 仅验证同服务内快照完整性/幂等/冲突；真正新服务实例/重启后 resume 与 resume 时重现 APPLIED 检测未由独立探针构造（见 report V-M5-01）。",
    "真实网络/GitHub/外部收据不覆盖（U2/U4）；补偿由探针脚本化钩子驱动。可选钩子缺失路径已由 P08/P09 覆盖；同域 OOB ENTRY_UNAVAILABLE 无适配器分支仍未独立构造。",
    "deps 扩展宿主 API 非公共 ABI；探针本地登记并黑盒调用；其生产接线（meta_loader OUTBOUND/instance_state/slots 桥接）待集成，不由本验证宣称完成。",
    "旧 309 项、旧预期表、实现方测试预期表不计入 M5 证据与计数。",
    "并发/压力/TSan 不在本验证；deps 并发由 M5 实现侧对抗测试与 M8 承担。",
]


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
        verdict = "fail"; reasons.append("probe timed out")
    if res.get("signal") is not None:
        verdict = "fail"; reasons.append(f"probe died by signal {res.get('signal')}")
    if res.get("start_error"):
        verdict = "fail"; reasons.append("probe start error")
    if res.get("rc") not in (0, 2) and verdict == "pass":
        verdict = "fail"; reasons.append(f"probe exit rc={res.get('rc')}")
    formula_ok = (checked == passes + failures) and (expected == checked + blocked)
    if expected == 0 or not formula_ok:
        verdict = "fail"; reasons.append("count formula / zero criteria")
    if checked == 0 and verdict == "pass":
        verdict = "fail"; reasons.append("zero checked criteria")
    if failures > 0:
        verdict = "fail"
    if verdict == "pass" and res.get("rc") != 0:
        verdict = "fail"; reasons.append("nonzero exit on pass")
    return {"id": pid, "name": name, "kind": "probe", "backend": backend, "raw": raw,
            "rc": res.get("rc"), "signal": res.get("signal"),
            "timed_out": bool(res.get("timed_out")),
            "start_error": bool(res.get("start_error", False)),
            "elapsed": round(res.get("elapsed", 0.0), 3),
            "expected": expected, "checked": checked, "passes": passes,
            "failures": failures, "blocked": blocked,
            "count_formula_ok": formula_ok, "verdict": verdict, "reasons": reasons,
            "binary_sha256": binary_sha, "cases": cases}


def made_entry(pid, name, kind, backend, raw, res, binary_sha=None):
    if kind == "probe":
        return probe_entry(pid, name, backend, raw, res, binary_sha)
    e = probe_entry(pid, name, backend, raw, res, None)
    e["kind"] = kind
    return e


def synthetic_blocked(pid, name, kind, detail, backend):
    return {"id": pid, "name": name, "kind": kind, "backend": backend, "raw": None,
            "rc": None, "signal": None, "timed_out": False, "start_error": False,
            "elapsed": 0.0, "expected": 1, "checked": 0, "passes": 0,
            "failures": 0, "blocked": 1, "count_formula_ok": True,
            "verdict": "blocked", "reasons": [detail], "binary_sha256": None,
            "cases": [{"probe": pid, "case": "probe.executed", "status": "blocked",
                       "expected": 1, "checked": 0, "detail": detail}]}


def load_registry():
    rows = []
    path = os.path.join(M5_INDEP, "config", "probes.conf")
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


def env_facts(libdir):
    def cap(cmd):
        r = C.run(cmd, timeout=20)
        return (r.get("stdout") or r.get("stderr") or "").strip().splitlines()[:1]
    facts = {"uname": platform.platform(), "python": platform.python_version()}
    for key, cmd in (("gcc", ["gcc", "--version"]), ("make", ["make", "--version"]),
                     ("git", ["git", "--version"]), ("uname_a", ["uname", "-a"])):
        lines = cap(cmd)
        facts[key] = lines[0] if lines else None
    return facts


def artefact_hashes(libdir, buildroot):
    out = {}
    for name in ("liblvmps_v111.a", "libcic.a"):
        p = os.path.join(libdir, "v111", name)
        if os.path.exists(p):
            out[name] = C.sha256_file(p)
    kdir = os.path.join(libdir, "v111", "kplug")
    if os.path.isdir(kdir):
        for n in sorted(os.listdir(kdir)):
            if n.endswith(".so"):
                out["kplug/" + n] = C.sha256_file(os.path.join(kdir, n))
    return out


def next_run_id(backend, tree):
    date = C.utc_now()[:10].replace("-", "")
    suffix = ("dirty-" + tree["tree_hash"]) if tree["dirty"] else "clean"
    prefix = f"{date}-{tree['commit'][:12]}-{suffix}-{backend}-"
    os.makedirs(RUNS_DIR, exist_ok=True)
    used = set()
    for n in os.listdir(RUNS_DIR):
        if n.startswith(prefix):
            try:
                used.add(int(n[len(prefix):]))
            except ValueError:
                pass
    i = 1
    while i in used:
        i += 1
    return prefix + f"{i:02d}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", choices=["real-abi", "planning"], default="planning")
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m5v")
    ap.add_argument("--run-id", default=None)
    args = ap.parse_args()
    backend = args.backend
    build_root = os.path.abspath(args.build_root)
    libdir = os.path.join(build_root, "lib")
    bindir = os.path.join(build_root, "bin")
    tree = C.git_info(ROOT)
    run_id = args.run_id or next_run_id(backend, tree)
    run_dir = C.ensure_new_run_dir(RUNS_DIR, run_id)
    os.makedirs(os.path.join(run_dir, "raw"), exist_ok=True)
    rows = load_registry()
    entries = []
    build_rc = None
    compile_rc = None
    if backend == "real-abi":
        bres = C.run(["make", "-j8", f"BUILD={libdir}", "v111-build", "v111-cic", "v111-plugins"],
                     cwd=ROOT, timeout=1800)
        write_log(run_dir, "build.log", bres,
                  f"make -j8 BUILD={libdir} v111-build v111-cic v111-plugins")
        build_rc = bres["rc"]
        cres = C.run(["bash", os.path.join(M5_INDEP, "scripts", "compile_check.sh"), libdir, bindir],
                     cwd=ROOT, timeout=600)
        write_log(run_dir, "compile.log", cres,
                  f"compile_check.sh {libdir} {bindir}")
        compile_rc = cres["rc"]
    for row in rows:
        pid = row["id"]
        if row["kind"] == "probe":
            if backend != "real-abi":
                entries.append(synthetic_blocked(pid, row["name"], "probe",
                    "planning backend: real ABI probe not executed", backend))
                continue
            exe = os.path.join(bindir, pid.lower())
            # binary name is the compile source stem, not the probe id
            stem = os.path.splitext(os.path.basename(row["source"]))[0]
            exe = os.path.join(bindir, stem)
            if not os.path.exists(exe):
                entries.append(synthetic_blocked(pid, row["name"], "probe",
                    "probe binary missing (compile failed?)", backend))
                continue
            env = {"M5_BACKEND": backend,
                   "M5_DEPS_PLUGIN": os.path.join(libdir, "v111", "kplug", "kplug_deps.so")}
            res = C.run([exe], cwd=ROOT, env=env, timeout=row["timeout"])
            raw = write_log(run_dir, pid + ".log", res, exe)
            entries.append(probe_entry(pid, row["name"], backend, os.path.relpath(raw, run_dir),
                                       res, C.sha256_file(exe)))
        else:
            script = os.path.join(M5_INDEP, row["source"])
            res = C.run([sys.executable, script, "--backend", backend], cwd=ROOT,
                        timeout=row["timeout"])
            raw = write_log(run_dir, pid + ".log", res, f"{sys.executable} {script} --backend {backend}")
            entries.append(made_entry(pid, row["name"], row["kind"], backend,
                                      os.path.relpath(raw, run_dir), res))
    totals = {k: sum(e[k] for e in entries) for k in ("expected", "checked", "passes", "failures", "blocked")}
    reasons = []
    if build_rc not in (None, 0):
        reasons.append(f"build rc={build_rc}")
    if compile_rc not in (None, 0):
        reasons.append(f"compile rc={compile_rc}")
    for e in entries:
        if e["verdict"] != "pass":
            reasons.append(f"{e['id']} verdict={e['verdict']}")
    if any(e["verdict"] == "blocked" for e in entries):
        reasons.append("blocked probes present (blocked is never pass)")
    pass_all = (not reasons) and totals["expected"] > 0 and totals["failures"] == 0 and totals["blocked"] == 0
    facts = env_facts(libdir)
    hashes = artefact_hashes(libdir, build_root)
    result = {"run_id": run_id, "backend": backend, "timestamp_utc": C.utc_now(),
              "tree": tree, "env": facts, "build_root": build_root,
              "build_rc": build_rc, "compile_rc": compile_rc,
              "artefact_sha256": hashes, "probes": entries, "totals": totals,
              "exit_criteria": {"pass": pass_all, "reasons": reasons},
              "eu_map": EU_MAP, "mps_slice": MPS_SLICE, "uncovered": UNCOVERED}
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    with open(os.path.join(run_dir, "env.md"), "w", encoding="utf-8") as f:
        f.write(f"# M5 run {run_id}\n\n")
        f.write(f"- backend: {backend}\n- timestamp_utc: {result['timestamp_utc']}\n")
        f.write(f"- commit: {tree['commit']} dirty={tree['dirty']} tree_hash={tree['tree_hash']}\n")
        for k, v in facts.items():
            f.write(f"- {k}: {v}\n")
        for k, v in hashes.items():
            f.write(f"- sha256 {k}: {v}\n")
        f.write(f"- build_rc: {build_rc} compile_rc: {compile_rc}\n")
    with open(os.path.join(run_dir, "summary.md"), "w", encoding="utf-8") as f:
        f.write(f"# M5 run summary: {run_id}\n\n")
        f.write(f"- backend: {backend}; tree_hash: {tree['tree_hash']}; commit: {tree['commit']}\n")
        f.write(f"- exit_criteria.pass: **{pass_all}**\n\n")
        f.write("| probe | verdict | expected | checked | passes | failures | blocked |\n|---|---|---|---|---|---|---|\n")
        for e in entries:
            f.write(f"| {e['id']} {e['name']} | {e['verdict']} | {e['expected']} | {e['checked']} | {e['passes']} | {e['failures']} | {e['blocked']} |\n")
        f.write(f"\nTotals: {json.dumps(totals)}\n\n")
        if reasons:
            f.write("Reasons:\n" + "\n".join("- " + r for r in reasons) + "\n")
    print(json.dumps({"run_id": run_id, "backend": backend, "totals": totals,
                      "exit_criteria": {"pass": pass_all, "reasons": reasons}}, ensure_ascii=False))
    return 0 if pass_all else 1


if __name__ == "__main__":
    sys.exit(main())
