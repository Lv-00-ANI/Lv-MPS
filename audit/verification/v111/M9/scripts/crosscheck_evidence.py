#!/usr/bin/env python3
"""M9 evidence cross-check (read-only), REV 1.0.

Reads evidence-matrix.json and the signoff/rerun result.json files it references;
verifies existence, counts, tree/lib identity, M8 findings, final4 rerun results
and known consistency findings. Does NOT rebuild anything or modify M0-M8.

Run (WSL): python3 audit/verification/v111/M9/scripts/crosscheck_evidence.py
Exit 0 = all hard checks pass and expected open findings are recorded.
"""
import json, sys, hashlib
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
M9 = SCRIPTS.parent
V111 = M9.parent
ROOT = V111.parents[2]
MATRIX = M9 / "evidence-matrix.json"
FINAL4_LIB = "280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f"
EXPECTED_STATUS = {"pass": 0, "partial": 48, "blocked": 2, "uncovered": 4}
EXPECTED_UNCOVERED = {"MPS-20", "MPS-22", "MPS-24", "MPS-28"}
EXPECTED_BLOCKED = {"MPS-12", "MPS-48"}
M5_SLICE_KEYS = {"MPS-03", "MPS-09", "MPS-10", "MPS-36", "MPS-37", "MPS-38"}
RERUN_EXPECT = {  # milestone -> (expected, checked, passes, blocked, failures, non-pass probes)
    "M0": (132, 131, 128, 1, 3, {"M0-P05", "M0-P06", "M0-P07", "M0-P10"}),
    "M1": (201, 201, 199, 0, 2, {"M1-P01"}),
    "M2": (287, 287, 287, 0, 0, set()),
    "M3": (540, 540, 540, 0, 0, set()),
    "M4": (460, 460, 460, 0, 0, set()),
    "M5": (311, 311, 311, 0, 0, set()),
    "M6a": (242, 242, 242, 0, 0, set()),
    "M6b": (442, 442, 442, 0, 0, set()),
    "M6c": (192, 191, 191, 1, 0, {"M6c-P06"}),
    "M7": (363, 363, 363, 0, 0, set()),
}

def probe_counts(result):
    te = tc = tp = tb = tf = 0
    probes = result.get("probes") or []
    for p in probes:
        te += int(p.get("expected", 0)); tc += int(p.get("checked", 0))
        tp += int(p.get("passes", p.get("pass", 0)) or 0)
        tb += int(p.get("blocked", 0)); tf += int(p.get("failures", p.get("fail", 0)) or 0)
    return te, tc, tp, tb, tf, probes

def main():
    ok = True
    def check(cond, msg):
        nonlocal ok
        print(("PASS " if cond else "FAIL ") + msg)
        if not cond: ok = False

    m = json.loads(MATRIX.read_text(encoding="utf-8"))
    mps = m["mps"]; by_id = {x["id"]: x for x in mps}
    print("== matrix ==")
    check(len(mps) == 54 and sorted(by_id) == [f"MPS-{i:02d}" for i in range(1, 55)], "54 MPS rows MPS-01..MPS-54 present")
    counts = {k: sum(1 for x in mps if x["status"] == k) for k in EXPECTED_STATUS}
    check(counts == EXPECTED_STATUS, f"status counts {counts}")
    check({x["id"] for x in mps if x["status"] == "uncovered"} == EXPECTED_UNCOVERED, "uncovered set = MPS-20/22/24/28")
    check({x["id"] for x in mps if x["status"] == "blocked"} == EXPECTED_BLOCKED, "blocked set = MPS-12/48")
    check(all(x["status"] != "pass" for x in mps), "no MPS whole item is pass")

    print("\n== original signoff runs (process evidence) ==")
    total_pass = 0
    for key, r in m["runs"]["original"].items():
        d = V111 / r["dir"]
        for fn in ("result.json", "summary.md", "env.md"):
            check((d / fn).is_file(), f"orig {key}: {fn} exists")
        j = json.loads((d / "result.json").read_text(encoding="utf-8"))
        check(r["lib"] in json.dumps(j), f"orig {key}: lib SHA {r['lib'][:12]}... present")
        te, tc, tp, tb, tf, probes = probe_counts(j)
        check((te, tc, tp, tb, tf) == (r["expected"], r["checked"], r["passed"], r["blocked"], r["failed"]),
              f"orig {key}: counts {te}/{tc}/{tp}/{tb}/{tf}")
        check(len(probes) == r["probes"], f"orig {key}: probe count {len(probes)}")
        total_pass += tp
        tree = j.get("tree_hash") or (j.get("target") or {}).get("tree_hash") or (j.get("tree") or {}).get("tree_hash")
        check(tree == r["tree"], f"orig {key}: tree_hash {tree} == {r['tree']}")
        nonpass = [p.get("id", "?") for p in probes if (p.get("verdict") or p.get("status")) != "pass"]
        expect_nonpass = {"M0": {"M0-P05"}, "M6c": {"M6c-P06"}}.get(key, set())
        check(set(nonpass) == expect_nonpass, f"orig {key}: non-pass probes {nonpass}")
    check(total_pass == 3202, f"orig total independent passing cases = {total_pass} (expected 3202)")

    print("\n== final4 unified reruns (M9/reruns) ==")
    rerun = m["runs"]["final4_rerun"]
    for key in ["M0","M1","M2","M3","M4","M5","M6a","M6b","M6c","M7"]:
        r = rerun[key]; d = V111 / r["dir"]
        jf = d / "result.json"
        check(jf.is_file(), f"rerun {key}: result.json exists ({r['dir']})")
        if not jf.is_file(): continue
        j = json.loads(jf.read_text(encoding="utf-8"))
        check(FINAL4_LIB in json.dumps(j), f"rerun {key}: lib SHA = final4 280ec15c... present")
        te, tc, tp, tb, tf, probes = probe_counts(j)
        exp = RERUN_EXPECT[key]
        check((te, tc, tp, tb, tf) == exp[:5], f"rerun {key}: counts {te}/{tc}/{tp}/{tb}/{tf} expected {exp[:5]}")
        nonpass = {p.get("id") or p.get("probe") for p in probes if (p.get("verdict") or p.get("status")) != "pass"}
        check(nonpass == exp[5], f"rerun {key}: non-pass probes {sorted(nonpass)}")
        tree = j.get("tree_hash") or (j.get("target") or {}).get("tree_hash") or (j.get("tree") or {}).get("tree_hash")
        print(f"INFO rerun {key}: tree_hash={tree}")
        if key == "M6c":
            fr = j.get("freeze", {})
            check(fr.get("all_match") is True and fr.get("checked") == 15, f"rerun M6c: freeze all_match=true checked=15 ({fr})")
            check("P06" in (j.get("raw_p06") or "") or any((p.get("id")=="M6c-P06" and p.get("verdict")=="blocked") for p in probes), "rerun M6c: P06 blocked retained")
        if key == "M0":
            p06 = [p for p in probes if p.get("id") == "M0-P06"][0]
            check(p06.get("verdict") == "error", "rerun M0: P06 recorded error/timeout (not pass)")
            p07 = [p for p in probes if p.get("id") == "M0-P07"][0]
            p10 = [p for p in probes if p.get("id") == "M0-P10"][0]
            check(p07.get("verdict") == "fail" and p10.get("verdict") == "fail", "rerun M0: P07/P10 recorded fail (stale-probe drift, not implementation fail)")
        if key == "M1":
            check(j.get("exit_criteria", {}).get("EU1 初始材料与启动根") == "失败", "rerun M1: EU1 fail recorded")
            mps_slice = j.get("mps_slice") or {}
            check(all(v == "通过" for v in mps_slice.values()) and len(mps_slice) == 10,
                  "rerun M1: result mps_slice still marks 10 MPS pass despite EU1 fail -> runner metadata inconsistency (documented; not used as pass)")
        if key == "M2":
            check(all((p.get("verdict") or p.get("status")) == "pass" for p in probes), "rerun M2 compat: all 11 probes pass")
    check((V111 / rerun["M2"]["dir"] / "result.json").is_file(), "M2 compat runner run present")

    print("\n== M8 signoff ==")
    r8 = m["runs"]["m8"]; d8 = V111 / r8["dir"]
    j8 = json.loads((d8 / "result.json").read_text(encoding="utf-8"))
    te, tc, tp, tb, tf, probes = probe_counts(j8)
    check((te, tc, tp, tb, tf) == (113, 113, 110, 0, 3), f"M8 counts {te}/{tc}/{tp}/{tb}/{tf} == 113/113/110/0/3")
    check(j8.get("freeze", {}).get("all_match") is True and j8.get("freeze", {}).get("checked") == 15, "M8 freeze 15/15 all_match=true")
    check(j8.get("exit_criteria", {}).get("all_pass") is False and j8.get("exit_criteria", {}).get("mps17_pass") is False, "M8 all_pass=false and mps17_pass=false")
    check(j8.get("exit_criteria", {}).get("budget_declared") is False, "M8 budget_declared=false (U9)")
    check(j8.get("eu", {}).get("EU3 hot-path runtime cost observation (alloc/syscall/lock/clock/latency) (O2)") == "fail", "M8 EU3 fail")
    check(j8.get("eu", {}).get("EU7 static reachability and applicability honesty (O2.3/O2.7)") == "fail", "M8 EU7 fail")
    mm = j8.get("mps_slice", {})
    def m8v(prefix): return next((v for k, v in mm.items() if k.startswith(prefix)), None)
    check(m8v("MPS-02") == "pass" and m8v("MPS-07") == "pass" and m8v("MPS-12") == "pass" and m8v("MPS-51") == "pass", "M8 slices: MPS-02/07/12/51 pass")
    check("observations_only" in str(m8v("MPS-17")) and "not pass" in str(m8v("MPS-17")), "M8 MPS-17 observations_only (not pass)")
    check(m8v("MPS-48") == "not_executed", "M8 MPS-48 not_executed")

    print("\n== consistency findings ==")
    old = json.loads((V111 / "M5/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-03/result.json").read_text(encoding="utf-8"))
    old_keys = {k.split()[0] for k in old.get("mps_slice", {})}
    check("MPS-07" in old_keys, f"historical M5 run-03 mps_slice mislabeled (contains MPS-07): {sorted(old_keys)}")
    m5 = json.loads((V111 / m["runs"]["original"]["M5"]["dir"] / "result.json").read_text(encoding="utf-8"))
    m5_keys = {k.split()[0] for k in m5.get("mps_slice", {})}
    check(m5_keys == M5_SLICE_KEYS, f"M5 signoff-of-record mps_slice = {sorted(m5_keys)}")
    check(m5.get("exit_criteria", {}).get("pass") is True and m5.get("totals", {}).get("passes") == 311, "M5 signoff-of-record 311/311 exit pass=true")
    m4readme = (V111 / "M4/README.md").read_text(encoding="utf-8")
    check("fe740343-real-abi-06" in m4readme, "M4 README still cites pre-freeze run-06 (documented stale; exit review uses 897efd74)")
    m6c = json.loads((V111 / m["runs"]["original"]["M6c"]["dir"] / "result.json").read_text(encoding="utf-8"))
    check(m6c["mps"].get("MPS-12 control process separable from instances (M6c slice)") == "blocked" and m6c["mps"].get("MPS-48 meta-process rebuild and recovery binding (M6c slice)") == "blocked", "original M6c mps: MPS-12/MPS-48 blocked")

    print("\n== evidence paths / freeze file ==")
    missing = []
    for x in mps:
        for sl in x["slices"]:
            p = sl["evidence_path"].split("（")[0]
            if not (ROOT / p).is_file(): missing.append((x["id"], p))
    check(not missing, f"all matrix slice evidence paths exist (missing={missing})")
    ff = (M9 / "freeze-sha-final4.txt").read_text(encoding="utf-8")
    entries = [l for l in ff.splitlines() if l.strip() and not l.startswith("#")]
    check(len(entries) == 15 and entries[0].split()[0] == FINAL4_LIB, f"freeze-sha-final4.txt has 15 entries incl. final4 lib ({len(entries)})")

    print("\n== gates ==")
    gates = {
      "G1": ["MPS-21","MPS-28","MPS-30"], "G2": ["MPS-01","MPS-02","MPS-03","MPS-04","MPS-22","MPS-25","MPS-26","MPS-36","MPS-37"],
      "G3": ["MPS-29","MPS-35","MPS-41","MPS-42","MPS-43","MPS-44","MPS-50","MPS-51"], "G4": ["MPS-05","MPS-06","MPS-07","MPS-20","MPS-23","MPS-27","MPS-33","MPS-34","MPS-39","MPS-40","MPS-45","MPS-46"],
      "G5": ["MPS-08","MPS-09","MPS-14","MPS-15","MPS-16","MPS-18","MPS-38","MPS-52","MPS-53","MPS-54"], "G6": ["MPS-10","MPS-11","MPS-12","MPS-13","MPS-24","MPS-47","MPS-48"],
      "G7": ["MPS-17","MPS-19","MPS-31","MPS-32","MPS-49"]}
    allids = sorted(i for v in gates.values() for i in v)
    check(len(allids) == 54 and len(set(allids)) == 54, "gate map covers 54 unique MPS")
    for gname, ids in gates.items():
        check(all(by_id[i]["status"] != "pass" for i in ids), f"{gname}: no pass -> gate not closable")
    print("\nRESULT:", "ALL CHECKS PASS" if ok else "FAILURES PRESENT")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
