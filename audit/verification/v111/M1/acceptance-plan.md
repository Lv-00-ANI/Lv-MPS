# M1 独立验收计划：初始材料与最小受治理闭环（M1/V / task-19）

| 项 | 内容 |
|---|---|
| 任务 | task-19（M1.V）：M1 独立验收规划与探针（初始材料/最小受治理闭环） |
| 作者 | m1-verifier（独立验证子代理，与实现 lane 分离） |
| 日期 | 2026-12-18 |
| 状态 | **规划落盘（待 M1 契约冻结 / 实现落盘后对接）**；本文件不含任何“已通过”结论 |
| 写区 | 仅 `audit/verification/v111/M1/**`、`tests/v111/independent/m1/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交 |
| 权威 | D13 v1.11（§5.1/§5.4/§6/§7/§8/§12.5/§17/§18/§19、附录 B/C）、P-013（D1–D4/D7/D9）、CIC-001、`audit/implementation/v111-architecture-plan.md` §3.4/§7/§8/§12/§15/§18、`v111-verification-plan.md`（T5 G1/G2 与 MPS）、`v111-m0-exit-review.md`、lead 的 M1 编排与验收口径（2026-12-18 消息） |
| 独立 oracle | 本目录 `oracle/O1–O8`：由上述条款与本代理自建观察模型推导；**不**读取实现方预期表、`tests/negative/expected.json`、实现内部状态表或实现方测试断言 |
| 证据 | `audit/verification/v111/M1/runs/<run-id>/`（`env.md`、`result.json`、`summary.md`、`raw/*.log`），只增不改；run-id 已存在则拒绝覆盖 |
| 探针 | `tests/v111/independent/m1/`（真实公共头 + 真实 v111 库 + 外部观察；与 M0 探针目录分离） |

## 0. 摘要

1. 本计划把 M1 目标“初始材料 + 最小受治理闭环”拆成 **EU1–EU8 八个独立验收单元**，并为每个单元给出正例、合法对照、定向负例、对抗/故障注入、精确拒绝判据与外部观察面。
2. 验收只认**真实公共 ABI / 真实库 / 进程外观察**；probe 只 include `include/lvmps/**` 与探针本地头，不 include `src/v111/internal/**`，不引用实现内部状态表、实现方测试或旧 309 项。
3. 每个探针内含**活性/变异对照**（合法正例成功、移除关键键或单点变异后必须被拒/失败、计数非空），以确保“拒绝”不是恒拒、“零效果”不是空转。
4. 失败分类严格：超时、信号退出、启动失败、编译失败均**不**算成功拒绝；负例必须同时满足退出/返回码、具名原因（`lv_err` + `lv_reason` + 诊断字段）、零效果/零回调/零预留三条件。
5. 范围诚实：M1 只做**受限模式**最小闭环；用户授权插件/多来源独立授权/非受限授予/依赖视图/完整 outbox/跨进程/Stage-0 A1–A3 不在 M1 范围，证据中显式列为未覆盖，不据 M1 结论外推。
6. 当前公共头仍为 M0 形态（`plugin/*` 暂定），M1 契约由 task-17 落盘并经 lead 冻结。本计划 §8 列出对接点；头冻结后本代理按实际 ABI 适配 `tests/v111/independent/m1/` 并实跑，结果写入 `report.md` 与状态矩阵，**未执行一律记未执行**。

## 1. 范围、权威与独立性

### 1.1 M1 验收对象（lead 口径 + T5 G0–G2 + 架构 §18.1 M1）

M1 垂直切片目标：**受信初始材料 + 默认禁止 + 内核默认授权最小 + 基础类型/基础检查插件根 + 类型注册绑定 CIC 模型与检查器 + CIC 最小判定 + 约束编译视图/允许集合 + 检查与占用同一提交 + C 直接用户插件受查 + 一个受限任务可准入/拒绝/结算 + 故障事实/默认处置**。

M1 明确**不做**（不得被探针要求，也不得被 M1 证据宣称）：
- 用户授权插件绑定、多来源独立授权、跨对象修改、非受限模式授予、关键绑定持久化（M4）；
- 完整 CIC 前端/规范模型/判定池/缓存（M2；M1 仅最小判定与三态/预算/失败关闭）；
- 完整类型注册表/快照/恢复（M2；M1 为最小注册与根/自证禁止）；
- 协议系统/装配九阶段/槽位/交接/生命周期编排（M3）；
- 依赖视图/服务解析/选择性撤销（M5）；
- 效果域/outbox/故障持久化与上报/补偿（M6a）；
- 存储恢复/git 写/发布（M6b）；Stage-0 A1–A3/自举/元进程重建（M6c）；
- Python 桥（M7）；跨进程/隔离/性能（M8）。

> 架构 §18.1 对 M1 的主要 MPS 为 05、06、23（部分）、29（部分）、35（部分）、41（部分）、44（部分）、50（部分）、51（部分）、52（部分）；**M1 不关闭任何 MPS 整项与 G2/G3 门**，仅提供 M1 切片证据。

### 1.2 权威与 oracle 异源

- 设计权威：D13 v1.11 条款（§5.1/§5.4/§6.3/§6.7/§7/§8/§12.5/§17–§19）+ P-013 D1–D4/D7/D9 + T5 的 MPS-05/06/23/29/35/41/44/50/51/52 观察载体与判定条件。
- Oracle 由本代理独立编写为逻辑状态/不变量/判定表（`oracle/O1–O8`），仅描述“从公开头可见的输入/输出/外部效果/故障事实”应满足的性质；不采用实现方提供的 expected 表，不读取实现私有结构。
- 探针有效性由**对照**证明：每个关键判定至少一组合法正例（必须通过）+ 一组改变一个输入/移除一个键的对照（必须产生可观察差异或被拒）+ 一组单点违规（必须按具名原因拒绝）。
- 契约实现细节（字段名、错误码精确值、枚举）以 lead 冻结后的 `include/lvmps/**` 为准；若契约与 D13/P-013 冲突或存在缺口，本代理登记为“契约缺口”并报 lead，不静默用实现现状替代设计。

### 1.3 独立性与分离纪律

- 不修改 `include/lvmps/**`、`src/v111/**`、`Makefile`、`scripts/**`、旧树、`external/`、D13；不改实现方测试/预期表。
- 探针目录 `tests/v111/independent/m1/` 自带 Makefile/配置/运行器；使用独立 WSL ext4 `BUILD=/var/tmp/lv-mps-m1v-*`；构建真实库（`make BUILD=... v111-build`），不复用实现方单元测试二进制，不混编旧树。
- 证据 run-id 只增不改；发现实现缺陷时记录失败 case、预期/观察/最小复现与分类（实现缺陷/契约缺口/探针自身/环境），不自行修改实现；真实缺陷交 lead。
- 旧 309 项与旧 `expected.json` 不作 oracle、不计入证据；`legacy_309_counted=false` 写入 result.json。

## 2. M1 验收单元（EU1–EU8）

| 单元 | 目标 | 独立判定要点（摘要） | 主要 MPS | 探针 |
|---|---|---|---|---|
| **EU1 初始材料与启动根** | 初始材料按依赖序装载；缺失/失败失败关闭并清理 | 装载顺序可观察且满足依赖（meta_loader→kernel_auth→type_system→decider_cic→base_types/base_checkers→constraint→boot_update）；缺任一必需材料或 init/装载失败→启动拒绝、无 ACTIVE 半成品、已装载者逆序清理（fini/Cell 销毁/装载记录 FAILED）；用户材料不能顶替内核初始材料 | 29（部分）、35（部分）、49（部分） | M1-P01 |
| **EU2 基础类型/检查器根与无自证** | 基础类型与基础检查插件为根；用户类型/检查链有根、闭合、无环、无自证/互证 | 基础类型目录（至少 memory、cpu 等；含模型/范围/残留/ownership 与基础检查绑定）注册成功；用户类型/检查链以基础为根；自引用、类型-检查互证环、缺根、缺依赖、依赖乱序/版本不符→拒绝；候选不能以自身新类型/检查插件批准自身 | 41（部分）、43（部分）、45（部分） | M1-P02 |
| **EU3 类型注册绑定 CIC 模型 + 检查器** | 注册必须绑定 CIC 模型与检查插件；CIC 最小判定三态/预算/失败关闭；基础目录与约束视图编译 | 缺 CIC 模型/缺检查器绑定/缺范围或残留声明/版本不符→阻断；CIC 肯定/否定/不可判定三态保留，UNDECIDABLE 绝不通过；预算耗尽/深度超限/不可用→不通过且原因与预算种类可辨；检查器只判类型层，不执行约束/处置/命题兑现；基础类型目录与编译约束视图安装后可观察 | 41（部分）、43（部分） | M1-P03、M1-P04 |
| **EU4 内核默认授权最小 + 默认拒绝** | 受限默认；默认模型最小判定；缺绑/异常失败关闭；无隐式特权 | 默认受限；在册允许集合/授权内→继续；缺键、越界、显式拒绝、版本不符、无法判定→不执行且不产生效果（原因可区分）；授权绑定缺失/损坏或授权 hook 不可用→失败关闭（不得默认放行/回退放行）；显式“内核默认”与缺失可区分；内核/元/用户/C 身份不带来隐式特权 | 05（部分）、50（部分）、35（部分） | M1-P05 |
| **EU5 检查+占用同一提交边界** | 类型/约束检查与配额/在途预留同一受保护提交；拒绝零回调零预留 | quota=1 并发争用恰一赢家；hook 内改变版本→提交点 `E_CONSTRAINT_CHANGED` 且无票据/无预留/零回调；拒绝/未判定零回调零预留；允许恰执行一次；finish 幂等、不双释放；结算后额度回收；检查与占用分离（先检查后另占）被反例检出 | 06（部分）、50（部分）、23（部分） | M1-P06 |
| **EU6 C 直接插件受查** | C 用户插件无桥仍受类型/所有权/约束/门检查；不可绕过 | 合法 C 插件经受治理装载/绑定并经门调用→成功且记录；未绑定类型/检查器/授权或直接旁路调用→阻断、无目标效果；C 身份/语言不豁免；插件仅在其允许集合内生效；init/fini 失败清理；插件不能直接写其它对象/绕过门 | 29（部分）、35（部分）、44（部分）、50（部分） | M1-P07 |
| **EU7 受限任务准入/拒绝/结算** | 一个受限任务的端到端受治理闭环 | 受限任务作为子执行域建立；按任务允许集合+类型+授权+配额准入→执行恰一次→结算/归还；拒绝类（缺键/越界/未判定/版本不符/过期/模式违规）零回调零效果、原因具名、故障事实落盘；越界/旁路尝试默认终止+报告；任务停止后不再准入新操作；结算幂等 | 05（部分）、06（部分）、50（部分）、51（部分）、44（部分） | M1-P08 |
| **EU8 故障事实、默认处置与无假通过** | 故障事实内核生成/不可删；默认处置先于插件；证据诚实、探针非空转 | 拒绝即写故障事实（mode/phase/reason/evidence 等可观察字段）；用户处置插件只在阻断后，无放行/删除入口，失败/超时→默认处置+追加事实+diag `FALLBACK_USED`；故障日志满→仍失败关闭+显式 `FAULT_UNRECORDED`；证据/静态面检查（公共头自包含、无私有 include、无旧树/旧 expected、M1 范围声明诚实、旧 309 不计数）；探针变异/对照有效 | 52（部分）、44（部分）、49（部分） | M1-P09、M1-P10、M1-P11 |

> 说明：M0 已独立验证 fixed point/gate/fault/loader/Stage-0 A0（EC1–EC7）；M1 验收**不重复**把 M0 结论当 M1 证据，而是在 M1 真实类型/授权/约束/C 插件/任务集成路径上重新观察门、故障与清理语义。

## 3. 探针矩阵（设计；接口名待 M1 公共头冻结后落为实际调用）

探针为独立 C 程序（真实库链接，`-Iinclude` 仅公共头）或外部 Python 脚本；输出 JSONL case + summary，格式与 M0 独立验证（`expected/checked/passes/failures/blocked` 与计数公式）一致，运行器 `tests/v111/independent/m1/scripts/run_all.py` 汇总为 `result.json`。

| Probe | 名称/类别 | 正例与合法对照 | 负例/反例 | 对抗/故障注入 | 观察面/判据 |
|---|---|---|---|---|---|
| M1-P01 | 初始材料装载顺序与失败清理（真实 ABI） | 全部必需初始材料按依赖序装载成功；顺序轨迹满足偏序；commit/就绪后可观察就绪材料集合 | 缺某必需初始材料→启动拒绝、无 ACTIVE；用户角色材料冒充初始材料→拒绝；重复/未登记材料→拒绝 | 某初始材料 init 失败→其 fini 被调、Cell 销毁、记录 FAILED、已装载者清理、无半成品；依赖未就绪即装载→拒绝 | 外部可见装载记录/顺序 trace/fini 计数/Cell 状态；对照：改变依赖顺序必须失败 |
| M1-P02 | 基础类型/检查器根、链与自证禁止（真实 ABI） | 基础类型+基础检查器注册为根；用户类型/检查器链解析到根成功；检查器依赖闭合 | 自引用、A↔B 互证环、缺根、缺依赖、版本不符、候选自批→拒绝；无根用户链→拒绝 | 依赖图注入环；候选类型/检查器试图批准自身注册；基础绑定缺失→阻断 | 注册结果/拒绝原因/链解析记录；对照：合法链在移除任一依赖后失败 |
| M1-P03 | CIC 最小判定与类型绑定（真实 ABI，可能复用 m1-cic decider） | CIC 模型绑定+检查器注册成功；模型结论 YES/NO/INC 与三态对应；合法对象检查 LEGAL | 缺 CIC 模型/缺检查器/缺范围/缺残留声明→拒绝注册；UNDECIDABLE 当通过→必须不通过；预算/深度耗尽→不通过且区分；CIC 不可用→不通过 | 预算极小/深度上限/模型格式损坏/版本不符/不可用注入；检查器越界执行约束或处置→不认可 | 注册记录、verdict/reason/budget_kind、是否继续执行；对照：改变模型/事实使判定变化 |
| M1-P04 | 类型注册 + 检查器绑定 + 约束视图编译（真实 ABI） | 基础类型（memory/cpu/等）注册含 CIC 模型、范围/残留、ownership 描述、检查器绑定；约束编译视图安装后合法请求在允许集合内通过 | 缺模型/检查器/范围/构成/依赖→阻断；检查器版本不符/不可用/超预算→不通过；类型注册缺失/未完成装配→不发布、不产生效果 | 注册中途失败/部分依赖缺失/检查器超时或崩溃；装配前核验失败不得部分可见 | 注册记录/编译视图版本/检查结果/是否产生效果；对照：移除一个绑定即阻断 |
| M1-P05 | 内核默认授权最小 + 默认拒绝（真实 ABI） | 显式内核默认绑定（如 M1 ABI 提供）下在授权范围内请求通过；受限默认 | 缺绑/损坏/授权 hook 不可用→失败关闭（非放行）；缺键/越界/显式空集/版本不符/未判定→拒绝且原因可区分；元/内核/C 身份无隐式放行 | 授权 hook 返回错误/非法 verdict/超时→不通过；显式默认 vs 缺失区分；移除必要键→同一请求被拒 | 决策结果/原因/policy 版本/回调与效果计数；对照：改变键或范围产生差异 |
| M1-P06 | 检查+占用同一提交与并发（真实 ABI） | 允许操作执行恰一次，预留/在途/结算正确；quota=1 两并发恰一成功；不同 Cell 独立 | 拒绝/未判定零回调零预留；版本在 hook 期间变化→提交点拒绝且无票据；非法票据重用/双结算被拒；超卖/双赢家检出 | 并发屏障最后一份争用；hook 内改写版本；hook 抛错/超时；结算后重放；故障日志满 | 门 stats/票据/回调计数/外部效果/预留；关键交错次数与赢家 |
| M1-P07 | C 直接插件受查与生命周期（真实 ABI） | C 用户插件（经 M1 用户插件装载/绑定）按类型+授权+约束在允许集合内调用成功并记录；init/fini 正常 | 无类型/检查器/授权绑定→拒绝装载或调用；直接旁路入口/裸目标写→不可能或失败；C 插件越界写→阻断零效果；插件不能执行未授权直接效果 | 插件 init 失败→fini 清理、无半启用；fini 失败记录可重试；插件崩溃/返回错误→调用不视为成功、无越界效果 | 装载记录/绑定/门调用记录/目标外部效果；对照：同插件在撤去绑定后失败 |
| M1-P08 | 受限任务准入/拒绝/结算端到端（真实 ABI） | 受限任务 Cell 创建/绑定；允许操作准入→执行一次→finish 结算；任务停止后不再准入；多操作额度守恒 | 缺键/越界/未判定/版本不符/过期/模式违规（非受限能力入受限域）→零效果零回调、原因具名、故障事实落盘；先效果后阻断/旁路尝试→终止+报告 | 并发最后一份；任务在途时停止/撤权；hook 超时；结算冲突/UNKNOWN 不报完成 | 任务/Cell 状态、门 stats、外部目标字节、故障事实、任务账与结算 |
| M1-P09 | 故障事实与默认处置（真实 ABI） | 拒绝/阻断生成故障事实（内核生成，字段含 mode/phase/reason/evidence）；无用户处置时默认处置并记录；合法处置插件仅在阻断后执行且仍阻断 | 故障事实不可删（无删除 API，用户插件无法删除/篡改/抑制）；处置插件不能放行/豁免/改类型/授权判断；插件失效/超时/非法结果→退回默认并追加“处置失效”事实+diag；故障日志满→仍失败关闭+未记录标志 | 处置插件失败/返回“放行”/超时；故障日志满时拒绝；事实写入后重读一致；旁路（效果已发生）阶段标为 BETWEEN/BYPASS 而非阻断 | 故障事实重读/计数/summary/处置记录/diag 标志；对照：无插件走默认 |
| M1-P10 | 静态面、范围诚实与证据自检（Python 外部） | 公共头可独立编译；探针仅公共头/本地头；M1 头声明受限范围；构建独立且不混旧树 | 任何探针 include 私有头/旧头→失败；result 引用旧 expected/旧 309→失败；run 目录覆盖→拒绝；超时/信号/启动失败被计为成功拒绝→自检失败 | 变异：伪造一条失败分类/空计数/零判据→自检必须检出；run 只增不改 | 静态扫描/构建日志/result.json 自洽性/runner 自检 |
| M1-P11 | 运行器/诊断诚实性自检（Python 外部） | 正常通过/具名拒绝/超时/信号/启动失败/空计数/计数不平/blocked-only/旧 309 引用分别正确分类；run 只增不改 | 任何错误分类（超时当拒绝、缺原因当通过、空计数当通过）→自检失败 | 变异：缺陷分类器/缺陷计数公式必须被自检检出 | runner_selftest 输出/result.json |

> 具体 C 入口、结构体字段与错误码以冻结后的 M1 公共头为准；探针设计不预设实现内部结构。若 M1 契约未暴露某观察面（例如初始材料装载顺序不可外部观察），登记为**契约/可观察性缺口**交 lead，不改为读私有结构。

## 4. 证据与运行约定

### 4.1 证据目录

`audit/verification/v111/M1/`：
- `README.md`（入口/状态/复跑）、`acceptance-plan.md`（本文件）、`oracle/O1–O8`、`evidence-template.md`、`report.md`（实跑后写）、`runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`。

run-id：`<YYYYMMDD>-<commit12>[-dirty-<treehash8>]-real-abi-<seq>`；已存在则拒绝，不覆盖。`result.json` 至少含：`run_id/backend/target(commit,dirty,tree_hash,lib_sha256,build_dir)`、`environment`、`probes[]`（含 cases）、`exit_criteria`（EU1–EU8 与 MPS 切片状态）、`legacy_309_counted:false`、`uncovered[]`、时间戳；探针二进制/脚本 SHA-256 记录。

### 4.2 失败分类与负例判据

- 负例“通过”须同时满足：非超时、非信号退出、非启动/编译失败；返回码为契约指定拒绝码；具名原因（`lv_reason`/诊断）区分于其他拒绝类；可观察的零回调/零预留/零目标效果（以及冲突/故障事实等按 case 的附加条件）。
- 任何“只断言返回非零”“只断言没崩溃”“空循环/零计数”均判失败（无假通过）。
- 每个探针的 summary 必须满足 `expected == checked + blocked`、`checked == passes + failures` 且 `expected > 0`；否则判 fail。
- 失败归因：实现缺陷 / 契约缺口或可观察性缺口 / 探针自身错误 / 环境；探针自身错误修正后保留记录（见最终 report §偏差）。

### 4.3 执行方式（WSL，待对接后定稿）

```sh
# 1) 独立构建真实库到私有 BUILD（与实现/其他 lane 隔离）
make -j8 BUILD=/var/tmp/lv-mps-m1v-build v111-build
# 2) 构建并运行 M1 独立探针（真实 ABI）
python3 tests/v111/independent/m1/scripts/run_all.py \
  --build-root /var/tmp/lv-mps-m1v-build
# 3) lead 复核：以新 run-id 复跑，核对 result.json exit_criteria 与 raw 日志
```

具体入口/参数在 M1 契约冻结后补全并同步本文件与 `tests/v111/independent/m1/README.md`。

## 5. 状态矩阵（最终 signoff run `20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01`，tree `5a999bc3694c3f6b`，lib SHA `11f33324…a77`；历史 run `…-d7e8cd55`、`…-a4cd4a17`、`…-fd119f45` 一致）

| 单元 | 状态 | 主证据 | 备注 |
|---|---|---|---|
| EU1 初始材料与启动根 | **通过** | M1-P01 29/29 | 含复制目录损坏/缺失后序 .so 的失败清理 |
| EU2 基础类型/检查器根与无自证 | **通过** | M1-P02 26/26 | 根解析 depth=1；环/自成员/无根/伪造拒绝 |
| EU3 类型注册 + CIC 最小绑定 | **通过** | M1-P03 17/17、M1-P04 24/24 | PROBLEM→TYPE_MISMATCH；深模型→DEPTH_EXCEEDED+DEPTH；允许视图语义/版本 |
| EU4 内核默认授权最小 + 默认拒绝 | **通过** | M1-P05 23/23 | 显式 vs 缺失；缺绑/stale/unbind 失败关闭 |
| EU5 检查+占用同一提交 | **通过** | M1-P06 18/18 | hook 改版本→E_CONSTRAINT_CHANGED；quota=1 五轮恰一赢家 |
| EU6 C 直接插件受查 | **通过** | M1-P07 22/22 | 自编 C 插件；三态/生命周期/失败清理；非受限能力入受限域拒绝 |
| EU7 受限任务准入/拒绝/结算 | **通过** | M1-P08 18/18 | 多拒绝类零回调+BLOCKED 事实；父/任务停止；quota 并发 |
| EU8 故障事实/默认处置/无假通过 | **通过** | M1-P09 9/9、M1-P10 9/9、M1-P11 7/7 | 不可删/满时未记录/UNKNOWN；静态面与运行器自检 |

> 说明：2026-12-18 19:40 更新；M1 在声明范围内通过，不关闭任何 MPS 整项或 G2/G3 门；详见 `report.md`。

## 6. 未覆盖与不外推（M1 范围内亦须保留）

1. M1 仅受限模式；非受限授予/恢复、用户授权插件、多来源独立授权、跨对象修改→M4，未覆盖。
2. CIC 完整前端/规范模型/判定池/缓存/恢复→M2；M1 仅最小判定与三态/预算/失败关闭，不据此宣称 MPS-41/42 通过。
3. 类型快照/版本化恢复/完整 ownership 执行→M2/M4；M1 仅注册绑定、根/无自证、基础目录与声明性 ownership 描述（以 M1 契约为准）。
4. 协议/装配/槽位/交接/依赖/效果/outbox/持久故障→M3/M5/M6a；M1 故障事实为最小落盘（内存/契约声明能力），不宣称耐久/上报/outbox。
5. Stage-0 A1–A3/自举/元进程重建/跨进程/隔离/性能/Python 桥→M6c/M7/M8；M1 同进程。
6. MPS-05/06/23/29/35/41/44/50/51/52 在 M1 仅获部分/切片证据；整项与 G2/G3 门由后续里程碑按 T5 关闭；旧 309 不计。
7. 断电耐久、真实发布/签名、GPU/Lean、不可信隔离部署属外部/后续（U1–U10），本计划不覆盖。

## 7. 对接清单（随契约/实现落盘更新）

| 依赖 | 提供方 | 需要的可观察面/入口（待冻结头确认） | 状态 |
|---|---|---|---|
| M1 公共 ABI：类型注册/基础类型目录/检查器绑定/根与自证禁止 | task-17 m1-contract | 类型注册/查询 API、拒绝原因、基础目录枚举、链/依赖解析结果 | 待落盘 |
| M1 公共 ABI：约束编译视图/允许集合、与门提交绑定 | task-17 | 编译视图安装/版本、请求绑定字段、与 gate 版本元组/票据的关系 | 待落盘 |
| M1 公共 ABI：初始材料清单/启动顺序/失败清理/用户插件装载 | task-17 | 初始材料枚举与依赖、启动/就绪/清理观察面、C 用户插件装载/绑定入口 | 待落盘 |
| M1 公共 ABI：内核默认授权最小/绑定显式默认 vs 缺失 | task-17 / M1-C lane | 绑定结构/查询、拒绝原因/策略版本、hook 失败关闭 | 待落盘 |
| CIC 最小 decider 与类型模型绑定 | task-18 m1-cic | decider 绑定/三态/预算/诊断/不可用失败关闭（不暴露 CIC 内部句柄） | 待落盘 |
| M1 实现 lane A/B/C/D | lead 派发 | 真实库入口/可观察记录；保持公共头与冻结契约一致 | 待派发 |

**契约缺口/可观察性风险（先登记，待契约冻结核对）**：
- 初始材料装载顺序与失败清理是否可从公共 ABI/外部记录观察（否则需 L0 在契约中提供只读观察面，如启动记录/材料状态查询）；不得由验证方读私有结构。
- “显式内核默认授权 vs 绑定缺失”在 M1 是否已有结构记录/查询入口；若 M1 仅最小默认授权，则该项按“缺失失败关闭 + 默认模型生效路径”验证，显式记录区分留待 M4 并登记未覆盖。
- C 直接用户插件装载/调用在 M1 的公开入口（用户插件 loader/宿主）与可观察装载记录；若 M1 以库内夹具替代装载器，须在契约/报告中明确，探针不得把夹具当真实装载证据。
- 检查与占用同一提交在 M1 的门/约束视图集成方式（是否经 `lvmps_gate_*` 版本元组 + hook/decider + 允许集合编译视图）；不得另设第二条绕过门的效果路径。
- 拒绝写故障事实的“阶段”（BLOCKED/UNKNOWN 等）与字段在 M1 契约中的最小集合；用户处置插件入口的 ABI 是否已可在 M1 真实调用（否则 M1 只验证无插件默认处置与不可删性，插件替换留 M6a 显式未覆盖）。

## 7.1 探针与运行器落盘状态（2026-12-18 17:30）

- 探针源码：`tests/v111/independent/m1/probes/m1_p01_initial.c`（EU1）、`m1_p02_roots.c`（EU2）、`m1_p03_cic.c`/`m1_p04_constraint.c`（EU3）、`m1_p05_auth.c`（EU4）、`m1_p06_commit.c`（EU5）、`m1_p07_cplugin.c`（EU6）、`m1_p08_task.c`（EU7）、`m1_p09_fault.c`（EU8）；均只 include 公共头与探针本地头，已通过 C17 `-Werror` 语法检查。
- 探针框架：`m1_fixture.[ch]`（真实 arena/handle/CellCore/fault/judge/gate/loader/Stage-0 + 初材 plan/image；初材目录 `LVMPS_V111_KPLUG_DIR`）、`m1_helpers.[ch]`（USER 检查器/类型注册、任务绑定、目标回调）、`m1_model.[ch]`（独立 lvcic-model v1 编码器；已与 m1-cic 公开样例 `minimal_legal` 107B 逐字节一致）。
- 用户插件夹具：`fixtures/m1_user_{business,checker,nocall,badabi}.c`（探针自编真实 C .so，不依赖实现方夹具；`build_fixtures.sh` 构建）。
- 运行器：`scripts/run_all.py`（真实 ABI：`make BUILD=... v111-build v111-plugins` → 构建夹具 → 编译并运行探针 → 证据落盘；`--backend planning` 仅 P10/P11 自检，非验收）、`static_surface_probe.py`（P10：S1–S9）、`runner_selftest.py`（P11：R1–R7）。
- planning 自检 run：`runs/20261218-e1f1a39dc7b5-dirty-2f7f23b1-planning-01`：P10 9/9（计划/oracle、25 公共头自包含、探针仅公共头、无旧 expected、范围诚实、配置探针齐全、故障无删除 API、user ABI 无内核面、M1 契约在盘）、P11 7/7；**非验收**。
- 真实 ABI 实跑：**未执行**（M1 实现 lane 与初材 .so 构建目标待落盘）。
- 探针与契约对接要点：初材产物按 lead 约定 `$(BUILD)/v111/kplug/kplug_<name>.so`；探针链接真实静态库时使用 `-Wl,--whole-archive -rdynamic` 以便 dlopen 初材 .so 共享宿主符号（若实现采用共享库/其他方案，按实际构建调整并在报告记录）。

## 8. 变更记录

- 2026-12-18：初版计划落盘（任务规划、oracle 设计、探针矩阵、证据口径、对接清单）。无实现/契约改动。
- 2026-12-18 16:55：记录 m1-contract 的 M1 公共头计划与调整后的探针口径（见 §9）；头尚未落盘，计划仍为待对接状态。
- 2026-12-18 17:30：M1 公共头 25 个与契约报告落盘；探针/夹具/运行器落盘并通过语法与 planning 自检（§7.1）；真实 ABI 待实现落盘。
- 2026-12-18 19:40：M1 实现落盘并完成真实 ABI 验证（run `20261218-e1f1a39dc7b5-dirty-fd119f45-real-abi-02`：11 探针 202/202，EU1–EU8 通过；19:52 在最新源码快照复跑 `…-dirty-a4cd4a17-real-abi-01` 同样 202/202；20:07 冻结快照复跑 `…-dirty-d7e8cd55-real-abi-01` 同样 202/202；20:55 M1 lane 停写后 signoff 复跑 `…-dirty-5a999bc3-real-abi-01` 同样 202/202，EU 全通过，lib SHA 与 lead 最终 build 一致）；报告 `report.md` 落盘；未覆盖/缺陷修复记录见报告 §5/§6。
## 9. 对接更新（2026-12-18 16:55，m1-contract 计划；以落盘后头为准）

m1-contract 告知的 M1 公共头计划（**尚未落盘**，本代理按其准备探针骨架，冻结后逐项对齐）：

- 新增头：`include/lvmps/type.h`、`kernel/type.h`、`kernel/constraint.h`、`kernel/auth.h`、`kernel/meta.h`、`kernel/initial.h`；修改 `plugin/plugin.h`（call 入口）、`plugin/checker.h`、`plugin/auth.h`、`plugin/disposal.h`、`kernel/plugin.h`（`lvmps_plugin_loader_resolve`）、README。
- 初始材料：`kernel/initial.h`；`lv_initial_material_id` 7 项 M1 必需（META_LOADER→KERNEL_AUTH→TYPE_SYSTEM→DECIDER_CIC→BASE_CHECKERS→BASE_TYPES→CONSTRAINT；BOOT_UPDATE 留 M6c，M1 出现即拒）；`lvmps_initial_catalog`、`lvmps_initial_plan_validate`、`lvmps_boot_load_initial_group`（STAGING 按 plan 装载；失败逆序清理、boot FAILED、无半成品；`lv_initial_services` 提供 meta_loader/kernel_auth/type_system/constraint/type_decider）。
- 类型：`type.h`（`lv_type_registration`/`lv_type_record`、`lv_cic_model_ref`、`lv_model_scope`、`lv_checker_ref`/`lv_checker_binding`、`lv_type_composition`、`lv_type_ownership`、`lv_base_type_id`）+ `kernel/type.h`（`lv_type_system_ops`：register/get/resolve_root/seal/stats；初材阶段只准 BASE_ROOT 基础登记，seal 后基础/根一律拒、只准 USER；缺模型/范围/残留/构成/ownership/检查器/根/自环/不闭合→具名拒绝）。M1 必需根暂定 memory/cpu/handle/ownership，其余可选。
- 约束：`kernel/constraint.h`；M1 允许集合键=(effect_kind,target_type)（读=NONE、写/状态=STATE）；`lv_allow_entry`/`lv_allow_view_info`/`lv_allow_binding`；`compile/install/get_binding/uninstall`；constraint 插件注册 fast CHECK hook（允许→LEGAL；DENY/空视图→PROBLEM/OUT_OF_SCOPE；无匹配键→UNDECIDABLE/MISSING_COVERAGE；超 max_units→PROBLEM/OUT_OF_SCOPE）；与 gate 版本元组绑定，版本变化→`E_CONSTRAINT_CHANGED`。
- 授权：`kernel/auth.h`；`lv_kernel_auth_ops`（bind KERNEL_DEFAULT→auth_version；get_binding/unbind；USER_PLUGIN 在 M1 拒绝）；fast AUTH hook：显式 KERNEL_DEFAULT 绑定且版本匹配→LEGAL；缺绑→UNDECIDABLE/AUTH_MISSING；版本/绑定不符→失败关闭；不回退放行。
- C 用户插件：`plugin/plugin.h`（`lv_user_call`/`lv_user_call_result`/`lv_user_outcome` 显式结果）+ `kernel/meta.h`（`lv_meta_loader_ops`：load_user/get_user/unload_user/get_target/get_checker_ops/count）；装载只建 Cell/校验 ABI，不放行效果；权限/检查仍经 gate。
- 任务：不新增 task.h；M1 任务=受限子 Cell（parent 下 mode=restricted、quota/max_inflight；READY→RUNNING、停止 DRAINING）+ 绑定 + `lvmps_gate_set_versions` + gate invoke/admit/finish；M1 最小闭环建议 `LV_EFFECT_NONE`，STATE/EXTERNAL 仍按 M0 要求 disposal_ref/version/DISPOSAL hook。
- 处置：M1 不接线用户处置插件（M6a）；默认处置=阻断+报告（M0 fault.h + gate 拒绝写 BLOCKED、UNKNOWN 写 UNKNOWN）；M1 证据不声称处置插件替换。

**据此调整的探针口径**：
- M1-P01：失败清理的故障注入优先采用“复制夹具后损坏后序初始材料 .so / 缺失 artifact”而非伪造插件，保持真实装载器/真实初始材料；若契约支持 plan 中路径覆盖则在探针中显式标注。
- M1-P05：因 M1 无显式“缺失 vs 内核默认”之外的用户绑定结构测试，以“KERNEL_DEFAULT 显式绑定 vs 未绑定/版本不符”区分验证；用户授权插件/多来源记未覆盖（M4）。
- M1-P06：约束视图/允许集合键=(effect_kind,target_type) 作为 M1 检查输入；并发最后一份由门配额+约束视图共同验证。
- M1-P07：C 用户插件经 `lv_meta_loader_ops.load_user/get_target` 作为受治理目标回调，经 `lvmps_gate_invoke` 调用；不直接调用插件 call 作为受治理路径证据。
- M1-P08：任务=受限子 Cell + 允许集合绑定 + gate；effect_kind=NONE 最小闭环；STATE/EXTERNAL 的处置要求按 M0 拒绝路径登记。
- M1-P09：M1 验证故障事实不可删/默认处置/关闭；用户处置插件替换与失败回退按契约列为 M6a 未覆盖（除非头中已接线）。
- 待确认：初始材料 .so 制品路径/如何由 plan 定位；用户插件/检查器夹具路径约定；`lv_initial_services` 中各类 ops 的取得方式；`lvmps_gate_set_versions` 与 constraint/auth binding 的版本取值顺序。