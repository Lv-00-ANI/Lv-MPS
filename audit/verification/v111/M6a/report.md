# M6a 独立验证报告（task-63）

| 项 | 内容 |
|---|---|
| 验证代理 | m6a-verifier（独立于实现 lane） |
| 日期 | 2026-12-19 |
| 状态 | **正式 real-abi signoff 通过（M6a 切片，2026-12-19）**：run `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01`（lead 冻结 VM1/lead-final3；全新 BUILD `/var/tmp/lv-mps-m6av-final3`）：P01–P07 合计 242/242 checks pass，exit_criteria=true；lib/cic/kplug 共 15 项 SHA-256 与 lead 冻结值逐项一致；不关闭任何 MPS 整项/G 门。 |
| 写区 | audit/verification/v111/M6a/**、tests/v111/independent/m6a/**；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |

## 1 结论摘要

1. 独立探针经公共 ABI（`include/lvmps/**` + 文档 ops 入口）验证 M6a：效果模板/域/begin/影子九步/apply/逆与补偿/共享写与排他恢复权/独立性证据/resolve/移交/关闭与待定导出（P01/P02）；处置宿主（P03）；outbox 九态与外发语义（P04）；完整故障 v2/默认动作表/append-only/报告/flush/最小投影（P05）；静态独立性与 runner 自检（P06/P07）。
2. 冻结前实跑（工作树、私有 BUILD `/var/tmp/lv-mps-m6av/lib`）：run-03（P03 增补 DOMAIN/CELL 绑定解析顺序后）P01 50/50、P02 32/32、P03 31/31、P04 57/57、P05 39/39（209/209）、P06 20/20、P07 13/13（合计 242/242）；更早 run-01/run-02 为 239/239（P03 28）。具体 run 记录见 §2；以 run 目录 result.json 为准。
3. 发现并闭环 3 项：V-M6a-01（faults report_status 未知 id 错误映射；按 lead 裁定修实现后 P05 通过）、V-M6a-02（outbox arm 另一代已 ARMED 记录错误映射；按 lead 裁定修实现后 P04 收紧为唯一 send_claimed 并 57/57 通过）、V-M6a-03（事实表满 reason，与 M0 对齐，lead 接受 L0-M6a-01；oracle 接受 FAULT_LOG_FULL/CAPACITY）。
4. **正式 signoff（2026-12-19，VM1/lead-final3）**：在 lead 冻结树上以全新 BUILD `/var/tmp/lv-mps-m6av-final3` 运行 `run_all.py --backend real-abi`，run `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01`，tree_hash `957223e4ae8e1c79`，P01 50/50、P02 32/32、P03 31/31、P04 57/57、P05 39/39、P06 20/20、P07 13/13 → 242/242，0 fail/blocked，exit_criteria.pass=true；本 run env.md 的 `liblvmps_v111.a` SHA-256 `79bc5d5bf89a0cf5dba2b79ef64d46b4894f72f10bcf043520d79f953d4e345d`、`libcic.a` `360eb27c…aa83` 与 13 个 kplug .so SHA 与 lead 冻结清单（VM1）逐项一致（15/15 无差异）。
5. 本验证只提供 M6a 切片证据：不关闭任何 MPS 整项或 G 门，不宣称生产可用。

## 2 运行记录

正式 signoff 冻结树：commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`、dirty、tree_hash `957223e4ae8e1c79`（lead 冻结 VM1/lead-final3，含 m0-contract README/harness/contract_check 文档整合与 negative 输出格式修复；source/tests 停写，本验证报告/README 更新不改变 tree_hash 中的源码/测试）。环境 WSL2 Ubuntu 22.04 / GCC 11.4.0 / GNU Make 4.3 / Python 3.10.12 / git 2.34.1。冻结前预跑使用 `/var/tmp/lv-mps-m6av/lib`；正式 signoff 使用全新 BUILD `/var/tmp/lv-mps-m6av-final3`。

| run-id | backend | 时间(UTC) | tree_hash | liblvmps_v111.a SHA-256 | 结果 | exit_criteria |
|---|---|---|---|---|---|---|
| `20261219-e1f1a39dc7b5-dirty-82e030d1911e686f-planning-01` | planning | 2026-12-19T03:15Z 左右 | 82e030d1911e686f | — | P06 static 19/20（static.runner_never_executes_impl_tests 因 runner 文档串含 expected.json 触发误报）；P07 13/13；P01–P05 blocked | false（planning 不作验收；P06 文本修正后重跑） |
| `20261219-e1f1a39dc7b5-dirty-82e030d1911e686f-planning-02` | planning | 2026-12-19T03:16Z 左右 | 82e030d1911e686f | — | P06 20/20、P07 13/13；P01–P05 blocked（未执行） | false（预期：planning 永不作为验收） |
| `20261219-e1f1a39dc7b5-dirty-82e030d1911e686f-real-abi-01` | real-abi | 2026-12-19T03:16:45Z | 82e030d1911e686f | `3b894c3cc18355de4d4089a51395508b46c9242dee31e69898bfc5b8e2fbfb4b`（libcic `360eb27c…aa83`） | P01 50/50、P02 32/32、P03 28/28、P04 57/57、P05 39/39、P06 20/20、P07 13/13；合计 239/239 pass，0 fail/blocked | **true** |
| `20261219-e1f1a39dc7b5-dirty-82e030d1911e686f-real-abi-02` | real-abi | 2026-12-19T03:18:10Z | 82e030d1911e686f | `64885f22ff1e0b98bf52c542e9f37df88678d36deb8570a4c095845222e1cc3e`（libcic 同上） | 同上：P01–P07 合计 239/239 pass，0 fail/blocked | **true** |
| `20261219-e1f1a39dc7b5-dirty-7497e53d204b7619-real-abi-01` | real-abi | 2026-12-19T03:24:44Z | 7497e53d204b7619 | `49d367532deb81eb31ab2176e2d1401e9adea98c0fbc2afcb7732182730e166d`（libcic 同上） | P01 50/50、P02 32/32、P03 31/31、P04 57/57、P05 39/39、P06 20/20、P07 13/13；合计 242/242 pass，0 fail/blocked | **true** |
| `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01` **（正式 signoff，VM1）** | real-abi | 2026-12-19T04:36:42Z | 957223e4ae8e1c79 | `79bc5d5bf89a0cf5dba2b79ef64d46b4894f72f10bcf043520d79f953d4e345d`（libcic `360eb27c…aa83`；13 kplug SHA 与 lead 冻结一致） | P01 50/50、P02 32/32、P03 31/31、P04 57/57、P05 39/39、P06 20/20、P07 13/13；合计 **242/242** pass，0 fail/blocked；15/15 SHA 与 lead 冻结值一致 | **true** |

- 证据：`runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`；正式 signoff 为 `runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/`（含 `raw/build.log`、`raw/compile.log` 与 P01–P07 各日志；此前 run 目录均保留，append-only）。
- 正式 signoff SHA 核对（env.md vs lead VM1 清单）：liblvmps_v111.a `79bc5d5b…345d`、libcic.a `360eb27c…aa83`、kplug_base_checkers `c020c2eb…` / base_types `5cc2495e…` / boot_update `427abb3f…` / constraint `91090dff…` / control `99bb44c8…` / decider_cic `5d9850f6…` / deps `6ea1a30e…` / kernel_auth `e8b51e0c…` / lifecycle `06b6dbf2…` / meta_loader `a0fb0d36…` / protocol_system `3b51537e…` / slots_handover `57bd7458…` / type_system `98abc94a…`，共 15 项全部相等。
- 注意：run-01/run-02/run-03 是**冻结前工作树实跑**（dirty；lead 未冻结快照；run-02 在 m6c-host 修复 xproc.c 后重建 lib，lib SHA 变为 64885f22…；run-03 在 P03 增补 DOMAIN/CELL 解析顺序断言时 m6c lane 又在写 lib，tree_hash 变为 7497e53d204b7619、lib SHA 49d36753…），仅证明当时树探针/契约与实现一致，不等同正式 signoff。正式 signoff 需在 lead 冻结快照上以新 run-id 复跑并核对 lib/cic/kplug SHA 与冻结值一致（见 §6）。
- lead 2026-12-19 正式冻结（VM1/lead-final3，BUILD=/var/tmp/lv-mps-lead-final3；全量 v111-test 364/364、harness 31/31、check 172/52、ascii 184 等）；本验证随即在冻结树上完成正式 signoff（见上）。
- planning-01→planning-02 仅修 runner 的 UNCOVERED 文本（去掉字面 expected.json 以消除静态检查误报），未改任何探针断言/oracle。
- lib/kplug SHA 列表见 run 的 env.md（含 kplug_boot_update/control 等新增 wrapper）；tree_hash 记录见 result.json.tree。

## 3 发现与处置

| 编号 | 发现 | 判定依据 | 处置/复跑 |
|---|---|---|---|
| V-M6a-01 | P05 `fault.report_status_unknown_fault_rejected`：`report_status(unknown id)` 原返回 `LV_E_INTERNAL/fault.args` | fault.h 错误映射：unknown fault id (get/append_audit/report_status) → E_STALE_HANDLE/HANDLE_STALE/fault.unknown | lead 裁定按头修；m6a-effects 修改 op_report_status（先清零 out，返回 E_STALE_HANDLE/HANDLE_STALE/fault.unknown）；本验证重建 `/var/tmp/lv-mps-m6av/lib` 后 P05 39/39 通过 |
| V-M6a-02 | P04 `outbox.second_execution_cannot_arm_while_claimed`：另一代 arm 已 ARMED 记录原返回 NOT_READY/outbox.state（单发送权仍保持） | outbox.h:172-173：send right claimed by another → OWNER_MISMATCH/OWNER_MISMATCH/outbox.send_claimed | lead 裁定按头修；m6a-outbox 调整先判 claim（另一代→send_claimed；同代已 ARMED→state）；P04 严格断言唯一 send_claimed 后 57/57 通过 |
| V-M6a-03 / L0-M6a-01 | P05 `fault.fact_capacity_full_fail_closed`：事实表满 reason=FAULT_LOG_FULL（detail fault.capacity） | 头原写 LV_REASON_CAPACITY；M0 用 FAULT_LOG_FULL | lead 接受与 M0 对齐并更新 fault.h 注释；oracle 接受 FAULT_LOG_FULL 或 CAPACITY（err/detail 精确）；审计满仍 CAPACITY |

备注（非缺陷、口径登记）：P04 submit required_durability=0 用 config.default（AT2）；AT3 被 durability_insufficient 拒绝。P04 query 不可用/未决后的记录状态实现为 PENDING（头允许 pending/unknown），oracle 接受 UNKNOWN/PENDING 并断言非 NOT_SENT/CONFIRMED。CONFIRMED 记录的 resolution 实现在 receipt 确认时置 COMMITTED（头未禁止）。P03 未强求 plugin HANDLED 路径的 DEFAULT_DISPOSITION 审计（头列五类，但实现只写 attempt/result；默认路径要求 DEFAULT_DISPOSITION）。

## 4 覆盖（EU → 断言数）

| 探针 | 断言 |
|---|---|
| M6a-P01 | 50 |
| M6a-P02 | 32 |
| M6a-P03 | 31 |
| M6a-P04 | 57 |
| M6a-P05 | 39 |
| M6a-P06 静态 | 见 result.json |
| M6a-P07 自检 | 见 result.json |

EU/MPS 切片映射与逐 oracle 规则见 acceptance-plan.md 与 oracle/O1–O6。

## 5 未覆盖与残余（显式）

1. 不关闭任何 MPS 整项/G 门；M5 四栏报告/撤销策略、M6b 存储恢复、M6c 更新/多进程、M7 桥、M8 并发/隔离/性能不在本验证。
2. 断电/介质耐久（U3）未覆盖（WSL 不能证明真实断电）；不外推任意 Linux 断电保证。
3. 真实网络/外部服务/收据（U2/U4）未覆盖：外发/查询/补偿由脚本化适配器经公共 ABI 驱动真实 outbox；真实用户 .so 处置插件/M3 元数据 provider 解析/真实 retire guard 服务由 fake provider/guard 替代，M9 需真实联调。
4. binding CORRUPT / store-unavailable 注入未通过公共 ABI 黑盒覆盖（M6b P04 已覆盖 store 层 corrupt）；覆盖 ABSENT/EXPLICIT_DEFAULT/EXPIRED/REVOKED/ACTIVE_PLUGIN 与回退。
5. D-3：M0 gate 最小日志未加 observer；gate-origin 事实仅经 ingest_minimal 做有损投影（标 MINIMAL_PROJECTION）；不宣称 gate-origin 全字段。
6. 并发/压力/TSan/热路径（M8）未覆盖；探针为单进程确定性（含一次回调内重入与单发送权检查）。
7. 旧 309 项、旧 expected.json、实现测试预期表不计入证据。

## 6 正式签收记录（已完成，2026-12-19）

1. lead 通知正式冻结 VM1（lead-final3）：BUILD=/var/tmp/lv-mps-lead-final3，并给出 tree_hash/制品 SHA 清单。
2. 本验证在冻结树（commit e1f1a39、dirty、tree_hash 957223e4ae8e1c79）上以全新 BUILD `/var/tmp/lv-mps-m6av-final3`、新 run-id `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01` 运行 `run_all.py --backend real-abi`：build_rc=0、compile_rc=0、P01–P07 全 pass、242/242、exit_criteria.pass=true。
3. env.md 的 15 项制品 SHA-256（liblvmps_v111.a、libcic.a、13 个 kplug .so）与 lead 冻结值逐项比较：0 mismatches；已回填本报告 §2 与 README/acceptance-plan 状态为正式 signoff（仅 M6a 切片，不关闭整项/G 门）。
4. 交付给 lead：run-id、tree_hash、242/242、exit_criteria=true、SHA 一致；任务 task-63 complete。未改实现/公共头/Makefile/旧树/external/D13；未提交。
