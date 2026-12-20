#!/usr/bin/env python3
"""Standalone WP-05 runner self-test (no ABI build). Requires the compiled
wp05_child fixture; used for development smoke checks and for inspecting the
MPS-16 main-gate evidence names without a full run."""
import argparse
import json
import os
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
RUNNER_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "runner"))
sys.path.insert(0, RUNNER_DIR)
import wp05_runner as R  # noqa: E402
import wp05_selftest as ST  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--child", required=True)
    ap.add_argument("--tmp-dir", default="/var/tmp/wp05-selftest-tmp")
    args = ap.parse_args()
    cases = ST.run_selftests(args.child, args.tmp_dir)
    env = R.evaluate_cases("wp05-runner-selftest", cases)
    for c in cases:
        print(json.dumps(c, ensure_ascii=False))
    print(json.dumps(dict(env, summary=True), ensure_ascii=False))
    return env["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
