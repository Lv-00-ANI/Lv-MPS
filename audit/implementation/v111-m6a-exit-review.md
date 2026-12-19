# M6a 出口评审（效果/处置/outbox/完整故障，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M6a：效果域/贡献记录/共享写+排他恢复权/独立性证据/处置模板/逐操作记录/影子九步/逆与补偿、处置插件宿主/绑定解析/响应期限/fallback+审计、outbox 9 态/NOT_SENT/WITHDRAWN/at-least-once/未知不完成/不盲重试/单发送权/待定对账/责任移交/外发查询补偿适配、完整故障 v2/默认动作表/append-only audit/报告/flush/ingest_minimal |
| 结论 | **M6a 通过（M6a 切片）；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M6a 冻结评审（含 L0-M6a-01） |
| 证据边界 | 旧 309 不计；断电 U3/真实网络外发 U2/U4/binding CORRUPT 注入/D-3 gate-origin 全字段/M8 并发性能未覆盖 |

## 1 交付物

- 契约：M6a 5 头（`kernel/{effect,outbox,disposal}.h` 新增；`kernel/fault.h`、`plugin/disposal.h` 追加；L0-M6a-01 注释澄清）。
- 实现：`src/v111/kernel/effect/**`（effect_service/effect_codec）、`kernel/disposal/**`（disposal_host）、`kernel/fault/**`（fault_service）、`kernel/outbox/**`（codec/service/send/admin/adapters）、`internal/{effect,disposal,fault,outbox}/**`；`lvmps_effect_ops_v1`、`lvmps_disposal_host_ops_v1`、`lvmps_faults_ops_v1`、`lvmps_fault_action_from_disposition`、`lvmps_outbox_ops_v1`（直接库符号；配置/调用方注入）。
- 测试：`v111-test` 364 项（含 M6a 14 项）；M6a 独立 7 探针/242 case。
- 报告：`audit/implementation/v111-m6a-{contract,effect,outbox}-report.md`；独立验证 `audit/verification/v111/M6a/**`；本文件。

## 2 Lead 最终冻结复跑（VM1 / lead-final3）

- `/var/tmp/lead-final3.log`：`v111-test` **364/364**（unit 108、negative 198、adversarial 58）、`v111-harness` 31/31、`v111-plugins` 13 kplug+8 examples、`v111-check` 172/52、ascii 184、doc、lock；legacy 首次 1 transient，重跑 failures=0。
- SHA：`liblvmps_v111.a=79bc5d5b…345d`、`libcic.a=360eb27c…aa83`；13 kplug 已记录。

## 3 独立验证 signoff（m6a-verifier）

- **Signoff run**：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/`（全新 BUILD `/var/tmp/lv-mps-m6av-final3`；tree `957223e4ae8e1c79`；commit e1f1a39 dirty）。
- **P01–P07 242/242**：P01 50、P02 32、P03 31、P04 57、P05 39、P06 20、P07 13；**0 fail/blocked**；`exit_criteria.pass=true`；build/compile rc=0。
- **15/15 项 SHA** 与 VM1 冻结清单逐项一致（lib/libcic/13 kplug；0 mismatch）。
- 独立 oracle/model/fixture/runner；不复用实现预期表/旧 309；P06 静态面、P07 运行器自检。
- 仅 M6a 切片证据；不关闭 MPS 整项/G 门。

## 4 缺陷/口径闭环

- **V-M6a-01**：`report_status` 未知 fault id 返回 `E_INTERNAL/fault.args` → 按冻结 `fault.h` 修为 `E_STALE_HANDLE/HANDLE_STALE/fault.unknown`；P05 39/39；回归断言 43/0、neg 32/0。
- **V-M6a-02**：outbox arm 已 ARMED 且 claim 被另一 execution_generation 持有时返回 `E_NOT_READY/outbox.state` → 修为 `E_OWNER_MISMATCH/OWNER_MISMATCH/outbox.send_claimed`（同代仍 outbox.state）；P04 57/57；无第二 claim/发送。
- **V-M6a-03 / L0-M6a-01**：事实表满 `E_ARENA_FULL/FAULT_LOG_FULL`、审计满 `E_ARENA_FULL/CAPACITY`；头注释已澄清，无 ABI/行为变更。
- 其余：P03 增补 DOMAIN/CELL 绑定解析顺序 3 条（31/31）；m6a-effects 负例协议、m6a-outbox format-truncation 修复。

## 5 已知限制与未覆盖（M6a）

- D-3：M0 gate 保持最小 lv_fault_log；M6a 路径 emit 全字段，gate-origin 全字段 observer 未落（未改 M0）；`ingest_minimal` 标 `MINIMAL_PROJECTION`；MPS-52 全字段不能声称覆盖所有来源。
- 断电 U3/真实网络外发/外部收据 U2/U4、binding CORRUPT 注入（公开 ABI 无注入面）、真实用户 .so/retire guard 全联调、M5 四栏/outbox 全联调、M8 并发/性能/TSan、部分 payload/容量边界；kplug.effects/outbox 包装器未加（直接库符号，由 host/M6c 接线）。
- 不关闭 MPS 整项/G 门；不宣称生产可用。

## 6 结论与下一步

- **M6a 出口通过（M6a 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：等待 M6c signoff 与出口评审；随后 M8（隔离/性能）与 M9（MPS-01–54 全量证据、最终审核/重构）。
- 本文件与全部 M6a 证据未提交；最终统一审核/重构与批准后提交。
