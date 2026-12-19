# M9 最终验收报告（MPS-01–54 全量证据评估）

| 项 | 内容 |
|---|---|
| 版本/状态 | **REV 1.0 — 最终评估版本（2026-12-19，Asia/Shanghai）**：基于 final4 冻结树（lib `280ec15c…`）、M8 signoff、M9 统一复跑。**结论：不可签收**（原因与残余见下）；本报告不构成用户最终签收，最终签收由用户作出 |
| 评估对象 | D13 v1.11 附录 C MPS-01–54；M0–M8 独立验证证据；M9 final4 统一复跑 |
| 设计/验证权威 | D13 v1.11；P-013；T5 验证计划；架构报告 §18；实施计划；各 milestone 出口评审与 M8 exit review |
| 独立性 | M9 仅读取证据与 result.json 并做只读交叉核验；未改实现/公共头/Makefile/旧树/external/D13/M0–M8 写区；未提交。final4 复跑在最终树以独立 BUILD `/var/tmp/lv-mps-m9-*` 执行，结果落 `audit/verification/v111/M9/reruns/**` |
| 证据口径 | 旧 309 项不计；planning/dry/model-selftest/失败重出 run 不计验收；切片“通过”不关闭整项；未执行/未覆盖/blocked 不计通过 |

## 1 最终结论

- **MPS-01–54 整项状态**：`pass` **0** 项；`partial` **48** 项；`blocked` **2** 项（MPS-12、MPS-48）；`uncovered` **4** 项（MPS-20、MPS-22、MPS-24、MPS-28）。**没有任何一项达到整项通过。** 逐项见 [mps-evidence-matrix.md](mps-evidence-matrix.md) / [mps-evidence-detail.md](mps-evidence-detail.md)。
- **验收门**：**G1–G7 全部未关闭**；G8 未进入；G0 无正式门报告；无书面豁免。见 [gate-status.md](gate-status.md)。
- **final4 统一复跑**：M2–M7 及 M8 的声明切片在最终树（lib 280ec15c…）重复通过/保持 blocked；**M0 重跑 3 fail + 1 timeout error + 1 blocked（旧探针漂移/超时，未重签）**、**M1 兼容重跑 199/201（旧探针漂移，未重签）**；不计为通过也不计为实现失败（lead 裁定）。
- **M8 signoff**：113 checks / 110 pass / **3 fail** / 0 blocked；`all_pass=false`；**V-M8-01 严格热路径不成立**；**MPS-17 不通过**（U9 budget 未声明 + strict-hot fail）；**MPS-48 not_executed/blocked**；MPS-02/07/12/51 slice pass；不关闭任何整项/G 门。
- **U1–U10 均未提供**，也无书面范围裁剪/豁免（lead 2026-12-19 确认）。
- **不可宣称全量完成或生产可用。**

## 2 证据基础（可复核）

### 2.1 原 milestone signoff（过程证据，分属多棵树）

| 里程碑 | run-id（简） | tree_hash | lib 前缀 | 探针 | 通过/已检 | blocked | 主要切片 MPS |
|---|---|---|---|---:|---:|---:|---|
| M0 | …467bc26d-real-abi-03 | 467bc26dbbf91fe7 | 58c18feb | 16 | 164/164 | 1（模型 P05） | 16/17/29/30/35/44/50/51/52 仅预验，无 mps_slice |
| M1 | …5a999bc3-real-abi-01 | 5a999bc3694c3f6b | 11f33324 | 11 | 202/202 | 0 | 05/06/23/29/35/41/44/50/51/52 |
| M2 | …a24f7af6-real-abi-02 | a24f7af6d50eb26e | 3dbe5aeb | 11 | 287/287 | 0 | 41/42/43/45/47 |
| M3 | …fe740343-real-abi-01 | fe7403436d15efb7 | 973bc310 | 10 | 540/540 | 0 | 01/04/10/11/21/25/26/27/30/45/47 |
| M4 | …897efd74-real-abi-01 | 897efd7422287c78 | 88cdd725 | 13 | 460/460 | 0 | 33/34/39/40/46/51/54 |
| M5 | …4b411115892d1382-real-abi-02 | 4b411115892d1382 | 79bc5d5b | 9 | 311/311 | 0 | 03/09/10/36/37/38（重出后 mps_slice 正确） |
| M6a | …957223e4…-real-abi-01 | 957223e4ae8e1c79 | 79bc5d5b | 7 | 242/242 | 0 | 07/08/15/38/52/53/54 |
| M6b | …897efd74-real-abi-01 | 897efd7422287c78 | 88cdd725 | 10 | 442/442 | 0 | 12/14/15/18/32/54 |
| M6c | 20261219-m6cv-vm1-signoff-02 | 96947486546522e5 | 79bc5d5b | 8 | 191/192 已检 | 1（P06） | 19/31/49/51 pass；12/48 blocked |
| M7 | …897efd74-real-abi-01 | 897efd7422287c78 | 88cdd725 | 11 | 363/363 | 0 | 13/17/29 |

合计：106 探针；**3,202 个通过 case**；显式 blocked 2（M0-P05、M6c-P06）；失败 0。这些是**原树上的分片过程证据**，不是 final4 同树证据。

### 2.2 final4 统一复跑（M9/reruns；同树切片证据）

| 里程碑 | 复跑 run-id | tree_hash | 探针 | exp/chk/pass | blocked | fail/error | 结果 |
|---|---|---|---:|---|---:|---|---|
| M0 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 16 | 132/131/128 | 1 | 3 fail + 1 error | **未重签/异常**：P06 timeout 600.08s；P07 6/8（T1/T2 旧静态清单）；P10 5/6（M6a 合法符号命中旧 forbidden 表）；P05 模型 blocked。EC4/EC5 fail。 |
| M1 | m9-final4-compat-real-abi-01 | 1ac09a9f2c867f6a | 11 | 201/201/199 | 0 | 2 fail | **未重签**：M9 兼容 runner（仅 CPython embed 链接，lead 批准）。P01 26/28（count_so_files==7 vs 13 旧探针漂移）；EU1 fail；其余 10 探针全过；result mps_slice 仍全标通过→runner 元数据不一致。 |
| M2 | m9-final4-compat-real-abi-01 | 1ac09a9f2c867f6a | 11 | 287/287/287 | 0 | 0 | **pass**（M9 兼容 runner 仅链接修复） |
| M3 | m9-final4-real-abi-01 | 4ef41b76e1659600 | 10 | 540/540/540 | 0 | 0 | **pass**（EU1–EU9） |
| M4 | m9-final4-real-abi-01 | 4ef41b76e1659600 | 13 | 460/460/460 | 0 | 0 | **pass**（EU1–EU9） |
| M5 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 9 | 311/311/311 | 0 | 0 | **pass**（mps_slice=MPS-03/09/10/36/37/38） |
| M6a | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 7 | 242/242/242 | 0 | 0 | **pass** |
| M6b | m9-final4-real-abi-01 | 4ef41b76e1659600 | 10 | 442/442/442 | 0 | 0 | **pass**（EU1–EU9） |
| M6c | m9-final4-real-abi-01 | 2a5c0c93a5459d67 | 8 | 192/191/191 | 1 | 0 | **pass with blocked**：P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true |
| M7 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 11 | 363/363/363 | 0 | 0 | **pass**（EU1–EU10） |

- 全部复跑链接 lib `280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f`（final4；crosscheck 校验）。
- 合计（10 个复跑 suite）：3,170 expected / 3,168 checked / **3,163 pass** / 5 fail / 2 blocked / 1 error（P06 timeout）。
- tree_hash 分批：1ac09a9f（M0/M1/M2/M5/M6a/M7）、4ef41b76（M3/M4/M6b）、2a5c0c93（M6c）。差异来自运行期间验证文档（未跟踪 audit 文件）增加；**source/tests 已冻结，lib SHA 全程一致**；最终以 15 项产物 SHA 为锚。
- 原始 runner 的 M1/M2 blocked 重跑保留（`reruns/M1/m9-final4-real-abi-01`、`reruns/M2/m9-final4-orig-real-abi-01`）；M5/M6a/M6c 使用仅改 `SCRIPT_DIR`/`RUNS_DIR` 的 M9 兼容副本（原 runner 未改，输出在 `/var/tmp` 后复制 M9）。

### 2.3 M8 signoff（final4；独立 m8-verifier）

- run `20261219-m8v-vm1-signoff-02`（tree_hash bcb3b96f20d716dc；15/15 SHA = final4；`M8/report.md`、`audit/implementation/v111-m8-exit-review.md`）。
- P01 21/21、P02 24/24、**P03 17/19 fail 2**、P04 14/14、P05 11/11、**P06 9/10 fail 1**、P07 14/14 → **113 checks / 110 pass / 3 fail / 0 blocked**；all_pass=false；budget_declared=false；mps17_pass=false。
- EU1/2/4/5/6/8/9 pass；**EU3 fail、EU7 fail**（V-M8-01）；MPS 切片：MPS-02 pass、MPS-07 pass、MPS-12 pass、MPS-51 pass；**MPS-17 observations_only（不通过）**；**MPS-48 not_executed/blocked**。
- **V-M8-01**：稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket 10/op，真实 type/auth 14/op）+ clock_gettime 2/op；静态可达 clock_gettime@clock.o、pthread_mutex@cell_core.o/fault_log.o；零目标 B0 下违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 项成立。gate ticket 墓碑不回收（max_tickets 为单实例生命周期总准入上限、扫描随已用线性增长；设计评估项）。
- 正面独立证据：fast path 堆分配 0、socket/connect 0；strace 0/2000/20000 ops 总 syscall 238/238/238；真实 type/auth latency n=60 p50 1207.5ns/p95 1532.4ns；gate+FAST hook 有界 64 票 n=10000 p50 411.9/p99 736.4/p99.9 11523.2 ns；无拦截器 10000 p50 350.2ns；慢 hook p50 184287ns；STRICT_HOT+SLOW 拒绝且 hook 零调用；N/10N meta/task 0/0；真实 OS 隔离（UNTRUSTED ISOLATED RUNNING、/proc 核对 NoNewPrivs/Seccomp/Cap*/Uid/Gid/ns/RLIMIT/cgroup、helper socket/setuid/open 被拒、RO root/USER+PID ns 真实施加、unknown seccomp/缺 cgroup/OTHER/observed_only 等 REFUSE）；真实控制/隔离 worker 多进程切片；可观测性默认零分配/可关闭/有界/不改判决。
- M8 明示未覆盖：U-META-FULL、U-REVOKE、U-OS-GENERAL（仅 WSL2 root）、U-TARGET-HW、U9 无预算、MPS-48 not_executed；未做多线程/TSan 全量。

### 2.4 lead final4 实现侧复跑与 legacy 瞬时失败

- lead `/var/tmp/lead-final4.log`：`v111-test` **365/365**（unit 109、neg 198、adv 58）、harness 31/31、check 172/52、plugins 13 kplug+8 examples、ascii 184、doc、lock；15 项产物 SHA 见 `M9/freeze-sha-final4.txt`。
- **legacy 首次 1 负载瞬时失败**：`test_integration_handover:712 err_draining>=1`；同 BUILD 重跑 RC=0 failures=0（`/var/tmp/lead-final4-legacy.log`），standalone 亦 failures=0。**记录保留、不隐去**；legacy 属旧 v1.2，不进入 v1.11 证据，也不改变切片结论。

## 3 不能签收的直接原因（最终）

1. **整项无 pass、门未关闭**：0/54 pass；G1–G7 未关闭；G8 未进入。
2. **无切片 owner 的未覆盖项**（lead 裁定不扩范围）：**MPS-28（G1 必需）、MPS-22（G2 必需）、MPS-20（G4 必需）、MPS-24（G6 必需）** 无任何切片级证据；**MPS-34 主体**（五维所有权/双确认）无切片；**MPS-16** 仅 M0 预验。详见 §3.1。
3. **M6c-P06 / U-REBUILD-FULL blocked**：MPS-12、MPS-48 与 EU4 blocked；M8 真实多进程/隔离切片虽给 MPS-12 slice pass，仍不关闭整项；P06 源未实现。
4. **M8 真实失败 V-M8-01**：严格热路径不成立（逐 op mutex+clock、静态可达禁入符号）；**MPS-17 不通过**（另加 U9 budget 未声明，按 T5 只报观测）；MPS-02 不宣称全量（U-META-FULL）；MPS-48 not_executed；M8 不关闭 G 门。
5. **M9 final4 统一复跑暴露旧探针漂移/超时**：M0 P06 timeout、P07/P10 fail；M1 P01 26/28；M1 result mps_slice 与 EU1 fail 不一致。均不计通过、不算实现失败、未重签（§3.2）。
6. **MPS-19 未覆盖 U-A1/U-UNKNOWN**：A1 仅 staged 结构/预算自检（冻结 update.h 无 loader/CellCore/隔离执行器参数），未真实启动候选；commit 未知故障注入/双写者并发未实跑；U4 信任锚声明未提供。
7. **U1–U10 全部未提供/无书面豁免**：U2/U4 阻碍 MPS-32/19/31；U3 阻碍 08/14/15/53/54 断电子项；U5 阻碍 CIC 批准版本（41/42/43/45/47/48）；U6 阻碍生产隔离部署（29/12/48）；U7 阻碍 GPU/Lean（41/29）；U8 阻碍真实外发（15/53）；U9 阻碍 MPS-17；U1/U10 阻碍范围/最终签收。
8. **其它显式未覆盖/缺口**：MPS-30 的 effects/outbox 为直接库符号（kplug 包装器未加，清单≠实际装载未全量）；MPS-52 gate-origin 仅 MINIMAL_PROJECTION（D-3，全字段 observer 未落地）；MPS-14 快照首差异正例公共 ABI 不可构造；M3 装配 stage 8/9 深层绑定核验受冻结 ABI 限制；MPS-07 三类生效点/强撤权资源侧隔离未覆盖（U-REVOKE）；MPS-44/50 完整行为/旁路处置未闭环。
9. **流程物缺失**：`gate-reports/G0..G8.md` 未落盘；顶层 `audit/verification/v111/README.md` 未建立（本 M9 提供基线）；M4 README 仍指 pre-freeze run-06（已记录）；无用户最终签收。

### 3.1 未关闭门 / 无切片 owner / 建议用户裁定或后续工作项（lead 2026-12-19 裁定）

| MPS | 主门 | 状态 | 情况 | 切片 owner / 建议 |
|---|---|---|---|---|
| MPS-28 | G1 | uncovered | 无任何切片证据；不在 M8；G1 关闭必需项（统一执行域与角色可组合） | **无切片 owner** — 建议用户裁定为后续工作项或书面豁免 |
| MPS-22 | G2 | uncovered | 无任何切片证据；不在 M8；G2 关闭必需项（模块组不持有成员生命周期） | **无切片 owner** — 同上 |
| MPS-20 | G4 | uncovered | 无任何切片证据；不在 M8；G4 关闭必需项（子系统权利受父级限制/引用环） | **无切片 owner** — 同上 |
| MPS-24 | G6 | uncovered | 无任何切片证据；不在 M8；G6 关闭必需项（同签名不推出行为可替换） | **无切片 owner** — 同上 |
| MPS-34 | G4 | partial | 仅 M4 授权连续性切片；五维所有权/转移双确认/义务结清/未知效果责任无切片；不在 M8 | **主体无切片 owner** — 建议用户裁定为后续工作项 |
| MPS-16 | G5 | partial | 仅 M0 级预验（P10/P11）；无完整切片（合法空集/expected>0 checked=0/unknown/溢出/缺失检查器/异常退出判定） | **无完整切片 owner** — 建议用户裁定为后续工作项 |
| MPS-02 | G2 | partial | M8 slice pass（N/10N 元域增量 0、边界对照非零）但 U-META-FULL：无 pause/租约到期/恢复后重验；不宣称全量 | m8-verifier 已完成切片；整项仍需后续工作项 |

按 lead 裁定，不临时扩展 M8 或新增实现范围；以上在 M8 后仍按实际状态保留为 uncovered/partial，**不得关闭 G1–G7，不得宣称任何整项 pass**。若用户希望最终签收，需另行指派后续工作项，或按 T5 对相应门/项作书面豁免（豁免≠通过；当前无任何豁免）。

### 3.2 final4 统一复跑异常与旧探针漂移（lead 已裁定记录方式；不改 M0/M1 写区、不重签）

| 项 | 现象 | 判定（lead 2026-12-19 裁定） | 证据 |
|---|---|---|---|
| M0-P06 | `rc=None timed_out=True elapsed=600.08s`；B1–B2/B2c clean/v111-build/v111 等已 pass | runner 对 P06 硬编码 600s；补充直跑（`timeout 1500`）完成：**35/39 pass、4 fail**——B2c_complete 的 v111-harness/unit/negative/test 各在 120s 单目标超时（探针逐目标 120s 上限；其日志显示同一 owner 前一 build 仍持锁等待）；B1–B10 锁行为（owner/PID、全入口等待、不支持非 owner 释放、超时拒绝、SIGKILL 后 stale=free、自定义 BUILD、lock-test、cwd 无关、源树未改）通过。**原 600s timeout 与补充 4 个 timeout 均如实记、不计通过**（非锁失败证据，属探针超时上限） | `M9/reruns/M0/m9-final4-real-abi-01/raw/M0-P06.log`；`M9/reruns/M0/supplemental-M0-P06-direct.log` |
| M0-P07 | T1 fail、T2 fail：listed=105/disk=118；T3 compile 105 src all_v111 通过 | lead 核对 final4 Makefile 用 `find` 自动发现，`obj/kernel/host/host.o` 与 `obj/kernel/diag/perf_diag.o` 已编译 → **旧静态探针过期（非构建漏编）** | `M9/reruns/M0/.../raw/M0-P07.log` |
| M0-P10 | C4 fail：lib 中 `lvmps_fault_action_from_disposition` 命中 forbidden_syms | M6a 合法公共符号命中 M0 旧 forbidden 表 → **旧探针漂移** | `M9/reruns/M0/.../raw/M0-P10.log` |
| M1-P01 | `fault_copy_plugin_dir`/`fault_missing_artifact_setup` fail：期待 count_so_files==7，final4 为 13 kplug .so | **旧探针漂移**（新增 protocol_system/lifecycle/slots_handover/deps/boot_update/control 合法）；未重签 | `M9/reruns/M1/m9-final4-compat-real-abi-01/raw/M1-P01.log` |
| M1 result mps_slice | EU1=失败但 mps_slice 10 项仍标“通过” | runner 元数据不一致；**不得据 M1 重跑 mps_slice 判 pass** | `M9/reruns/M1/m9-final4-compat-real-abi-01/result.json` |

以上统一记「旧探针漂移/未重签」：不隐去、不当作实现失败、不算通过；原 M0/M1 signoff 仅作过程证据，final4 同树证据缺口如实保留。

## 4 门状态（摘要，详见 gate-status.md）

| 门 | MPS 数 | pass | 关键缺口 | 状态 |
|---|---:|---:|---|---|
| G0 | — | — | 无正式 G0 门报告；T5 顶层状态矩阵/oracle 索引未建 | 无正式关闭记录 |
| G1 | 3 | 0 | MPS-28 uncovered；21/30 partial | 未关闭 |
| G2 | 9 | 0 | MPS-22 uncovered；MPS-02 经 M8 升 partial 但 U-META-FULL；其余 partial | 未关闭 |
| G3 | 8 | 0 | 全部 partial；MPS-29/51 获 M8 隔离切片补充；U5/U6/U7 | 未关闭 |
| G4 | 12 | 0 | MPS-20 uncovered；34 主体无切片；其余 partial | 未关闭 |
| G5 | 10 | 0 | MPS-16 仅预验；U3/U8；其余 partial | 未关闭 |
| G6 | 7 | 0 | MPS-12/48 blocked；MPS-24 uncovered；其余 partial | 未关闭 |
| G7 | 5 | 0 | **MPS-17 不通过（V-M8-01 + U9）**；19 U-A1/U-UNKNOWN；32 缺 U2/U4；31/49 partial | 未关闭 |
| G8 | 54 | 0 | U1–U10 未提供；无最终签收 | 未进入 |

## 5 最终验收建议（剩余工作，按顺序）

### P0 — 签收前必须由 lead/用户决定/完成

1. **对无切片/未重签项作出裁定**（lead 已明确不扩 M8/新实现范围，故由用户决定）：MPS-28、22、20、24（uncovered）、MPS-34 主体、MPS-16；可选：(a) 立项后续工作项补齐独立验证（新增 slice 需 lead 指派 owner、不写既有写区、新证据落盘），或 (b) 用户按 T5 逐项书面豁免（须列理由/范围/批准人；豁免≠通过）。**当前无任何豁免。**
2. **修复/决定 M0/M1 旧探针漂移与超时**：若要以 final4 同树证据替代原 M0/M1 signoff，需 owner 更新旧探针（7→13 kplug、forbidden 表、目标清单；调 P06 timeout）并重验/重签——当前 source/tests 冻结，M9 不改；否则在验收材料中明确 M0/M1 以原 signoff + 漂移记录为准，相关 MPS 保持不通过。M1 runner mps_slice 与 EU1 不一致应记录为 runner 元数据缺陷。
3. **关闭 M6c P06 / U-REBUILD-FULL**：实现并独立复验 recovery 集成 rebuild→publish 全部门（ISOLATED 拒绝发布、INCOMPLETE/BLOCKED 仅 ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、LOST 才可 reauth 且不复活旧任务授权）；否则 MPS-12/48 保持 blocked，G6 不关闭。
4. **补齐 U-A1 / U-UNKNOWN 与契约缺口**：A1 真实候选执行需 P-013 契约扩参（lead/用户决定）；commit 未知/双写者注入；D-3 gate-origin 全字段 observer；MPS-30 kplug 包装/清单一致；MPS-14 第二合法 registry 观察面；MPS-43/17 插桩/分项测量。
5. **修复或明确接受 V-M8-01**：严格热路径要求逐 op 无锁/无时钟；当前 gate 有 mutex+2 clock_gettime，静态可达禁入符号。需 lead 决定是重构热路径（去锁/去时钟/改为有界快速路径并在设计上重新裁定）、还是修订 D13/验收口径（须 P-013+/P-014 提案与用户批准）。不得以“观测值”替代 MPS-17 通过。
6. **用户提供 U1–U10（或逐项书面豁免）**：见 §7；并批准 P-013 的待所有者确认项。
7. **流程收尾**：建立 `gate-reports/G0..G8.md` 与状态矩阵（M9 evidence-matrix 可作基线）；修正 M4 README；最终在干净提交/标签上重跑关键门；提交/归档旧树按 P-013 D9 另行获用户批准（当前不提交/不归档）。

### P1 — 证据质量/复跑建议

- 统一 runner 的 MPS/EU 映射与“全部 probe pass 才标记 pass”的判定逻辑（M1/M5 两起元数据问题）；加入跨 runner 一致性自检。
- 保留 `freeze-sha-final4.txt` 与每个 rerun 的 result.json/raw 日志；`crosscheck_evidence.py` 可复跑复核（RC=0）。
- 最终签收指纹建议包含：commit/tree_hash/15 项产物 SHA/各 suite result 哈希；本次复跑显示 tree_hash 对未跟踪验证文档敏感，应改用源码树摘要或固定 manifest 作为同树判据。
- U9 未声明前 MPS-17 只报观测值；如用户给出预算/目标硬件，需新 run 复跑并重新判定。

## 6 最终审核 / 重构建议

### 6.1 契约层（需 lead/所有者决定；M9 不擅改）

- **热路径（V-M8-01）**：gate/CellCore/fault_log 的互斥锁与 clock_gettime、gate ticket 墓碑不回收，是 D13 §14 严格热路径的结构性冲突；需要架构级决定（无锁/有界票据池/时间来源替代、或修订性能条款），不能靠探针豁免。
- **A1 候选真实执行**：冻结 update.h 的 A1 请求无 loader/CellCore/隔离执行器参数；建议 P-013 变更补齐或由用户书面修改验收范围。
- **装配深层绑定核验**：M3 stage 8/9 的 type/auth/disposal 深层核验受冻结 ABI 限制；建议加入可观察的绑定校验结果/原因。
- **gate-origin 全字段故障事实**：统一 fault 生成路径或提供 observer，消除 MINIMAL_PROJECTION 损失（MPS-52）。
- **MPS-14 第二合法状态**：提供受治理的观察/构造入口，或明确以独立模型复算作为等价证据并登记设计。
- **内核插件清单（MPS-30）**：`kplug.effects`/`kplug.outbox` 等直接库符号；补 kplug 包装并纳入装载记录，或由所有者修订 P-013 D1 清单口径。

### 6.2 实现/验证工程建议

- 先冻结契约与观察面，再收敛重构：把本轮 M8/旧探针漂移引出的契约问题集中走一次 P-013 修订评审。
- 把重复 runner 模板（expected/计数/结果/静态禁词/链接标志）抽成共享库，减少分叉（M1 链接缺失、M1/M5 元数据错配、M0 静态探针与 M6a 公共符号漂移均属模板/维护问题）。
- “实现自测/legacy”与“独立证据”分离：legacy 瞬时失败必须保留记录但不进入 v1.11 证据；所有通过须引用同树 signoff/rerun result.json + 指纹。
- 证据只增不改：原 M5 错配 run、失败重出 run、M0/M1 失败/漂移重跑、legacy 瞬时失败均应保留历史。
- 旧树/旧测试按 P-013 获批准后移动到 `archive/`（移动不删除）；当前不归档、不提交。

## 7 仍需用户提供 / 决定（不得由代理自行豁免）

见 [external-evidence-and-user-inputs.md](external-evidence-and-user-inputs.md) §1、§3 的完整 U1–U10 清单。摘要：**U1** 部署/范围声明（含 WSL2 是否接受、GPU/Lean/CUDA/隔离范围）；**U2** 发布流程/制品区/真实发布；**U3** 断电耐久平台；**U4** 初始根/信任锚；**U5** CIC 批准版本/接口；**U6** 不可信隔离部署证据；**U7** GPU/Lean；**U8** 真实外部服务；**U9** 负载/性能预算/目标硬件；**U10** 豁免与最终签收。

同时请用户裁定：无切片项（MPS-28/22/20/24、34 主体、16）是立项后续工作项还是书面豁免；M0/M1 旧探针漂移是否后续更新重验；V-M8-01 热路径是重构还是修订验收条款；P-013 待所有者确认项。

## 8 签收条件核对清单（当前均未满足）

- [ ] 54 项逐项状态明确：已有（0 pass/48 partial/2 blocked/4 uncovered）；但无通过项。
- [ ] G1–G7 全部关闭或经所有者书面豁免关闭：**未满足**（G1–G7 未关闭）。
- [ ] U1–U10 齐备：**未满足**（全部未提供）。
- [ ] 无未解释失败：M8 V-M8-01 失败、M0/M1 重跑漂移/超时已解释但未关闭/未重签；U-A1/U-UNKNOWN 未执行。
- [ ] 残余/未覆盖/假设/外部证据清单完整：本文件及 M9 目录已列；仍待用户裁定后续工作/豁免。
- [ ] 独立验证报告与 lead 复核完成：M9 报告已出；lead 复核/门报告待。
- [ ] 用户最终签收：**未满足**。

**最终判断：在 MPS-28/22/20/24、34 主体、16 等未覆盖项、M6c P06、M8 V-M8-01/MPS-17、MPS-19 U-A1/U-UNKNOWN、U1–U10 以及 M0/M1 同树漂移问题解决或获书面豁免前，不可签收，不可宣称生产可用或全量完成。**
