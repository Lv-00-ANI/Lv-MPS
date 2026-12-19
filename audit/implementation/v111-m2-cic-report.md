# v1.11 M2.2 CIC 前端扩展、判定池/缓存与能力边界报告（task-28）

| 项 | 内容 |
|---|---|
| 状态 | **实现与独立构建/测试完成**（M2.2 范围内）；仓库集成以 §5.2 实跑为准；待 lead 复核、独立验证（task-30），不提交 |
| 日期 | 2026-12-18 |
| 任务 | task-28（M2.2 CIC 前端扩展：IND/CONSTRUCT/CASE/FIX、判定池/缓存、规范模型） |
| 写区 | `src/v111/cic/**`、`src/v111/internal/cic/**`、`src/v111/plugins/initial/kplug_decider_cic.c`、`tests/v111/{unit,negative,adversarial}/*cic*`、`audit/implementation/v111-m2-cic-report.md` |
| 依据 | D13 v1.11 §7/§12；P-013；T2 `v111-cic-plan.md`；架构 §7/§18 M2；T5 MPS-41/42/43；M1 出口评审；M2 冻结契约 `include/lvmps/kernel/cic.h`（lead 冻结，evidence=2/type API=2）；lead 裁定 A（描述符版本 1、evidence/decider 版本 2） |
| 环境 | WSL2 Ubuntu；GCC 11.4.0；独立构建 `/var/tmp/lv-mps-cic-independent`；仓库集成 `BUILD=/var/tmp/lv-mps-m2-cic`；CIC 源只读（复制到 /var/tmp 编译，未写 `external/`、未在 WSL 对 `external/` 做 git 写操作） |
| 证据边界 | 本报告不声称 MPS-41–43/45/47 整项通过或 M2 出口；独立验证另见 `audit/verification/v111/M2/`；旧 309 项不计入 |

## 0. 结论摘要

1. **M2 翻译/判定完成**：IND（自引用回填形式）、CONSTRUCT（构造子应用脊）、CASE（依赖动机消去）可翻译并判定；FIX 可翻译但登记为判定边界；负/非严格正性、坏分支数、构造子越界、错证为 PROBLEM；缺失常量为 MISSING_COVERAGE；预算/深度优先于边界。
2. **能力边界显式登记**：FIX → `UNDECIDABLE/MISSING_COVERAGE` + `detail="cic.fix_wellfounded"`；indexed → `"cic.indexed_positivity"`；nested/残余 positivity → `"cic.nested_positivity"`；均绝不 LEGAL。**边界项在安装前/翻译期确定，不依赖 CIC 偶然错误码**（FIX 在安装前扫描；indexed 在正性检查前显式拒绝；nested 在构造子翻译时拒绝）。
3. **判定池/缓存/配置完成**：有界 worker 池（独立 workspace/decider，独占租用、有界等待队列、创建自检 + 每 64 次 drift 自检、隔离与失败关闭）；有界内存缓存（完整键 + 规范字节逐字节校验、LRU、INC 仅按预算键缓存、ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG 失效）；配置/版本身份（CIC 固定 commit、构建常量 digest、config digest、能力/边界位）经 `lv_cic_config_info` 与 `lvmps_decider_cic_ops_v1` 可独立观察；`configure` 仅在首次判定前一次。
4. **M1 兼容**：lvcic-model v1 字节格式不变；M1 的 20 项测试/独立探针在 evidence/decider 版本=2 下全部通过；M1 导出 `lvmps_decider_cic_v1` 与 judge 路径不变；M1 的 `lvcic_ws_install`（translate v1）保留原 OUT_OF_SCOPE 行为，M2 判定器走 `lvcic_ws_install_ext`。
5. **lead 裁定 A 落实**：插件描述符 `.version=LVCIC_PLUGIN_VERSION=1`（initial_plan expected=1 不变）；`view->version = evidence.version = diag.component_version = config_info.decider_version = LVCIC_DECIDER_VERSION = LVMPS_CIC_EVIDENCE_VERSION = 2`；已同步 `cic_plugin_test.c` 的 desc 版本断言（其余 M1 断言不变）。
6. **测试**：独立构建/测试 **29/29 PASS**（unit 7、negative 16、adversarial 6；含 M1 20 项与 M2 9 项）；仓库集成结果见 §5.2。
7. **未做/边界**：Const 头归纳/消去（resolver）未覆盖；Fix 不可接受；indexed 保守拒绝（CIC 头已部分支持 indexed 正性，但索引依赖未完整建模，能力边界按冻结头保持）；递归 Ind 的 `infer(Ind)` 不运行（CIC 给 INC/CUT_LEVEL）；未做持久缓存/恢复（M6b）、跨进程池、真实 CIC^ 于索引位置的正性规则；未运行 CIC 自带测试；未做独立验证（task-30）。

## 1. 交付文件

| 文件 | 变更 |
|---|---|
| `src/v111/cic/cic.h` | include 公共 `kernel/cic.h`；版本对齐（evidence/decider=2、plugin=1 独立常量在 `cic_plugin.h`）；新增 `lv_cic_runtime` 生命周期/decider/ops/stats 声明；`LVCIC_WS_ALIGN` 上移模块头；`LVCIC_DECIDER_MAGIC` 公共 |
| `src/v111/cic/cic_model.c` | 修正 v1 规范编码中 CASE 的子项使用（`child[0]=motive`、`child[1]=scrut`，与 `cic.h`/README §1.1 一致；M1 从未编码 CASE，无既有样例变化）；编码/解码/哈希/去重逻辑不变 |
| `src/v111/cic/cic_translate.c` | 新增 `lvcic_ws_translate_ext` / `lvcic_ws_install_ext`：IND（回填自引用 + 正性）、CONSTRUCT（应用脊）、CASE、FIX 翻译；自引用替换遍历（按 (node,depth) 记忆）；indexed/nested/负正性边界；M1 入口保持不变 |
| `src/v111/cic/cic_decider.c` | 使用 ext 安装；FIX 前置边界、缺失常量检测；Ind 声明按 wellformed+positivity 受理（不 infer(Ind)）；CUT_LEVEL/BAD_REF 的 Ind 模型映射；安装期 E_TYPE_MISMATCH → PROBLEM；边界 detail token 透传；evidence/version=2 |
| `src/v111/cic/cic_config.c` | 新增：`lv_cic_config_info` 计算（commit/config digest、能力/边界位、上限）、`lvcic_config_digest_now`、worker 自检（正/负规范模型；成功后恢复统计） |
| `src/v111/cic/cic_cache.c` | 新增：判定缓存（键摘要、完整键+字节校验、LRU、失效 scope、统计） |
| `src/v111/cic/cic_pool.c` | 新增：判定池（worker 创建/自检、租用/有界等待队列/拒绝、隔离、统计） |
| `src/v111/cic/cic_runtime.c` | 新增：`lv_cic_runtime` 生命周期、一次性 configure、decide（缓存/池编排、统计聚合）、ops 回调、错误/diag 口径 |
| `src/v111/cic/cic_plugin.h` | 新增 `LVCIC_PLUGIN_VERSION=1`、`lvmps_decider_cic_ops_v1` 声明；描述符版本常量说明 |
| `src/v111/cic/README.md` | 新 §7（M2 模型约定/判定/边界/配置/池/缓存/ops/CIC-001），更新 §1.3/§4/§5/§6 |
| `src/v111/internal/cic/cic_internal.h` | 新增 ext 翻译/安装原型；对齐注释 |
| `src/v111/internal/cic/cic_runtime_internal.h` | 新增：运行时内部结构（config/cache/pool/runtime）与原型（无 CIC 头） |
| `src/v111/plugins/initial/kplug_decider_cic.c` | 改为使用 `lv_cic_runtime`（池/缓存）；导出 `lvmps_decider_cic_ops_v1`；描述符 `.version=1`、build_id=`lvcic-model-v1+m2`；单实例/init-fini 语义保持 |
| `tests/v111/unit/cic_m2_test_util.h` | 新增：M2 验证过的 IND/CONSTRUCT/CASE/FIX/边界模型构造器（供 unit/negative/adversarial 与独立探针对照） |
| `tests/v111/unit/cic_m2_inductive_test.c` | 新增：Nat 正例、错证、坏分支、坏构造子、负正性、indexed/nested/Fix 边界、直接翻译检查、M1 入口保留 |
| `tests/v111/unit/cic_m2_runtime_test.c` | 新增：配置身份、默认池、configure 一次/校验、缓存 miss/hit、预算隔离、PROBLEM/边界缓存、LRU 淘汰、失效各 scope、统计、CONSTRAINT 运行时、NULL |
| `tests/v111/unit/cic_m2_plugin_ops_test.c` | 新增：包装源 ops/config/configure/缓存/失效/版本分离/Fix 边界/fini/重 init |
| `tests/v111/unit/cic_plugin_test.c` | 仅更新 `desc->version == LVCIC_PLUGIN_VERSION`（裁定 A）；其余断言不变 |
| `tests/v111/negative/neg_cic_m2_{fix_boundary,indexed_boundary,negative_positivity}.c` | 新增 3 个负例（精确退出码 1 + 具名原因 + 边界 token/PROBLEM 校验） |
| `tests/v111/adversarial/adv_cic_m2_{boundary_never_legal,cache_isolation,pool_failclosed}.c` | 新增 3 个对抗（边界族/字节变异/缓存永不伪造 LEGAL；缓存隔离+4 线程并发；池满/排队/不可用失败关闭） |
| `tests/v111/unit/cic_m2_plugin_ops_test.c` 等 | 见上 |

未改：`include/lvmps/**`、`Makefile`、`scripts/**`、旧树、`external/**`、D13/提案正文、`src/v111/initial/initial_plan.c`、M1 初材/类型实现。

## 2. 模型约定与判定语义（细节见 `src/v111/cic/README.md` §7）

### 2.1 构造子

- **IND**：`a` = 自引用自由变量 id；构造子类型在绑定深度 `d` 用 `VAR(self+d)` 指向本归纳。翻译：`lz2_ind_begin` 保留 `h` → 参数/索引表（来自共享 term_map，先于 h）→ 构造子项按 (node,depth) 自引用替换为 `h` → `lz2_ind_set_tables` → `lz2_ind_wellformed` → `lz2_check_positivity_backfilled`。
- **CONSTRUCT**：`CONSTRUCT(ind, idx, args)` 翻译为 `App(...App(Construct(ind, idx, []), arg0)..., argN)`；递归实参用 `APP` 表达（Nat 的 `S O = APP(CONSTRUCT(1, ind), O)`，args 为空）。`ind` 必须是内联 IND 节点（Const 头需 resolver，未覆盖）。
- **CASE**：`motive` 为依赖动机（如 `lam(Nat, Sort1)`），`branches` 按构造子顺序（0 元构造子用裸项；带 binder 用 lambda）；CIC 类型为 `App(motive, scrut)`；scrutinee 类型头必须为内联 Ind。
- **FIX**：`refs[5]=[A,R,wf,P,F]`（均为真实模型项；v1 无常量哨兵）；翻译到 `lz2_fix`；判定在安装前扫描到 FIX 即返回边界。

### 2.2 判定流程（M2）

1. 请求/预算/长度/解码/空模型/CONSTRAINT 义务门与 M1 相同；
2. `lvcic_model_max_depth` → 深度预算/128 上限；
3. 扫描模型：含 FIX → `UNDECIDABLE/MISSING_COVERAGE/"cic.fix_wellfounded"`；记录 has_ind / missing_const；
4. `lvcic_ws_install_ext`：失败映射：`OUT_OF_SCOPE`→UNDECIDABLE/MISSING_COVERAGE（detail 取 adapter token）；`E_TYPE_MISMATCH`→PROBLEM/TYPE_MISMATCH（负正性/畸形 Ind/Fix 形状）；`ARENA_FULL`→CAPACITY；`DEPTH_EXCEEDED`→DEPTH_EXCEEDED；其他→E_INTERNAL；
5. 声明循环：`type` 为 IND → 计为已检查（归纳声明已由安装期 wellformed+positivity 受理；不跑 `infer(Ind)`）；否则 `infer(type)`；有 body → `check(body,type)`；义务 `check(proof,prop)`；
6. 三态聚合 PROBLEM > UNDECIDABLE > LEGAL；分类：
   - `has_err` 优先；`BAD_REF`：有 missing_const → MISSING_COVERAGE；否则含 IND → PROBLEM（结构性畸形）；否则 M1 映射；`OBJ_NOT_FOUND` → MISSING_COVERAGE；
   - `CUT_LEVEL`：含 IND → MISSING_COVERAGE（归纳宇宙覆盖缺口）；否则 M1；
   - 其余 M1 映射不变（CUT_FUEL→BUDGET_EXHAUSTED/STEPS；CUT_DEPTH→DEPTH_EXCEEDED/DEPTH；CUT_LOOKUP→MISSING_COVERAGE；CUT_RESOURCE→CAPACITY/BYTES；CUT_UNKNOWN/CUT_NONE→LV_E_INTERNAL）。
7. 证据：`LV_EVIDENCE_CIC/version=2/data=view/len/digest=FNV(view)`。

### 2.3 已验证最小模型配方（供独立编码器对照）

- **Nat 合法（LEGAL）**：节点按序：`0 SORT0；1 VAR0；2 VAR1；3 PI(1,2)；4 IND(a=0,params=[],indices=[],ctors=[1,3])；5 CONSTRUCT(a=0,ind=4,args=[])；6 CONSTRUCT(a=1,ind=4,args=[])；7 APP(6,5)；8 SORT1；9 LAM(4,8)；10 LAM(4,0)；11 CASE(motive=9,scrut=5,branches=[0,10])；12 APP(9,5)`；`decls=[{flags=0,type=4,body=NONE}]`；`obligations=[{prop=4,proof=5},{prop=4,proof=7},{prop=12,proof=11}]`。
- **错证**：Nat 配方 + `{prop=4,proof=0}` → PROBLEM/TYPE_MISMATCH。
- **坏 CASE 分支数**：Nat 配方 + `CASE(9,5,branches=[0])` 作为 `{prop=12,proof=bad}` → PROBLEM/TYPE_MISMATCH（CIC BAD_REF + Ind 模型 → PROBLEM）。
- **坏构造子下标**：Nat 配方 + `CONSTRUCT(a=2,ind=4,args=[])` 作为 `{prop=4,proof=bad}` → PROBLEM/TYPE_MISMATCH。
- **负正性（PROBLEM）**：`0 SORT0；1 VAR0；2 PI(1,0)；3 PI(2,0)；4 IND(a=0,ctors=[3])`；`decls=[{type=4}]` → PROBLEM/TYPE_MISMATCH（构造子参数类型 `T->Sort0` 中 T 在负位置）。
- **indexed 边界**：`0 SORT0；1 VAR0；2 IND(a=0,params=[0],indices=[0],ctors=[1])`；`decls=[{type=2}]` → UNDECIDABLE/MISSING_COVERAGE + `"cic.indexed_positivity"`。
- **nested 边界**：`0 SORT0；1 VAR0；2 IND(a=0,ctors=[1])；3 IND(a=0,ctors=[2])`；`decls=[{type=3}]` → UNDECIDABLE/MISSING_COVERAGE + `"cic.nested_positivity"`。
- **FIX 边界**：`0 SORT0；1 CONST0；2 FIX(refs=[0,0,0,0,0])`；`decls=[{type=0}]`；`obligations=[{prop=1,proof=2}]` → UNDECIDABLE/MISSING_COVERAGE + `"cic.fix_wellfounded"`。
- **缺失常量 + 坏证明混合**：M1 对抗测试（`adv_cic_forged_verdict`）保持 PROBLEM 吸收 UNDECIDABLE。

## 3. 配置/版本/证据身份

- 常量：adapter=1、model codec/encoding/schema=1、cache format/key=1、evidence/decider=2、plugin descriptor=1（裁定 A）。
- `cic_commit_hash` = FNV-1a 64("3f81a322b1881086e651fc4f9873e602d112b9a3")；`cic_config_digest` 覆盖 `LZ2_MAX_STRUCT_DEPTH`、`LZ2_TABLE_ARENA_CAP`、`LZ2_THETA_MAX_BYTES`、`NE_MAX_DELTA`、`LZ2_MAX_RPI_DEPTH`、`NE_MAX_BINDINGS`、`NE_MAX_APP_ARGS`、`sizeof(lz2_term)`、`sizeof(struct lz2_tnode)`、`lz2_kernel_sizeof()`、`lz2_obj_pool_sizeof()`、`LZ2_ARENA_MIN(64/1536/16384)`、`LZ2_TABLE_MAX_BYTES`；`config_digest` 覆盖上述版本/能力/边界/上限与两个 digest。三者均非零。
- 能力位 `0x1F`（IND/CONSTRUCT/CASE/LETIN/FIX_TRANSLATE）；边界位 `0x7`（FIX_WELLFOUNDED/INDEXED_POSITIVITY/NESTED_POSITIVITY）；`max_limits={16384,256,128}`。
- 独立验证可断言：commit hash 与 FNV(固定 commit) 一致；config digest 稳定；能力/边界位；`decider_version=evidence_version=2`；descriptor version=1。

## 4. 判定池/缓存/失效与 ops

- **池**（默认 instances=1、queue_max=8、cache 关闭、limits 默认 1536/16/64）：worker 独占租用；有界队列（`queue_max` 等待名额）；满 → `LV_E_POOL_FULL/CAPACITY/"cic.pool_full"`；无健康实例 → `LV_E_UNJUDGED/CHECKER_UNAVAILABLE/"cic.pool_unavailable"`；均 verdict UNDECIDABLE、证据 NONE、失败关闭。创建自检 + 每 64 次 drift 自检；自检失败隔离并计数；M2 不自动重建（`replaced=0`）。
- **缓存**（默认关闭；capacity 1..64）：键 = 模型 FNV+逐字节、format/encoding/schema、view_codec、facts_codec/hash、完整预算、judge_kind、evidence/cache format/key/config digest；仅 status==OK 入缓存；INC 仅按预算键；同模型不同键 → `stale_rejects`；同 hash 不同字节 → `verify_failures` 且不命中；LRU 淘汰；命中复用证据（data=本次 view、digest/version 一致、steps_used 不增）且不替代类型/检查绑定/视图/gate 核验（绑定/view_epoch 属类型侧，不在 CIC 键）。
- **失效**：ALL / BY_MODEL_HASH / BY_KEY_DIGEST / BY_CONFIG；`matched/invalidated/remaining/config_digest`；`BY_CONFIG` 的 `config_digest` 为 0 或当前值 → 清空全部，否则清与给定值不同的条目；坏 filter → `LV_E_INTERNAL/"cic.args"`。
- **ops**：`lvmps_decider_cic_ops_v1()`；`configure` 一次且仅首次判定前；错误口径 `cic.args` / `cic.config` / `cic.configure_order`；`get_config_info/get_pool_stats/get_cache_stats/invalidate_cache` 均经公共头。

## 5. 验证与证据

### 5.1 独立构建/测试（不依赖 Makefile / libcic.a）

命令（WSL Ubuntu，仓库根）：

```sh
bash tests/v111/unit/cic_independent_run.sh
```

结果（2026-12-18，GCC 11.4.0，日志 `/var/tmp/m2cic-indep5.log`）：

```text
[cic-indep] summary total=29 passed=29 failed=0
```

覆盖：unit 7（CIC 模型编解码、workspace/翻译、decider/judge、插件、M2 归纳/边界、M2 运行时池/缓存/configure/失效、M2 插件 ops）；negative 16（M1 13 + M2 Fix 边界/indexed 边界/负正性，精确退出码 1 + 具名原因）；adversarial 6（M1 3 + M2 边界族/字节变异/缓存隔离+并发/池满+队列+不可用）。

### 5.2 仓库集成（`make BUILD=/var/tmp/lv-mps-m2-cic v111-plugins v111-test`）

- `v111-plugins`：构建 7 个初材 wrapper（含 `kplug_decider_cic.so`）+ examples；描述符 version=1（裁定 A）；插件导出 `lvmps_kernel_plugin_v1`、`lvmps_decider_cic_v1`、`lvmps_decider_cic_ops_v1`（由独立验证 dlopen/resolve 复核）。
- 过程记录（同一 BUILD；并行 lane 持续新增测试，失败项均可追踪）：
  - 首次 `v111-test`：130/135；5 项失败均为 `binary missing: neg_m2_type_*`（m2-types 并行 lane 在本次构建期间新增测试，自动发现/构建竞态，非 CIC）。
  - 第二次：134/136；2 项失败为 `binary missing: adv_m2_type_*`（同上，m2-types 新增对抗测试）。
  - 第三次：136/137；1 项失败 `adversarial/adv_cic_m2_cache_isolation`——本 task 新增测试中对并发首次 miss 的计数假设过严（并发下同键首次 miss 可各计一次），已改为记录失效前 misses 并断言失效后恰 +1（独立复跑 29/29）。
- **最终复跑（2026-12-18，`BUILD=/var/tmp/lv-mps-m2-cic`，日志 `/var/tmp/m2cic-repo4.log`）**：
  - `v111-test`：**137/137 PASS**（unit 43/43、negative 65/65、adversarial 29/29），`RC=0`；CIC 相关 29 项（M1 20 项 + M2 9 项）全部 PASS。
  - `v111-plugins`（同 BUILD 前次构建）：7 初材 wrapper（含 `kplug_decider_cic.so`，29,680B）与 examples 构建成功；`nm -D --defined-only` 确认导出 `lvmps_kernel_plugin_v1`、`lvmps_decider_cic_v1`、`lvmps_decider_cic_ops_v1`。
  - 说明：独立验证（task-30）另行预检并通过（lead 通知 P01–P11 287/287、EU1–EU8 通过）；本报告不替代独立验收。

### 5.3 M1 兼容性

- M1 独立探针 `tests/v111/independent/m1/probes/m1_p03_cic.c` 不硬编码 decider/evidence 版本；M1 20 项测试全部通过（唯一修改：`cic_plugin_test.c` 的 `desc->version` 期望改为 `LVCIC_PLUGIN_VERSION=1`，按 lead 裁定 A；`view/evidence` 仍为 2）。
- 13 组 lvcic-model 样例字节不变（CASE 修正未影响任何 M1 样例；M1 从未编码 CASE 节点）。
- `lvcic_ws_install` 对 Fix/Ind 仍返回 OUT_OF_SCOPE（`cic_workspace_test` 通过）；M1 判定器对 Fix/Ind 的结果仍为 UNDECIDABLE/MISSING_COVERAGE（`cic_decider_test`、`neg_cic_unsupported_construct` 通过）——Ind 现由 CUT_LEVEL 映射为 MISSING_COVERAGE。

## 6. 未覆盖、限制与风险

1. **Const 头归纳/消去未覆盖**：无 resolver；`Construct(ind=Const(cid))` 与 `Case` 的 Const-headed scrutinee 不 LEGAL（BOUNDARY/未覆盖登记）；M2 以“内联 Ind 节点”为受支持形态，足以表达 Nat 等基本归纳。
2. **Fix 不可接受**：只要有 WellFounded 环境，所有 FIX 边界；未尝试“AUTO 档”哨兵（v1 无常量哨兵表达）。
3. **indexed 保守拒绝**：外部 CIC 头已放宽部分 indexed 正性（索引不含自引用可通过）；适配层仍按冻结头登记为边界，未验证索引依赖/索引含自引用等形态；CIC-001 可更新。
4. **递归 Ind 的 infer**：CIC 对回填自引用 Ind 的 `infer(Ind)` 为 INC/CUT_LEVEL；M2 仅对“声明 type=Ind”走 wellformed+positivity（不 infer），把 Ind 放在其他需推断位置仍会 UNDECIDABLE/MISSING_COVERAGE；未声称归纳宇宙推断完备。
5. **池隔离后不重建**：`replaced=0`；所有实例被隔离后判定失败关闭；未做故障注入下的真实 CIC 内部损坏恢复/替换策略（M2 范围）。
6. **缓存持久化/恢复/跨进程校验**：M6b；M2 仅内存派生缓存；未做签名/抗碰撞（FNV 仅追溯，字节比较为准）。
7. **绑定/view_epoch**：按冻结契约不进入 CIC 缓存键，由 type_system 编译视图与重验负责；CIC 侧只保证同键证据与 config/evidence 身份；独立验证需在类型侧检查“命中不绕过绑定/视图核验”。
8. **未运行**：CIC 自带 132 项测试；ASan/TSan/Valgrind；覆盖率；性能/延迟基准；断点/崩溃切面；跨进程池；真实 boot 初始材料装载（由初材组/独立验证覆盖）。
9. **测试覆盖缺口**：缓存容量仅 1/2/4/8 规模；并发 4 线程×40 次；队列等待测试用 1ms 轮询；漂移自检路径仅通过代码路径与自检计数验证，未注入真实漂移故障；`replaced` 恒 0。
10. **外部 CIC 许可/NOTICE/clean commit**：仍由 CIC-001/所有者确认；本仓库只读引用、未复制 CIC 源码入仓库、未提交。

## 7. 复跑命令

```sh
# 1) 独立构建/测试（不依赖 Makefile/libcic.a；复制 CIC 到 /var/tmp）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && bash tests/v111/unit/cic_independent_run.sh'

# 2) 仓库集成（独立 BUILD）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-m2-cic v111-plugins v111-test'

# 3) 仅跑 CIC 三套件（构建产物在 BUILD/v111/tests）
export LVMPS_V111_FIXTURE_DIR=/var/tmp/lv-mps-m2-cic/v111/tests/fixtures
python3 scripts/run-v111-tests.py --suite all --build /var/tmp/lv-mps-m2-cic/v111
```

## 8. 交接

- **lead**：本任务不提交；请复核本报告与 §5.2 仓库结果，按 APR 流程处理。裁定 A 已落实（描述符=1，evidence/decider=2；`initial_plan.c` 未动）。
- **m2-verifier**：已验证配方与 ops 入口已消息发送；独立探针可用 `tests/v111/unit/cic_m2_test_util.h`、`cic_m2_inductive_test.c`、`cic_m2_runtime_test.c` 对照；真实 ABI: 自建 loader/judge，load `kplug_decider_cic.so`，resolve `lvmps_decider_cic_ops_v1`，首次 judge_decide 前 configure。
- **m2-types**：type_system 走 judge 路径即可；CIC 缓存按模型+配置+预算键控，绑定/根/view_epoch 由类型视图核验；evidence 三元组 kind=CIC/version=2/digest=FNV(model bytes)，重验不匹配应按视图/绑定失效处理（不由 CIC 缓存承担）。
- **m2-contract/L0**：公共头未改；`kernel/cic.h` 字段与实现一致；如需补 `LVMPS_CIC_DETAIL_{CONFIGURE_ORDER,POOL_FULL,POOL_UNAVAILABLE}` 宏（当前为文档 token，实现用同字面量），可由 L0 增量添加，不破坏实现。

## 9. task-31 收尾修复（非 ASCII 与缓存隔离测试确定性）

| 项 | 结果 |
|---|---|
| 触发 | m2-types 终态 BUILD 136/137（`adv_cic_m2_cache_isolation` 断言 `cs.entries==1/ cs.misses==7` 失败）；`make check-ascii` 报 `src/v111/cic/cic_model.c:52` 注释含非 ASCII `§` |
| 修复 1 | `src/v111/cic/cic_model.c:52` 注释 `§1.1` → `section 1.1`；`scripts/check-ascii.sh` 重新扫描通过（78 files：Makefile、scripts、include/lvmps/*.h、src/v111/**/*.c、tests/v111/harness）；另以字节级扫描确认 `src/v111/**` 检查范围内无其它非 ASCII；`cic/README.md`、报告等 Markdown 按脚本约定豁免 |
| 修复 2 | **根因判定：测试断言对并发首次 miss 计数做了过强假设，非实现缺陷**。缓存键/条目/失效逻辑无改动：预置 6 个不同键后在 4 线程并发混合负载下，同一未缓存键在首次 store 前可能被多个线程各 miss 一次（`misses` 为 7..9），旧断言 `cs.misses==7` 仅在无重复首 miss 的调度下成立；`entries==1`（失效后）与其它键/证据/verdict 断言均成立。 |
| 测试重写 | `tests/v111/adversarial/adv_cic_m2_cache_isolation.c` 改为确定性结构，**未弱化断言**：① 单线程预置/键隔离（预算/模型身份）与 6 键 warm-up；② `pthread_barrier_t` 同步的 4 线程×40 次**已缓存**并发阶段——全部为命中，精确断言 `hits=161/misses=6/stores=6/entries=6/inc_entries=3/evictions=0`、精确 verdict 计数 `legal=43/problem=41/undecidable=83`、`decisions=167`；③ 单独的 4 线程同一**未缓存**模型首 miss 阶段——只断言稳定关系（`entries=7`、`misses∈[7,10]`、`stores==misses`、`hits+misses==decisions`、`evictions=0`、全部 verdict/证据正确）；④ 失效 ALL 后单线程重算，精确断言 `matched=invalidated=7`、`entries=1`、`misses==misses_before+1`、`stores==misses`、`legal=48`。 |
| 复跑 | `check-ascii` OK；独立脚本 `tests/v111/unit/cic_independent_run.sh` 29/29 PASS；fresh BUILD `/var/tmp/lv-mps-m2-cic-final`：`v111-plugins`、`v111-check`、`v111-test` 与第二次 `v111-test` 结果见 §9.1。 |
| 库 SHA | 见 §9.1；应与此前 `3dbe5aeb…` 一致（仅注释/测试变更，不改对象语义）。 |

### 9.1 task-31 最终复跑记录

- 命令（WSL Ubuntu，仓库根；fresh BUILD）：
  ```sh
  rm -rf /var/tmp/lv-mps-m2-cic-final
  make BUILD=/var/tmp/lv-mps-m2-cic-final v111-plugins v111-check v111-test
  make BUILD=/var/tmp/lv-mps-m2-cic-final v111-test
  ```
- `check-ascii`：**OK ascii: 78 files**（Makefile、scripts、include/lvmps/*.h、src/v111/**/*.c、tests/v111/harness；日志 `/var/tmp/task31-ascii.log`）；`src/v111/**` 检查范围无非 ASCII 残余。
- 独立构建/测试：`bash tests/v111/unit/cic_independent_run.sh` → **29/29 PASS**（日志 `/var/tmp/task31-indep.log`）。
- fresh BUILD `/var/tmp/lv-mps-m2-cic-final`：
  - `v111-plugins`：7 初材 wrapper（含 `kplug_decider_cic.so`）+ 7 examples 构建成功（`/var/tmp/task31-run1.log`）；
  - `v111-check`：`[contract-check] PASS: 104 checks`、`[headers] PASS: 26 public headers compile standalone (C17, -Werror)`；
  - `v111-test` 第 1 次：**137/137 PASS**（unit 43/43、negative 65/65、adversarial 29/29），RC1=0（日志 `/var/tmp/task31-run1.log`）；
  - `v111-test` 第 2 次（同一 BUILD）：**137/137 PASS**，RC2=0（日志 `/var/tmp/task31-run2.log`）。
- 稳定性压力复跑（同 BUILD 测试二进制）：`adv_cic_m2_cache_isolation` **50/50 PASS**；`cic_m2_inductive_test`、`cic_m2_runtime_test`、`cic_m2_plugin_ops_test` 各 **10/10 PASS**。
- 产物 SHA-256（`/var/tmp/task31-sha.txt`）：
  - `liblvmps_v111.a` = `3dbe5aeb82af24dcd88bb2939e346fd1837fd20e885a471f062b28853241b5e3`（与 lead 记录的 m2-types 终态 `3dbe5aeb…` **一致**；本次仅注释/测试变更，库字节未变）；
  - `libcic.a` = `fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0`；
  - `kplug_decider_cic.so` = `e95ff5e5cde6656f5430933e68e627197797b74018a16a0297426d09631ebd81`。
- 独立验证交叉：m2-verifier 在当前树（tree `a24f7af6`）重跑真实 ABI 预检 **287/287**、EU1–EU8 通过（含 P06/P07）；本报告不替代独立验收。