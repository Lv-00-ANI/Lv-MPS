# M5 独立验证报告（task-64 / m5-verifier）

| 项 | 内容 |
|---|---|
| 验证代理 | m5-verifier（独立于 m5-contract / m5-deps / m5-revocation 实现 lane） |
| 日期 | 2026-12-19 |
| 状态 | **正式 signoff 完成（重出：runner 元数据修正后；VM1/lead-final3 冻结制品 SHA 不变）**：run-id `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`，fresh BUILD `/var/tmp/lv-mps-m5v-signoff-03`，311/311，exit_criteria.pass=true；15 个冻结制品 SHA-256 与 lead 冻结清单逐项一致（liblvmps_v111.a `79bc5d5b…`）。原 real-abi-03 因 result.json 的 EU/MPS 元数据错位作废为记录，见 §2.4/§2.5。 |
| 写区 | 仅 `audit/verification/v111/M5/**`、`tests/v111/independent/m5/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |
| 范围 | 仅 MPS-03/09/10/36/37/38 的 M5 切片；不关闭任何 MPS 整项或 G 门，不宣称生产可用。 |

## 1 结论摘要

- EU1 依赖目录/域隔离/解析状态（P01）；EU2 视图/epoch/committed 冻结/retiring/两索引/刷新/代理/环（P02）；EU3 扩展宿主边界（P03）；EU4 撤销单位/唯一执行权/冻结排空/独立性/共享写（P04）；EU5 撤销排序/暂停/补偿/四栏/未知/export-resume/真实 deps 排空（P05）；EU6 静态独立性与运行器自检（P06/P07）。
- 计划/oracle 由冻结头文字、D13/T5、架构 §9 独立转写；未复用实现预期表、实现测试或旧 309 结果。
- 探针只引用公共 `include/lvmps/**` 头与本地探针头；effect 边界为探针自建替身（仅验证 M5 编排，不替代 M6a）；deps 使用真实 `kplug_deps.so` 的公开 `lvmps_deps_ops_v1`；宿主边界符号为本征验证登记的非公共集成面（见 dependency-registry）。

## 2 运行记录（append-only）

### 2.1 工作树预冻结 planning 运行（不作验收）

- `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-planning-01`：首次 planning 运行；P06 有 3 条静态断言失败（检查字符串过严/缺显式 MPS 编号），已修正检查与 oracle 文档后复跑；本 run 保留，不删除。
- `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-planning-02`：planning `totals={expected:40,checked:35,passes:35,failures:0,blocked:5}`；5 个 real-ABI 探针按设计记 blocked，exit_criteria.pass=false（planning 永不作为验收）；P06=22/22、P07=13/13。
- `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-planning-03`：加入 P08/P09 后的 planning：`totals={expected:42,checked:35,passes:35,failures:0,blocked:7}`；7 个 real-ABI 探针按设计 blocked，exit_criteria.pass=false；P06=22/22、P07=13/13。
- `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-planning-01`：runner 元数据修正后的 planning（新 tree_hash）：`totals={expected:42,checked:35,passes:35,failures:0,blocked:7}`；7 个 real-ABI 探针按设计 blocked，exit_criteria.pass=false；P06=22/22、P07=13/13；result.json 的 mps_slice/eu_map 为 M5 口径。

### 2.2 工作树预冻结 real-ABI 运行（仅作预冻结状态，不等同正式 signoff）

- run-id：`20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01`
- 命令：`python3 tests/v111/independent/m5/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m5v`（runner 内部以 `make -j8 BUILD=/var/tmp/lv-mps-m5v/lib v111-build v111-cic v111-plugins` 构建并运行 compile_check）
- commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty=true，tree_hash `957223e4ae8e1c79`；build_rc=0，compile_rc=0。
- 环境：WSL2 Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；gcc 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.5）；GNU Make 4.3；Python 3.10.12；git 2.34.1。
- 制品 SHA-256：liblvmps_v111.a `49d367532deb81eb31ab2176e2d1401e9adea98c0fbc2afcb7732182730e166d`；libcic.a `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；kplug_deps.so `6ea1a30e4d2fe56516b2fe3a7707a48afc959c986d3e9b3b55eb614b06c80b53`（其余 kplug 见 run 的 result.json）。
- 结果：`totals={expected:301,checked:301,passes:301,failures:0,blocked:0}`；`exit_criteria.pass=true`，reasons=[]。

| 探针 | verdict | expected | checked | passes | failures | blocked |
|---|---|---:|---:|---:|---:|---:|
| M5-P01 deps/域隔离/解析/发布 | pass | 56 | 56 | 56 | 0 | 0 |
| M5-P02 视图/epoch/committed 冻结/retiring/刷新/代理/环 | pass | 50 | 50 | 50 | 0 | 0 |
| M5-P03 扩展宿主边界 | pass | 33 | 33 | 33 | 0 | 0 |
| M5-P04 撤销单位/唯一执行权/冻结排空/独立性/共享写 | pass | 69 | 69 | 69 | 0 | 0 |
| M5-P05 排序/暂停/跨域补偿/四栏/未知/export-resume/deps 排空 | pass | 58 | 58 | 58 | 0 | 0 |
| M5-P06 静态独立性/范围诚实 | pass | 22 | 22 | 22 | 0 | 0 |
| M5-P07 运行器自检 | pass | 13 | 13 | 13 | 0 | 0 |


### 2.3 工作树预冻结 real-ABI 运行二（含 P08/P09 补测；仍为预冻结）

- run-id：`20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-02`
- 同一命令与 build-root；build_rc=0、compile_rc=0；tree commit/tree_hash 同 2.2（dirty：加入独立验证文档/探针后 tree_hash 仍以当次 result.json 为准）。
- 结果：`totals={expected:311,checked:311,passes:311,failures:0,blocked:0}`；`exit_criteria.pass=true`。P01=56、P02=50、P03=33、P04=69、P05=58、P06=22、P07=13、**P08=5、P09=5**。
- 补测：P08 未配置 compensate 钩子 → foreign 项 REFUSED/compensation_unavailable、FAILED、零 dispose；界内项仍 COMPLETED。P09 未配置 isolate 钩子 → independence ISOLATE / shared-write ISOLATE 均 FAILED、项 REFUSED/isolate_unavailable、零 dispose（run 传播 E_NOT_READY 属契约允许）。
- 说明：real-abi-01（301/301，7 探针）保留为历史预冻结记录，已由 real-abi-02（311/311，9 探针）覆盖当前探针集合；两者均为工作树预冻结，不等同正式 signoff。

说明：以上为工作树预冻结预检（实现 lane 尚未全部停写、lead 尚未发出冻结通知），**不写成正式 signoff**；正式 signoff 需在 lane 停写+冻结通知后以新 run-id 复跑并核对 lib/kplug SHA 与 lead 冻结值一致（记录追加到本节）。


### 2.4 正式 signoff（重出：runner 元数据修正后；VM1 冻结制品 SHA 不变）

- 发布记录：原正式 signoff `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-03`（signoff-01，311/311）保留为历史；其探针本体与计数正确，但 `result.json` 的 `eu_map`/`mps_slice` 误用了 M6a 内容（m9-verifier 发现），**已作废为 signoff-of-record**，由本节重出 run 替代；修正与重出过程见 §2.5。
- 触发：lead 正式冻结通知（2026-12-19，`/var/tmp/lead-final3.log` ALL_DONE；v111-test 364/364、v111-check 172/52、v111-harness 31/31、v111-plugins 13 kplug+8 examples）。
- 全新 BUILD：`/var/tmp/lv-mps-m5v-signoff-03`（独立于预冻结 `/var/tmp/lv-mps-m5v` 及此前 signoff-01/02；未预先存在）；命令：`python3 tests/v111/independent/m5/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m5v-signoff-03`。
- 正式 run-id（记录）：`20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`；backend=real-abi；build_rc=0，compile_rc=0；result.json 的 timestamp/制品 SHA 见 run 目录。
- tree：commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`、dirty=true、tree_hash `4b411115892d1382`。**说明**：与 VM1 原 run（`957223e4ae8e1c79`）的 status_lines 差异仅为新增未跟踪文档 `audit/implementation/v111-{m5,m6a,m6c}-exit-review.md`（3 行），source/tests 无改动；且 tree_hash 只哈希 status+diff、不含未跟踪内容。冻结身份以 lead 冻结清单 + 本轮实编 15 个制品 SHA-256 逐项一致为准。
- 制品 SHA-256 逐项核对（result.json.artefact_sha256 vs lead 冻结清单）：**15/15 一致，0 mismatch，0 extra**：
  - liblvmps_v111.a `79bc5d5bf89a0cf5dba2b79ef64d46b4894f72f10bcf043520d79f953d4e345d`
  - libcic.a `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`
  - 13 个 kplug（含 kplug_deps.so `6ea1a30e4d2fe56516b2fe3a7707a48afc959c986d3e9b3b55eb614b06c80b53`）全部与 lead 清单一致（逐项值见 run 的 result.json）。
- 结果：`totals={expected:311,checked:311,passes:311,failures:0,blocked:0}`；`exit_criteria.pass=true`，reasons=[]；无超时/信号/启动错误；各探针 rc=0。

| 探针 | verdict | expected | checked | passes | failures | blocked |
|---|---|---:|---:|---:|---:|---:|
| M5-P01 | pass | 56 | 56 | 56 | 0 | 0 |
| M5-P02 | pass | 50 | 50 | 50 | 0 | 0 |
| M5-P03 | pass | 33 | 33 | 33 | 0 | 0 |
| M5-P04 | pass | 69 | 69 | 69 | 0 | 0 |
| M5-P05 | pass | 58 | 58 | 58 | 0 | 0 |
| M5-P06 | pass | 22 | 22 | 22 | 0 | 0 |
| M5-P07 | pass | 13 | 13 | 13 | 0 | 0 |
| M5-P08 | pass | 5 | 5 | 5 | 0 | 0 |
| M5-P09 | pass | 5 | 5 | 5 | 0 | 0 |

- 结论：M5 独立验证切片（MPS-03/09/10/36/37/38 的 M5 部分）在 VM1 冻结树上正式签收通过；不关闭任何 MPS 整项或 G 门，不宣称生产可用；未覆盖/外部依赖见 §5。


### 2.5 元数据错位修正与重出记录（append-only）

- 发现（m9-verifier）：`tests/v111/independent/m5/scripts/run_all.py` 由 M6a runner 派生时，`EU_MAP`/`MPS_SLICE`/`UNCOVERED` 仍为 M6a 内容（MPS-07/08/15/38/52/53/54，EU 为 effect/outbox/故障），与 M5 acceptance-plan/report/静态探针的 MPS-03/09/10/36/37/38 不一致。探针本体 311/311 正确，但 `result.json` 的 `mps_slice`/`eu_map` 错位。
- 修正（仅本验证写区）：`run_all.py` docstring task-63→task-64；`EU_MAP` 改为 acceptance-plan 的 EU1–EU7（EU1=P01、EU2=P02、EU3=P03、EU4=P04、EU5=P05、EU7=P08/P09、EU6=P06/P07）；`MPS_SLICE` 改为六项：MPS-03=[P01,P02]、MPS-09=[P04,P05,P08,P09]、MPS-10=[P02,P05]、MPS-36=[P01,P02]、MPS-37=[P01,P02]、MPS-38=[P04,P05,P08,P09]；`UNCOVERED` 改为 M5 report §5 口径。探针语义/断言数未改（311 case 不变）。
- 重出尝试一（失败，保留历史）：run-id `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-01`，BUILD `/var/tmp/lv-mps-m5v-signoff-02`；`totals={expected:311,checked:311,passes:310,failures:1,blocked:0}`，exit pass=false，唯一失败 P06 `static.runner_never_executes_impl_tests`——原因为新 UNCOVERED 文案含字面 `expected.json` 触发静态探针的旧证据引用禁词。该 run 不得计验收；修正文案为“旧预期表”（不含禁词），未改探针检查。
- 重出正式 run（记录）：`20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`，BUILD `/var/tmp/lv-mps-m5v-signoff-03`；`totals={expected:311,checked:311,passes:311,failures:0,blocked:0}`，exit_criteria.pass=true；分流 P01=56、P02=50、P03=33、P04=69、P05=58、P06=22、P07=13、P08=5、P09=5。
- 重出 run 的 `result.json` 元数据核对：`mps_slice` 键恰为 MPS-03/09/10/36/37/38 六项；`eu_map` 键为 EU1–EU7 对应 M5 plan；`uncovered` 为 M5 口径（无 M6a MPS/outbox/故障条目）。
- 重出 run 的制品 SHA-256 与 VM1/lead 冻结清单逐项核对：**15/15 一致，0 mismatch，0 extra**（liblvmps_v111.a `79bc5d5b…`、libcic.a `360eb27c…`、kplug_deps.so `6ea1a30e…`，其余 12 kplug 一致），即 VM1 冻结 SHA 不变。

## 3 发现 / 裁定 / 澄清（预冻结；lead 已接受 V-M5-01..05 口径）


- V-M5-01（oracle 澄清）：`run` 对终态记录返回当前报告且不重新执行（revocation.h L277）；因此“曾 UNDONE 重现 APPLIED → RESIDUAL”不是普通 `run` 的路径，而是 `resume` 校验路径（头 L239–251）。探针把普通 run 按“返回报告/re-execution=0”断言，重新出现检测的 resume 黑盒构造列为未覆盖（需要可控持久化快照/新服务实例）。
- V-M5-02（oracle 澄清）：累计报告在同一 revocation 内已由本次撤销 UNDONE 的项在后续 run 保持 UNDONE（不重执行、不改为 already_settled SKIPPED）；already_settled 仅用于本请求开始前已结清的贡献（如初态 UNDONE/COMPENSATED/CANCELLED）。与头 L193–197/L545–549 的“处理前状态”语义一致。
- V-M5-03（oracle 澄清）：adapter-route PENDING 项的 query/重试受请求有效 retry_limit 约束；默认 policy（NULL/retry_limit=0）下不查询不重试（头 L205–209、实现报告裁定 5）。P05 用显式 retry_limit>=1 的请求验证“先查询再有界重试”。
- V-M5-04（oracle 澄清）：`lv_dep_change` PROVIDER 类型要求 `realm != 0`（deps.h L384–392 的 “realm + ...” 与 validate 实现一致）；无 service_key 时以 realm+provider/provider_gen 仅经实际引用索引/发布关系取种子，探针验证 retiring 引用被纳入且无该引用的 Cell 不被刷新。
- V-M5-05（契约文字歧义，已在 O1 登记并采用裁定）：可选边缺失的 `state_detail`：views.h L233–236 字段规则为 last_error=LV_OK/detail=NULL；deps.h L68 注释提到 `deps.optional_absent`。实现与契约报告 §4 采用 views.h 字段规则；P01 按此通过，建议 lead 在最终合并时统一头注释文字。
- V-M5-06（覆盖限制）：P04 初始计划包含的若干独立性负例（missing tests bit、empty observer、duplicate pair、pair not selected）因 revocation 记录上限 32（公共契约 L332）被裁剪，保留 not_proven/conflict/missing flag/flag-field contradiction/alias/shared-write-no-exclusive/covered short/out_count mismatch/empty evidence/both-sides-selected/hook error/over-capacity + isolate 三态 + valid proof；裁剪项不由独立探针计通过（如需可在后续新进程探针补测）。
- V-M5-07（已由 P08/P09 补测）：P08 以独立进程 configure（省略 compensate）验证：foreign 项 REFUSED basis `revocation.basis_compensation_unavailable` → FAILED，零 dispose、零 compensate 调用；in-bound 项仍 COMPLETED（5/5）。P09 以独立进程 configure（省略 isolate）验证：independence ISOLATE 与 shared-write ISOLATE 均不报 ISOLATED、不以 dispose 替代；报告 FAILED、项 REFUSED basis `revocation.basis_isolate_unavailable`、零 dispose；run 对缺失/失败 isolate 返回传播的 E_NOT_READY（头 L279–286/报告裁定允许）(5/5)。仍未单独覆盖：同域 OOB ENTRY_UNAVAILABLE 且无适配器（P08 项为 foreign 路由）；无需补测的 source 侧预期不计入本验证。

## 4 独立性/诚信核对

见 P06 静态断言与 dependency-registry：无实现内部头引用、无实现测试/旧 expected、无网络、证据只写 runs 目录；oracle 不由实现预期表反推。

## 5 未覆盖 / 外部依赖（最终口径）

1. 不关闭任何 MPS 整项或 G 门；仅 MPS-03/09/10/36/37/38 的 M5 切片。
2. M6a 效果记录/影子/逆/补偿本体由 M6a 独立验证承担；P04/P05 使用探针 effect 边界替身，不替代 M6a，不构成真实 effect 服务端到端证据。
3. 真实 lifecycle/outbox 集成、真实崩溃/断电/跨进程恢复、TSan/压力、M6c 多进程/隔离/更新不在本切片。
4. resume 仅验证同服务内快照完整性/幂等/冲突；真正“新服务实例/重启后 resume”与 resume-时重现 APPLIED 检测未由独立探针构造（见 V-M5-01）。
5. 真实网络/GitHub/外部收据不覆盖（U2/U4）；补偿由探针脚本化钩子驱动。可选钩子缺失路径已由 P08/P09 覆盖；同域 OOB ENTRY_UNAVAILABLE 无适配器分支仍未独立构造。
6. deps 扩展宿主 API 非公共 ABI；探针本地登记并黑盒调用；其生产接线（meta_loader OUTBOUND/instance_state/slots 桥接）待集成，不由本验证宣称完成。
7. 旧 309 项、旧 expected.json、实现方测试预期表不计入 M5 证据与计数。
8. 并发/压力/TSan 不在本验证；deps 并发由 M5 实现侧对抗测试与 M8 承担。
