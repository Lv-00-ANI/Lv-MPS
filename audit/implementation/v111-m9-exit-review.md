# M9 最终验收与出口评审（MPS-01–54，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 最终证据 | `audit/verification/v111/M9/**` REV 1.0（final-acceptance-report、mps-evidence-matrix/detail、json/csv、gate-status、external-evidence-and-user-inputs、reruns/**、crosscheck-output） |
| 最终冻结 | **final4**：lib `280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f`；libcic `360eb27c…`；13 kplug；15 项 SHA 见 M9/freeze-sha-final4.txt；`v111-test` 365/365、harness 31/31、check 172/52、plugins 13+8、ascii 184、doc、lock；legacy 首次负载瞬时失败后同 BUILD 重跑 failures=0 |
| **最终结论** | **不可签收；不得宣称全量完成或生产可用。MPS-01–54 整项 pass=0、partial=48、blocked=2、uncovered=4；G1–G7 未关闭，G8 未进入，G0 无正式门报告。** |

## 1 最终矩阵（M9 REV 1.0）

- pass **0**；partial **48**；blocked **2**（MPS-12、MPS-48）；uncovered **4**（MPS-20、MPS-22、MPS-24、MPS-28）。
- 0 个门关闭（G1–G7 未关闭，G8 未进入，G0 无正式门报告）；无书面豁免；旧 309 不计入。
- 只读交叉核验 crosscheck_evidence.py：RC=0，158 PASS/0 FAIL（证据路径、原 signoff、final4 rerun、M8 计数/tree/lib/freeze 校验；G1–G7 无 pass）。

## 2 final4 统一复跑结果（M9，6 个 slice 全通过/部分通过）

- M2 287/287、M3 540/540、M4 460/460、M5 311/311（M5 mps_slice 修正后）、M6a 242/242、M6b 442/442、M7v 363/363；M6c 191 checked pass + P06 blocked（0 checked）；M8 113 checks/110 pass/3 fail（all_pass=false）；全部使用 lib `280ec15c…`。
- M0：128 pass/3 fail/1 error/1 blocked。P06 build_lock_probe 600s timeout（更长 1500s 直跑 35/39，B2c 多目标 120s 上限仍超时）；P07 fail 6/8：旧静态探针 listed 105/disk 118，但 Makefile 已改为 find 自动发现且 obj/kernel/host/host.o、obj/kernel/diag/perf_diag.o 已编译 → **旧探针漂移，非构建漏编**；P10 fail 5/6：M6a 合法符号 `lvmps_fault_action_from_disposition` 命中旧 forbidden 表 → **旧探针漂移**；P05 blocked（模型适配器）。M0 未重签。
- M1：原 runner 在 final4 缺 CPython embed 链接→P01–P09 blocked；经 lead 批准 M9 兼容副本仅追加 embed ldflags 后 199/201；P01 26/28，2 fail 为旧 `count_so_files(tmpdir)==7` vs final4 13 kplug 静态漂移；其余 10 探针通过；该 rerun 的 mps_slice 元数据不一致，不据此判 pass。M1 未重签。
- M2 原 runner 同样 blocked；兼容 runner 287/287 全过（仅链接修复）。
- tree_hash 在复跑期间因未跟踪验证文档增加而分批为 1ac09a9f / 4ef41b76 / 2a5c0c93；source/tests 冻结、lib 全程 280ec15c；以 15 项产物 SHA 为锚。

## 3 M8 signoff（final4；独立）

- run `20261219-m8v-vm1-signoff-02`：113 checks/110 pass/3 fail/0 blocked；`all_pass=false`；budget_declared=false；mps17_pass=false；freeze 15/15 一致。
- V-M8-01：gate.invoke 每 op mutex lock/unlock（10–14/op）+ clock_gettime 2/op，静态可达；零目标 B0 违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 的项成立；gate ticket 墓碑不回收（设计评估项）；EU3/EU7 fail。
- 真实 OS 隔离/多进程/可观测性切片通过；MPS-02/07/12/51 slice pass；MPS-17 observations only（U9 无预算，不通过）；MPS-48 blocked（P06）。

## 4 未关闭/需用户裁定（M9 §5/§6）

- (a) 无切片 owner 的 MPS-28（G1 必需）、MPS-22（G2）、MPS-20（G4）、MPS-24（G6）uncovered；MPS-34 主体（五维所有权/双确认）无切片；MPS-16 仅 M0 预验。请裁定后续工作项或书面豁免（豁免≠通过）。
- (b) M0/M1 旧探针漂移/超时是否更新旧探针后重验或仅记录；当前未重签。
- (c) V-M8-01：热路径重构（去除逐 op mutex/clock 或提供预算与目标硬件）或修订验收条款；当前 strict-hot 不成立、MPS-17 不通过。
- (d) U1–U10 全部未提供、无书面范围裁剪；U9 无预算；请提供外部证据/范围决定。
- (e) P06/U-REBUILD-FULL → MPS-12/48/EU4 blocked；M6c U-A1（候选真实执行）、U-UNKNOWN（commit 故障注入）；MPS-19/U-A1、MPS-52 gate-origin 仅 MINIMAL_PROJECTION、MPS-30 kplug.effects/outbox 包装未加、MPS-14 第二合法 registry 不可构造、M3 stage8/9 深层绑定受冻结 ABI 限制等未覆盖，需后续实现/契约变更。
- 其他：legacy 首次负载瞬时失败 `test_integration_handover:712 err_draining>=1` 同 BUILD 重跑 failures=0；不进入 v1.11 证据。
- 顶层 v111 README 状态矩阵缺失（M9 evidence-matrix 提供基线）；gate-reports/G0..G8.md 未建立。

## 5 结论与建议

- **最终验收结果：不通过签收。** 已完成 M0–M7/M6b/M5/M6a/M6c 及 M8 切片的实现/独立 signoff，但整项 evidence 仅 partial/blocked/uncovered；G1–G7 未关闭。
- 建议：先由用户对上述 (a)–(e) 逐项裁定（后续工作/书面范围决定/预算与硬件/外部证据），再决定下一迭代；当前不得提交、不得宣称生产可用或全量完成。
- 本文件及全部证据未提交；最终统一审核/重构与批准后提交。
