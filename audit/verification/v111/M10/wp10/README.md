# M10 WP-10 独立验证审计目录

## 当前结论（2026-12-20，M10 final6 正式签收）
- **正式签收 PASS：232/232 cases（0 fail / 0 blocked）**；冻结清单 `audit/verification/v111/M10/freeze-sha-final6.txt` 25/25 SHA 匹配；全新 BUILD 重建 25/25 产物与冻结逐字节一致。
- 签收 run：`runs/20261220-wp10-signoff-final6/`（mode=`signoff`）；报告见 `SIGNOFF-REPORT-final6.md`。
- 历史：预检 run 01 230/232（缺口 G-WP10-1）→ 修复复验 run 02 232/232 → final6 正式签收 232/232。
- 独立探针/夹具在 `tests/v111/independent/m10/wp10/`；只写允许写区；未改实现/公共头/Makefile/旧树/external/D13；未提交。

## 文件
- `SIGNOFF-REPORT-final6.md`：最终正式签收报告（冻结清单 25/25、全新重建对比、232/232、G-WP10-1 复核、源 SHA）。
- `PLAN.md`：验证计划、写区、独立性边界、执行方式、签收前提。
- `ORACLE.md`：由 D13/P-013/冻结 ownership.h 推导的独立 oracle（O1–O12）。
- `PREFLIGHT-REPORT.md`：初始预检报告（230/232，G-WP10-1 缺口及定位、15 项观察 SHA、残余/未覆盖）。
- `RECHECK-20261220-run02.md`：G-WP10-1 修复后复验（232/232，preflight）。
- `GAP-ANALYSIS.md`：G-WP10-1 详细证据/根因/复现与修复复验；瞬态观察。
- `runs/20261220-wp10-preflight-01/`：预检 run 证据（230/232）。
- `runs/20261220-wp10-preflight-02/`：修复复验 run 证据（232/232）。
- `runs/20261220-wp10-signoff-final6/`：正式签收 run 证据（`result.json`、`env.md`、`summary.md`、`raw/` 含 `freeze-manifest.txt`、构建与 5 个 probe 原始 JSON lines）。

## 签收复跑
```sh
python3 tests/v111/independent/m10/wp10/scripts/run_all.py --mode signoff \
  --run-id 20261220-wp10-signoff-final6 \
  --build-root /var/tmp/lv-mps-m10-wp10-signoff \
  --freeze-manifest /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
```
runner 在 signoff 模式要求 lead 冻结清单存在且 25 项 SHA 全部匹配，并在全新 BUILD 中重建后再次比对 25 项产物；任一不匹配/缺失即拒绝（退出 3）或失败。
