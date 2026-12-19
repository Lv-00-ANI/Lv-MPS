# M2 独立验证（M2.V / task-30）

| 项 | 内容 |
|---|---|
| 验证代理 | m2-verifier（独立于 m2-contract / m2-types / m2-cic 实现 lane） |
| 论域 | D13 v1.11 M2 切片：类型/CIC/检查完整；MPS-41/42/43/45/47 的 M2 切片 |
| 状态 | **M2.V 独立验收在声明范围内通过（M2 切片；287/287，正式 signoff run `…-a24f7af6-real-abi-02`，EU1–EU8 全通过）；待 lead 最终签收/出口评审**；不关闭 MPS 整项/G 门 |
| 写区 | `audit/verification/v111/M2/**`、`tests/v111/independent/m2/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划（EU/探针/MPS 切片/未覆盖/门） | `acceptance-plan.md` |
| 独立 oracle O1–O10 | `oracle/` |
| 证据模板 | `evidence-template.md` |
| 探针/夹具/运行器 | `tests/v111/independent/m2/` |
| 规划自检 run（非验收） | `runs/<run-id>-planning-XX/` |
| 真实 ABI signoff run（待冻结后） | `runs/<run-id>-real-abi-XX/`（尚未产生） |
| 最终报告 | `report.md`（待真实 ABI 后完成） |

## 当前结论（signoff 后）

1. **正式 signoff run**：`runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`（`env.md`/`result.json`/`summary.md`/`raw/` 13 文件）；工作树 tree_hash `a24f7af6d50eb26e`、commit `e1f1a39d…` dirty 未提交；lib SHA `3dbe5aeb…b5e3`、libcic `fba38930…c0b0`、kplug_decider_cic `e95ff5e5…bd81` 与 lead 冻结快照一致；**11 探针全 pass、287/287、EU1–EU8 全通过、无 fail/error/blocked/timeout/signal、legacy_309_counted=false**。判定权威为 `result.json`。
2. **范围**：仅 MPS-41/42/43/45/47 的 M2 切片通过；**不关闭任何 MPS 整项或 G2/G3/G4/G6 门**；不宣称生产可用/全量完成；M2 无 unregister/retire/delete（M3）、无持久缓存/恢复编排（M6b）、无跨进程/隔离/性能（M8）。
3. **闭环缺陷**：L0-M2-01（decider 描述符版本与 evidence 版本分离；m2-cic/lead）；I-1（snapshot import 元素字符串指针悬空；m2-types 修复后 P04 54/54 复验）。详见 `report.md` §5。
4. **run 说明**：`…-real-abi-01` 为同树同库全通过 run，其 env.md oracle 样板沿用了 M1 文本（元数据瑕疵）；修正 runner env 样板后以新 run-id 重跑，`…-real-abi-02` 为最终 signoff run；run-01 保留作历史，不计最终证据。
5. **P04 方式**：三 fixture 用复制 kplug 目录到 /var/tmp + 独立 boot（decider 每 .so 单实例）；等价/不等价边界见 `report.md` §3/§6；不声称产品跨进程恢复（M6b/M8）。

## 复跑

```sh
# 仅规划/静态自检（非验收；S7 在 M2 契约落盘前应为 blocked）
python3 tests/v111/independent/m2/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m2v-plan
# 真实 ABI（待 M2 契约冻结、实现停写、lead 冻结快照后）
make -j8 BUILD=/var/tmp/lv-mps-m2v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m2/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m2v
```

## 对接状态

- 2026-12-18：已向 m2-contract 提交可观察面/反例清单并按其冻结头实现探针；与 m2-types/m2-cic/lead 对齐：API=2/evidence=2、视图语义、快照 merge/current、CIC 池/缓存、SLOW checker 注册拒绝、M2 无 unregister/retire。待实现落盘与 lead 冻结快照后跑真实 ABI signoff（新 run-id/tree/lib SHA）。
