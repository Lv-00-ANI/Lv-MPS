#!/usr/bin/env python3
"""Self-test for scripts/run-v111-tests.py (runner semantics only).

Builds tiny synthetic tests in a temporary root/build and verifies that the
runner:
  - passes positive/adversarial tests only on exit 0;
  - classifies signal death and timeouts as failures;
  - accepts a negative case only when: normal exit, exact declared exit code,
    exact declared named reason, side_effect=0, and exactly one result line;
  - rejects wrong exit code, wrong reason, missing result line, side_effect=1,
    missing/invalid directive, missing binary;
  - refuses empty suites (exit 2) and reports config errors for suite=all.

This validates the runner protocol, NOT any mechanism implementation. It does
not read repository test files or the legacy oracle.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent.parent
RUNNER = REPO / "scripts" / "run-v111-tests.py"
TMP_BASE = os.environ.get("TMPDIR") or ("/var/tmp" if os.path.isdir("/var/tmp") else tempfile.gettempdir())
CC = os.environ.get("CC", "cc")

DIRECTIVE = "/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */"
RESULT = 'printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\\n");'

CASES: list[dict] = []


def add_case(name: str, files: dict[str, str], suite: str, expect_rc: int,
             expect_substrings: list[str], skip_binaries: list[str] | None = None) -> None:
    CASES.append({
        "name": name, "files": files, "suite": suite, "expect_rc": expect_rc,
        "expect": expect_substrings, "skip_binaries": skip_binaries or [],
    })


# positive / adversarial
add_case("pos_ok", {"unit/pos_ok.c": "int main(void) { return 0; }"}, "unit", 0,
         ["PASS unit/pos_ok"])
add_case("pos_fail", {"unit/pos_fail.c": "int main(void) { return 1; }"}, "unit", 1,
         ["FAIL unit/pos_fail", "expected 0"])
add_case("pos_signal", {"unit/pos_signal.c": "#include <signal.h>\nint main(void) { raise(SIGSEGV); return 0; }"},
         "unit", 1, ["FAIL unit/pos_signal", "signal"])
add_case("adv_ok", {"adversarial/adv_ok.c": "int main(void) { return 0; }"}, "adversarial", 0,
         ["PASS adversarial/adv_ok"])
add_case("adv_fail", {"adversarial/adv_fail.c": "int main(void) { return 3; }"}, "adversarial", 1,
         ["FAIL adversarial/adv_fail", "exit=3"])

# negative: correct rejection (directive is always the first non-empty line)
add_case("neg_ok", {"negative/neg_ok.c": (
    DIRECTIVE + "\n#include <stdio.h>\n"
    "int main(void) { " + RESULT + " return 1; }\n")},
    "negative", 0, ["PASS negative/neg_ok", "reason=E_OUT_OF_SCOPE", "side_effect=0"])

add_case("neg_alt_exit", {"negative/neg_alt_exit.c": (
    "/* LVMPS-NEG: reason=E_UNJUDGED exit=7 side_effect=0 */\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=7 reason=E_UNJUDGED side_effect=0\\n"); return 7; }\n')},
    "negative", 0, ["PASS negative/neg_alt_exit", "exit=7", "reason=E_UNJUDGED"])

add_case("neg_reason_duplicate", {"negative/neg_alt_exit.c": (
    "/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=2 side_effect=0 */\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=2 reason=OUT_OF_SCOPE side_effect=0\\n"); return 2; }\n')},
    "negative", 0, ["PASS negative/neg_alt_exit", "exit=2", "reason=OUT_OF_SCOPE"])

# negative: wrong exit code
add_case("neg_wrong_rc", {"negative/neg_wrong_rc.c": (
    DIRECTIVE + "\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\\n"); return 2; }\n')},
    "negative", 1, ["FAIL negative/neg_wrong_rc", "exit mismatch"])

# negative: signal death
add_case("neg_signal", {"negative/neg_signal.c": (
    DIRECTIVE + "\n#include <signal.h>\nint main(void) { raise(SIGSEGV); return 1; }\n")},
    "negative", 1, ["FAIL negative/neg_signal", "signal"])

# negative: timeout (must not pass)
add_case("neg_timeout", {"negative/neg_timeout.c": (
    DIRECTIVE + "\n#include <unistd.h>\nint main(void) { sleep(5); return 1; }\n")},
    "negative", 1, ["FAIL negative/neg_timeout", "timeout"])

# negative: wrong named reason
add_case("neg_wrong_reason", {"negative/neg_wrong_reason.c": (
    DIRECTIVE + "\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=E_UNJUDGED side_effect=0\\n"); return 1; }\n')},
    "negative", 1, ["FAIL negative/neg_wrong_reason", "reason mismatch"])

# negative: result line missing / duplicated
add_case("neg_missing_result", {"negative/neg_missing_result.c": (
    DIRECTIVE + "\n#include <stdio.h>\nint main(void) { return 1; }\n")},
    "negative", 1, ["FAIL negative/neg_missing_result", "missing LVMPS-NEG-RESULT"])

add_case("neg_duplicate_result", {"negative/neg_duplicate_result.c": (
    DIRECTIVE + "\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\\n"); '
    'printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\\n"); return 1; }\n')},
    "negative", 1, ["FAIL negative/neg_duplicate_result", "exactly one"])

# negative: side_effect=1 must fail both directive and result
add_case("neg_side_effect_result", {"negative/neg_side_effect_result.c": (
    DIRECTIVE + "\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=1\\n"); return 1; }\n')},
    "negative", 1, ["FAIL negative/neg_side_effect_result", "side_effect"])

add_case("neg_side_effect_directive", {"negative/neg_side_effect_directive.c": (
    "/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=1 */\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\\n"); return 1; }\n')},
    "negative", 1, ["FAIL negative/neg_side_effect_directive", "side_effect"])

# negative: missing/invalid directive
add_case("neg_missing_directive", {"negative/neg_missing_directive.c": (
    "#include <stdio.h>\nint main(void) { return 1; }\n")},
    "negative", 1, ["FAIL negative/neg_missing_directive", "missing first-line directive"])

add_case("neg_zero_exit_directive", {"negative/neg_zero_exit_directive.c": (
    "/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=0 side_effect=0 */\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=0 reason=E_OUT_OF_SCOPE side_effect=0\\n"); return 0; }\n')},
    "negative", 1, ["FAIL negative/neg_zero_exit_directive", "exit must be in 1..125"])

add_case("neg_bad_reason_token", {"negative/neg_bad_reason_token.c": (
    "/* LVMPS-NEG: reason=BOGUS exit=1 side_effect=0 */\n#include <stdio.h>\n"
    'int main(void) { printf("LVMPS-NEG-RESULT exit=1 reason=BOGUS side_effect=0\\n"); return 1; }\n')},
    "negative", 1, ["FAIL negative/neg_bad_reason_token", "not a named"])

# negative: missing binary
add_case("neg_missing_binary", {"negative/neg_missing_binary.c": (
    DIRECTIVE + "\n#include <stdio.h>\nint main(void) { return 1; }\n")},
    "negative", 1, ["FAIL negative/neg_missing_binary", "binary missing"],
    skip_binaries=["negative/neg_missing_binary"])

# empty and mixed suites
add_case("empty_unit", {}, "unit", 2, ["no test sources", "EMPTY"])
add_case("empty_negative", {}, "negative", 2, ["no test sources", "EMPTY"])
add_case("all_ok", {
    "unit/pos_ok.c": "int main(void) { return 0; }",
    "negative/neg_ok.c": DIRECTIVE + "\n#include <stdio.h>\nint main(void) { " + RESULT + " return 1; }\n",
    "adversarial/adv_ok.c": "int main(void) { return 0; }",
}, "all", 0, ["PASS unit/pos_ok", "PASS negative/neg_ok", "PASS adversarial/adv_ok"])
add_case("all_missing_negative", {
    "unit/pos_ok.c": "int main(void) { return 0; }",
    "adversarial/adv_ok.c": "int main(void) { return 0; }",
}, "all", 2, ["no test sources", "negative:0/0 (EMPTY)"])
add_case("unit_fail_among_pass", {
    "unit/a_ok.c": "int main(void) { return 0; }",
    "unit/b_fail.c": "int main(void) { return 4; }",
}, "unit", 1, ["PASS unit/a_ok", "FAIL unit/b_fail", "passed=1 failed=1"])


def compile_case(src: Path, binary: Path) -> None:
    binary.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        CC, "-std=c17", "-O0", "-g", "-Wall", "-Wextra", "-Werror",
        "-D_POSIX_C_SOURCE=200809L", str(src), "-o", str(binary),
    ]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"compile failed for {src}: {p.stdout}")


def run_case(case: dict, tmp: Path) -> tuple[bool, str]:
    name = case["name"]
    root = tmp / name / "root"
    build = tmp / name / "build"
    root.mkdir(parents=True, exist_ok=True)
    build.mkdir(parents=True, exist_ok=True)
    skip = set(case["skip_binaries"])
    for rel, code in case["files"].items():
        base = rel[:-2] if rel.endswith(".c") else rel
        src = root / "tests" / "v111" / (base + ".c")
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_text(code, encoding="utf-8")
        if base not in skip:
            compile_case(src, build / "tests" / base)
    cmd = [
        sys.executable, str(RUNNER),
        "--root", str(root), "--build", str(build),
        "--suite", case["suite"], "--timeout", "1",
    ]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
    out = p.stdout or ""
    ok = p.returncode == case["expect_rc"]
    missing = [s for s in case["expect"] if s not in out]
    if not ok:
        return False, f"rc={p.returncode} expected={case['expect_rc']} missing={missing} out={out.strip()[-600:]!r}"
    if missing:
        return False, f"rc={p.returncode} missing substrings={missing} out={out.strip()[-600:]!r}"
    return True, f"rc={p.returncode}"


def main() -> int:
    if not RUNNER.is_file():
        print(f"[runner-selftest] FAIL: missing runner {RUNNER}", file=sys.stderr)
        return 1
    tmp = Path(tempfile.mkdtemp(prefix="lv-mps-v111-runner-selftest-", dir=TMP_BASE))
    failed = 0
    try:
        for case in CASES:
            try:
                ok, detail = run_case(case, tmp)
            except Exception as exc:  # noqa: BLE001 - report any setup error as failure
                ok, detail = False, f"exception: {exc}"
            if ok:
                print(f"PASS {case['name']} {detail}")
            else:
                failed += 1
                print(f"FAIL {case['name']} {detail}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failed:
        print(f"[runner-selftest] FAIL: {failed} of {len(CASES)} scenarios failed")
        return 1
    print(f"[runner-selftest] PASS: {len(CASES)} scenarios (protocol only; no mechanism claimed)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
