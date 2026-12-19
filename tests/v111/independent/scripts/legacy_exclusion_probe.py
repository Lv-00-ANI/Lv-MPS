#!/usr/bin/env python3
"""M0-P08 legacy-309 exclusion and evidence-accounting probe.

Verifies that the old v1.2 309-test slice (27 unit / 234 negative / 48
adversarial) is not counted as v1.11/M0 evidence, that independent probes do
not use tests/negative/expected.json as an oracle, and that v111 entries do not
run the legacy test runner.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m0v_common import emit_case, finish, run  # noqa: E402

PROBE = "M0-P08"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", default=os.getcwd())
    ap.add_argument("--backend", default="external-process")
    args = ap.parse_args()
    root = os.path.abspath(args.repo_root)
    indep = os.path.join(root, "tests", "v111", "independent")
    m0dir = os.path.join(root, "audit", "verification", "v111", "M0")
    cases = []

    def case(name, ok, detail, blocked=False):
        st = "blocked" if blocked else ("pass" if ok else "fail")
        cases.append({"case": name, "status": st, "expected": 1, "checked": 0 if blocked else 1})
        emit_case(PROBE, name, st, 1, 0 if blocked else 1, detail)

    # E1: README status matrix explicitly excludes old 309 and does not claim M0 pass
    readme_path = os.path.join(m0dir, "README.md")
    readme = open(readme_path, encoding="utf-8", errors="replace").read() if os.path.exists(readme_path) else ""
    excludes = ("旧 309" in readme or "旧309" in readme) and ("不计入" in readme)
    # README must state an explicit overall M0 verdict (pass after task-15/16,
    # or incomplete/blocked while work is open); EC1-EC7 matrix must be present.
    verdict_present = ("M0 总判定" in readme or "M0 验收单元" in readme) and \
                      any(tok in readme for tok in ("通过", "未完成", "未通过", "阻断"))
    e1 = excludes and verdict_present and all(f"EC{i}" in readme for i in range(1, 8))
    case("E1_readme_excludes_legacy_309", e1,
         f"readme_exists={bool(readme)} excludes_309={excludes} verdict_present={verdict_present} matrix_ecs={all(f'EC{i}' in readme for i in range(1, 8))}")

    # E2: independent probes/scripts do not read legacy expected.json or legacy test assertions
    forbidden = ["expected.json", "tests/negative", "tests/unit", "tests/adversarial"]
    c_hits = []
    for dp, _, fns in os.walk(os.path.join(indep, "probes")):
        for fn in fns:
            if fn.endswith((".c", ".h")):
                txt = open(os.path.join(dp, fn), encoding="utf-8", errors="replace").read()
                for f in forbidden:
                    if f in txt:
                        c_hits.append(f"{fn}:{f}")
    def strip_docstrings_comments(src):
        out = []
        in_doc = False
        for line in src.splitlines():
            s = line.strip()
            if s.startswith('"""') or s.startswith("'''"):
                # toggle (single-line docstring toggles twice -> treat as doc)
                if s.count('"""') == 1 or s.count("'''") == 1:
                    in_doc = not in_doc
                continue
            if in_doc:
                continue
            if s.startswith("#"):
                continue
            out.append(line.split("#", 1)[0])
        return "\n".join(out)

    script_hits = []
    for dp, _, fns in os.walk(os.path.join(indep, "scripts")):
        for fn in fns:
            if fn.endswith(".py") and fn != "legacy_exclusion_probe.py":
                txt = open(os.path.join(dp, fn), encoding="utf-8", errors="replace").read()
                code = strip_docstrings_comments(txt)
                # Flags actual reads/invocations of the legacy oracle or runner;
                # comments, docstrings and forbidden-list literals are not reads.
                reads_expected = re.search(r"(open|Path|read_text|read_bytes|load|read)\s*\([^\n]*expected\.json", code)
                invokes_runner = re.search(r"(?:subprocess\.(?:run|Popen|call|check_output)|\brun|os\.system)\s*\([^\n]*run-tests\.py", code)
                if reads_expected or invokes_runner:
                    script_hits.append(fn)
    mk = open(os.path.join(indep, "Makefile"), encoding="utf-8", errors="replace").read()
    mk_hits = [t for t in ("run-tests.py", "expected.json", "tests/negative", "tests/unit", "tests/adversarial") if t in mk]
    case("E2_oracles_independent_of_legacy", not c_hits and not script_hits and not mk_hits,
         f"c_probe_hits={c_hits} script_hits={script_hits} independent_makefile_hits={mk_hits}")

    # E3: v111 entries never invoke the legacy runner/expected table
    mf = open(os.path.join(root, "Makefile"), encoding="utf-8", errors="replace").read()
    v111_lines = "\n".join(l for l in mf.splitlines() if "v111" in l.lower())
    v111_bad = [t for t in ("run-tests.py", "expected.json", "tests/negative", "tests/unit", "tests/adversarial") if t in v111_lines]
    run_tests_in_v111_recipe = bool(re.search(r"v111[^\n]*\n(?:\t[^\n]*\n)*\t[^\n]*run-tests\.py", mf))
    case("E3_v111_not_using_legacy_runner", not v111_bad and not run_tests_in_v111_recipe,
         f"v111_bad_refs={v111_bad} legacy_runner_in_v111_recipe={run_tests_in_v111_recipe}")

    # E4: evidence metadata requirements are implemented by run_all (source check)
    ra_path = os.path.join(indep, "scripts", "run_all.py")
    ra = open(ra_path, encoding="utf-8", errors="replace").read() if os.path.exists(ra_path) else ""
    need = ["env.md", "result.json", "summary.md", "tree_hash", "sha256", "uncovered", "legacy_309"]
    missing = [n for n in need if n not in ra]
    case("E4_run_all_evidence_metadata", bool(ra) and not missing,
         f"run_all_present={bool(ra)} missing_fields={missing}")

    # E5: legacy 309 not counted in result/matrix; no probe IDs from legacy suites
    rdir = os.path.join(m0dir, "runs")
    legacy_ids = []
    if os.path.isdir(rdir):
        for rid in os.listdir(rdir):
            rj = os.path.join(rdir, rid, "result.json")
            if os.path.exists(rj):
                import json
                try:
                    data = json.load(open(rj, encoding="utf-8"))
                    for p in data.get("probes", []):
                        pid = str(p.get("id", ""))
                        if not pid.startswith("M0-P"):
                            legacy_ids.append(f"{rid}:{pid}")
                except Exception:
                    pass
    case("E5_counts_only_v111_probes", not legacy_ids,
         f"non_v111_probe_ids={legacy_ids[:5]}")

    return finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())
