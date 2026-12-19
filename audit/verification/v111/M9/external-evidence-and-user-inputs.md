# M9 外部证据 U1–U10、待用户提供项与未关闭技术项

> 状态截至 2026-12-19 **REV 1.0**（final4 冻结 + M8 signoff 已并入）。lead 于 2026-12-19 明确答复：**没有任何 U1–U10 已由用户提供，也没有书面范围裁剪**；仅已知范围假设（语言桥只做 Python；Lean/CUDA 不实现桥；真实 GitHub Releases/断电/验签等外部证据未提供）。按 T5 §4.3/§5.5，未取得外部证据前相关 MPS 不得标 pass，相关门不得关闭；豁免须用户书面批准，不能由实现方/验证方自行豁免。

## 1 U1–U10 提供状态

| 编号 | 证据/声明 | T5 关联 MPS | 状态 | 所需形式（T5 §4.2） | 未提供的影响 |
|---|---|---|---|---|---|
| U1 | 目标部署与验收范围声明 | 全部；29、41、17 | **未提供** | 书面声明：目标 Linux 内核/架构/发行版、是否接受 WSL2 验收、Python 版本政策、GPU/Lean/CUDA 是否在范围、可信插件/隔离部署形态。 | 部署/范围不确定；MPS-17/29/41 与全部项最终签收缺范围前提；WSL2 结果不得外推目标部署。 |
| U2 | 发布流程与发布制品 | 32；19、31 | **未提供** | 发布流程文件（构建配方、可复现步骤、制品区、签名形式、密钥/信任锚、签名责任）；真实发布 tag/URL、产物、digest、签名文件与验签记录；GitHub Releases 承载证据或批准替代。 | MPS-32/19/31 不能关闭；本地裸仓库/本地发布目录只验证机制。 |
| U3 | 断电/介质耐久证据 | 08、14、15、53、54；12、32 | **未提供** | 真实 Linux VM/硬件或所有者批准的故障注入平台，在五个切面分别断电并重读；记录注入点/文件系统/同步语义/恢复事实；与进程崩溃分开报告。 | MPS-08/14/15/53/54 的断电子项未关闭；WSL 进程崩溃/注入不能替代。 |
| U4 | 初始根与信任锚声明 | 19、29、49；32 | **未提供** | 初始受信材料清单（内核授权、基础类型/检查插件、元协议/装载）、信任锚、签名/校验责任、开发版无签名政策、部署记录。 | MPS-19/29/49/32 不能关闭；本地 gpg 测试密钥只验证流程。 |
| U5 | CIC 批准版本与接口 | 41、42、43、45、47、48；18、19 | **未提供** | 所有者批准的 CIC 干净提交/digest、接口与能力清单、已知限制、不修改确认；如纳入外部证明义务提供 Lean/离线证据；CIC 新接口提案。 | CIC 当前 external 工作树脏/未由所有者固定；MPS-41/42/43/45/47/48 的 CIC 绑定证据缺批准基线；Lean 义务未覆盖。 |
| U6 | 不可信原生隔离部署证据 | 29、12、48（并及 51、49、07） | **未提供** | 独立进程、最小 OS 权限、所有者实际强制资源入口的部署配置与运行证据；或所有者批准范围裁剪。 | MPS-29/12/48 的不可信隔离/生产部署子项；M8 本地验证只是机制层；WSL root 不足以证明生产隔离。 |
| U7 | GPU/Lean 范围与证据 | 41、29、17 | **未提供** | 硬件/驱动/工具链与运行证据；或所有者批准 CPU-only/不含 Lean 的范围裁剪。 | MPS-41 的 GPU 基础类型/设备能力、MPS-29 的设备能力未覆盖；未获书面裁剪前不得默认通过或外推 CPU-only。 |
| U8 | 真实外部服务集成证据 | 15、53 | **未提供** | 若要求真实外部效果：端点、协议、回执/查询/补偿证据与幂等范围；否则明确接受本地替代。 | MPS-15/53 真实外发/收据/查询/补偿仅由脚本化适配器验证，不能外推真实服务。 |
| U9 | 负载模型/性能预算与目标硬件 | 17、02 | **未提供** | 声明的负载、阈值、测量条件；目标硬件证据；无声明时明确 MPS-17 只报观测值。 | MPS-17 不得判通过（T5 明文）；MPS-02 的 N/10N 观测缺预算/负载模型。 |
| U10 | 豁免与最终签收决定 | 全部 | **未提供** | 所有者批准的范围裁剪/豁免清单（逐项、附理由）；最终验收签收；不得由实现方或验证方自行豁免。 | 无任何豁免；G8 不能进入；不能宣称全量完成/生产可用。 |

## 2 未关闭的技术项（实现/验证待办，非用户 U 项）

| 编号 | 内容 | 影响 MPS/门 | 现状 | 责任 |
|---|---|---|---|---|
| P06 / U-REBUILD-FULL | M6c recovery 集成 rebuild→publish 门：ISOLATED 拒绝发布、INCOMPLETE/BLOCKED 仅 ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、LOST 才可 reauth 且不复活旧任务授权 | MPS-12、MPS-48（blocked）；EU4；G6 | M6c-P06 verdict=blocked，expected=1/checked=0；源未实现 | m6c-host 实现 + m6c-verifier 独立复验（lead 调度） |
| V-M8-01 严格热路径不成立 | 稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket 10/op，真实 type/auth 14/op）+ clock_gettime 2/op；静态可达 clock_gettime@clock.o、pthread_mutex@cell_core.o/fault_log.o；零目标 B0 违例位 24（LOCKS+CLOCKS） | MPS-17（不通过）、MPS-02（热路径严格上界）；EU3/EU7 fail | **M8 真实发现（未修复）**；M8-P03 17/19、P06 9/10；仅分配/syscall/meta 为 0 的项成立；gate ticket 墓碑不回收（max_tickets 为单实例生命周期总准入上限，扫描随已用线性增长） | gate/type/auth 热路径去锁去时钟属 lead/设计决定（final4 冻结未改）；U9 预算需用户 |
| U9 / budget 未声明 | lead 2026-12-19 裁定无 lead/用户性能预算/负载模型/目标硬件；M8 `budget_declared=false`、`mps17_pass=false` | MPS-17（不通过）、MPS-02 | M8 只报观测值（含延迟分位），不判通过 | 用户提供 U9（或明确接受仅观测） |
| U-A1 | 候选真实执行：A1 现仅 staged 结构自检/预算计量；冻结 update.h 无 loader/CellCore/隔离执行器参数 | MPS-19（partial）；G7 | 未覆盖，不计 A1 全量满足 | m6c-update（需 lead 决定契约是否扩参） |
| U-UNKNOWN | commit 未知故障注入/双写者并发未实跑；release 证据来自请求必填字段 | MPS-19（partial）；G7 | 未覆盖 | m6c-update + m6c-verifier |
| D-3 / gate-origin 全字段 | M0 gate 保持最小 lv_fault_log；gate-origin 事实仅经 ingest_minimal 有损投影（MINIMAL_PROJECTION），全字段 observer 未落地 | MPS-52（partial） | 有损投影已标注；不能声称全来源全字段 | m0-gate + M6a |
| MPS-14 首差异正例 | 快照导入重导出首差异正例需第二合法 registry 状态，公共 ABI 无法构造；M6b 登记为未覆盖 | MPS-14（partial） | 未伪造通过 | m2-types/m6b-verifier 或 lead 裁定契约观察面 |
| M5 元数据 | 原 M5 signoff run `…957223e4…-real-abi-03` 的 result.json mps_slice/eu_map 错配为 M6a 内容（runner 常量未替换） | MPS-03/09/10/36/37/38 的证据映射 | **已闭环**：m5-verifier 修 runner 后重出 run `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`（311/311、mps_slice 正确、15/15 SHA 与 VM1 一致）；M9 矩阵已引用新 run | m5-verifier（已完成） |
| M4 README | README 仍指 pre-freeze run-06；最终 signoff 为 897efd74 run-01 | M4 证据索引 | 需更新（不改证据） | m4-verifier/lead |
| 未分配切片 | **MPS-20、MPS-22、MPS-24、MPS-28 无任何切片证据（uncovered）**；MPS-16 仅 M0 预验；MPS-34 主体（五维所有权/双确认）无切片；MPS-30 全量内核插件清单/装载未全量 | G1（28）、G2（22）、G4（20、34）、G5（16）、G6（24）、G1（30） | **lead 2026-12-19 裁定不临时扩 M8/新实现范围**；仍为 uncovered/partial；MPS-28 为 G1 关闭必需项 | 建议用户裁定为后续工作项或书面豁免（不得代理自行豁免） |
| M8 signoff | 真实 OS 隔离/信任部署、多进程、热路径/N-10N/可观测性 | MPS-02/07/12/17/48/51；交叉 29/18/49 | **已完成，all_pass=false**：run 20261219-m8v-vm1-signoff-02；113 checks/110 pass/3 fail/0 blocked；MPS-02/07/12/51 slice pass；**MPS-17 observations_only（不通过）**；**MPS-48 not_executed/blocked**；EU3/EU7 fail；15/15 SHA=final4；V-M8-01。M8 明示 U-META-FULL、U-REVOKE、U-OS-GENERAL、U-TARGET-HW 未覆盖 | m8-verifier（已完成）；未关闭项由 lead/用户裁决 |
| final4 统一复跑 | M0–M7 可执行套件在 final4（lib 280ec15c）重跑；输出 M9/reruns/**；BUILD=/var/tmp/lv-mps-m9-* | 全部切片证据、G1–G8 | **已完成（M9）**：M2 287/287、M3 540/540、M4 460/460、M5 311/311、M6a 242/242、M6b 442/442、M6c 191 pass+P06 blocked、M7 363/363；**M0 128 pass/3 fail/1 error(P06 timeout)/1 blocked；M1 199/201（P01 2 fail 旧探针漂移）→ 未重签**。M1/M2 用 M9 兼容 runner（仅加 CPython embed 链接，lead 批准）；M5/M6a/M6c 用仅改输出目录的兼容副本 | m9-verifier 已完成；M0/M1 漂移由 lead/用户裁定是否后续更新旧探针重验 |
| M0 final4 重跑异常 | P06 build_lock_probe timeout 600.08s（runner 硬编码 600s；B1–B2/B2c clean/v111-build/v111 已 pass）；补充直跑 `timeout 1500` 完成 35/39 pass、4 fail（B2c_complete v111-harness/unit/negative/test 各 120s 单目标超时；B1–B10 锁行为通过）；P07 6/8 fail（T2 listed=105/disk=118、T1；lead 核对 final4 Makefile 用 find 自动发现，host.o/perf_diag.o 已编译 → 旧静态探针过期，非构建漏编）；P10 5/6 fail（C4 `lvmps_fault_action_from_disposition` 命中旧 forbidden 表，M6a 合法公共符号） | M0 切片（MPS-16/17/29/30/35/44/50/51/52 预验） | **未重签；不计通过，不算实现失败**；M0 原 signoff 保留为过程证据；不改 M0 写区 | lead 裁定：记录「旧探针漂移/未重签」；后续是否更新旧探针重验由用户/lead 决定 |
| M1 final4 重跑异常 | 原 runner 链接缺 CPython embed 库→blocked；M9 兼容 runner 仅链接修复后 199/201：P01 26/28（`count_so_files(tmpdir)==7` vs final4 13 kplug → 旧探针漂移）；另 M1 result.json `mps_slice` 仍全标通过而 EU1 fail → runner 元数据不一致（不据此判 pass） | M1 切片（MPS-05/06/23/29/35/41/44/50/51/52） | **未重签；不计通过，不算实现失败**；其余 10 探针全过 | lead 批准兼容 runner；后续是否更新旧探针重验由 lead/用户决定 |
| legacy final4 瞬时失败 | lead final4 首跑 legacy 1 项失败：`test_integration_handover:712 err_draining>=1`；同 BUILD 重跑 RC=0 failures=0（`/var/tmp/lead-final4-legacy.log`），standalone 亦 failures=0 | 旧 v1.2 legacy（不计 v1.11 证据）；工程稳定性信号 | **已记录；不隐去、不进入 v1.11 证据** | lead 记录；不据此改变 v1.11 切片结论 |
| M8 未覆盖项 | U-META-FULL（无元进程 pause/租约到期/恢复后重验→MPS-02 不宣称全量）；U-REVOKE（MPS-07 三类生效点不在 M8）；U-OS-GENERAL（仅 WSL2 root 本机）；U-TARGET-HW（WSL2 虚拟化延迟非目标硬件）；MPS-48 not_executed | MPS-02/07/17/48 及相关 | M8 acceptance-plan/exit review 明示；不冒充完成 | lead/用户裁定后续工作项或接受限制 |
| 门报告/状态矩阵 | T5 的 `gate-reports/G0..G8.md` 与 `audit/verification/v111/README.md` 未落盘 | 流程完整性 | M9 evidence-matrix/gate-status 提供基线；门评审仍需 lead/验证方 | lead |
| 顶层产物缺口 | `kplug.effects`/`kplug.outbox` 等内核服务直接库符号，包装器未加；用户不可直接替换未以真实 .so 替换试验 | MPS-30、MPS-53 | M6a/M6c exit review 已登记 | lead/M6a/M6c |

## 3 仍需用户提供/决定（汇总清单）

- [ ] **U1** 书面部署与范围声明（含是否接受 WSL2 作为验收环境、Python 版本政策、GPU/Lean/CUDA/隔离形态）。
- [ ] **U2** 发布流程、制品区、真实发布 tag/产物/digest/签名文件与验签记录（或批准替代）。
- [ ] **U3** 断电/介质耐久平台与五个切面的外部证据（或批准故障注入方式）。
- [ ] **U4** 初始根/信任锚/签名校验责任/开发版无签名政策声明。
- [ ] **U5** CIC 所有者批准的干净提交/digest、接口与能力清单、限制与不修改确认。
- [ ] **U6** 不可信原生/Python 隔离部署证据（独立进程/最小 OS 权限/实际强制资源入口），或书面范围裁剪。
- [ ] **U7** GPU/Lean 工具链与设备证据，或书面 CPU-only/不含 Lean 裁剪。
- [ ] **U8** 真实外部服务端点/协议/回执/查询/补偿证据，或明确接受本地替代。
- [ ] **U9** 负载模型、性能预算/阈值、目标硬件（否则 MPS-17 只报观测值）。
- [ ] **U10** 逐项豁免清单（如有）与最终签收决定；以及对 P-013 待所有者确认项的正式裁定。

> 说明：以上 U 项只能由用户/所有者提供或书面批准，M9、lead 及各实现/验证子代理均不得自行豁免或替代。
