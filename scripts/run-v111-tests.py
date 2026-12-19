#!/usr/bin/env python3
"""v1.11 test runner for tests/v111/{unit,negative,adversarial}.

This runner is the implementation-side build/test harness for the v1.11 tree.
It is NOT the independent verification runner and never reads legacy
tests/negative/expected.json or invokes scripts/run-tests.py. Independent
verification lives in tests/v111/independent/ and audit/verification/v111/.

Conventions (documented in tests/v111/README.md):
  unit, adversarial : each *.c is a self-checking executable; exit 0 = pass.
  negative          : each *.c is an executable expected to REJECT; the first
                      non-empty line declares
                        /* LVMPS-NEG: reason=<TOKEN> exit=<N> side_effect=0 */
                      and a correct rejection prints exactly one line
                        LVMPS-NEG-RESULT exit=<N> reason=<TOKEN> side_effect=0
                      and exits with <N> (1..125). Only a normal exit with the
                      declared code, the declared named reason, and side_effect
                      zero counts as a pass; timeout, signal death, start errors,
                      wrong exit code, wrong/missing reason and a missing result
                      line all fail.

Runner exit codes: 0 = all selected tests passed; 1 = at least one test failed;
2 = configuration error (empty suite, bad usage, missing directories). An empty
suite is never a pass.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

SUITES = ("unit", "negative", "adversarial")
PROG = "run-v111-tests.py"

# Named rejection reasons accepted in negative directives: error names from
# D13 Appendix B (as returned by lvmps_err_name) and lv_reason names (as
# returned by lvmps_reason_name). Never OK/NONE/unknown.
ALLOWED_REASONS = frozenset({
    # closed error set (D13 Appendix B)
    "E_STALE_HANDLE", "E_TYPE_MISMATCH", "E_OWNER_MISMATCH",
    "E_OUT_OF_SCOPE", "E_UNJUDGED", "E_CONSTRAINT_CHANGED",
    "E_LEASE_EXPIRED", "E_NOT_READY", "E_DRAINING", "E_DESTROYED",
    "E_POOL_GONE", "E_POOL_EPOCH", "E_POOL_FULL", "E_NOT_POOLABLE",
    "E_DEPTH_EXCEEDED", "E_ARENA_FULL", "E_INTERNAL",
    # lv_reason names
    "OUT_OF_SCOPE", "MISSING_COVERAGE", "UNDECIDABLE", "BUDGET_EXHAUSTED",
    "VERSION_MISMATCH", "ABI_INCOMPATIBLE", "CHECKER_UNAVAILABLE",
    "CHECKER_FAILED", "AUTH_MISSING", "AUTH_DENIED", "AUTH_UNAVAILABLE",
    "DISPOSAL_UNAVAILABLE", "DISPOSAL_FAILED", "CONSTRAINT_CHANGED",
    "DEPTH_EXCEEDED", "MODE_VIOLATION", "HANDLE_STALE", "BINDING_STALE",
    "LEASE_EXPIRED", "FAULT_LOG_FULL", "FINISH_CONFLICT", "UNKNOWN_OUTCOME",
    "NOT_READY", "INTERNAL", "OWNER_MISMATCH", "TYPE_MISMATCH",
    "CAPACITY", "SLOW_PATH_DISALLOWED",
})

DIRECTIVE_RE = re.compile(r"^/\*\s*LVMPS-NEG:\s*(.*?)\s*\*/$")
RESULT_RE = re.compile(
    r"^LVMPS-NEG-RESULT\s+exit=(\d+)\s+reason=([A-Z][A-Z0-9_]*)\s+side_effect=(\d+)$"
)


def fail(msg: str) -> None:
    print(f"[{PROG}] ERROR: {msg}", file=sys.stderr)


def parse_directive(source: Path) -> tuple[dict | None, str | None]:
    try:
        text = source.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        return None, f"cannot read source: {exc}"
    first = None
    for line in text.splitlines():
        if line.strip():
            first = line.strip()
            break
    if first is None:
        return None, "empty source"
    m = DIRECTIVE_RE.match(first)
    if not m:
        return None, "missing first-line directive /* LVMPS-NEG: reason=... exit=... side_effect=0 */"
    fields: dict[str, str] = {}
    for token in m.group(1).split():
        if "=" not in token:
            return None, f"bad directive token {token!r}"
        key, value = token.split("=", 1)
        if key in fields:
            return None, f"duplicate directive key {key!r}"
        fields[key] = value
    allowed_keys = {"reason", "exit", "side_effect"}
    extra = sorted(set(fields) - allowed_keys)
    if extra:
        return None, f"unknown directive key(s): {', '.join(extra)}"
    missing = sorted(allowed_keys - set(fields))
    if missing:
        return None, f"missing directive key(s): {', '.join(missing)}"
    if fields["reason"] not in ALLOWED_REASONS:
        return None, f"reason {fields['reason']!r} is not a named error/reason token"
    try:
        exit_code = int(fields["exit"], 10)
    except ValueError:
        return None, f"exit is not an integer: {fields['exit']!r}"
    if exit_code < 1 or exit_code > 125:
        return None, f"exit must be in 1..125 (got {exit_code})"
    if fields["side_effect"] != "0":
        return None, f"side_effect must be 0 (got {fields['side_effect']!r})"
    fields["exit"] = str(exit_code)
    return fields, None


def parse_result(stdout: str) -> tuple[dict | None, str | None]:
    lines = stdout.splitlines()
    hits = [line.strip() for line in lines if line.strip().startswith("LVMPS-NEG-RESULT")]
    if not hits:
        return None, "missing LVMPS-NEG-RESULT line"
    if len(hits) != 1:
        return None, f"expected exactly one LVMPS-NEG-RESULT line, got {len(hits)}"
    m = RESULT_RE.match(hits[0])
    if not m:
        return None, f"malformed LVMPS-NEG-RESULT line: {hits[0]!r}"
    return {"exit": m.group(1), "reason": m.group(2), "side_effect": m.group(3)}, None


def run_one(root: Path, build: Path, suite: str, source: Path, timeout: float) -> tuple[bool, str]:
    stem = source.stem
    binary = build / "tests" / suite / stem
    if not binary.is_file():
        return False, f"binary missing: {binary} (build step did not produce it?)"
    env = os.environ.copy()
    env.setdefault("LVMPS_V111_ROOT", str(root))
    env.setdefault("LVMPS_V111_BUILD_DIR", str(build))
    env.setdefault("LVMPS_V111_FIXTURE_DIR", str(build / "tests" / "fixtures"))
    env.setdefault("LVMPS_V111_KPLUG_DIR", str(build / "kplug"))
    t0 = time.monotonic()
    try:
        proc = subprocess.run(
            [str(binary)],
            cwd=str(root),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return False, f"timeout after {timeout:g}s (never a successful rejection)"
    except OSError as exc:
        return False, f"start error: {exc} (never a successful rejection)"
    elapsed_ms = int((time.monotonic() - t0) * 1000)
    out = proc.stdout.decode("utf-8", errors="replace")
    rc = proc.returncode

    if rc < 0:
        return False, f"terminated by signal {-rc} (crash; never a successful rejection)"
    if suite in ("unit", "adversarial"):
        if rc != 0:
            return False, f"exit={rc} (expected 0); output: {out.strip()[:400]!r}"
        return True, f"exit=0 ({elapsed_ms}ms)"

    # negative suite
    directive, derr = parse_directive(source)
    if derr is not None or directive is None:
        return False, f"bad negative directive: {derr}"
    expected_rc = int(directive["exit"])
    expected_reason = directive["reason"]
    if rc != expected_rc:
        return False, (
            f"exit mismatch: expected {expected_rc}, got {rc}; "
            f"output: {out.strip()[:400]!r}"
        )
    result, rerr = parse_result(out)
    if rerr is not None or result is None:
        return False, f"{rerr}; output: {out.strip()[:400]!r}"
    if result["exit"] != str(expected_rc):
        return False, f"result line exit={result['exit']} does not match declared exit={expected_rc}"
    if result["reason"] != expected_reason:
        return False, (
            f"reason mismatch: expected {expected_reason}, result line {result['reason']}"
        )
    if result["side_effect"] != "0":
        return False, f"side_effect must be 0 in result line, got {result['side_effect']}"
    return True, f"exit={rc} reason={expected_reason} side_effect=0 ({elapsed_ms}ms)"


def discover(root: Path, suite: str) -> list[Path]:
    directory = root / "tests" / "v111" / suite
    if not directory.is_dir():
        return []
    return sorted(p for p in directory.glob("*.c") if p.is_file())


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="v1.11 test runner (tests/v111)")
    ap.add_argument("--suite", required=True, choices=list(SUITES) + ["all"])
    ap.add_argument("--build", required=True, help="v111 build directory (e.g. BUILD/v111)")
    ap.add_argument("--root", default=None, help="repository/test root (default: repo root)")
    ap.add_argument("--timeout", type=float, default=60.0, help="per-test timeout seconds")
    args = ap.parse_args(argv)

    root = Path(args.root).resolve() if args.root else Path(__file__).resolve().parent.parent
    build = Path(args.build).resolve()
    if args.timeout <= 0:
        fail("--timeout must be positive")
        return 2
    suites = list(SUITES) if args.suite == "all" else [args.suite]

    print(
        f"[{PROG}] root={root} build={build} suite={args.suite} timeout={args.timeout:g}s"
    )

    config_error = False
    total = passed = failed = 0
    suite_summaries: list[str] = []
    for suite in suites:
        sources = discover(root, suite)
        if not sources:
            fail(
                f"no test sources in tests/v111/{suite} "
                "(empty suite is not a pass; add real tests or select another suite)"
            )
            config_error = True
            suite_summaries.append(f"{suite}:0/0 (EMPTY)")
            continue
        sp = sf = 0
        for source in sources:
            total += 1
            ok, detail = run_one(root, build, suite, source, args.timeout)
            if ok:
                passed += 1
                sp += 1
                print(f"PASS {suite}/{source.stem} {detail}")
            else:
                failed += 1
                sf += 1
                print(f"FAIL {suite}/{source.stem} {detail}")
        suite_summaries.append(f"{suite}:{sp}/{sp + sf}")

    print(
        f"[{PROG}] summary suites={','.join(suite_summaries)} "
        f"total={total} passed={passed} failed={failed}"
    )
    if config_error:
        return 2
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
