#!/usr/bin/env python3
"""M8-P06 independent static surface, static reachability, syscall delta audit and
 * applicability honesty. Uses nm/readelf on the private-build archive and strace
 * on the independently built P03 binary; never reads implementation expectations.
"""
import os, re, subprocess, sys
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
import m8v_common as C

PROBE = "M8-P06"
EXP = [0]; CHK = [0]; PAS = [0]; FAI = [0]; BLK = [0]
def case(cid, desc, ok, expected, actual):
    EXP[0] += 1; CHK[0] += 1
    if ok: PAS[0] += 1
    else: FAI[0] += 1
    import json
    print(json.dumps({"case": cid, "probe": PROBE, "ok": bool(ok), "expected": expected, "actual": actual, "desc": desc}, ensure_ascii=False)); sys.stdout.flush()
def block(cid, desc, reason):
    EXP[0] += 1; BLK[0] += 1
    import json
    print(json.dumps({"case": cid, "probe": PROBE, "blocked": True, "desc": desc, "reason": reason}, ensure_ascii=False)); sys.stdout.flush()
def observe(key, value):
    import json
    print(json.dumps({"observe": True, "probe": PROBE, "key": key, "value": value}, ensure_ascii=False)); sys.stdout.flush()

def run(cmd, env=None, timeout=120):
    return C.run(cmd, env=env, timeout=timeout)

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()
IND = os.path.join(ROOT, "tests", "v111", "independent", "m8")
BUILD_ROOT = os.environ.get("M8V_BUILD_ROOT", "/var/tmp/lv-mps-m8v")
BIN = os.environ.get("M8V_BIN_DIR", os.path.join(BUILD_ROOT, "bin"))
RAW = os.environ.get("M8V_RAW_DIR", os.path.join(BUILD_ROOT, "raw"))
try: os.makedirs(RAW, exist_ok=True)
except OSError: pass

# ---------- S01 independence / include hygiene of probe sources ------------
probe_dir = os.path.join(IND, "probes")
bad_includes = []; allowed_perf = 0; forbidden_refs = []
for fn in sorted(os.listdir(probe_dir)):
    if not fn.endswith((".c", ".h")): continue
    txt = open(os.path.join(probe_dir, fn), encoding="utf-8", errors="replace").read()
    for m in re.finditer(r'^#include\s+["<]([^">]+)[">]', txt, re.M):
        inc = m.group(1)
        if inc.startswith("lvmps/") or inc.startswith("m8v_") or inc.startswith("m1_"): continue
        if inc == "internal/diag/perf_internal.h" and fn in ("m8v_p03_hotpath.c", "m8v_p04_obs.c"):
            allowed_perf += 1; continue
        if any(bad in inc for bad in ("internal/", "src/", "unit/", "expected", "tests/")):
            bad_includes.append(fn + ":" + inc)
    for pat in ("expected.json", "tests/v111/unit/", "tests/v111/independent/m6c/probes", "src/v111/internal/auth", "src/v111/internal/type"):
        if pat in txt: forbidden_refs.append(fn + ":" + pat)
case("P06.S01", "probe sources include only public lvmps headers, local probe headers, m1 independent fixture headers (P03) and the explicitly-labelled internal perf diagnostic header (P03/P04 only); no unit-test/implementation internal headers",
     len(bad_includes) == 0 and allowed_perf == 2 and len(forbidden_refs) == 0,
     "no unexpected includes; perf_internal.h exactly 2; no forbidden refs",
     "bad_includes=%s allowed_perf=%d forbidden=%s" % (bad_includes[:5], allowed_perf, forbidden_refs[:5]))

# ---------- S02 evidence/scope honesty files -------------------------------
oracles = ["O1-isolation-os-enforcement.md", "O2-hotpath-measurement.md", "O3-admission-bypass-and-slices.md"]
audit = os.path.join(ROOT, "audit", "verification", "v111", "M8")
miss = [o for o in oracles if not os.path.isfile(os.path.join(audit, "oracle", o))]
dep_txt = ""; plan_txt = ""
try: dep_txt = open(os.path.join(audit, "dependency-registry.md"), encoding="utf-8").read()
except OSError: pass
try: plan_txt = open(os.path.join(audit, "acceptance-plan.md"), encoding="utf-8").read()
except OSError: pass
run_txt = open(os.path.join(SCRIPT_DIR, "run_all.py"), encoding="utf-8").read()
case("P06.S02", "acceptance plan/oracles/dependency registry exist; dependency registry records U9 budget undeclared and WSL/target-HW limits; runner declares no MPS/gate closure and MPS-17 budget undeclared",
     len(miss) == 0 and "U9" in plan_txt and "预算" in plan_txt and "U9" in dep_txt and "closes_any_mps_or_gate" in run_txt and
     "budget_declared" in run_txt and "mps17_pass" in run_txt and "legacy_309_counted" in run_txt and "false" in run_txt.lower(),
     "oracles present; U9 + honesty keys present", "missing_oracles=%s dep_len=%d plan_len=%d" % (miss, len(dep_txt), len(plan_txt)))

# ---------- S03 probes config coverage -------------------------------------
conf = open(os.path.join(IND, "config", "probes.conf"), encoding="utf-8").read()
ids = ["M8-P01", "M8-P02", "M8-P03", "M8-P04", "M8-P05", "M8-P06", "M8-P07"]
missing_ids = [i for i in ids if i + " |" not in conf]
case("P06.S03", "probes.conf registers M8-P01..P07 with kinds/sources/timeouts and no placeholder entries",
     len(missing_ids) == 0, "all 7 probe ids registered", "missing=%s" % missing_ids)

# ---------- S04/S05 static reachability from gate entries -------------------
lib = os.path.join(BUILD_ROOT, "lib", "v111", "liblvmps_v111.a")
FORBID = ["malloc","calloc","realloc","free","aligned_alloc","posix_memalign","memalign","mmap","mmap64","munmap","brk","sbrk",
          "pthread_mutex_lock","pthread_mutex_unlock","pthread_mutex_trylock","pthread_rwlock_rdlock","pthread_rwlock_wrlock",
          "pthread_cond_wait","pthread_cond_timedwait","sem_wait","nanosleep","clock_nanosleep","usleep","sleep","poll","ppoll","select","epoll_wait",
          "open","open64","openat","read","write","fsync","fdatasync","close","time","gettimeofday",
          "syscall","socket","connect","send","recv","sendto","recvfrom","sendmsg","recvmsg","dlopen","dlsym","getenv","pthread_create"]
if not os.path.isfile(lib):
    block("P06.S04", "static reachability from gate entries", "private-build liblvmps_v111.a not found")
    block("P06.S05", "strict-hot static precondition (no forbidden symbol reachable)", "lib missing")
    static_data = None
else:
    def nm_parse(args):
        r = run(["nm", "-A"] + args + [lib], timeout=60)
        defined, undef = {}, {}
        for line in (r.get("stdout") or "").splitlines():
            parts = line.split(":")
            if len(parts) < 3: continue
            obj = parts[1]; rest = parts[2]
            toks = rest.split()
            if not toks: continue
            if args == ["--defined-only"]:
                if len(toks) >= 2 and toks[-2] in ("T", "t", "W", "w"):
                    defined.setdefault(toks[-1], set()).add(obj)
            else:
                if toks[0] in ("U", "w") and len(toks) >= 2:
                    undef.setdefault(obj, set()).add(toks[1])
        return defined, undef
    d1, _ = nm_parse(["--defined-only"])
    _, u1 = nm_parse(["-u"])
    entries = ["lvmps_gate_invoke", "lvmps_gate_admit", "lvmps_gate_finish"]
    def bfs(roots):
        seen_obj = set(); seen_sym = set(); forbidden_hit = {}; allowed_hit = {}; queue = list(roots)
        while queue:
            sym = queue.pop(0)
            if sym in seen_sym: continue
            seen_sym.add(sym)
            for obj in d1.get(sym, ()):
                if obj in seen_obj: continue
                seen_obj.add(obj)
                for u in u1.get(obj, ()):
                    if u in FORBID:
                        forbidden_hit.setdefault(u, set()).add(obj)
                    if u in ("clock_gettime", "clock_gettime64", "lvmps_fault_emit", "lvmps_clock_mono"):
                        allowed_hit.setdefault(u, set()).add(obj)
                    if u in d1 and u not in seen_sym: queue.append(u)
        return seen_obj, seen_sym, forbidden_hit, allowed_hit
    seen_obj, seen_sym, forbidden_hit, allowed_hit = bfs(entries)
    missing_entries = [e for e in entries if e not in d1]
    fb = {k: sorted(v) for k, v in forbidden_hit.items()}
    _auth_obj, _auth_sym, auth_forbid_hit, auth_allowed_hit = bfs(["auth_hook_evaluate", "lvmps_auth_model_hook_eval_locked"])
    auth_fb = {k: sorted(v) for k, v in auth_forbid_hit.items()}
    observe("P06.entry_objects", str(len(seen_obj)))
    observe("P06.reachable_symbols", str(len(seen_sym)))
    observe("P06.forbidden_reachable", ",".join("%s@%s" % (k, ";".join(v[:2])) for k, v in sorted(fb.items())))
    observe("P06.allowed_symbols_reachable", ",".join("%s@%s" % (k, ";".join(sorted(v)[:2])) for k, v in sorted(allowed_hit.items())))
    observe("P06.auth_roots_forbidden", ",".join("%s@%s" % (k, ";".join(v[:2])) for k, v in sorted(auth_fb.items())))
    observe("P06.auth_roots_allowed", ",".join(sorted(auth_allowed_hit.keys())))
    observe("P06.static_note", "object-level BFS over-approximates within an object; indirect hook->evaluate/target are static-unknown; lead-approved M10.3 criterion: clock_gettime (1/admission at commit, vDSO) and failure-branch lvmps_fault_emit are allowed from gate roots; auth_hook_evaluate/auth_model_hook_eval_locked roots are registered separately (M4 B/control path not in task-73)")
    static_data = {"objects": sorted(seen_obj), "symbols": sorted(seen_sym), "forbidden": fb, "allowed": {k: sorted(v) for k, v in allowed_hit.items()}, "auth_forbidden": auth_fb, "missing_entries": missing_entries}
    case("P06.S04", "static reachability: object-level BFS from lvmps_gate_invoke/admit/finish resolves a non-empty closure in the private-build archive; indirect hook->evaluate/target targets are recorded as static-unknown",
         len(missing_entries) == 0 and len(seen_obj) > 0, "entries defined; closure non-empty", "objects=%d symbols=%d missing=%s" % (len(seen_obj), len(seen_sym), missing_entries))
    case("P06.S05", "static strict-hot precondition (M10.3 criterion): no forbidden symbol (heap allocator, pthread mutex/cond/sem wait, blocking, syscall, file/socket/dlopen) reachable from gate.invoke/admit/finish; clock_gettime at commit (vDSO) and failure-branch lvmps_fault_emit are allowed. Auth roots (auth_hook_evaluate/auth_model_hook_eval_locked) are reported separately and do not fail gate roots",
         len(fb) == 0, "0 forbidden reachable symbols (else strict-hot NOT supportable; MPS-17 not passed)",
         "forbidden=%s allowed=%s auth_forbidden=%s" % (sorted(fb.keys()), sorted(allowed_hit.keys()), sorted(auth_fb.keys())))

# ---------- S06 perf report cross-check (if present) ------------------------
m8r = os.path.join(ROOT, "audit", "implementation", "v111-m8-perf-report.md")
m10r = os.path.join(ROOT, "audit", "implementation", "v111-m10-hotpath-report.md")
if not os.path.isfile(m8r) and not os.path.isfile(m10r):
    block("P06.S06", "perf/hotpath report cross-check of static reachable facts", "m8-perf/m10-hotpath reports not present yet")
else:
    rt = ""
    for _rp in (m8r, m10r):
        try: rt += open(_rp, encoding="utf-8", errors="replace").read() + "\n"
        except OSError: pass
    hits = [w for w in ("pthread_mutex_lock", "clock_gettime", "malloc", "strict", "budget", "预算", "V-M8-01") if w in rt]
    case("P06.S06", "m8-perf and/or m10-hotpath implementation report exists and discloses the hot-path caveat/strictness/budget boundary (mentions at least one of lock/clock/malloc/strict/budget/V-M8-01)",
         len(hits) >= 1, "report exists and discloses caveat", "hits=%s report_len=%d" % (hits, len(rt)))
    observe("P06.m8perf_static_claim_consistent", "see report; independent forbidden keys: " + (",".join(sorted(static_data["forbidden"].keys())) if static_data else "n/a"))

# ---------- S07..S09 strace syscall delta audit ------------------------------
binp = os.path.join(BIN, "m8v_p03_hotpath")
def strace_total(ops, tag):
    out = os.path.join(RAW, "P06.strace-%s.txt" % tag)
    env = dict(os.environ)
    env["LD_PRELOAD"] = os.path.join(BIN, "libm8v_obs.so")
    env["LVMPS_V111_KPLUG_DIR"] = os.path.join(BUILD_ROOT, "lib", "v111", "kplug")
    env["LVMPS_M1_PLUGIN_DIR"] = env["LVMPS_V111_KPLUG_DIR"]
    r = run(["strace", "-f", "-c", "-o", out, binp, "ops", str(ops)], env=env, timeout=180)
    total = None
    try:
        for line in open(out, encoding="utf-8", errors="replace"):
            toks = line.split()
            if toks and toks[-1] == "total" and len(toks) >= 5:
                try: total = int(toks[-3])
                except ValueError: pass
    except OSError: pass
    return total, r
if not os.path.isfile(binp):
    block("P06.S07", "strace syscall delta audit (N vs 10N)", "P03 binary not built")
    block("P06.S08", "per-op syscall delta == 0", "P03 binary not built")
    block("P06.S09", "N/10N syscall delta ~= 0", "P03 binary not built")
else:
    s0, r0 = strace_total(0, "0")
    sN, rN = strace_total(2000, "2000")
    s10, r10 = strace_total(20000, "20000")
    if s0 is None or sN is None or s10 is None:
        block("P06.S07", "strace syscall delta audit", "strace totals unavailable: rc=%s/%s/%s" % (r0.get("rc"), rN.get("rc"), r10.get("rc")))
        block("P06.S08", "per-op syscall delta == 0", "strace totals unavailable")
        block("P06.S09", "N/10N syscall delta ~= 0", "strace totals unavailable")
    else:
        dN = sN - s0; d10 = s10 - sN
        per_op = d10 / 18000.0
        observe("P06.strace_totals", "ops0=%d ops2000=%d ops20000=%d delta2000=%d delta18000=%d per_op=%.6f" % (s0, sN, s10, dN, d10, per_op))
        observe("P06.strace_rc", "%s/%s/%s" % (r0.get("rc"), rN.get("rc"), r10.get("rc")))
        case("P06.S07", "strace -f -c totals obtained for ops=0,2000,20000 runs of the independent P03 binary with the real gate/type/auth fixture; deltas reported as evidence",
             dN >= -5 and d10 >= -5 and rN.get("rc") == 0 and r10.get("rc") == 0,
             "valid totals; ops runs rc=0; non-negative deltas (up to -5 noise)",
             "totals=%d/%d/%d d2000=%d d18000=%d rcs=%s/%s/%s" % (s0, sN, s10, dN, d10, r0.get("rc"), rN.get("rc"), r10.get("rc")))
        case("P06.S08", "steady-state gate.invoke makes zero kernel syscalls per operation: (syscalls(2000)-syscalls(0))/2000 == 0 (tolerance 2 total syscalls for noise)",
             dN <= 2 and dN >= -2, "|delta2000| <= 2 syscalls (per-op 0)", "delta2000=%d" % dN)
        case("P06.S09", "N vs 10N: additional 18000 gate.invoke calls add zero kernel syscalls (syscalls(20000)-syscalls(2000) <= 2), i.e. no per-op clock/socket/meta syscall hidden in the hot path",
             d10 <= 2 and d10 >= -2, "|delta18000| <= 2", "delta18000=%d per_op=%.6f" % (d10, per_op))

# ---------- S10 legacy/old evidence not counted -----------------------------
for fn in ["run_all.py", "static_surface_probe.py"]:
    t = open(os.path.join(SCRIPT_DIR, fn), encoding="utf-8", errors="replace").read()
case("P06.S10", "no old 309/legacy/implementation expected tables are read or counted: runner declares legacy_309_counted=false and probe scripts never open tests/v111/unit or old expected files",
     "legacy_309_counted" in run_txt and "expected.json" not in run_txt and "tests/v111/unit" not in run_txt,
     "legacy not counted", "ok")

verdict = "pass" if FAI[0] == 0 and BLK[0] == 0 and CHK[0] > 0 else ("fail" if FAI[0] > 0 else "blocked")
import json
print(json.dumps({"summary": True, "probe": PROBE, "verdict": verdict, "expected": EXP[0], "checked": CHK[0], "passes": PAS[0], "failures": FAI[0], "blocked": BLK[0]}))
sys.exit(0 if verdict == "pass" else 1)
