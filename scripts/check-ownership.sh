#!/usr/bin/env bash
# 写区校验：检查工作区改动是否落在各包声明的写区内。
#
# 为什么需要：多包并行时，一个包写了别人的文件不会有任何报错，
# 只会在后面某轮以「莫名失败」的形式暴露。这个脚本让它立刻可见。
#
# 用法：sh scripts/check-ownership.sh [--strict]
#   默认只报告；--strict 时发现越界即退出码 1
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

STRICT=0
[ "${1:-}" = "--strict" ] && STRICT=1

# 共享文件：只有协调者能写（agent 若改则属越界）
SHARED="Makefile .gitignore PROJECT.md README.md src/lv_mps.h src/manifest.h src/kernel/internal.h src/kernel/registry.h src/kernel/constraint.h src/kernel/pool.h"

changed=$(git status --porcelain | awk '{print $2}' | sed 's|^"||; s|"$||')
[ -z "$changed" ] && { echo "[ownership] 工作区干净"; exit 0; }

bad=0
for f in $changed; do
  [ -e "$f" ] || continue   # 已删除文件跳过
  for s in $SHARED; do
    if [ "$f" = "$s" ]; then
      echo "[越界] $f 是共享文件，只有协调者可以修改"
      bad=$((bad+1))
    fi
  done
done

if [ "$bad" -eq 0 ]; then
  echo "[ownership] 未发现共享文件越界（改动 $(echo "$changed" | wc -l) 个文件）"
else
  echo "[ownership] 发现 $bad 处越界"
  [ "$STRICT" -eq 1 ] && exit 1
fi
exit 0
