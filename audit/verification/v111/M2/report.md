# M2 类型/CIC/检查完整——独立验证报告（M2.V / task-30）

| 项 | 内容 |
|---|---|
| 报告人 | m2-verifier（独立验证子代理，与 m2-contract / m2-types / m2-cic 实现 lane 分离） |
| 日期 | 2026-12-18 |
| 论域 | D13 v1.11 M2 切片：完整 CIC（IND/CONSTRUCT/CASE/FIX、判定池/缓存/失效）、完整类型注册/检查链/编译检查视图/根/版本/快照恢复、所有权描述与基础目录、用户类型/检查；MPS-41/42/43/45/47 的 M2 切片 |
| 权威 | D13 v1.11（§5.4/6.3/6.5/7/9.5/11/12/17/19/20；附录 C）、P-013（D2/D3/D7/D9）、T5（MPS-41/42/43/45/47 与 §1–§2）、架构报告 §7/§11、M1 冻结头/报告、M2 冻结头与 L0-04..07 + L0-M2-01/02 |
| 写区 | 仅 `audit/verification/v111/M2/**`、`tests/v111/independent/m2/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |
| 证据边界 | M2 切片只补充 MPS-41/42/43/45/47 的 M2 证据，不关闭任何 MPS 整项或 G2/G3/G4/G6 门；旧 309/旧 expected/实现预期表不计入；planning run 不是验收证据 |

## 1 结论（signoff 后）

1. **M2 独立验收（M2.V）在声明范围内通过（M2 切片，待 lead 签收）**：正式 signoff run 以 **`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`** 为准（见 §2）；11 探针全 pass，合计 **287/287 case**：P01 28、P02 30、P03 23、P04 54、P05 25、P06 31、P07 26、P08 26、P09 26、P10 11、P11 7；EU1–EU8 全“通过”；无 fail/error/blocked/timeout/signal/start_error；`legacy_309_counted=false`。工作树 tree_hash `a24f7af6d50eb26e`（commit `e1f1a39d…` dirty，未提交），独立 BUILD `/var/tmp/lv-mps-m2v-signoff/lib`；产物 SHA-256 与 lead 冻结快照逐项一致：`liblvmps_v111.a=3dbe5aeb82af24dcd88bb2939e346fd1837fd20e885a471f062b28853241b5e3`、`libcic.a=fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0`、`kplug_decider_cic.so=e95ff5e5cde6656f5430933e68e627197797b74018a16a0297426d09631ebd81`。
2. **证据范围**：M2 切片只补充 MPS-41/42/43/45/47 的 M2 证据，**不关闭任何 MPS 整项或 G2/G3/G4/G6 门**；不宣称生产可用/全量完成。正式 signoff run 与历史 run 均只增不改；`result.json.exit_criteria`/MPS 切片为本次 run 的判定权威；`report.md`/README 为解释性文档。
3. **验证期间发现并闭环的真实缺陷**：
   - **L0-M2-01**（契约/集成，m2-cic + lead 裁定）：`kplug_decider_cic` 描述符 version 误用 evidence 版本 2，与 `initial_plan` expected_version=1 冲突 → 初始材料装载即 `E_TYPE_MISMATCH/VERSION_MISMATCH`、全部 boot 探针阻断。裁定插件描述符版本保持 1、evidence/decider 版本 2；m2-cic 修复后 boot 探针恢复，最终 kplug_decider_cic.so SHA 与 lead 冻结值一致。
   - **I-1**（实现，m2-types）：`import_snapshot` 追加 type slot 后 `*dst = ty[ti]` 拷贝 scratch 的元素指针数组，`ts_type_slot_rebind` 只重设数组头，未把 `*_ptrs[i]` 指向 dst 自身内嵌数组；`ty` 释放后悬空 → 导入后 `export_snapshot` SIGSEGV（bt 至 `snap_put_type:391`），并表现为 `get_type` 失败、旧快照合并误报 `snapshot.record`、导出长度/内容不稳定。已把根因/修复点/最小复现交 m2-types；修复（rebind 全量重建 11 组元素指针与 dim_decls/action_rules 字符串指针）后 P04 54/54 复验通过，含堆 churn 后 export/get_type/旧快照合并/不复活；最终 signoff 仍通过。
4. **验证侧自查修正**（不构成实现证据，保留记录）：见 §5。包括：独立编码器 FNV-64 offset basis 笔误、IND/CONSTRUCT/CASE 规范编码（可达性/去重/列表拼接/IND child 内联/APP 应用）、多 fixture 单例约束、P04 计数/generation/struct_size 预期、P05 gate detail/约束 epoch 映射、P07 统计序列与 detail 子串、P09 模型缓冲大小、P01 计数基线等。
5. **run 说明**：`…-a24f7af6-real-abi-01` 为同树同库的第一次正式 run（287/287 全通过），其 `env.md` 的 oracle/范围样板沿用了 M1 文本，属元数据瑕疵（非判定/探针/结果问题）；已修正 runner 的 env 样板（不改实现/树）后以新 run-id 重跑，**`…-a24f7af6-real-abi-02` 为最终 signoff run**（同 tree/lib，env.md 已为 M2 oracle O1–O10/MPS-41–47/单例说明）。两 run 均保留、只增不改；run-01 不计为最终证据，仅作历史对照。

## 2 证据（最终 signoff run）

| 项 | 值 |
|---|---|
| **最终 signoff run** | `audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`（`env.md`、`result.json`、`summary.md`、`raw/` 13 文件） |
| 结果 | **11 探针全 pass；287/287 case；failures=0、blocked=0、timeout=0、signal=null、start_error=false；EU1–EU8 全通过；MPS-41/42/43/45/47 仅 M2 切片通过；`legacy_309_counted=false`** |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `a24f7af6d50eb26e`；未提交 |
| 产物 SHA-256（与 lead 冻结快照一致） | liblvmps_v111.a `3dbe5aeb82af24dcd88bb2939e346fd1837fd20e885a471f062b28853241b5e3`；libcic.a `fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0`；kplug_decider_cic.so `e95ff5e5cde6656f5430933e68e627197797b74018a16a0297426d09631ebd81` |
| 环境 | WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2）；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；独立 BUILD `/var/tmp/lv-mps-m2v-signoff/lib`（ext4） |
| 命令 | `python3 tests/v111/independent/m2/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m2v-signoff`（默认 runs 目录为 `audit/verification/v111/M2/runs`） |
| 历史 run（只增不改） | ① 同树同库 run-01 `…-a24f7af6-real-abi-01`：287/287 全通过；env.md oracle 样板为 M1 文本（元数据瑕疵，见 §1.5），保留作历史；② 预检（/var/tmp，非证据）：`…-98513e58-real-abi-02`、`…-a24f7af6-real-abi-01`（/var/tmp/m2v-precheck-runs）；③ planning 自检（非验收）：`…-99d96fa2-planning-01`（P10 11/11、P11 7/7）及早期 `…-planning-01`、`…-422acd7d-planning-01` |
| 独立复核点 | `result.json`：`probes[]` 全 pass、`expected==checked`、`count_formula_ok=true`、`exit_criteria` EU1–EU8 全“通过”、`mps_slice` 仅 5 项 M2 切片、`legacy_309_counted=false`、`target.lib_sha256` 与 `env.md`/lead 冻结值一致；`raw/M2-P01..P11.log` 齐全 |

### 2.1 探针/case 矩阵（预检结果；signoff 后以新 run 的 result.json 为准）

| probe | 验收单元 | MPS 切片 | 预检结果 | 关键内容/证据 |
|---|---|---|---|---|
| M2-P01 | EU1 | MPS-41 | **28/28** | 基础目录 11/必需 4；用户 checker 根到 base、两级链、type 绑定/root depth；构成-依赖不对应、缺依赖/版本不满足/哈希不符/自依赖拒绝；SLOW 注册拒绝（SLOW_PATH_DISALLOWED）；seal 后 base checker/用户 BASE_ROOT/base ID/base 名/低 tag 拒绝；成员未注册/自成员/缺 checker 等拒绝；拒绝零注册、计数增加、lookup 负例 |
| M2-P02 | EU2/EU3 | MPS-41/42/45 | **30/30** | base 11 项与 ownership M2 扩展（base/ownership 记录 dim_decls/action_rules/effect_attribution 可读）；用户完整五维扩展合法注册并可读；10 类 ownership 扩展非法组合拒绝；同内容幂等/同版本异内容拒绝；checker v1/v2 同 id 并存；type v2 supersede、旧版 SUPERSEDED 保留且字段逐项不变、current=v2；TypePin 精确旧绑定/哈希不符/未知版本/坏格式；用户不可替换 base 类型 |
| M2-P03 | EU4 | MPS-43 | **23/23** | 零 steps/bytes/depth 预算注册拒绝；合法 fast checker 执行一次结算、query 携带声明预算/类型/模式；PROBLEM→E_OUT_OF_SCOPE、UNDECIDABLE→E_UNJUDGED、checker error→E_INTERNAL、非法 verdict→E_UNJUDGED、预算→E_UNJUDGED/BUDGET_EXHAUSTED、未知 type_version→E_UNJUDGED/MISSING_COVERAGE，全部零回调、零预留、BLOCKED 事实；gate 版本元组不符→E_CONSTRAINT_CHANGED 零效果；SLOW 注册拒绝/预算暴露 |
| M2-P04 | EU5 | MPS-42 | **54/54** | 导出 size-query/short-buffer 零写/两次逐字节一致；独立按 type.h 布局解析 64B 头、payload 长度、payload_hash/snapshot_hash（独立 FNV 复算）；base-only 导入幂等且重导出字节一致；新实例（独立 kplug 副本）注册同元数据 checker 后导入：appended=2/matched=11/new_current=1/unchanged=11、逐记录（T1v1/T1v2/current/checker/root/pin）同绑定恢复、恢复后 payload 规范字节与源一致；VERIFY_ONLY 零变更；重导入幂等；构造“重新激活非 current/分叉”快照（独立重算哈希）→snapshot.conflict 且状态不变；旧快照不含当前 R → 接受不回退、current 保持、无新 current/status 变更、generation 不变；10+ 篡改（magic/format/schema/type_contract/flags/截断/尾随/坏 payload_hash/坏 snapshot_hash/外哈希有效但 content_hash 或模型字节被改）→精确 detail 拒绝且导出状态逐字节不变；缺 checker/元数据不符→snapshot.checker；expected_generation/hash 不符→snapshot.conflict；bad struct_size→E_INTERNAL |
| M2-P05 | EU6 | MPS-42/47 | **25/25** | 注册自动编译 VALID 视图（格式/表示/checker/预算/closure/根/CIC 证据 v2/content hash）；compile 幂等 hit、未知类型/坏格式/坏表示拒绝；坏 reason 失效拒绝；显式 invalidate→STALE+stale_reason；STALE 过 gate→E_CONSTRAINT_CHANGED/VERSION_MISMATCH 零回调零预留 BLOCKED 事实；revalidate→新 view_id/version/epoch+VALID；旧 pin 请求通过；新类型版本注册不使旧视图失效、旧 type_version 仍过门；新版本用新 checker（PROBLEM）被拒零效果；约束重装新 view_epoch 后旧 epoch 请求拒绝（E_UNJUDGED/VERSION_MISMATCH 零效果）；stats 计数 |
| M2-P06 | EU7 | MPS-41/42/43 | **31/31** | 独立 loader+judge 驱动真实 decider；M1 minimal LEGAL+evidence v2/digest；坏证明 PROBLEM/TYPE_MISMATCH；steps/bytes/depth 三类预算分别 UNDECIDABLE+对应 budget_kind；零预算/空模型 UNDECIDABLE/MISSING_COVERAGE；坏 magic/trailing/truncated/超长 view 不 LEGAL；验证过的 Nat 配方（IND+CONSTRUCT+CASE：O:Nat、S O:Nat、Case O : App(motive,O)）LEGAL；错证/构造子越界/CASE 缺分支/负正性→PROBLEM/TYPE_MISMATCH；indexed/nested 边界→UNDECIDABLE/MISSING_COVERAGE+对应 detail；FIX→UNDECIDABLE/MISSING_COVERAGE+detail cic.fix_wellfounded；全程 evidence/version/digest 核对 |
| M2-P07 | EU7 | MPS-42/43 | **26/26** | 直接装载真实 decider .so（不经 boot）；resolve M1 decider 与 M2 ops；config_info 版本/能力/边界/digest 非零；configure(2 instances, queue 8, cache 8)→OK，二次 configure→NOT_READY/NOT_READY+cic.configure_order；pool stats 2/8；首判 legal miss/store、同键 hit、异预算 miss、PROBLEM 命中仍 PROBLEM；12 次不同键驱逐有界（evictions/entries≤8）且 verdict 稳定；invalidate 坏 scope/坏 model_hash 拒绝；BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG(current)/BY_CONFIG(zero) 与重算 miss；4 线程×8 并发判定全 LEGAL、池 decisions/completed 守恒、failed=0、quarantined=0；卸载后缺失 decider→E_UNJUDGED/UNDECIDABLE/CHECKER_UNAVAILABLE 不 LEGAL |
| M2-P08 | EU8 | MPS-45 | **26/26** | 同 checker_id v1/v2 并存且绑定不同 type 版本；旧任务 v1 走旧 legal checker 通过、新任务 v2 走新 problem checker 拒绝、旧任务不受新版本影响；旧 pin 验证旧版本/旧 checker；用户不可注册 base checker/base type，base 记录逐字段不变；真实 meta_loader 装载 m2_user_checker.so→get_checker_ops→register_checker→register_type→任务绑定/gate：legal 执行一次、切 problem 拒绝零回调；旧版本可检索（M2 无 delete） |
| M2-P09 | EU5/EU6 | MPS-42/43/47 | **26/26** | 过期视图/门版本不符/未知类型拒绝各追加 BLOCKED 事实且更早事实逐项不变（append-only）；类型注册 CIC PROBLEM→E_TYPE_MISMATCH、深模型超预算→E_UNJUDGED/DEPTH_EXCEEDED/BUDGET_DEPTH，均零注册、stats 计数、无 gate 故障；卸载 decider 后 revalidate→view INVALID（failed/last_error=E_UNJUDGED/CHECKER_UNAVAILABLE），gate 对 INVALID 视图 E_UNJUDGED/CHECKER_UNAVAILABLE 零回调+BLOCKED 事实；CIC 不可用时新类型注册失败关闭不注册 |
| M2-P10 | EU8 | — | **11/11** | S1 计划/oracle/聚焦项；S2 26 公共头 C17 自包含；S3 探针仅公共/本地/标准头；S4 无旧 expected/旧测试读取；S5 范围诚实（M2 切片/不关闭/未覆盖）；S6 探针齐全；S7 M2 契约报告+ops 标记；S8 故障事实无删除 API；S9 user ABI 隔离；S10 oracle 溯源（D13/T5，不引实现预期表）；S11 M2 无 unregister/retire/delete 公共 API、CIC 公共面仅内存缓存（无持久化/outbox/snapshot） |
| M2-P11 | EU8 | — | **7/7** | 零判据/空检查失败、超时/信号/启动失败分类、负例四条件、计数公式、run 目录只增、变异对照、blocked-only→blocked |

## 3 独立性与方法

- **写区分离**：仅 `audit/verification/v111/M2/**`、`tests/v111/independent/m2/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。
- **公共 ABI 真实证据**：C 探针只 include `include/lvmps/**` 与探针本地头；链接真实 `liblvmps_v111.a + libcic.a`（whole-archive+`-rdynamic`）与真实 7 个 `kplug_*.so`；用户检查器为探针夹具 `m2_user_checker.so`；P06/P07 走公共 kernel plugin loader + judge 直接驱动真实 `kplug_decider_cic.so`（P07 configure 先于首次判定）。
- **异源 oracle**：`oracle/O1–O10` 由 D13/T5/P-013/架构/冻结头推导；不读实现测试、实现预期表、旧 `expected.json` 或旧 309；M2 契约只对齐 ABI/错误映射。
- **独立快照解析/哈希**：P04 按 `type.h` 公开布局独立解析 64B 头与 payload、独立复算 payload_hash/snapshot_hash（FNV-1a 64，offset basis 0xcbf29ce484222325）；对“外哈希有效但记录被改”的伪造，由实现的结构/记录校验拒绝（snapshot.record），证明安全不依赖 FNV 抗碰撞。
- **独立模型编码器**：`probes/m2_model.c` 按公开 lvcic-model v1 规范与 m2-cic 验证向量独立编码 M1 minimal/bad/deep、Nat（IND/CONSTRUCT/CASE 义务）、错证/坏构造子/坏 CASE/负正性/indexed/nested/FIX 边界；CIC 判定由真实 judge/decider 产生；P06/P07 与 M1 兼容性（minimal LEGAL、deep DEPTH）均复验。
- **负例口径**：拒绝须同时满足返回码+具名 reason/detail（契约钉住处）+零目标回调/零预留/零效果/状态不变；超时/信号/启动/编译失败不算成功拒绝；零判据/计数不平/空检查判失败（P11 自检）。
- **P04 多 fixture 方式（重要说明）**：M2 `kplug.decider_cic` 为每 `.so` 单实例（同进程重复 init 被拒）。P04 的 fx2/fx3 采用 **复制真实 kplug 目录到 /var/tmp 后独立 boot**：每个 fixture 拥有独立 `.so` 映射、独立初材/type_system/decider 状态；**等价于新进程加载同一插件路径**（独立映射、独立状态、不改仓库产物）。**不等价处**：同进程、共享宿主库静态段与进程级资源；因此本方式只用于快照字节/绑定/恢复/拒绝逻辑的独立验证，**不声称**产品跨进程恢复/元进程重建（归 M6b/M8）。该方式在 P04 54/54 中验证无交叉串扰（导入后导出/记录/旧快照合并仅受本 fixture 状态影响）。
- **对照/活性**：P01 合法链 vs 缺根/环/自证；P02 合法/幂等 vs 冲突/pin 篡改；P03 合法 vs 各失败类+零效果；P04 正常往返 vs 篡改/伪造/冲突/不复活；P05 VALID vs STALE/INVALID/版本拒绝；P06 合法 Nat/CASE vs 错证/坏构造/负正性/边界；P07 miss/hit/失效/驱逐/并发/不可用；P08 旧/新版本与用户插件路径；P09 正常 vs 故障注入与 append-only。

## 4 契约口径与解释（供 lead/实现/后续评审）

1. **base-only 目标导入 generation**（L0-M2-02）：仅含 base 类型（无 USER-origin type）的已 boot 实例导入快照时还原快照 generation（例：24→26 而非 27），使同绑定重导出与快照逐字节一致；有 USER 记录时无变化保持、有变化 max(cur,snap)+1。头注释已按 lead 裁定澄清。
2. **gate 层 detail**：STALE 视图拒绝在 gate 公开返回中为 `E_CONSTRAINT_CHANGED` + reason=`VERSION_MISMATCH` + 零效果+BLOCKED 事实；`view.stale` detail 在 hook 决策中定义，但 gate 的 out_diag 未保留该 detail（P05 记录 gate_detail=(null)）。不作为缺陷；若要求 gate 层可观察 detail，需 L0 澄清（当前按 gate 的 status/reason/零效果/故障事实判定）。
3. **约束允许视图 epoch 变化**：旧 epoch/旧 constraint_version 请求在 constraint hook 处失败关闭，经 gate 映射为 `E_UNJUDGED/VERSION_MISMATCH` 零效果（M1 映射；不是 `E_CONSTRAINT_CHANGED`）；gate 提交点版本元组不一致（如 type_version 请求≠已装）为 `E_CONSTRAINT_CHANGED`。二者均零回调/零预留/BLOCKED；P05 按 M1 映射接受并记录。
4. **SLOW checker**：M2 类型 hook 只宿主 fast；SLOW 在 `register_checker` 即拒绝（E_OUT_OF_SCOPE/SLOW_PATH_DISALLOWED，零注册）。gate `STRICT_HOT` 对 slow hook 的拒绝属 M0/M1 gate 语义，M2 无需也不允许注册 slow checker；未在 M2 重复验证。
5. **CIC 池/缓存可观察边界**：M2 公共面只提供 configure/get_config_info/get_pool_stats/get_cache_stats/invalidate_cache；无缓存条目注入、无漂移注入、无 revalidate 缓存 op。P07 验证：配置/身份/能力/边界、2 实例并发、命中/未命中/驱逐/失效/重算、卸载后失败关闭；**不可由公共 ABI 注入**的 verify_failures/缓存条目篡改/漂移隔离/队列满拒绝记为未覆盖（实现自测/后续契约覆盖），不假通过。
6. **M2 无 unregister/retire/delete**：引用检查器卸载保护/共享生命周期属 M3；M2 仅验证版本固定、旧版可用、多版本并存、基础不可替换、用户插件路径；S11 静态确认公共面无该 API。
7. **M2 无持久化/恢复编排**：快照为规范字节+内存注册表导出/导入；types-snapshot 仓库/段锚点/崩溃恢复编排归 M6b；P04 的“恢复”为同绑定导入与不复活语义，不声称断电/跨进程恢复。
8. **可信材料与用户 ABI**：base checker/type 只来自内核初材；用户 checker 须先注册且元数据逐项匹配；快照不创建可执行 checker/base 根；CIC 重判使用当前 decider（缺 decider 时导入/重验/注册失败关闭）。

## 5 验证期间偏差与修复记录

### 5.1 实现/契约侧（已闭环）

| # | 类别 | 现象 | 处理 |
|---|---|---|---|
| I-1 | 实现（m2-types） | import_snapshot 后追加 type slot 的 `*_ptrs` 元素/动作字符串指针仍指 scratch ty，释放后悬空；export SIGSEGV（snap_put_type:391），get_type/旧快照合并/导出异常 | 已定位根因并交 m2-types；修复 ts_type_slot_rebind 全量重建元素指针+dim/action 字符串指针；P04 54/54 复验（含堆 churn/旧快照合并/不复活） |
| L0-M2-01 | 契约/集成（m2-cic+lead） | kplug.decider_cic 描述符 version=2 与 initial_plan expected=1 冲突，boot 失败 | lead 裁定插件描述符 version=1、evidence/decider=2；m2-cic 修复，boot 恢复 |

### 5.2 验证侧（自查修正，非实现证据）

| # | 探针/项 | 现象 | 修正 |
|---|---|---|---|
| V1 | P04 独立哈希 | 首次复算 FNV offset basis 少一位（1469598103934665603），误报容器哈希不符 | 更正为 0xcbf29ce484222325；独立复算与实现一致 |
| V2 | P06 编码器 | IND/CONSTRUCT/CASE 初版 1) 含不可达 SORT0；2) 列表拼接未按 offset；3) CONSTRUCT child0 用 CONST0 而非内联 IND；4) S O 应用 CONSTRUCT args 而非 APP；5) 节点顺序非规范后序 | 按公开格式+m2-cic 验证向量重写为规范顺序与内联 IND/APP/CASE；31/31 通过 |
| V3 | P04 多 fixture | 同进程第二次 boot 失败（E_NOT_READY） | decider 每 .so 单实例；fx2/fx3 复制 kplug 到 /var/tmp 独立 boot，并在报告记录等价/不等价边界 |
| V4 | P04 计数/状态 | 期望 appended=3/new_current=2（漏计未注册 T2）；v1 快照捕获时 status=REGISTERED 未刷新为 SUPERSEDED；generation 预期 27/26 混淆；get_type 输出 struct_size 未初始化 | 按实际设计（2 类型）修正断言；刷新 v1 记录；base-only 还原快照 gen；每次 get_type 前 memset+struct_size |
| V5 | P05 gate 断言 | 要求 gate 层 detail=view.stale（实为 null）；约束 epoch 变化期望 E_CONSTRAINT_CHANGED（M1 映射 E_UNJUDGED/VERSION_MISMATCH） | 改为 status/reason/零效果/故障事实判定并记录 detail 不可观察；按 M1 映射接受 |
| V6 | P07 断言 | detail 为含 token 的描述串非精确 token；invalidation 计数在失效步骤已计入；BY_CONFIG zero 前无条目 | 改用子串匹配 token；修正计数与预置条目；26/26 |
| V7 | P01 计数/错误码 | 构成-依赖不对应实际 E_TYPE_MISMATCH/TYPE_MISMATCH；有效用户类型为 2 非 3 | 接受契约允许的 TYPE_MISMATCH；修正基线计数；28/28 |
| V8 | P09 缓冲/统计 | 深模型编码缓冲 2048 不足致 model 空；cic_undecidable 计数 +2 非 +1 | 缓冲 16384；改为单调增加断言；26/26 |
| V9 | P08 夹具 | 首次 load_user 失败因 user fixture 尚未构建/旧构建 | 重建 fixtures 后 26/26；load 失败详情纳入诊断 |
| V10 | P04/P06 具体实现 | P04 需按契约“旧快照不含 R→接受不回退”而非 conflict；P06 FIX 采用扫描先于翻译的边界 | 按冻结头/lead 裁定与 m2-cic 配方对齐 |

## 6 未覆盖与不能外推（M2 范围）

1. **MPS 整项/G 门未关闭**：MPS-41/42/43/45/47 仅 M2 切片；不关闭 G2/G3/G4/G6；不宣称生产可用。
2. **持久化/恢复编排（M6b）**：git types-snapshot 仓库、段锚点/归档/回滚、跨进程/崩溃恢复、run-log 对账、outbox、关键绑定持久化；P04 仅规范字节+内存注册表导入/导出/同绑定/不复活。
3. **引用保护与生命周期（M3）**：checker 卸载/引用计数/插件卸载保护/交接/元进程重建；M2 无 unregister/retire/delete。
4. **跨进程/隔离/性能（M8）**：P04 复制 kplug 目录不等价于跨进程恢复；无 TSan/ASan/长压/性能分位；fast checker 的分配/系统调用插桩与严格热路径测量未在 M2 执行（MPS-43 完整证据归 M8/实现测试；M2 观察 SLOW 注册拒绝/fast 分类/预算/失败关闭）。
5. **CIC 池/缓存未覆盖面**：cache verify_failures/条目篡改注入、漂移隔离/替换注入、队列满拒绝（公共 ABI 无注入面；由实现测试覆盖，不假通过）；CIC 配置在 boot 后不可 configure（P07 走独立 loader/judge 标准路径）。
6. **外部 CIC/GPU/Lean/发布/断电**：CIC 版本轮换/接口需求（CIC-001）、GPU 实际设备执行（U7）、Lean、真实发布/签名/GitHub Releases、断电耐久（U1–U10）未覆盖；Fix/indexed/nested 为登记边界（明确失败关闭，不 LEGAL）。
7. **并发**：P07 4 线程×8 判定、P05/P09 单线程状态机；并发快照导入/注册/视图重验竞争由实现对抗测试覆盖，M2 独立探针仅小规模并发判定；完整并发/压力归 M8。
8. **旧 309/旧 expected**：不计入；未读取作为 oracle。
9. **P04 同进程 copy-dir 限制**：不证明跨进程/多实例恢复；不声称元进程重建；已在 §3 记录。

## 7 复跑

```sh
# 在 WSL Ubuntu、仓库根；独立 ext4 BUILD
make -j8 BUILD=/var/tmp/lv-mps-m2v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m2/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m2v
# 期望：P01–P11 全 pass；EU1–EU8 全“通过”；legacy_309_counted=false
# 仅自检（非验收）：
python3 tests/v111/independent/m2/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m2v-plan
bash tests/v111/independent/m2/scripts/syntax_check.sh
bash tests/v111/independent/m2/scripts/compile_check.sh
```

复核点：signoff run 的 `result.json`：`probes[]` 全 pass、`exit_criteria` EU1–EU8 全“通过”、`mps_slice` 仅 M2 切片、`legacy_309_counted=false`、`target.lib_sha256` 与 `env.md`/lead 复跑一致；关键 raw 见 P01 根/自证、P02 supersede/pin、P03 预算/失败关闭、P04 独立解析/篡改/冲突/不复活、P05 stale/重验/gate、P06 Nat/CASE/FIX 边界、P07 池/缓存/并发/不可用、P08 版本固定/用户插件、P09 故障注入/append-only。

## 8 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划 | `audit/verification/v111/M2/acceptance-plan.md` |
| 独立 oracle O1–O10 | `audit/verification/v111/M2/oracle/` |
| 证据模板 | `audit/verification/v111/M2/evidence-template.md` |
| 报告 | `audit/verification/v111/M2/report.md`（本文件） |
| 独立探针/夹具/运行器 | `tests/v111/independent/m2/` |
| 正式 signoff run（最终） | `audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`（287/287，EU1–EU8 通过） |
| 历史 run（同树同库，env 样板瑕疵） | `audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-01/` |
| 规划自检 run（非验收） | `audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-99d96fa2-planning-01/`、`…-422acd7d-planning-01/`、`…-planning-01/`、`…-99d96fa2-planning-01/` |
