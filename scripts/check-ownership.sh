#!/usr/bin/env bash
# 写区校验：列出工作区改动，并标注其中哪些是共享文件。
#
# 局限（必须写清）：脚本无法知道「谁改的」，因此不能判定越界，只能提示。
# 真正的越界判定依赖派单表 + 协调者复核；本脚本的作用是让共享文件的改动
# 在提交前必须被看见一次，而不是混在几十个文件里被漏掉。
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
      echo "[共享文件改动] $f  （应为协调者本人修改，请确认）"
      bad=$((bad+1))
    fi
  done
done

if [ "$bad" -eq 0 ]; then
  echo "[ownership] 未发现共享文件越界（改动 $(echo "$changed" | wc -l) 个文件）"
else
  echo "[ownership] 有 $bad 处共享文件改动，请确认都是协调者本人所为"
  [ "${STRICT:-0}" -eq 1 ] && exit 1
fi
exit 0
