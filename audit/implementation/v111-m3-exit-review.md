# M3 出口评审（协议/元协议/装配/槽位/交接/生命周期/MPS-21/MPS-45，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M3：协议定义/实例/系统、模块组、域表、元协议治理、装配九阶段、槽位/稳定代理/lease、交接状态机/fence/commit、生命周期/任务子 Cell/END/移交、单元/原子/根编排/层号 MPS-21、type/checker retire 引用保护 MPS-45 |
| 结论 | **M3 通过（M3 切片）；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M3 冻结评审（`v111-m3-contract-review.md`） |
| 证据边界 | 旧 309 不计；持久 tombstone/恢复、M4 用户授权、M5 D/R/V、M6a 外部效果强制、M7、M8 跨进程/隔离/性能未覆盖 |

## 1 交付物

- 契约：M3 10 头（`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`、`plugin/{protocol,meta}.h`）；L0-08..12 等登记。
- 实现：`src/v111/kernel/protocol/**`、`assembly/**`、`unit/**`、`slots/**`、`handover/**`、`lifecycle/**`、`type/type_retire.c`（+ type_system/view/snapshot tombstone 钩子）、`internal/{protocol,assembly,unit,slots,handover,lifecycle}/**`；`kplug_protocol_system`、`kplug_meta_loader`（ext+unit+assembly）、`kplug_slots_handover`、`kplug_lifecycle`（lifecycle+retire guard）、`kplug_type_system`（retire ops）；constraint per-instance getter。
- 测试：`v111-test` 277 项（含 M3 unit/negative/adversarial）；M3 独立 10 探针/540 case。
- 报告：`audit/implementation/v111-m3-{contract,protocol,protocol-unit,protocol-ext,slots,lifecycle}-report.md`、`v111-m3-unit-report.md`；独立验证 `audit/verification/v111/M3/**`；本文件。

## 2 Lead 冻结快照复跑

- `BUILD=/var/tmp/lv-mps-lead-m4-final`（日志 `/var/tmp/lead-m4-final.log`）：`v111-test` **277/277**；`v111-harness` **31/31**；`v111-plugins` 10 kplug+8 examples；`v111-check` 143/41；legacy 309；ascii 123；doc；lock-test ALL PASS。
- 冻结产物：`liblvmps_v111.a=973bc310…dc50`；`libcic.a=fba38930…c0b0`；`kplug_protocol_system=458a9dfe…0714`、`kplug_slots_handover=3ea14745…c5a4`、`kplug_lifecycle=b509475b…e8da0`、`kplug_meta_loader=087fb3e2…3a5b`、`kplug_type_system=902c75d8…9d00` 等。

## 3 独立验证 signoff（m3-verifier）

- **Signoff run**：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/`；tree `fe7403436d15efb7`；全新 BUILD `/var/tmp/lv-mps-m3v-signoff`。
- **P01–P10 540/540**：P01 75、P02 64、P03 45、P04 54、P05 75、P06 82、P07 66、P08 59、P09 12、P10 8；**EU1–EU9 全通过**；MPS 切片 11 项（MPS-01/04/10/11/21/25/26/27/30/45/47）通过；0 fail/error/blocked/timeout/signal；exit 0；legacy_309_counted=false。
- 目标与冻结 SHA 逐项一致；tree_hash signoff 前后不变。
- 独立 oracle O1–O9、独立模型/服务加载、静态 S1–S12、运行器自检 R1–R8；不复用实现预期表/旧 309。

## 4 闭环缺陷

| 编号 | 问题 | 处理 |
|---|---|---|
| L0-M3-01 | `assembly merge_config` provenance 指向已 free 临时缓冲（UAF，P03 SIGSEGV） | m3-protocol 用服务自有 `merge_buf` 持久化；P03 provenance 全过 |
| L0-M3-02 | `begin` 接受全空 body，违反 assembly.h 错误表 | 修复为 `E_TYPE_MISMATCH/TYPE_MISMATCH/assembly.request`；P03 通过 |
| 其他 | RESERVED_MASK 误用（lifecycle）；MPS-21 契约补丁；type retire/tombstone；A.4 向量 | 修复/落盘并纳入测试 |

## 5 已知限制与未覆盖（M3）

- 持久 tombstone/恢复编排、崩溃切面、外部效果强制（TRIAL_ONLY 仅暴露）、A0–A3 实际运行、内部递归终止证明、跨进程/隔离/性能/TSan、M4/M5/M6/M7/M8/U1–U10 未覆盖。
- 装配 stage 8 type/auth/disposal 深层核验受冻结 ABI 限制（结构校验+写 tuple，实际缺失由 gate 期拒绝）；装配 `auth_version=1` 为合成值；config 校验在 begin；single realm 受单 CellCore 限制。
- 不关闭 MPS 整项/G 门；旧 309 不计；不宣称生产可用。

## 6 结论与下一步

- **M3 出口通过（M3 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：M6b 存储/恢复/git/映像/发布实现与独立验证；M5/M6a/M6c 契约与实现；M7 独立验证；M8/M9 随后。
- 本文件与全部 M3 证据未提交；最终统一审核/重构与批准后提交。
