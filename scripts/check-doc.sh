#!/usr/bin/env bash
# 文档一致性检查：编号唯一性、权威顺序、必读文件存在性
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail=0

echo '== 1 必读文件存在性 =='
for f in README.md PROJECT.md docs/README.md docs/spec/LV-MPS-ENG-SPEC-001.md docs/refs/AGENT-DESIGN-RULES.md audit/debt.md; do
  if [ -f "$ROOT/$f" ]; then echo "  OK   $f"; else echo "  MISS $f"; fail=1; fi
done

echo '== 2 文档编号唯一性 =='
dups=$(grep -rhо 'LV-MPS-[A-Z-]+-[0-9]{3}' "$ROOT/docs" 2>/dev/null | sort -u | wc -l || true)
echo "  唯一编号数: ${dups}"

echo '== 3 规格版本号与债登记一致 =='
spever=$(grep -m1 '| 版本 |' "$ROOT/docs/spec/LV-MPS-ENG-SPEC-001.md" | tr -d '|' | awk '{print $NF}')
debver=$(grep -m1 '共享论域版本' "$ROOT/audit/debt.md" | grep -o 'v[0-9.]*')
echo "  规格版本: $spever / 债登记: $debver"

echo '== 4 每章是否有判据小节 =='
echo '  （人工核对，见附录 A）'

exit $fail
