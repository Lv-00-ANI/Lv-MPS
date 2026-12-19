# M2 类型/CIC/检查完整——独立验收计划（M2.V / task-30）

| 项 | 内容 |
|---|---|
| 报告人 / 角色 | m2-verifier（M2 独立验证子代理；与 m2-contract / m2-types / m2-cic 实现 lane 分离） |
| 日期 | 2026-12-18 |
| 论域 | D13 v1.11 M2 切片：完整 CIC 前端（IND/CONSTRUCT/CASE/FIX、判定池/缓存/失效）、完整类型注册/检查链/编译检查视图/根/版本/快照恢复、所有权描述与基础类型目录、用户类型/检查插件；对应 MPS-41/42/43/45/47 的 M2 切片 |
| 权威 | 用户指示 > D13 v1.11（§5.1/5.4、§6.3、§7、§9.5、§11、§12、§17、§19、§20；附录 C）> P-013（D2/D3/D7/D9）> T5（MPS-41/42/43/45/47 与 §1–§2）> 架构报告 §7/§11/§18（M2）> M1 冻结公共头/契约（M2 增量以 m2-contract 冻结头与 L0-04+ 为准） |
| 写区 | 仅 `audit/verification/v111/M2/**` 与 `tests/v111/independent/m2/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交 |
| 证据边界 | M2 切片只补充 MPS-41/42/43/45/47 的 M2 证据，不关闭任何 MPS 整项或 G2/G3/G4/G6 门；旧 309 项、旧 `tests/negative/expected.json` 与实现方测试预期表不计入；规划/自检 run 不是验收证据 |

## 1 目标与判定原则

1. **独立**：本套探针只 include `include/lvmps/**` 公共头与探针本地头；链接真实 `liblvmps_v111.a + libcic.a`（whole-archive + `-rdynamic`）与真实初材 `kplug_*.so`；用户类型/检查器/插件为探针自编真实 C 夹具。不读 `src/v111/internal/**`、实现测试、实现预期表。
2. **异源 oracle**：`oracle/O1–O10` 由本代理从 D13/T5/P-013/架构报告/冻结头独立推导；M2 契约头只用于对齐可观察入口与错误映射，不替代 D13/T5 语义。契约与 D13/T5 冲突时以 D13/T5 判缺陷并报告 lead。
3. **失败关闭口径**：拒绝必须同时满足：返回码/具名 reason 精确；零目标回调；零预留/零 in-flight 变化；无外部效果（探针 trace/计数）；允许时须有阳性对照（同一路径合法输入成功）。超时、信号、启动失败、编译失败不算成功拒绝。
4. **不可伪造/不可复活**：快照/视图/缓存/池输入均视为不可信字节；任何篡改、版本不符、缺根、自证、改版本、用旧快照回退/复活已取代版本或已撤销事实，必须具名拒绝且原状态不变。
5. **不做外推**：M2 只声明本报告列出的真实 ABI 观测；未执行项计 `未执行/阻断`；不把 M2 切片写成 MPS 整项通过；不把规划自检当验收。

## 2 验收单元（EU）与探针映射

| 单元 | 内容 | 探针 | 主 MPS |
|---|---|---|---|
| **EU1 类型注册绑定与检查链根** | 用户类型绑定 CIC 模型+rooted 检查器；检查器依赖闭合/无环/版本匹配/根到 base；构成与检查器依赖对应；模型范围/抽象/残留/义务；seal 后自证/根伪造拒绝；旧 11 项目录与 M2 必需根 | M2-P01、M2-P10 | MPS-41 |
| **EU2 所有权与基础目录** | ownership 五维完整字段/校验/记录可读；非法描述拒绝；基础目录项/required 标记/基础记录不可替换；所有权随类型版本固定 | M2-P02 | MPS-41/29 |
| **EU3 版本化与 supersede** | 任一 model/scope/checker/构成/ownership/依赖变更须新版本；同 (id,version) 幂等/异内容拒绝；旧版本 SUPERSEDED 保留、旧 pin/旧实例行为不变；多版本检查器并存 | M2-P02、M2-P08 | MPS-42/45 |
| **EU4 检查器预算/依赖/失败关闭/半内核** | budget 非零且耗尽具名；fast/slow 分类与 STRICT_HOT 拒绝；缺检查器/依赖不匹配/error/UNDECIDABLE/非法 verdict 全不通过；零效果；检查器不执行约束/处置 | M2-P03 | MPS-43 |
| **EU5 类型快照导出/导入/恢复** | 规范字节/确定性/内容哈希；全新实例导入后同绑定逐字段一致；篡改/坏版本/伪造哈希/伪造 checker 绑定/缺根/环/base 自证拒绝；不降级/不复活；异步/失败原子性 | M2-P04、M2-P09 | MPS-42 |
| **EU6 编译检查视图/重验/缓存失效/gate 版本** | 视图编译/内容哈希/非法链拒绝；显式失效/重验失败/CIC 证据变化/绑定丢失→旧视图 STALE/INVALID（注册新类型版本不使旧版本视图失效，MPS-42 旧实例固定）；重验产生新视图/epoch；STALE 视图过 gate → E_CONSTRAINT_CHANGED（保留 stale_reason/detail）零回调零预留+BLOCKED 事实；INVALID 保留精确绑定失败码/预算；门 Cell 版本元组变化仍由 gate/E_CONSTRAINT_CHANGED；旧 pin 不受影响；M2 无缓存条目注入面（verify_failures 归实现/未覆盖） | M2-P05、M2-P09 | MPS-42/47 |
| **EU7 CIC 前端与判定池/缓存** | IND/CONSTRUCT/CASE/FIX 规范编码/翻译/判定；M1 字节兼容；合法/不合法/无法判定/预算种类证据；FIX/indexed 不支持处明确失败而非 LEGAL；池多实例/并发/自检/漂移/版本失效/不可用失败关闭；缓存键含版本/配置/预算，命中/失效/篡改不产生错误 verdict | M2-P06、M2-P07 | MPS-41/42/43 |
| **EU8 生命周期/半内核角色与无假通过** | 检查器与类型版本绑定、引用中不得静默卸载/替换、未被引用可卸载、多版本并存；基础类型/检查器/内核授权不可用户替换；更新仅内核路径（M2 可观察切片）；静态面/独立性/范围诚实；运行器与诊断诚实 | M2-P08、M2-P10、M2-P11 | MPS-45 |

**MPS 切片映射（仅切片，不关闭整项）**：

| MPS | M2 切片 | 探针 |
|---|---|---|
| MPS-41 类型注册绑定 CIC 模型+检查插件 | 模型/范围/检查器绑定/根/三态/自证拒绝/GPU 范围声明/装配前核验（M2 观察面） | P01、P02、P03、P06、P10 |
| MPS-42 类型模型/检查插件/构成/依赖版本化与恢复 | 版本/supersede/快照只增/同绑定恢复/不复活/视图缓存失效/首差异（M2 观察面；持久化与崩溃编排归 M6b） | P02、P04、P05、P07、P09 |
| MPS-43 检查插件半内核拦截、最小资源与依赖对应 | budget/fast-slow/STRICT_HOT/依赖对应/失败关闭/零效果（静态+运行观察；插桩分配/系统调用计数与真实性能分位归 M8） | P03、P06、P07、P10 |
| MPS-45 统一生命周期与内核/半内核角色 | 检查器版本固定/引用保护/多版本并存/基础不可替换/生命周期记录可观察（内核更新/回滚归 M6c） | P02、P08 |
| MPS-47 交接中的类型/检查/授权兼容 | 旧 pin 固定旧版本、新版本/重验/epoch 与 gate 版本拒绝、候选兼容检查的最小可观察切片（真正交接/双准入归 M3/M6c） | P02、P05、P09 |

## 3 探针清单

### M2-P01 类型/检查链根、无环、版本、构成对应、自证拒绝（EU1）
- 正例：基础目录 11 项（required 按 M2 契约）注册后 seal；USER checker 依赖 base-root checker（直接/传递链），USER type 绑定 rooted checker、构成链到 base 成员；M2 扩展（若契约提供）用户检查器链/多级依赖、构成成员与检查器依赖对应合法用例；模型/范围/抽象/残留/义务缺失拒绝。
- 负例：缺 checker/未注册/无模型/无范围/无残留说明/空构成/成员未注册/成员链断根/BASE_ROOT 标志与 origin 不符/base ID/tag/名/区间/tag<0x2000；checker 自依赖、依赖未注册、依赖 min_version 不满足、依赖版本不匹配、未知依赖、多根；构成成员与 checker 依赖不对应（按 M2 契约规则）；自引用/互证环（直接注册不可表示时经快照导入构造，见 P04）；候选自批新版本；seal 前 USER 注册、seal 后 BASE 注册。
- 观察：get_checker/get_type/resolve_root/stats（rejected_checkers/rejected_types 等）增量；返回码+具名 reason；失败零注册；成功后 root depth/root_type/root_checker 与绑定一致。

### M2-P02 所有权、基础目录、版本与 supersede（EU2/EU3）
- 正例：ownership 五维组合（单维/全维）、default_owner、至少一条 transfer/end/obligation/derivation 规则；基础类型记录 ownership 可读且五维/规则非空；同 (id,version) 同内容幂等；新版本（分别改变 model bytes、scope 文本、checker 版本/内容、composition、ownership、checker 依赖）注册成功、旧版本仍可 get_type 且 status=SUPERSEDED、旧版本内容逐字段不变；新版本 current/旧 pin 仍解析旧绑定；多版本 checker 并存；基础类型不可被用户同 ID/tag 覆盖、基础 checker 不可替换。
- 负例：ownership dimensions=0/未知位、default_owner 空、四类规则全空、空串规则项、flags 非零；同 (id,version) 异内容；同版本改任一字段；用户篡改 base 记录/以 base ID 注册；未被引用/被引用检查器卸载或替换（按契约可观察面）；检查器版本降级/同版本异内容；旧版本被静默改写（前后对比 content_hash/字段）。
- 观察：记录字段、status、resolve_root、stats、卸载/替换返回码、gate 对旧/新 type_version 的行为。

### M2-P03 检查器预算/依赖/失败关闭/半内核（EU4）
- budget：注册零 budget（steps/bytes/depth=0）拒绝；合法预算可观察；checker 在超预算/自报 BUDGET_EXHAUSTED 时 UNDECIDABLE/BUDGET_EXHAUSTED 且零效果；慢/快 path_class 在 binding/record 可观察；STRICT_HOT gate 遇 slow checker 拒绝（SLOW_PATH_DISALLOWED）且零回调；fast checker 在热路径通过。
- 失败关闭矩阵（真实 gate）：缺 checker（类型绑定 checker 后卸载/替换或快照伪造）、checker 返回 error、UNDECIDABLE、非法 verdict、未知 type_version、检查器版本变化、类型版本变化、缺依赖→均零目标回调、零预留、BLOCKED 故障事实（记录 subject/mode/reason）。
- 半内核职责：checker 只观察 query 并返回 verdict；即使 checker 试图“执行”或写 trace，也不产生目标效果；拒绝时目标回调计数不增；检查器不能删除/改写故障事实（故障日志 append-only、总数只增）。
- 依赖对应：合法链通过；缺依赖/版本不匹配/构成不对应/环（经快照）→注册或视图编译拒绝；错误可区分。

### M2-P04 类型快照导出/导入/恢复（EU5）
- 导出：在已注册基础+多个用户类型/检查器/版本的状态导出快照（含 supersede 状态）：字节非空、格式/版本头可读；同状态两次导出逐字节一致；导出缓冲不足 → E_ARENA_FULL + required 长度、零部分写；快照哈希=规范字节哈希（按契约）。
- 恢复：全新 fixture/type_system 实例导入快照 → get_type/get_checker/get_type_by_tag/resolve_root 对每个记录逐字段一致（content_hash、checker binding/deps/budget/version、composition、ownership、model bytes/hash、scope、status、root）。恢复同绑定：当快照含 v1、v2 且 v2 为 current 时，按快照 pin/恢复查询得到与原一致的 current 与旧 pin；不取“最新重算”。
- 篡改/伪造（逐项）：bad magic、截断、trailing、长度越界、坏哈希、坏 format/schema 版本、伪造 type content_hash、伪造 checker content_hash/version、checker 记录与类型绑定不一致、缺依赖/成员、自环/互证环、无根、base 自证/用户 BASE_ROOT、模型缺失/范围缺失、重复记录冲突、把 SUPERSEDED 标成 REGISTERED 或删历史。全部具名拒绝、原注册表不变、不产生半导入。
- 不可复活/不可改版本：导入到已有注册表——与现有 (id,version) 同内容幂等、异内容拒绝；旧快照导入不得把已被新版本取代的版本重新置为 current、不得删除/回退已有更新版本；如 M2 契约提供 revoke/tombstone，则其不可被旧快照复活；否则报告明确登记“撤销/复活编排归 M6b”，不宣称已覆盖。
- 失败原子性/并发：导入中途失败（长度/哈希/环）后原状态完整；并发导出/导入或两实例隔离（按契约与可实现面，避免不必要不稳定断言）。

### M2-P05 编译检查视图/重验/缓存失效/gate 版本拒绝（EU6）
- 编译：合法 type+checker 链编译出 view（view_id/version/content_hash/representation version/根/依赖按契约）；相同输入同哈希、不同输入异哈希；非法链/未注册版本/越界预算/缺模型范围→拒绝。
- 失效/重验：注册新类型版本（或 checker 新版本 / 显式 invalidate / CIC 配置版本变化，按契约）后旧视图 stale；重验/重编译得到新视图/新 view_epoch；旧视图对象不可被原地改写（前后对比）。
- gate 版本拒绝：用旧 view_epoch、旧 type_version、旧 constraint_version 的请求过真实 gate → E_CONSTRAINT_CHANGED（或契约具名码）+ VERSION_MISMATCH reason、零目标回调、零预留、BLOCKED 事实；换新视图/新 epoch 后同一操作通过一次并正常结算；旧实例/旧 pin 用旧版本仍按其绑定行为（与版本化语义一致，不静默升级）。
- 缓存：stats 可观察 compile/hit/miss/invalidate/stale/revalidate；失效后命中不返回旧结论；篡改/不匹配条目被拒绝或重算并产生具名证据；缓存缺失从权威输入重建；同输入字节不等时隔离/首差异（若 M2 契约/实现含缓存字节校验）。缓存不作为快照/恢复权威（P04 覆盖）。

### M2-P06 CIC IND/CONSTRUCT/CASE/FIX 前端与三态/预算（EU7）
- 独立 lvcic-model 编码器（M2 扩展版，基于公开编码规范/sample）构造：IND（合法归纳声明）、CONSTRUCT、CASE（合法消去）、FIX（不支持/受限，须明确 UNDECIDABLE/MISSING_COVERAGE/OUT_OF_SCOPE，绝不 LEGAL）；M1 已支持 SORT/VAR/CONST/PI/LAM/APP/LETIN 与 m1 sample 字节保持兼容（107B minimal 仍 LEGAL）。
- 正例：合法 IND/CONSTRUCT/CASE 模型（按 M2 CIC 契约支持范围）经 type registration 或真实 decider 判定为 LEGAL；坏构造（构造子类型不符/分支类型不符/非良基/未覆盖分支）→ PROBLEM 或 UNDECIDABLE（按契约具名），绝不含糊 LEGAL；FIX/indexed → 明确不支持失败。
- 三态：PROBLEM、UNDECIDABLE（CUT_LOOKUP/缺覆盖）、预算耗尽（STEPS/DEPTH/BYTES 三类 budget_kind 可观察）分别可区分；错误/非法输入不崩溃；证据含模型哈希/字节/预算种类（按契约）。
- 编码严格性：重复节点、不可达节点、乱序、非规范字节、trailing、坏 magic、超上限 → 拒绝；哈希与规范字节一致。
- M1 回归：M1 的 minimal/bad obligation/deep model 行为保持（LEGAL/PROBLEM/UNDECIDABLE+DEPTH）。

### M2-P07 CIC 判定池/缓存/失效/并发（EU7）
- 池：按契约配置多实例；并发（>=2 线程/句柄）提交独立判定，结果与串行一致（合法/非法/预算样例），无串扰/数据竞争崩溃；池 stats（实例/任务/漂移/替换/排空按契约）可观察。
- 自检/漂移：若契约提供自检或注入/漂移配置，固定输入判定必须一致；漂移实例停止接新、已有任务权利不扩大、排空替换；不支持的注入方式登记为未覆盖/由实现测试覆盖（不假通过）。
- 失效：CIC 配置/版本/表示版本或模型/类型版本变化使旧缓存/旧池签名失效；旧缓存不产生旧 verdict 误导；池不可用/初始化失败→需要新证明的装配失败关闭、零默认通过。
- 缓存：键包含模型哈希/类型版本/检查器版本/表示版本/CIC 配置/预算；命中/未命中/失效可观察；损坏/不匹配缓存不能得到不同 verdict；同输入规范字节不等→隔离+首差异（按契约）；缓存缺失可从权威模型重算且不得声称比较过旧副本。

### M2-P08 生命周期/引用保护/内核材料边界（EU8）
- 检查器/类型版本固定：被类型注册引用时卸载/替换被拒（具名 reason），未引用检查器可卸载（若 M2 契约提供卸载；否则按 supersede/版本化可观察面验证并在报告登记缺口）；同一 checker_id 多版本并存绑定不同类型版本，互不覆盖。
- 基础类型/基础检查器/内核默认授权不可被用户替换（同 ID/tag/基名/base-root 标志注册拒绝；经内核路径更新/回滚归 M6c，登记未覆盖）；用户类型/检查器经同一注册/生命周期路径，无“角色豁免”。
- 版本化后旧实例/旧 pin 固定旧版本；新实例用新版本；引用仍存不得删类型/检查器记录；supersede 后旧记录仍可解析（含快照恢复）。

### M2-P09 故障注入/原子性/不可伪造（EU5/EU6）
- 快照导入中断/损坏/部分写（若提供文件或流式面：截断/坏块/中途失败）；视图编译/重验失败；CIC 不可用/预算耗尽/损坏项；导入/重验失败后原注册表与 gate 绑定不变、无半发布、无旧状态破坏。
- gate 拒绝的故障事实：每次拒绝（版本不符/缺检查器/慢路径/未知类型/池不可用）写 BLOCKED 事实、阶段/主体/mode/reason 正确、append-only；故障日志满时仍失败关闭（引用 M1 P09 语义；M2 仅核对与 M2 路径相关）。
- 对照：失败后合法操作仍成功；修复（新版本/新视图）后成功。

### M2-P10 静态面、独立性与范围诚实（EU8，Python）
- 探针只 include 公共头/本地头，不引用 `src/v111/internal`、实现测试、旧 `tests/negative/expected.json`；配置探针齐全；oracle 文件齐全；文档声明 M2 切片/未覆盖/不关闭 MPS；无旧 309 计数；公共头自包含/API 面（按 v111-check 复跑）；不读内部状态表/旧 expected；扫描实现预期表引用。
- 静态检查不能证明实现正确，只证明验证独立性与诚实。

### M2-P11 运行器/诊断诚实自检（Python；非验收）
- 空判据/零检查失败；超时/信号/启动失败分类；负例四条件；计数公式；run 目录只增不覆盖；blocked-only→blocked；结果摘要与退出码一致。

## 4 环境、命令与证据

- 环境：WSL2 Ubuntu（按 T4/M1：GCC 11.4、Python 3.10、GNU Make 4.3、git 2.34）；独立 ext4 BUILD（如 `/var/tmp/lv-mps-m2v`）；探针/夹具日志写 `/var/tmp` 副本，不改仓库构建产物。
- 真实 ABI 构建（实现 lane 停写、lead 冻结快照后）：
  ```sh
  make -j8 BUILD=/var/tmp/lv-mps-m2v/lib v111-build v111-cic v111-plugins
  python3 tests/v111/independent/m2/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m2v
  ```
- 规划/自检（非验收）：`--backend planning`；只跑 M2-P10/P11。
- 证据：`audit/verification/v111/M2/runs/<run-id>/`（`env.md`、`result.json`、`summary.md`、`raw/`），append-only；记录 commit/tree_hash/lib SHA/探针二进制 SHA、命令、环境、每探针 case、退出判据、MPS 切片、未覆盖、legacy_309_counted=false。
- **当前状态**：M2 公共头尚未冻结；本计划/oracle/探针骨架先落盘。真实 ABI 结果待契约冻结与实现落盘后以新 run-id 记录；在真实 run 之前，M2 结论为“未执行/未完成”，不得写成通过。

## 5 验收门与签收条件（M2 切片）

1. M2-P01–P09 全部 pass（无 fail/error/blocked/timeout/signal/start_error），每探针 expected>0、计数公式成立；P10/P11 pass。
2. 每个 EU1–EU8 均有至少一个真实 ABI 正例+负例/对照；关键负例具名 reason 与零效果同时成立；故障/并发/原子性项有独立 case。
3. 异源 oracle 可追溯（每 case 注释 oracle 编号）；静态面/独立性检查通过；不使用实现预期表/旧 309。
4. 结果与 lead 复跑一致（同一源码快照 lib SHA/tree_hash）；报告列出证据 run、未覆盖、契约缺口/实现缺陷（若有）、残余风险。
5. 门禁：只声明 MPS-41/42/43/45/47 的 M2 切片；不关闭整项/G 门；不宣称生产可用；不提交。

## 6 故障注入、并发与未覆盖

- 故障注入：快照/视图/缓存/CIC 的损坏、篡改、版本不符、缺根、环、预算耗尽、池不可用、并发注册/导入/判定、导入/重验失败原子性；真实断电/进程崩溃后的恢复编排归 M6b（M2 仅内存/快照字节+恢复入口）。
- 并发：M2-P05 旧/新 epoch 竞争、P07 池并发、P04 并发/隔离（按契约可稳定复现的观察）；完整 TSan/性能分位归 M8。
- 未覆盖（本计划明确登记）：持久 git 快照库/崩溃恢复编排/跨段锚点（M6b）；真实交接/双准入（M3/M6c）；用户授权/非受限模式/多来源（M4）；协议/依赖视图/撤销（M3/M5）；Python 桥（M7）；跨进程/隔离/性能/TSan（M8）；外部 CIC 版本更新/所有者接口（CIC-001）；旧 309 与旧 expected。

## 7 对接节奏

1. 先落盘本计划、oracle O1–O10、runner/探针骨架与 planning 自检（不宣称通过）。
2. m2-contract 冻结 M2 头/报告后：对齐探针适配层（仅公共 ABI），实现 P01–P03/P04–P09；静态编译检查。
3. m2-types/m2-cic 实现落盘、lead 冻结快照后：真实 ABI signoff run；按失败分类（实现缺陷/探针缺陷/契约缺口）闭环并保留记录；新 run-id 复跑。
4. 汇总 report.md、result.json、exit_criteria、MPS 切片与未覆盖；向 lead 回传并 claim/complete task-30。

## 8 复跑与复核点

- 复核 `result.json`：`probes[]` 全 pass、`exit_criteria` EU1–EU8 全“通过”、`mps_slice` 仅 M2 切片、`legacy_309_counted=false`、`target.lib_sha256` 与 `env.md`/lead 复跑一致。
- 复核关键 raw：P01 根/环/自证、P02 supersede/ownership、P03 预算/STRICT_HOT/零回调、P04 快照往返/篡改/不复活、P05 stale view/gate 版本拒绝、P06 IND/CONSTRUCT/CASE/FIX 三态、P07 池并发/失效、P08 引用保护、P09 原子性/故障事实。
- 关键 case 行列与 oracle 编号对应，见各探针 `case` 命名与 `oracle/O*.md`。
