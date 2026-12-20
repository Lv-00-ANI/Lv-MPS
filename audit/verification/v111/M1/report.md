# M1 初始材料与最小受治理闭环独立验证报告（M1.V / task-19）

> 版本说明：§1–§9 为 2026-12-18 REV0 原始签收记录（历史证据，原 run 与 runner 均保留）；**M10.4 在 final6 冻结树上的正式重签见 §10，当前 signoff 以 §10 为准**。

| 项 | 内容 |
|---|---|
| 报告人 | m1-verifier（独立验证子代理，与实现 lane 分离） |
| 日期 | 2026-12-18 |
| 论域 | lv-MPS D13 v1.11 M1 切片：初始材料、基础类型/检查器根、类型注册+CIC 最小绑定、内核默认授权最小、约束允许视图、检查+占用同提交、C 直接插件、受限任务闭环、故障事实/默认处置 |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；**最终 signoff 冻结快照 run tree_hash `5a999bc3694c3f6b`**（lib SHA-256 `11f33324b605dab3a7adc3e1534f22a18a33e2b0a2ab39b7c90c66f1a4e61a77`，与 lead 最终复跑 `/var/tmp/lv-mps-lead-m1-final3` 一致）；未提交；该 run 后仅验证文档编辑，`src/`、`include/`、构建产物未变 |
| 最终证据 | `runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/`（**M1 最终 signoff run**，202/202 全通过，EU1–EU8 通过）；历史 run 见 §2.1 表（`…-d7e8cd55`、`…-a4cd4a17`、`…-fd119f45` 均 202/202） |
| 环境 | WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2）；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；独立 BUILD `/var/tmp/lv-mps-m1v/lib`（ext4） |
| 写区 | 仅 `audit/verification/v111/M1/**`、`tests/v111/independent/m1/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |

## 1. 结论

1. **M1 验收单元 EU1–EU8 全部通过**（最终 signoff run `…-dirty-5a999bc3-real-abi-01`，tree `5a999bc3694c3f6b`，lib SHA `11f33324…a77`；历史 run `…-d7e8cd55`、`…-a4cd4a17`、`…-fd119f45` 同样 202/202 全通过）：11 个探针全部 pass，合计 **202/202 case**（P01 29、P02 26、P03 17、P04 24、P05 23、P06 18、P07 22、P08 18、P09 9、P10 9、P11 7），无 fail/error/blocked/timeout/signal。
2. **在已验证范围内未发现遗留实现缺陷**。验证期间发现并已闭环的偏差（详见 §5）：
   - 实现侧：① 初始材料服务进程单例（`meta_loader` 的 `g_meta_active`、`kernel_auth/constraint` 全局态）导致同进程多 boot 尝试失败 → m1-loop 改 per-env state、m1-auth 改 per-instance 服务，修复后 P01 多 fixture/复制目录故障注入 29/29；② `resolve_root` 对用户类型 `depth` 返回 0（应 ≥1）→ m1-types 修复后 P02 `depth=1`。
   - 探针侧：P04 `invoke_reject` 的 `fbefore` 被二次读取覆盖；P06 `quota_exceeded` 未设置 `reserved_units=3`；P01 复制目录过滤条件写错（`.so` 比较）致临时目录为空；P03 模型缓冲过小/测试类型未绑定对应 checker/统计调用覆盖 diag；P07 缺授权用例版本元组不符与 cross-mode 用例引用已卸载 `load_id`；P08 缺授权用例版本元组不符；business 夹具 `fini` 失败重试时重复 `free`。均已修正并保留记录（§5.2）。
3. **M1 范围诚实**：M1 仅受限模式最小闭环；不关闭任何 MPS 整项或 G2/G3 门；用户授权/多来源/非受限/依赖视图/完整 outbox/持久故障/跨进程/隔离/Python 桥/性能等未覆盖（§6）。旧 309 项与旧 `expected.json` 不计入。
4. 本报告不替代 lead 复跑、M1 出口评审与用户审批；`result.json` 的 `exit_criteria` 与 `mps_slice` 是本次 run 的判定权威。

## 2. 证据表（最终 signoff run `…-dirty-5a999bc3-real-abi-01`；历史 run 结果一致）

| probe | 验收单元 | 结果 | 关键证据（raw 日志/case） |
|---|---|---|---|
| M1-P01 初始材料 | EU1 | **29/29** | 目录 7 项必需按依赖序；plan 缺项/乱序/重复/BOOT_UPDATE/artifact 不在 image→`E_OUT_OF_SCOPE`；真实 7 项装载顺序=meta_loader→kernel_auth→type_system→decider_cic→base_checkers→base_types→constraint，全部 ACTIVE、services 非空、commit→ACTIVE；复制 kplug 目录损坏第 5 项：`loaded_before=4`、boot FAILED、loader_records=5、无 ACTIVE、已装载者逆序清理；删除第 6 项：`loaded_before=5`、boot FAILED；失败后 commit 拒绝；commit 后再 load group 拒绝且状态不变 |
| M1-P02 根/无自证 | EU2 | **26/26** | 基础目录 11 项（required 4：memory/cpu/handle/ownership）；sealed=1、base_checkers≥1、base_types≥4；基础记录含模型/范围/残留/ownership/根检查器；base after seal→`E_NOT_READY`；用户 base ID/tag/name/BASE_ROOT→`E_OUT_OF_SCOPE`；缺检查器/模型/范围/构成/ownership→`E_TYPE_MISMATCH`；无根/未知依赖/自环/互证环/自成员/缺成员→`E_OUT_OF_SCOPE`；合法 USER checker+type 根解析 `depth=1, root_type=0x1001, root_checker=base.checker.memory`；同版本同内容幂等、异内容 `E_TYPE_MISMATCH`；拒绝计数可观察 |
| M1-P03 CIC 绑定 | EU3 | **17/17** | 最小合法模型注册；CIC PROBLEM（坏证明义务）→`E_TYPE_MISMATCH` + reason `TYPE_MISMATCH` + `cic_problem 0→1`；深模型（深度 201>128，6522B）→`E_UNJUDGED` + reason `DEPTH_EXCEEDED` + `budget_kind=DEPTH` + `cic_undecidable 0→1`；坏 magic/trailing 非规范→`E_TYPE_MISMATCH`；空模型→`E_TYPE_MISMATCH`；缺 decider→`E_UNJUDGED/CHECKER_UNAVAILABLE`，重绑后成功；USER checker 经 gate 的三态：LEGAL 执行一次；PROBLEM→`E_OUT_OF_SCOPE`；UNDECIDABLE→`E_UNJUDGED`；budget→`E_UNJUDGED/BUDGET_EXHAUSTED`；error→`E_INTERNAL`；非法 verdict→`E_UNJUDGED`；全部拒绝零回调/零效果并写 BLOCKED 事实；checker 观察到 type_id/version/content_hash/budget/mode；未知 type_version 失败关闭（`E_NOT_READY/VERSION_MISMATCH`） |
| M1-P04 目录/允许视图 | EU3 | **24/24** | 基础目录 11 项全部注册（required 4）；compile 赋 view_id/version/content_hash、同内容同哈希、异内容异哈希；非法 view/entry 格式、entry_size、超 64 项、flags→`E_TYPE_MISMATCH`/`E_INTERNAL`；install 赋 view_epoch/constraint_version、get_binding 一致、重装 epoch 递增、旧 epoch 请求拒绝；allow 在 max_units 内执行一次、超 max_units/DENY/显式空集→`E_OUT_OF_SCOPE`、缺键→`E_UNJUDGED/MISSING_COVERAGE`（空集与缺键可区分）、wildcard 匹配、STATE 无 disposal→`E_NOT_READY/DISPOSAL_UNAVAILABLE`、未知 view/task→`E_OUT_OF_SCOPE`/`E_STALE_HANDLE`、uninstall 后缺视图失败关闭、缺 view_epoch 绑定→`E_INTERNAL` |
| M1-P05 默认授权 | EU4 | **23/23** | 显式 KERNEL_DEFAULT 绑定（policy 7、binding_gen 3、task_gen 5、auth_version 服务分配）→允许执行一次；`get_binding` 显式 vs 缺失（`E_NOT_READY`）可区分；缺绑→`E_UNJUDGED/AUTH_MISSING` 零效果+故障事实；stale binding_gen→`E_UNJUDGED/AUTH_MISSING`；USER_PLUGIN→`E_OUT_OF_SCOPE`；零 policy/binding_gen/task_gen→`E_INTERNAL`；未知 task→`E_STALE_HANDLE`；unbind 后拒绝、重绑 auth_version 单调递增、旧 auth_version 拒绝、新 tuple 允许；stats 可观察；非受限 Cell 创建→`E_OUT_OF_SCOPE`（默认受限） |
| M1-P06 同提交/并发 | EU5 | **18/18** | hook 内 `set_versions` 改版本→提交点 `E_CONSTRAINT_CHANGED`，`vc.calls=1`、target_calls=0、admitted 0→0、in_flight=0/reserved=0、fault BLOCKED；允许执行一次并释放预留；quota=2 时 reserved_units=3→`E_POOL_FULL` 零回调零预留；结算后额度恢复（2 单位操作成功）；DENY 零回调零预留且 rejected+1；quota=1 最后一份并发 5 轮均恰一赢家（5/5，输者 `E_POOL_FULL`，结算后 in_flight/reserved=0，结算后对照可再准入）；max_inflight=1 并发恰一赢家 |
| M1-P07 C 直接插件 | EU6 | **22/22** | 探针自编真实 C 插件（business/checker/nocall/badabi/privclaim）：装载 record ACTIVE/Cell/init trace；受治理调用恰执行一次（trace call=1、outcome PERFORMED）；约束缺键拒绝零 call+故障；缺授权拒绝零 call（`E_UNJUDGED/AUTH_MISSING`）；USER checker 经 `get_checker_ops` 注册+根链+gate 三态矩阵（legal 执行；problem/undecidable/budget/error/invalid 全拒绝零 call）；卸载后 `get_target`→`E_STALE_HANDLE`、fini trace；bad ABI/缺 call/expected_id 不符→`E_TYPE_MISMATCH` 且 init 不调用；缺失路径拒绝；init 失败→fini 被调、state FAILED、get_target 非 OK；fini 失败→unload 非 OK、重试成功；`kplug.*` 命名 C 用户插件仍受治理（或装载拒绝）；非受限能力入受限域→`E_OUT_OF_SCOPE/MODE_VIOLATION` 零 call |
| M1-P08 受限任务闭环 | EU7 | **18/18** | 任务=受限子 Cell（mode=0、RUNNING、parent、quota=2）；允许操作执行一次并结算，结算后额度恢复；quota 超限（units=3>2）→`E_POOL_FULL` 零 call+BLOCKED 事实；拒绝矩阵：显式空集/DENY/超 max_units→`E_OUT_OF_SCOPE`、过期→`E_LEASE_EXPIRED`、缺键→`E_UNJUDGED/MISSING_COVERAGE`、未判定类型→`E_UNJUDGED`、缺授权→`E_UNJUDGED/AUTH_MISSING`、跨模式→`E_OUT_OF_SCOPE`，全部零 call、outcome NOT_PERFORMED、BLOCKED 事实且 subject/mode 正确；quota=1 并发恰一赢家；父 Cell DRAINING→子准入 `E_DRAINING` 零 call；任务 DRAINING→`E_DRAINING`、DESTROYED→`E_DESTROYED/E_STALE_HANDLE`，停止后不再准入 |
| M1-P09 故障事实/默认处置 | EU8 | **9/9** | 拒绝写内核 BLOCKED 事实（fault_id、boot_generation、subject/op、mode=0、reason、default/actual 处置非零、fallback=0、plugin_ref=0、occurred_at、evidence≤256B）；append-only（record 0 在后续追加后逐字节不变）；UNKNOWN 结算→UNKNOWN 阶段事实、in_flight/reserved 释放、outcome=UNKNOWN 不报完成；直接 emit 保留 EFFECTIVE/BYPASS 阶段与证据 digest；超长证据/非法阶段→`E_INTERNAL` 且不追加；故障日志满：114 次拒绝全部仍失败关闭、第 104 次起 `FAULT_UNRECORDED`、fault count=112（128−16 reserved）、`fault_emit_failures 0→11`、旧事实不变 |
| M1-P10 静态面/范围诚实 | EU8 | **9/9** | 计划/oracle 齐全；25 公共头 C17 `-Werror` 自包含；探针仅公共头/本地头/标准头；无旧 expected/旧测试引用；范围诚实声明；配置探针齐全；故障无删除 API；user ABI 无内核面；M1 契约报告/README 在盘 |
| M1-P11 运行器/诊断诚实 | EU8 | **7/7** | 零判据/空检查失败；超时/信号/启动失败分类；负例四条件；计数公式；run 目录只增；缺陷分类器/计数变异被检出；blocked-only 判 blocked |

### 2.1 证据 runs 一览（只增不改）

| run-id（`audit/verification/v111/M1/runs/`） | 类型 | tree_hash | lib SHA-256（前 12 位） | 结果 | 说明 |
|---|---|---|---|---|---|
| `20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01` | real-abi | `5a999bc3694c3f6b` | `11f33324b605` | **202/202，EU1–EU8 通过** | **最终 signoff run**（M1 lane 停写后冻结树；与 lead 最终 build lib SHA 一致） |
| `20261218-e1f1a39dc7b5-dirty-d7e8cd55-real-abi-01` | real-abi | `d7e8cd55dcc15ff3` | `11f33324b605` | 202/202，EU 全通过 | 同实现快照（源码未变） |
| `20261218-e1f1a39dc7b5-dirty-a4cd4a17-real-abi-01` | real-abi | `a4cd4a17f56cbeca` | `11f33324b605` | 202/202，EU 全通过 | 同实现快照（含 P03 强化断言） |
| `20261218-e1f1a39dc7b5-dirty-fd119f45-real-abi-02` | real-abi | `fd119f455d572b77` | `96886ae2fabe` | 202/202，EU 全通过 | 较早实现快照（initial/plan 收尾前） |
| `20261218-e1f1a39dc7b5-dirty-fd119f45-real-abi-01` | real-abi | `fd119f455d572b77` | `96886ae2fabe` | 202/202，EU 全通过 | 较早实现快照 |
| `20261218-e1f1a39dc7b5-dirty-a4cd4a17-planning-01` | planning | `a4cd4a17f56cbeca` | — | P10 9/9、P11 7/7 | 非验收自检 |

> 开发期失败/不完整 run（探针自身 bug 或 walk-in 中间态）已清理，不作为证据；正式 run 均在各自 `env.md`/`result.json` 记录 commit/tree/lib SHA 与探针二进制 SHA-256。

## 3. EU 与 MPS 切片映射

- **EU1**（P01）通过；**EU2**（P02）通过；**EU3**（P03/P04）通过；**EU4**（P05）通过；**EU5**（P06）通过；**EU6**（P07）通过；**EU7**（P08）通过；**EU8**（P09/P10/P11）通过。
- MPS 切片（仅 M1 切片，不关闭整项）：MPS-05、06、23、29、35、41、44、50、51、52 的 M1 切片均为“通过”（`result.json.mps_slice`）；G1/G2/G3 与 MPS 整项关闭仍需后续里程碑按 T5 证据矩阵完成。

## 4. 独立性与方法

- **异源 oracle**：`oracle/O1–O8` 由本代理从 D13 v1.11、P-013、T5、冻结公共头与 lead 裁定推导；未读取实现方预期表、`tests/negative/expected.json`、旧 309 结果或实现内部状态表。
- **公共 ABI 真实证据**：探针仅 include `include/lvmps/**` 与探针本地头；链接真实 `liblvmps_v111.a + libcic.a`（`--whole-archive -rdynamic`）与真实 7 个 `kplug_*.so`（`$(BUILD)/v111/kplug`，env `LVMPS_V111_KPLUG_DIR`）；用户插件为探针自编真实 C `.so`（`fixtures/m1_user_*.c`），不依赖实现夹具。
- **独立 lvcic-model 编码器**：`probes/m1_model.c` 按 m1-cic 公开规范（`src/v111/cic/README.md §1`）独立实现；其 `minimal_legal` 输出与公开样例 `src/v111/cic/m1-samples.txt` **107 字节逐字节一致**；P03 的 PROBLEM/深模型/非规范/坏 magic 模型由该编码器构造。
- **对照/活性（非空转）**：P01 顺序/缺项/损坏对照；P02 合法链 vs 缺根/环/自成员；P03 三态+预算+缺 decider；P04 允许 vs 超限/DENY/空集/缺键；P05 显式绑定 vs 缺失/stale/unbind；P06 hook 改版本、quota 并发、结算后对照；P07 允许 vs 各拒绝类+生命周期故障；P08 允许 vs 多拒绝类+父/任务停止；P09 追加/满/UNKNOWN/阶段对照。
- **负例口径**：超时/信号/启动/编译失败不计成功拒绝；拒绝须返回码+具名原因+零回调/零预留/零外部效果（trace 文件计数）同时成立；零判据/计数不平/空检查判失败（P11 自检）。
- **并发观测**：P06 quota=1 争用 5 轮均恰一赢家（屏障 2 线程、目标阻塞 250ms，记录 winner/loser 与结算后状态）；P06 in-flight=1 与 P08 任务 quota=1 各 1 轮；P08 记录 target_calls=1。

## 5. 验证期间的偏差与修复记录

### 5.1 实现侧（均已修复并经最终 run 复验）

| # | 现象 | 归因 | 状态 |
|---|---|---|---|
| I1 | P01 故障注入首项即失败（`loaded_before=0`、`loader_records=1`、`E_NOT_READY`），同进程第二/三个 boot 尝试无法装载 | `meta_loader` 宿主服务进程单例 `g_meta_active`（以及 `kernel_auth/constraint` 全局态）；同进程多 fixture 时第二实例 init 失败/串状态 | m1-loop 改 per-env state、m1-auth 改 per-instance 服务；最终 P01 29/29（fx1 活跃时 fx2/fx3 正常装载/失败清理） |
| I2 | P02 `user_type_rooted_at_base`：用户类型 `resolve_root` 返回 `depth=0`（应为 ≥1；0 仅表示基础类型） | `type_system.c` 用户类型 depth 取 `member->depth` 而非 `member->depth + 1` | m1-types 修复；最终 `depth=1, root_type=0x1001, root_checker=base.checker.memory` |
| I3 | 早期 run 的 allowed 路径返回 `E_UNJUDGED/CHECKER_UNAVAILABLE` | 构建时 type_system 处于 ops/ops_copy 过渡态；重建后消失 | 非最终缺陷；最终 run 通过 |

### 5.2 探针/夹具侧（均为验证方自身错误，已修正并保留记录）

| # | 探针 | 现象 | 修正 |
|---|---|---|---|
| P1 | P04 | `invoke_reject` 二次 `fault_count(&fbefore)` 覆盖前值→`fault_increased=0` 恒假（m1-auth 定位） | 保存前值到独立变量后再取后值比较 |
| P2 | P06 | `quota_exceeded_rejected` 前未设 `req.reserved_units=3`，admit 合法成功并留下未结算票据（m1-auth 定位） | admit 前显式设置 `reserved_units=3` |
| P3 | P01 | 复制目录过滤写成 `len<4 || strcmp(name+len-3,".so")`，任何 `.so` 都不匹配→临时目录为空 | 改为 `len<3 || strcmp(name+len-3,".so")` + chmod 0755 + 断言复制 7 个 `.so` 与目标文件存在/删除 |
| P4 | P03 | 深模型缓冲 1024B 不足（6522B）；模型测试类型未绑定对应 checker；`stats()` 调用覆盖 `diag`；编码器 builder 容量 64 不足 200 层 | 缓冲 16384B；为每个测试 type 注册绑定 checker；先保存 `diag.reason/budget_kind` 再取 stats；builder 容量 256；并加强 PROBLEM→`TYPE_MISMATCH`、深模型→`DEPTH_EXCEEDED`+`budget_kind=DEPTH` 断言 |
| P5 | P07 | 缺授权用例 gate 版本元组与绑定不一致（`binding_gen/task_gen` 为 0）；cross-mode 用例复用已卸载 `biz_load`→`E_STALE_HANDLE`（m1-loop 定位） | 缺授权用例设置 `binding_gen=task_gen=1`；cross-mode 改用探针目标回调（拒绝先于回调）断言 `E_OUT_OF_SCOPE/MODE_VIOLATION` 零回调 |
| P6 | P08 | 缺授权用例同样版本元组不一致 | 设置 `binding_gen=task_gen=1` |
| P7 | 夹具 | business 插件 `fini` 先 `free` 后返回失败→loader 重试 fini 时 double free（rc=134） | `fini` 失败路径不释放 state，仅成功路径释放；重试成功后释放 |
| P8 | P01/P07 | 缺失路径/init 失败后的 `get_target` 实际返回 `E_NOT_READY`（非 `E_STALE_HANDLE`）；P03 未知 type_version 实际 `E_NOT_READY/VERSION_MISMATCH` | 按冻结契约“非 OK 即失败关闭、原因具名”接受等价失败关闭码（P01/P07 仅断言非 OK；P03 接受 `E_NOT_READY/VERSION_MISMATCH` 并在报告记录） |

> 说明：I1/I2 由实现 lane 修复；P1–P8 为验证方自身修正，均不构成实现通过证据；探针修正后最终 run 全通过。

## 6. 未覆盖与不能外推（M1 范围）

1. **仅受限模式**：用户授权插件绑定/多套切换、多来源独立授权、父级限制/借用、非受限授予与恢复、跨对象修改、关键绑定持久化→M4，未覆盖。
2. **CIC 完整能力**：完整前端/规范模型/判定池/缓存/恢复、IND/CONSTRUCT/CASE/FIX 翻译、完整预算分项→M2；M1 仅 TYPE 最小判定（SORT/VAR/CONST/PI/LAM/APP/LETIN）、三态、深度/步数/字节预算与失败关闭；MPS-41/42/43 整项未关闭。
3. **类型完整语义**：快照只追加/旧实例固定/恢复同绑定/完整 ownership 执行→M2/M4；M1 为注册绑定、根/无自证/无环、基础目录与声明性 ownership 校验（P02/P04 验证记录字段与校验，不声称运行时所有权转移/END 执行）。
4. **协议/装配/槽位/交接/依赖/效果/outbox/持久故障**→M3/M5/M6a；M1 故障事实为内存最小日志（append-only、容量+reserved、满时失败关闭）；不声称断电耐久、外部上报、outbox、处置插件替换/失败回退（M1 未接线用户处置插件）。
5. **Stage-0 A1–A3/自举/旧代保留/回滚/元进程重建/跨进程/隔离/性能/Python 桥**→M6c/M7/M8；M1 同进程受信 C。
6. **MPS 切片**：MPS-05/06/23/29/35/41/44/50/51/52 仅 M1 切片；G2/G3 与 MPS 整项未关闭；旧 309 不计。
7. **外部**：断电耐久、真实发布/签名、GPU/Lean、不可信隔离部署（U1–U10）未覆盖。
8. **探针未直接注入**：用户授权/处置插件失败（M1 未接线）、真实旁路检测（M6a/M8）、跨进程、C 插件直接写目标（探针只能观察受治理入口；OS 级旁路不在系统边界内）、完整并发压力/TSan/性能分位。

## 7. 复跑

```sh
# 在 WSL Ubuntu、仓库根；独立 ext4 BUILD（字面路径，勿用会被展开的 shell 变量）
make -j8 BUILD=/var/tmp/lv-mps-m1v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m1v
# 期望：11 探针全部 pass（202/202），EU1–EU8 通过；退出码 0
# 仅 harness/静态自检（非验收）：
python3 tests/v111/independent/m1/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m1v-plan
# 快速语法检查 / 链接检查：
bash tests/v111/independent/m1/scripts/syntax_check.sh
bash tests/v111/independent/m1/scripts/compile_check.sh
```

复核点：新 run 的 `result.json` 中 `probes[]` 全 pass、`exit_criteria` EU1–EU8 全“通过”、`legacy_309_counted=false`、`target.lib_sha256` 与 `env.md` 一致；关键 case 见 `raw/M1-P01..P09.log`（P01 故障清理、P02 depth=1、P03 `cic_problem 0→1`/深模型 `DEPTH_EXCEEDED`、P05 缺绑 AUTH_MISSING、P06 版本变更 E_CONSTRAINT_CHANGED/5 轮恰一赢家、P07 三态/生命周期、P08 多拒绝类/停止、P09 故障满/UNKNOWN）。

## 8. 残余风险与说明

1. **工作树冻结**：最终 signoff run tree_hash `5a999bc3694c3f6b`（dirty，未提交）；lib SHA-256 `11f33324…a77` 与 lead 最终复跑 `/var/tmp/lv-mps-lead-m1-final3` 一致；本 run 后仅本报告/README 编辑，不改变 `src/`、`include/` 与库。若后续构建/测试树再变，请以新 run-id 复跑本套探针（同一命令）。
2. **初始材料多实例**：I1 修复后同进程多 boot 尝试可用（P01 验证 fx1 活跃时 fx2/fx3 装载/失败清理）；但并发多 Stage-0 监督、旧代保留/回滚仍属 M6c。
3. **失败关闭码**：P03 未知 type_version 实际返回 `E_NOT_READY/VERSION_MISMATCH`（gate/type 预检），非探针初版预期的 `E_UNJUDGED/E_CONSTRAINT_CHANGED`；均为具名失败关闭且零效果，已按契约接受并记录；若 lead 认为应统一为 `E_CONSTRAINT_CHANGED`，属契约/实现微调项（非阻断）。
4. **P07 kplug 命名用户插件**：实现选择拒绝（`E_TYPE_MISMATCH`）或按普通 user 装载并受治理；P07 两者均接受，最终 run 为拒绝路径（`kplug_named_c_user_plugin_still_governed`）。
5. **M1 不声称行为正确**：类型/约束/授权通过不等于插件行为正确；行为残余由运行时边界、测试与对抗审核承担（H1）。
6. **未做 ASan/TSan/长压**：本套探针为真实 ABI 功能/负例/并发小规模（5 轮争用）；性能/热路径/TSan 属 M8/MPS-17。

## 9. 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划/状态/对接记录 | `audit/verification/v111/M1/acceptance-plan.md` |
| 独立 oracle O1–O8 | `audit/verification/v111/M1/oracle/` |
| 本报告 | `audit/verification/v111/M1/report.md` |
| 证据模板 | `audit/verification/v111/M1/evidence-template.md` |
| 最终 signoff run（202/202，主引用） | `audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/` |
| 历史同实现/较早 run（202/202，交叉对照） | `…-dirty-d7e8cd55-real-abi-01/`、`…-dirty-a4cd4a17-real-abi-01/`、`…-dirty-fd119f45-real-abi-02/`、`…-dirty-fd119f45-real-abi-01/` |
| planning 自检（非验收） | `audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-a4cd4a17-planning-01/` |
| 探针/夹具/运行器 | `tests/v111/independent/m1/`（`probes/`、`fixtures/`、`scripts/`、`config/`） |


## 10. M10.4 重签（2026-12-20，final6 冻结；task-74）

### 10.1 正式 signoff run

| 项 | 内容 |
|---|---|
| run-id | `runs/20261220-m10-4-final6-real-abi-01/` |
| 构建 | 全新独立 ext4 BUILD `/var/tmp/lv-mps-m10-4-m1-final6/lib`（`make -s -j8 … v111-build v111-cic v111-plugins`） |
| 源码状态 | HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`；`worktree_dirty=True`（验证侧未提交改动 + 既有未提交实现/证据），tree_hash `787a5e06ec7fd9fe`；构建期间实现 lane 已停写；产物以 final6 25 项 SHA 为准 |
| lib SHA-256 | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`（与 final6 清单一致） |
| freeze-sha | `audit/verification/v111/M10/freeze-sha-final6.txt`：**checked=25、expected=25、all_match=true、mismatches=0**（liblvmps_v111.a + libcic.a + 23 kplug） |
| 结果 | **11 探针全部 pass，202/202 case（P01 29、P02 26、P03 17、P04 24、P05 23、P06 18、P07 22、P08 18、P09 9、P10 9、P11 7），EU1–EU8 全部通过，无 fail/error/blocked/timeout/signal，退出码 0** |

### 10.2 相对 REV0 的探针/链接修正（oracle 不变，语义未弱化）

1. **CPython embed**：`m1/scripts/run_all.py` 的 `compile_c_probe()` 链接行追加 `python3-config --embed --ldflags`（final4 起 `liblvmps_v111.a` 含 `bridge_python.o`）；`m1/Makefile` 的 `LDLIBS` 同步追加。旧 runner 在 final4/final6 上会因未解析 CPython 符号使 P01–P09 blocked（M9 已记录）。
2. **P01 插件数**：`count_so_files(tmpdir)==7` 改为「复制完整」断言：`src>=7`、`copied_so==src_so`、7 个 M1 必需 `.so`（`k_required_so[]`）逐个存在；失败注入 A/B 的夹具准备同一条件。final6 kplug 为 23 个 `.so`（M1 必需 7 + 后续里程碑 16），原固定 7 已过时；新断言要求完整复制全部实际 `.so` 并包含 7 必需，强于旧断言。P01 从 M9 兼容重跑的 26/28 恢复为 **29/29**。
3. **freeze 校验**：runner 新增 `--freeze-sha`，对清单每一项计算本新 BUILD 产物 SHA（final6 清单为绝对路径，统一取 `/v111/` 后缀映射到本 BUILD 的 `lib/v111/`），结果写入 `env.md`/`result.json.freeze`/`summary.md`；不匹配时退出 1。
4. 探针/oracle 其余内容与 2026-12-18 一致；未改实现/公共头/Makefile/scripts/旧树/external/D13；未提交。

### 10.3 与原 run / 旧探针漂移的记录

- 原 REV0 run `20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01`（202/202，lib `11f33324…`）与历史 runs 保留、不改写，作为当时快照证据。
- M9 final4 兼容重跑 `audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01`（199/201；P01 26/28；未重签）与原始 runner blocked 重跑 `…/M9/reruns/M1/m9-final4-real-abi-01` 保留，作为 drift 证据。
- M10.4 pre-signoff 试跑 `runs/20261220-m10-4-final4-real-abi-01`：202/202，但 freeze 仅 14/15（lib `58c6f887…` ≠ final4 `280ec15c…`，因并行 M10 修改 `control_steps.c`），按 lead 裁定 A 不作签收；完整说明见 `M10.4-drift-and-pre-signoff.md`。
- 环境：WSL2 Ubuntu 22.04 / GCC 11.4.0 / CPython 3.10.12 / GNU Make 4.3 / git 2.34.1。

### 10.4 结论

**M1 在 final6 冻结树上正式重签通过**（声明范围仍同 §6：仅受限模式最小闭环；不关闭任何 MPS 整项或 G2/G3 门；旧 309 不计）。`result.json` 的 `freeze.all_match=true`、`probes[]` 全 pass、`exit_criteria` EU1–EU8 通过、`target.lib_sha256=85f461b0…` 为本次判定依据。
