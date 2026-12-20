#!/usr/bin/env bash
# Documentation consistency check for the current v1.11 layout.
# Replaces the obsolete pre-D13 script that referenced archived paths.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
fail=0

echo "== 1 required current documents =="
for f in \
    AGENTS.md README.md PROJECT.md \
    docs/README.md \
    docs/design/D13-engineering-design.md docs/design/D13-engineering-design.pdf \
    docs/theory/SDG-001.md docs/theory/SDG-001.pdf \
    docs/proposals/register.md docs/proposals/P-013-v111-architecture-contract.md \
    docs/proposals/CIC-001-cic-kernel-requirements.md \
    audit/implementation/v111-architecture-plan.md \
    audit/implementation/v111-implementation-plan.md \
    audit/implementation/v111-m0-contract-report.md \
    audit/implementation/v111-m0-build-report.md \
    audit/implementation/v111-m1-cic-build-report.md \
    audit/implementation/v111-m1-build-report.md \
    audit/implementation/v111-m7-build-report.md \
    audit/implementation/v111-m3m4m6b-integration-report.md \
    audit/implementation/v111-m5m6a-integration-report.md \
    audit/implementation/v111-m6c-integration-report.md \
    audit/implementation/v111-m10-integration-report.md \
    tests/v111/README.md \
    Makefile include/lvmps/README.md src/v111/README.md; do
    if [ -f "$f" ]; then
        echo "  OK   $f"
    else
        echo "  MISS $f"
        fail=1
    fi
done

echo "== 2 D13 version =="
if grep -q 'LV-MPS-DESIGN-013' docs/design/D13-engineering-design.md && \
   grep -q '1\.11' docs/design/D13-engineering-design.md; then
    echo "  OK   D13 v1.11"
else
    echo "  FAIL D13 version marker missing"
    fail=1
fi

echo "== 3 no pending markers in effective D13 =="
pending="$(grep -c 'PENDING REVIEW' docs/design/D13-engineering-design.md 2>/dev/null || true)"
if [ "${pending:-0}" = "0" ]; then
    echo "  OK   no pending blocks"
else
    echo "  FAIL $pending pending block(s) found in effective D13"
    fail=1
fi

echo "== 4 proposals registered =="
for f in docs/proposals/P-[0-9][0-9][0-9]-*.md; do
    [ -e "$f" ] || continue
    id="$(basename "$f" | cut -d- -f1-2)"
    if grep -q "$id" docs/proposals/register.md; then
        echo "  OK   $id"
    else
        echo "  FAIL $id missing from register.md"
        fail=1
    fi
done

echo "== 5 no obsolete archived-spec path references in build files =="
# Build the obsolete path from pieces so this script does not match itself.
old_path="docs/spec/LV-MPS-""ENG-SPEC-001.md"
if grep -RInF -- "$old_path" Makefile scripts 2>/dev/null; then
    echo "  FAIL obsolete path referenced"
    fail=1
else
    echo "  OK   no obsolete path in Makefile/scripts"
fi

if [ "$fail" -eq 0 ]; then
    echo "OK docs: current v1.11 layout consistent"
fi
exit "$fail"
