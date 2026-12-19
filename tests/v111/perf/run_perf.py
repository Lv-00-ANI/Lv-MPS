#!/usr/bin/env python3
"""M8.B perf run orchestrator (run inside WSL Ubuntu).

Runs the real perf harness binaries in an existing BUILD dir, collects raw JSON
lines, strace -c syscall totals for a single-batch N vs 10N pair, and the static
reachability audit. Writes raw logs + summary.json under
tests/v111/perf/results/<run-id>/ (or --out-dir). No expected-value table is
used: every number is produced by the binaries / tools in this run.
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
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
HERE = os.path.dirname(os.path.abspath(__file__))

LATENCY_SCENARIOS = [
    ("gate_only", 4096, 4),
    ("gate_type", 2048, 4),
    ("gate_auth", 4096, 4),
    ("gate_type_auth", 2048, 4),
    ("auth_missing", 1024, 2),
    ("slow", 256, 2),
    ("strict_hot_slow", 2048, 2),
    ("change_rebind", 4096, 2),
    ("timer_overhead", 4096, 4),
]

OBS_SCENARIOS = [
    "gate_only", "gate_type", "gate_auth", "gate_type_auth",
    "auth_missing", "slow", "strict_hot_slow", "change_rebind",
]


def run(cmd, cwd=None, timeout=1800):
    t0 = time.time()
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, timeout=timeout)
    return {"cmd": cmd, "rc": p.returncode, "stdout": p.stdout,
            "stderr": p.stderr, "elapsed_s": round(time.time() - t0, 3)}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        while True:
            b = fh.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def cpu_model():
    try:
        with open("/proc/cpuinfo") as fh:
            for line in fh:
                if line.startswith("model name"):
                    return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "unknown"


def parse_strace_total(path):
    calls = 0
    errors = 0
    with open(path, errors="replace") as fh:
        for line in fh:
            s = line.strip()
            if s.endswith("total"):
                parts = s.split()
                if len(parts) >= 6:
                    calls = int(parts[-3])
                    errors = int(parts[-2])
                elif len(parts) >= 5:
                    calls = int(parts[-2])
                break
    return calls, errors


def parse_json_line(stdout, tag):
    for line in stdout.splitlines():
        line = line.strip()
        if line.startswith("{") and line.endswith("}"):
            try:
                return json.loads(line)
            except json.JSONDecodeError:
                continue
    raise RuntimeError("no JSON object from " + tag)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="/var/tmp/lv-mps-m8b")
    ap.add_argument("--run-id", default=None)
    ap.add_argument("--out-dir", default=None)
    ap.add_argument("--skip-latency", action="store_true")
    ap.add_argument("--skip-strace", action="store_true")
    ap.add_argument("--skip-static", action="store_true")
    args = ap.parse_args()

    run_id = args.run_id or ("m8b-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
    out = args.out_dir or os.path.join(HERE, "results", run_id)
    os.makedirs(out, exist_ok=True)
    perf = os.path.join(args.build, "v111", "perf")
    lat = os.path.join(perf, "m8_perf_bench_lat")
    obs = os.path.join(perf, "m8_perf_bench_obs")
    for p in (lat, obs):
        if not os.path.isfile(p):
            print("missing binary: " + p, file=sys.stderr)
            return 2
    cmds = []
    raw = []
    summary = {
        "run_id": run_id,
        "generated_at": datetime.datetime.now().isoformat(timespec="seconds"),
        "build": args.build,
        "env": {
            "platform": platform.platform(),
            "kernel": platform.release(),
            "python": platform.python_version(),
            "cpu_model": cpu_model(),
            "cpu_count": os.cpu_count(),
        },
        "binary_sha256": {"lat": sha256_file(lat), "obs": sha256_file(obs)},
        "results": {"latency": {}, "observe": {}, "control": {},
                    "syscalls": {}, "static": None},
        "all_ok": True,
    }
    for name in ("/proc/meminfo",):
        try:
            with open(name) as fh:
                for line in fh:
                    if line.startswith("MemTotal"):
                        summary["env"]["memtotal"] = line.split(":", 1)[1].strip()
        except OSError:
            pass
    try:
        r = run(["git", "rev-parse", "HEAD"], cwd=ROOT)
        summary["env"]["git_head"] = r["stdout"].strip()
        r = run(["git", "status", "--porcelain"], cwd=ROOT)
        summary["env"]["git_status_sha256"] = hashlib.sha256(r["stdout"].encode()).hexdigest()
    except Exception as exc:
        summary["env"]["git_error"] = str(exc)

    # ---- latency runs
    if not args.skip_latency:
        for name, iters, repeats in LATENCY_SCENARIOS:
            cmd = [lat, "--scenario", name, "--iters", str(iters),
                   "--repeats", str(repeats)]
            r = run(cmd)
            cmds.append(r)
            try:
                d = parse_json_line(r["stdout"], name)
            except Exception as exc:
                print("latency %s failed: %s rc=%s stderr=%s" % (name, exc, r["rc"], r["stderr"][-500:]), file=sys.stderr)
                return 3
            d["runner"] = {"rc": r["rc"], "elapsed_s": r["elapsed_s"]}
            summary["results"]["latency"][name] = d
            raw.append(d)
            if r["rc"] != 0 or d.get("failed_ops", 1) != 0:
                summary["all_ok"] = False

    # ---- observation runs (N and 10N)
    for name in OBS_SCENARIOS:
        for label, iters in (("N", 1024), ("10N", 10240)):
            cmd = [obs, "--scenario", name, "--observe", "--iters", str(iters)]
            r = run(cmd)
            cmds.append(r)
            try:
                d = parse_json_line(r["stdout"], name)
            except Exception as exc:
                print("observe %s %s failed: %s rc=%s stderr=%s" % (name, label, exc, r["rc"], r["stderr"][-500:]), file=sys.stderr)
                return 3
            d["runner"] = {"rc": r["rc"], "elapsed_s": r["elapsed_s"]}
            summary["results"]["observe"].setdefault(name, {})[label] = d
            raw.append(d)
            if r["rc"] != 0 or d.get("failed_ops", 1) != 0:
                summary["all_ok"] = False

    # ---- single-batch N vs 10N for gate_only and gate_auth (+ syscalls)
    for name in ("gate_only", "gate_auth"):
        for label, iters in (("N", 1024), ("10N", 10240)):
            cmd = [obs, "--scenario", name, "--observe", "--iters", str(iters),
                   "--batch-ops", "20000"]
            r = run(cmd)
            cmds.append(r)
            d = parse_json_line(r["stdout"], name + " single")
            d["runner"] = {"rc": r["rc"], "elapsed_s": r["elapsed_s"]}
            summary["results"]["observe"].setdefault(name + "__single", {})[label] = d
            raw.append(d)
            if r["rc"] != 0 or d.get("failed_ops", 1) != 0:
                summary["all_ok"] = False
            if not args.skip_strace:
                stf = os.path.join(out, "strace_%s_%s.txt" % (name, label))
                scmd = ["strace", "-c", "-f", "-o", stf] + cmd
                sr = run(scmd)
                cmds.append(sr)
                if sr["rc"] != 0 or not os.path.isfile(stf):
                    print("strace failed for %s %s: %s" % (name, label, sr["stderr"][-500:]), file=sys.stderr)
                    summary["all_ok"] = False
                    continue
                calls, errors = parse_strace_total(stf)
                summary["results"]["syscalls"].setdefault(name, {})[label] = {
                    "total_calls": calls, "errors": errors,
                    "strace_file": os.path.basename(stf),
                    "ops": d.get("ops"),
                    "obs_lock_calls": d.get("obs", {}).get("lock_calls"),
                    "obs_clock_calls": d.get("obs", {}).get("clock_calls"),
                }

    # ---- trace / control-meta runs
    trace_cmd = [obs, "--scenario", "gate_type_auth", "--observe",
                 "--iters", "100", "--trace", "--control-meta", "3"]
    r = run(trace_cmd)
    cmds.append(r)
    d = parse_json_line(r["stdout"], "trace control")
    d["runner"] = {"rc": r["rc"], "elapsed_s": r["elapsed_s"]}
    summary["results"]["control"]["trace_and_meta"] = d
    raw.append(d)
    if r["rc"] != 0:
        summary["all_ok"] = False
    ctrl_cmd = [obs, "--scenario", "gate_type_auth", "--observe",
                "--iters", "64", "--control-meta", "7"]
    r = run(ctrl_cmd)
    cmds.append(r)
    d = parse_json_line(r["stdout"], "meta control")
    d["runner"] = {"rc": r["rc"], "elapsed_s": r["elapsed_s"]}
    summary["results"]["control"]["meta_only"] = d
    raw.append(d)
    if r["rc"] != 0:
        summary["all_ok"] = False

    # ---- static reachability
    if not args.skip_static:
        archive = os.path.join(args.build, "v111", "liblvmps_v111.a")
        sj = os.path.join(out, "static-reach.json")
        r = run(["python3", os.path.join(HERE, "m8_static_reach.py"), archive,
                 "--json", sj])
        cmds.append(r)
        if r["rc"] != 0 or not os.path.isfile(sj):
            print("static reachability failed: " + r["stderr"][-500:], file=sys.stderr)
            summary["all_ok"] = False
        else:
            with open(sj) as fh:
                summary["results"]["static"] = json.load(fh)

    # ---- derived slopes
    derived = {}
    for name, pair in summary["results"]["observe"].items():
        if "N" not in pair or "10N" not in pair:
            continue
        a, b = pair["N"], pair["10N"]
        oa, ob = a.get("ops", 0), b.get("ops", 0)
        if oa == 0 or ob <= oa:
            continue
        oa_a, oa_b = a.get("obs", {}), b.get("obs", {})
        entry = {"ops_N": oa, "ops_10N": ob}
        for field in ("alloc_calls", "alloc_bytes", "lock_calls", "clock_calls",
                      "meta_events", "task_records", "slow_calls",
                      "fast_hooks", "admits", "rejects"):
            va, vb = oa_a.get(field, 0), oa_b.get(field, 0)
            entry[field] = {
                "N": va, "10N": vb,
                "per_op_N": round(va / oa, 6) if oa else None,
                "per_op_10N": round(vb / ob, 6) if ob else None,
                "delta_10N_minus_N": vb - va,
                "slope_per_op": round((vb - va) / (ob - oa), 9),
            }
        entry["all_ok"] = (a.get("ok_ops") == oa and b.get("ok_ops") == ob)
        derived[name] = entry
    summary["derived"] = derived

    with open(os.path.join(out, "summary.json"), "w") as fh:
        json.dump(summary, fh, indent=2, sort_keys=True)
    with open(os.path.join(out, "raw.jsonl"), "w") as fh:
        for d in raw:
            fh.write(json.dumps(d, sort_keys=True) + "\n")
    with open(os.path.join(out, "commands.json"), "w") as fh:
        json.dump(cmds, fh, indent=2, sort_keys=True)
    print("run_id=%s out=%s all_ok=%s" % (run_id, out, summary["all_ok"]))
    for name, d in summary["results"]["latency"].items():
        ls = d.get("latency_ns", {})
        print("LAT %-18s p50=%-7s p99=%-7s p999=%-8s max=%-8s n=%s" % (
            name, ls.get("p50"), ls.get("p99"), ls.get("p999"),
            ls.get("max"), ls.get("samples")))
    for name, e in derived.items():
        obs = e
        print("OBS %-18s alloc/op=%s lock/op=%s clock/op=%s meta/op=%s" % (
            name, obs["alloc_calls"]["per_op_10N"],
            obs["lock_calls"]["per_op_10N"], obs["clock_calls"]["per_op_10N"],
            obs["meta_events"]["per_op_10N"]))
    for name, e in summary["results"]["syscalls"].items():
        if "N" in e and "10N" in e:
            print("SYS %-18s N=%s 10N=%s" % (name, e["N"]["total_calls"], e["10N"]["total_calls"]))
    return 0 if summary["all_ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
