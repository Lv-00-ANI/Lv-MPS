#!/usr/bin/env python3
"""Prepare read-only-(other-write-area) copies of runners that hardcode RUNS_DIR.

M5 / M6a / M6c runners compute RUNS_DIR under their own audit directory and have
no --runs-dir option. To rerun them on the final tree WITHOUT writing to those
audit dirs, this script copies only run_all.py to /var/tmp/lv-mps-m9-tools/<M>/
and patches SCRIPT_DIR (to the original scripts dir, so imports/probes/config
still resolve) and RUNS_DIR (to the M9 rerun output dir). The original runner
files are never modified.

Usage (WSL):
  python3 audit/verification/v111/M9/scripts/prepare_rerun_runners.py
  LVMPS_M9_SRC_SCRIPTS=<orig scripts dir> LVMPS_M9_RUNS_DIR=<out dir> \
      python3 /var/tmp/lv-mps-m9-tools/m5/run_all.py --backend real-abi ...
"""
import os, sys, difflib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[5]
TOOLS = Path("/var/tmp/lv-mps-m9-tools")
SPECS = {
    "m5": ("m5", 'RUNS_DIR = os.path.join(M5_AUDIT, "runs")'),
    "m6a": ("m6a", 'RUNS_DIR = os.path.join(M6A_AUDIT, "runs")'),
    "m6c": ("m6c", 'RUNS_DIR = os.path.join(AUDIT, "runs")'),
}
def main():
    for name, (d, runs_line) in SPECS.items():
        src = ROOT / "tests" / "v111" / "independent" / d / "scripts" / "run_all.py"
        orig = src.read_text(encoding="utf-8")
        patched = orig.replace(
            "SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))",
            'SCRIPT_DIR = os.environ["LVMPS_M9_SRC_SCRIPTS"]', 1)
        if runs_line not in patched:
            print("ERROR: RUNS_DIR pattern not found for", name); return 1
        patched = patched.replace(runs_line, 'RUNS_DIR = os.environ["LVMPS_M9_RUNS_DIR"]', 1)
        if patched == orig:
            print("ERROR: no change for", name); return 1
        out = TOOLS / name / "run_all.py"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(patched, encoding="utf-8")
        print("wrote", out)
        for l in list(difflib.unified_diff(orig.splitlines(), patched.splitlines(), n=0))[:14]:
            print("  ", l)
    # M1/M2: original runners predate M7 (bridge_python.o in liblvmps_v111.a).
    # Their link lines lack CPython embed libs; copy + add the same
    # python3-config --embed --ldflags that M3/M4/M7v already use. No probe,
    # assertion, source or oracle is changed.
    LINK_OLD = '"-rdynamic", "-pthread", "-ldl", "-lm", "-o", binp]'
    LINK_NEW = ('"-rdynamic", "-pthread", "-ldl", "-lm"] + '
                '(sh(["python3-config", "--embed", "--ldflags"], timeout=15)["stdout"] or "").split() + ["-o", binp]')
    for name in ("m1", "m2"):
        src = ROOT / "tests" / "v111" / "independent" / name / "scripts" / "run_all.py"
        orig = src.read_text(encoding="utf-8")
        patched = orig.replace(
            "SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))",
            'SCRIPT_DIR = os.environ["LVMPS_M9_SRC_SCRIPTS"]', 1)
        if LINK_OLD not in patched:
            print("ERROR: link line not found for", name); return 1
        patched = patched.replace(LINK_OLD, LINK_NEW, 1)
        if patched == orig:
            print("ERROR: no change for", name); return 1
        out = TOOLS / name / "run_all.py"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(patched, encoding="utf-8")
        print("wrote", out)
        for l in list(difflib.unified_diff(orig.splitlines(), patched.splitlines(), n=0))[:16]:
            print("  ", l)
    return 0
if __name__ == "__main__":
    sys.exit(main())
