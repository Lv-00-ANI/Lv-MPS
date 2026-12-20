# M1 初始材料与最小受治理闭环独立验证（M1.V / task-19）

> **M10.4 正式重签（2026-12-20，final6）**：最新 signoff run = `runs/20261220-m10-4-final6-real-abi-01/`，11 探针 **202/202**、EU1–EU8 全通过、**freeze 25/25**（`audit/verification/v111/M10/freeze-sha-final6.txt`，lib `85f461b0…18a3`），全新 BUILD `/var/tmp/lv-mps-m10-4-m1-final6/lib`。修正与 drift 见 `M10.4-drift-and-pre-signoff.md` 与 `report.md` §10；以下 2026-12-18 内容保留为 REV0 历史记录（原 run 不改写）。

| 项 | 内容 |
|---|---|
| 任务 | task-19：M1 独立验收规划与探针 |
| 作者 | m1-verifier（独立验证子代理） |
| 日期 | 2026-12-18 |
| 状态 | **M1 独立验证在声明范围内通过**（最终 signoff run `20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01`：11 探针 202/202，EU1–EU8 通过）；待 lead 在冻结快照复跑与 M1 出口评审；不关闭任何 MPS 整项 |
| 写区 | 仅 `audit/verification/v111/M1/**`、`tests/v111/independent/m1/**` |
| 依据 | D13 v1.11、P-013、CIC-001、T5（G0–G2 与 MPS）、架构 §3.4/§7/§8/§12/§15、M0 出口评审、lead M1 编排口径 |

## 入口

- 验收计划（范围/单元/探针矩阵/证据口径/对接与未覆盖）：`acceptance-plan.md`
- 独立 oracle（O1–O8）：`oracle/`
- 证据模板：`evidence-template.md`
- 验证报告（实跑后）：`report.md`
- 证据 runs：`runs/<run-id>/`（只增不改）
- 探针与运行器：`tests/v111/independent/m1/`

## 当前结论（2026-12-18 19:40）

- **M1 独立验证在声明范围内通过**：**最终 signoff run `runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01`（tree `5a999bc3694c3f6b`，lib SHA-256 `11f33324…a77`，与 lead 最终 build 一致）**：**11 探针全部 pass，202/202 case，EU1–EU8 全通过，无 fail/error/blocked/timeout/signal**；历史同实现 run `…-d7e8cd55`、`…-a4cd4a17` 与较早 `…-fd119f45` 结果一致。（P01 29、P02 26、P03 17、P04 24、P05 23、P06 18、P07 22、P08 18、P09 9、P10 9、P11 7）；**EU1–EU8 全部通过**；无 fail/error/blocked/timeout/signal。
- **不关闭任何 MPS 整项或 G2/G3 门**：MPS-05/06/23/29/35/41/44/50/51/52 仅 M1 切片通过；M1 仅受限模式最小闭环；M2–M8 与外部证据未覆盖（见 `report.md` §6）。
- 验证期间发现并闭环：实现侧 `meta_loader/kernel_auth/constraint` 进程单例→per-instance、`resolve_root` 用户类型 depth 0→1；探针侧 8 项自身错误（P04 fbefore、P06 reserved_units、P01 复制过滤、P03 缓冲/checker/diag、P07/P08 版本元组与 stale load_id、夹具 fini 双释放）均已修正并留痕（`report.md` §5）。
- 证据：`report.md`、`runs/…-real-abi-02/`（`env.md`/`result.json`/`summary.md`/`raw/`）；planning 自检 `runs/20261218-e1f1a39dc7b5-dirty-a4cd4a17-planning-01`（非验收）。
- **签收状态**：M1 lane 已停写；signoff run 与 lead 最终复跑 lib SHA 一致（`11f33324…a77`）；待 lead 最终签收/M1 出口评审与后续里程碑。历史 run 一览见 `report.md` §2.1。

## 状态矩阵（最终 run `…-real-abi-02`）

| 单元 | 状态 | 主证据 |
|---|---|---|
| EU1 初始材料与启动根 | **通过** | M1-P01 29/29 |
| EU2 基础类型/检查器根与无自证 | **通过** | M1-P02 26/26 |
| EU3 类型注册 + CIC 最小绑定 | **通过** | M1-P03 17/17、M1-P04 24/24 |
| EU4 内核默认授权最小 + 默认拒绝 | **通过** | M1-P05 23/23 |
| EU5 检查+占用同一提交 | **通过** | M1-P06 18/18 |
| EU6 C 直接插件受查 | **通过** | M1-P07 22/22 |
| EU7 受限任务准入/拒绝/结算 | **通过** | M1-P08 18/18 |
| EU8 故障事实/默认处置/无假通过 | **通过** | M1-P09 9/9、M1-P10 9/9、M1-P11 7/7 |

## 复跑（待探针落盘后补齐实际命令）

```sh
# 在 WSL Ubuntu、仓库根；独立 ext4 BUILD
make -j8 BUILD=/var/tmp/lv-mps-m1v/lib v111-build v111-plugins
python3 tests/v111/independent/m1/scripts/run_all.py --build-root /var/tmp/lv-mps-m1v
# 仅 harness/静态自检（非验收）：
python3 tests/v111/independent/m1/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m1v-plan
```

## 未覆盖/不外推

见 `acceptance-plan.md` §6。M1 仅受限模式最小闭环；MPS-05/06/23/29/35/41/44/50/51/52 仅切片证据，不关闭整项；旧 309 不计。