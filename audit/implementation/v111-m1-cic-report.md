# v1.11 M1.2 CIC 前端/适配与 decider 最小原型报告（task-18）

| 项 | 内容 |
|---|---|
| 状态 | **实现与独立构建/测试完成**（M1.2 范围内）；仓库集成 `make v111-test` 复跑结果见 §5.2；待 lead 复核/整合，不提交 |
| 日期 | 2026-12-18 |
| 任务 | task-18（M1.2 CIC 前端/适配最小原型：lvcic-model + decider） |
| 写区 | `src/v111/cic/**`、`src/v111/internal/cic/**`、`tests/v111/unit/cic_*`、`tests/v111/negative/neg_cic_*`、`tests/v111/adversarial/adv_cic_*`、`audit/implementation/v111-m1-cic-report.md` |
| 依据 | CIC-001（待审）；P-013；`v111-cic-plan.md`；`v111-architecture-plan.md` §3.4/§7/§8/§12/§15/§18；`include/lvmps/kernel/judge.h`；M0 出口评审；m1-contract 的 `include/lvmps/type.h` 对接口径（消息） |
| 环境 | WSL2 Ubuntu；GCC 11.4.0；独立构建 `/var/tmp/lv-mps-cic-independent`；CIC 源只读复制（未写 `external/`、未在 WSL 对 `external/` 做 git 操作） |

## 0. 结论摘要

1. **lvcic-model v1 完成**：规范二进制编码（magic "LVCICMOD"、版本/schema、元数据、声明、义务、规范后序去重节点表）、严格解码（拒绝非规范/重复/不可达/截断/尾随/版本不符）、FNV-1a 64 哈希（= `lvmps_fnv1a64(canonical_bytes,len)`）、校验与最大项高度。11 个 CIC 构造子均可编码/哈希/解码；名字与句柄不进入字节。规范见 `src/v111/cic/README.md` §1；样例字节与期望见 `src/v111/cic/m1-samples.txt`。
2. **适配层完成**：有界 workspace（arena/pool/theta/kernel/delta，默认 42,128 字节，全部调用方 16B 对齐内存，CIC 路径无堆分配）；每判定重置（arena 代际递增/pool 新身份）；规范后序 1:1 句柄翻译（`term_map`），`CONST(i)→cid=100+i`（避开 CIC 默认 kind 的 1..13），未声明/越界引用映射到未绑定 cid 使 CIC 报 MISSING；常量声明/环境装配/kernel 初始化；`lz2_kernel_check/infer` 有界执行与步数结算。
3. **`lvmps_decider`（kplug.decider_cic）完成**：`lv_decider` 实现（TYPE 与 CONSTRAINT 两个 provider；id/hash/version 见 §3），三态/错误映射完整（含 has_err 优先、CUT 分类、内部缺陷不折叠）、预算/深度/字节门与计价、证据（规范 view 字节 + FNV 摘要）、并发互斥、统计。**任何错误、预算耗尽、缺声明、未支持构造都不返回 LEGAL**。
4. **内核 C 插件完成**：`lvmps_kernel_plugin_v1`（`kplug.decider_cic`，依赖 `kplug.type_system`）+ `lvmps_decider_cic_v1`；init 校验 `env->judge` 并 `lvmps_judge_bind`，缺 judge/绑定失败/重复实例均失败关闭；fini 解绑并可幂等重试。
5. **测试**：实现侧 20 项（unit 4、negative 13、adversarial 3）。**独立构建/测试 20/20 PASS**（`bash tests/v111/unit/cic_independent_run.sh`，复制 CIC 到 /var/tmp 编译，CIC 20 源 C11 0 警告；适配层/测试 C17 `-Werror` 0 警告）；仓库集成最终复跑 **118/118 PASS、`TEST_RC=0`**，`v111-plugins` **`PLUGINS_RC=0`**（详见 §5.2，持久日志 `/var/tmp/lv-mps-m1-cic-final-evidence.log`）。
6. **未做/边界**：翻译 v1 不含 IND/CONSTRUCT/CASE/FIX（编码/哈希支持，判定为 UNDECIDABLE/MISSING_COVERAGE；M2 扩展）；Fix/带索引归纳受 CIC 自身限制；CIC `infer/conv` 不读 `fuel.depth`；FNV 仅追溯非抗碰撞；M2 的判定池/持久缓存/恢复未做；未做独立验证（m1-verifier task-19），**不声称 MPS-41–44 整项通过或 M2 完成**。
7. **初材包装源（lead M1 冻结补充）**：`kplug.decider_cic` 包装源在 `src/v111/plugins/initial/kplug_decider_cic.c`，由 `v111-plugins` 构建为 `$(BUILD)/v111/kplug/kplug_decider_cic.so`，不编入库；`.so` 的 dlopen/初材组装配由 build owner/初材组/独立验证覆盖（见 §5.4、§6）。

## 1. 交付文件

| 文件 | 内容 |
|---|---|
| `src/v111/cic/cic.h` | 模块接口（非公共 ABI）：lvcic-model AST/构建/编码/哈希/解码/校验/最大深度、limits/workspace、`lv_cic_decider` 配置/统计/生命周期、`lvmps_cic_decider_min_budget`、`lvcic_model_build_minimal` |
| `src/v111/cic/cic_model.c` | 规范编码/解码/哈希/校验（纯数据，无 CIC 头） |
| `src/v111/cic/cic_workspace.c` | workspace 尺寸/布局/初始化/重置/诊断 |
| `src/v111/cic/cic_translate.c` | 模型→CIC 翻译、cid/handle 翻译表、声明、env/kernel 装配、有界 check/infer |
| `src/v111/cic/cic_decider.c` | `lv_decider` 实现、请求/预算校验、三态/错误映射、证据、统计、互斥 |
| `src/v111/cic/cic_plugin.h` | 初材插件入口符号声明（`lvmps_kernel_plugin_v1`、`lvmps_decider_cic_v1`） |
| `src/v111/plugins/initial/kplug_decider_cic.c` | `kplug.decider_cic` 初材包装源（lead M1 冻结补充；导出两入口；不编入库，由 `v111-plugins` 构建为 `kplug_decider_cic.so`） |
| `src/v111/cic/README.md` | 规范/语义/映射/边界/构建说明（M1 落盘规范） |
| `src/v111/cic/m1-samples.txt` | 13 组规范模型字节样例 + 期望判定（独立编码器/测试对照） |
| `src/v111/internal/cic/cic_internal.h` | 唯一包含 CIC（`lz2_*`）头的内部头 |
| `src/v111/internal/cic/cic_model_internal.h` | 无 CIC 内部 helper 原型 |
| `tests/v111/unit/cic_test_util.h` | 测试模型构造/判官夹具/负例协议 helper |
| `tests/v111/unit/cic_*_test.c` | 4 个单测（模型、workspace/翻译、decider/judge、插件） |
| `tests/v111/negative/neg_cic_*.c` | 13 个负例（精确退出码+具名原因+零副作用声明） |
| `tests/v111/adversarial/adv_cic_*.c` | 3 个对抗（变异/伪造、预算扫描、并发） |
| `tests/v111/unit/cic_independent_run.sh` | 独立编译/测试脚本（不依赖 Makefile/libcic.a） |
| `audit/implementation/v111-m1-cic-report.md` | 本报告 |

未改：`include/lvmps/**`、`Makefile`、`scripts/**`、旧 `src/tests/examples`、`external/`、D13/提案正文。构建接入（`libcic.a`、链接顺序、`-Iexternal/.../src`）由 m0-contract 完成（task-20）。

## 2. 设计要点（细节见 `src/v111/cic/README.md`）

- **规范身份**：规范字节（含 codec/schema/元数据/声明/义务/规范后序节点表）是唯一权威；FNV-1a 64 仅追溯/缓存键。解码后重新规范编码并逐字节比较，拒绝重复节点/不可达节点/非后序/别名；因此“同版本不同正文/非规范别名”不会被静默接受。
- **语义**：声明类型 `infer(type)` 良构；有 body 时 `check(body,type)`；每条义务 `check(proof,prop)`。三态聚合 PROBLEM > UNDECIDABLE > LEGAL；空模型→UNDECIDABLE/MISSING_COVERAGE；CONSTRAINT 缺义务→UNDECIDABLE/MISSING_COVERAGE；TYPE 仅声明允许（基础类型最小模型即此类）。CIC 只判类型/证明可靠性，不判区间/额度/路径/时序命题，不执行约束，不证明行为正确。
- **翻译**：SORT/VAR/CONST/PI/LAM/APP/LETIN 支持（含依赖函数、宇宙、δ 透明展开、ζ LetIn）；IND/CONSTRUCT/CASE/FIX 编码/哈希/解码支持，翻译 v1 返回 `LV_E_OUT_OF_SCOPE` → UNDECIDABLE/MISSING_COVERAGE（不假装支持）。
- **不折叠**：先判 `has_err`；`INC+has_err` 不当作预算耗尽；`CUT_UNKNOWN`/`LZ_E_INTERNAL` 等内部缺陷返回 `LV_E_INTERNAL`（judge 强制 UNDECIDABLE 并传播），不静默降级为普通未判定。
- **预算**：steps 逐条扣减（`fuel.red=min(remaining,UINT32_MAX)`，`remaining-=spent`），耗尽即 UNDECIDABLE/BUDGET_EXHAUSTED/STEPS 并停止；模型项语法高度 `>budget.depth` 或 `>128` → UNDECIDABLE/DEPTH_EXCEEDED；`budget.bytes < workspace_bytes+view.len` → UNDECIDABLE/BUDGET_EXHAUSTED/BYTES；`steps/bytes/depth` 为 0 先于 CIC 工作拒绝；`view>16384` → E_ARENA_FULL/CAPACITY。M1 不重试/不放大预算。
- **句柄**：`term_map`/cid/pool handle 仅在 workspace 内部；公共值/证据/模型字节无 `lz2_*`；每判定重置后重建，旧句柄不跨判定；单 decider 实例 mutex 串行化。
- **证据**：`kind=CIC, version=1, data=view.ptr, len=view.len, digest=fnv1a64(view)`；空 view 为 NONE。

## 3. 接口常数与映射（供 type_system / base_types / startup）

- **Decider provider**：TYPE id=`"lvmps.decider_cic.type"`，id_hash=`0xa8eeb5296c38a33d`；CONSTRAINT id=`"lvmps.decider_cic.constraint"`，id_hash=`0x9af71c815d335a0a`；`api_version=LVMPS_DECIDER_API_VERSION(1)`，`version=LVCIC_DECIDER_VERSION(1)`；`judge_kind=LV_JUDGE_TYPE(1)` 或 `LV_JUDGE_CONSTRAINT(2)`。
- **请求**：`view_codec=1`（`LVMPS_TYPE_MODEL_VIEW_CODEC_V1`）；`facts_codec=0`（M1 无操作事实）；`facts` 必须为空；`mode` 不参与判定；推荐预算 `(steps=200000,bytes=65536,depth=128)`（默认 workspace 42,128B → 可容纳最大 16,384B 模型；`lvmps_cic_decider_min_budget()` 给出确切下限）。
- **lvcic-model ref 对应**：`format=LVMPS_CIC_MODEL_FORMAT_CANON_V1(1)`、`encoding_version=LVMPS_CIC_MODEL_ENCODING_V1(1)`、`bytes`=`lvcic_model_encode()` 输出、`content_hash`=`lvmps_fnv1a64(bytes,len)`（=`lvcic_model_hash`，非零）、`len>0`。`base_types` 可 `#include "cic/cic.h"`（`-Isrc/v111`）用 `lvcic_model_build_minimal(&m, "base.<type>", "none", "none")` + `lvcic_model_encode` + `lvcic_model_hash`；该最小模型（`P : Sort 0` 单声明）在 TYPE judge 下为 LEGAL，损坏/非规范/空模型分别→错误/UNDECIDABLE，均非 LEGAL。
- **插件**：包装源 `src/v111/plugins/initial/kplug_decider_cic.c`（不编入库；`v111-plugins` 构建为 `$(BUILD)/v111/kplug/kplug_decider_cic.so`，`-fPIC -shared` 且不链接两库；宿主以 `-Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -rdynamic` 导出 `lvmps_*/lz2_*` 供 dlopen 解析——lead M1 冻结裁定）。`lvmps_kernel_plugin_v1()` → 描述符（id `kplug.decider_cic`，hash `0x8494e549f1a772ac`，deps `kplug.type_system`，`required_mechanisms=0`）；`lvmps_decider_cic_v1()` → `const lv_decider *`（未初始化 NULL）。init：`env->judge==NULL`→`LV_E_NOT_READY`；绑定失败（如重复绑定）→ 清理并返回原错误；单实例，重复 init→`LV_E_NOT_READY`；fini 解绑+释放、幂等。
- **type_system 映射口径（冻结头）**：decider 对 PROBLEM/UNDECIDABLE 返回 `status=LV_OK + verdict`（judge.h 语义：“a non-LEGAL verdict with status LV_OK returns LV_OK”），并给出 reason/budget_kind/diag；请求/模型级错误返回 `LV_E_TYPE_MISMATCH / LV_E_ARENA_FULL / LV_E_OUT_OF_SCOPE / LV_E_INTERNAL` 且 verdict 强制 UNDECIDABLE。type_system 按 `kernel/type.h` 将 CIC 结果映射为注册错误：PROBLEM→`LV_E_TYPE_MISMATCH`、UNDECIDABLE/缺 decider→`LV_E_UNJUDGED`（保留 reason）；任何错误状态/非 LEGAL 都不注册、不放行。
- **映射摘要**（完整表见 README §2.2）：YES→LEGAL；NO→PROBLEM/TYPE_MISMATCH；CUT_FUEL→UNDECIDABLE/BUDGET_EXHAUSTED/STEPS；CUT_DEPTH→DEPTH_EXCEEDED/DEPTH；CUT_LEVEL→UNDECIDABLE；CUT_LOOKUP→MISSING_COVERAGE；CUT_RESOURCE→CAPACITY/BYTES；has_err BAD_REF/OBJ_NOT_FOUND→UNDECIDABLE/MISSING_COVERAGE；BAD_DEBRUIJN/STUCK/OBJ_*→PROBLEM/TYPE_MISMATCH；ARENA_FULL→CAPACITY/BYTES；DEPTH_EXCEEDED→DEPTH_EXCEEDED；INTERNAL 类→status=LV_E_INTERNAL/UNDECIDABLE。请求错误：view codec/facts codec 不符→E_TYPE_MISMATCH/VERSION_MISMATCH；facts 非空→E_OUT_OF_SCOPE/OUT_OF_SCOPE；空 view/损坏/非规范→E_TYPE_MISMATCH/TYPE_MISMATCH；view 超限→E_ARENA_FULL/CAPACITY。

## 4. CIC 能力边界与需所有者事项

**实现中确认/采用的 CIC 事实**（external HEAD `3f81a322b1881086e651fc4f9873e602d112b9a3`，只读）：

- 20 个生产 `.c` 在 `-std=c11 -O2 -g -Wall -Wextra -Werror -pedantic` 与 `-std=c17` 下均 0 警告；不需 `LZ2_TEST_BUILD`；生产源不需 POSIX 宏（POSIX 宏只影响 CIC 自带测试 `test_obj_locate_scale_class.c`）。
- **`-Wswitch-enum` 不能用于 CIC 源**：`src/rewrite.c:187` 的 switch 只列部分枚举，在 lv-MPS V111 flags 下 `-Werror` 失败（19/20）。必须用独立 CIC flags 编 `libcic.a`（m0-contract 已按此接入）。
- `lz2_obj_declare` 要求非 NULL 的 `out` handle（传 NULL 返回 `LZ_E_INTERNAL`）；适配层传内部 `decl_handle`。
- 未声明常量：env `get_type` 返回 MISSING → CIC 报 `INC+has_err(BAD_REF)`；映射为 UNDECIDABLE/MISSING_COVERAGE（不当作不透明公理）。
- 透明定义（transparent=1 + body）δ 展开有效；opaque 定义（body 但 transparent=0）不展开（Q:=P 透明时 `Q→P` 判 YES，opaque 判 NO）。
- `lz2_kernel_check` 在 `fuel.red=0` 时立即 `INC/CUT_FUEL` 且 spent=0；小预算（1）→ `INC/CUT_FUEL` spent=1。`infer`/`check` 报告 spent；`conv` spent 不可靠（未使用）。
- 对象层默认 kind 占 cid 1..13；适配层 cid 从 100 起。
- 模型超容量（arena/pool）在 CIC 返回 `LZ_E_ARENA_FULL`；映射为 UNDECIDABLE/CAPACITY，不截断。

**边界/需所有者（继续由 CIC-001 跟踪）**：

1. **Fix/良基递归**：无 WellFounded 环境，`wf` 哨兵路径为 INC/CUT_LOOKUP；M1 前端不做 Fix（OUT_OF_SCOPE→UNDECIDABLE）。需 CIC 提供良基环境或明确最低支持。
2. **带索引归纳**：positivity 对 indexed 返回 UNKNOWN（拒绝）；嵌套正性保守；递归声明需 Const(cid)+resolver。M1 未翻译归纳/消去（M2）。
3. **depth 预算**：`infer/conv` 不读 `fuel.depth`（只认编译期 128）；M1 以“模型语法高度预检 + CIC 128 结构上限 + CUT_DEPTH 映射”实现，不能对 <128 的运行时归约深度作逐次精确保证。需 CIC 支持可配置深度/中断/资源记账（CIC-001 §2.11/§3）。
4. **模型交换/哈希**：CIC 无 term codec/printer/内容哈希；lvcic-model 由 lv-MPS 自建。需所有者确认责任边界与版本兼容（CIC-001 §1.5）。
5. **许可/NOTICE/clean commit**：CIC Apache-2.0、无 NOTICE、版权归属待确认；需干净 commit+内容哈希+LF 分发；lv-MPS 整体许可待定。本轮未复制 CIC 源码入仓库、未改 external、未提交；发布前需所有者确认来源/NOTICE/许可。
6. **测试可移植性**：CIC 自带 132 项中 `test_obj_locate_scale_class.c` 在严格 `-std=c11` 下需 `-D_POSIX_C_SOURCE=200809L`，且计时型判据在并发负载下不稳定（T2 §3.1）——本轮未重跑 CIC 测试套件、未依赖其作为 lv-MPS 证据；建议所有者补 POSIX 宏/稳定判据/Linux CI/文档同步。
7. **诊断/终止/版本**：无结构化诊断/位置映射（适配层仅保留 `cut/err` 与静态 detail）；无版本宏/config digest；建议 CIC 提供（CIC-001 §1.2/§2.12）。

## 5. 验证与证据

### 5.1 独立编译/测试（不依赖 Makefile / libcic.a）

命令（WSL Ubuntu，仓库根）：

```sh
bash tests/v111/unit/cic_independent_run.sh
```

脚本行为：把 `external/level-cic-kernel/src` **只读复制**到 `/var/tmp/lv-mps-cic-independent/cic-src`；用 CIC 自有 C11 flags 编译 20 个生产源；用 C17 V111 flags 编译 `src/v111/cic/*.c` 与最小固定点对象（`abi/contract.c`、`fp/{arena,clock,judge}.c`）；编译并运行全部 20 个 CIC 测试；负例按 `LVMPS-NEG-RESULT` 协议精确校验退出码 1 与具名原因；空套件/超时/信号不算通过。

本次结果（2026-12-18，GCC 11.4.0）：

```text
[cic-indep] CIC sources: 20 (copied read-only from external/)
PASS unit/cic_decider_test
PASS unit/cic_model_codec_test
PASS unit/cic_plugin_test
PASS unit/cic_workspace_test
PASS negative/neg_cic_budget_bytes (exit=1 reason=BUDGET_EXHAUSTED)
PASS negative/neg_cic_budget_depth (exit=1 reason=DEPTH_EXCEEDED)
PASS negative/neg_cic_budget_steps (exit=1 reason=BUDGET_EXHAUSTED)
PASS negative/neg_cic_capacity (exit=1 reason=CAPACITY)
PASS negative/neg_cic_empty_model (exit=1 reason=MISSING_COVERAGE)
PASS negative/neg_cic_facts_rejected (exit=1 reason=OUT_OF_SCOPE)
PASS negative/neg_cic_ill_formed_decl (exit=1 reason=TYPE_MISMATCH)
PASS negative/neg_cic_missing_const (exit=1 reason=MISSING_COVERAGE)
PASS negative/neg_cic_model_malformed (exit=1 reason=TYPE_MISMATCH)
PASS negative/neg_cic_model_noncanonical (exit=1 reason=TYPE_MISMATCH)
PASS negative/neg_cic_proof_mismatch (exit=1 reason=TYPE_MISMATCH)
PASS negative/neg_cic_unsupported_construct (exit=1 reason=MISSING_COVERAGE)
PASS negative/neg_cic_wrong_codec (exit=1 reason=VERSION_MISMATCH)
PASS adversarial/adv_cic_budget_sweep
PASS adversarial/adv_cic_concurrency
PASS adversarial/adv_cic_forged_verdict
[cic-indep] summary total=20 passed=20 failed=0
```

### 5.2 仓库集成（`make v111-test`，m0-contract task-20 接入后）

m0-contract 已接入：`$(BUILD)/v111/libcic.a` 用 CIC flags 编 20 个 external 源（0 警告）；`src/v111/cic/*.c` 自动进 v111 库（C17 + CIC 头路径）；测试与 `contract_check` 链接 `$(V111_LIB) $(CIC_LIB) -ldl -lm`。

```sh
make BUILD=/var/tmp/lv-mps-m1-cic v111-plugins   # -> $(BUILD)/v111/kplug/kplug_decider_cic.so（不链接宿主库）
make BUILD=/var/tmp/lv-mps-m1-cic v111-test
```

最终复跑（2026-12-18 约 18:00，BUILD=/var/tmp/lv-mps-m1-cic，Makefile 已排除 plugins 并提供 `v111-plugins` 后）：

- `v111-plugins`：`kplug_decider_cic.so` 构建成功（`[kplug] built 1 wrapper(s): kplug_decider_cic.so`；约 29KB；定义 `lvmps_kernel_plugin_v1`/`lvmps_decider_cic_v1`，未定义符号仅 `lvmps_*/lvcic_*`；`liblvmps_v111.a` 中无插件目标/入口符号）。
- `v111-test`：**63/63 PASS**（unit 21/21、negative 30/30、adversarial 12/12；CIC 20 项全部包含），`TEST_RC=0`（该次输出见会话记录；当时日志写 /tmp，后因 WSL /tmp 复位未保留）。
- 用最终库与 `.so` 构造 host probe（`-rdynamic -Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -ldl -lm`）dlopen：`init rc=0`、`lvmps_decider_cic_v1()` init 前 NULL/后非 NULL、judge decide(minimal) `LEGAL`、`fini rc=0` 后 NULL。

**18:10 / 18:29 持久化证据日志复跑（`/var/tmp/lv-mps-m1-cic-final-evidence.log`）**：
- 18:10：`v111-plugins` 成功；`v111-test` 因并行 M1.3 lane 的类型实现编译错误阻断（`src/v111/kernel/type/base_checkers.c` + `internal/type/type_internal.h`），非 task-18 写区。
- 18:29（该 lane 修复后）：`v111-plugins` **构建全部 7 个初材 wrapper + examples 成功**（`kplug_base_checkers/base_types/constraint/decider_cic/kernel_auth/meta_loader/type_system.so`；`PLUGINS_RC=0`，`kplug_decider_cic.so` 已产出）；`v111-test` 被另一新增测试 `tests/v111/unit/m1_initial_group_test.c` 的编译告警阻断（`snprintf` 可能截断到 512B 缓冲，`-Werror=format-truncation`，Makefile:337），仍非 task-18 写区文件。
- 18:50（m1-init 修复该测试后）：`v111-plugins` 仍 `PLUGINS_RC=0`（7 wrappers + 7 examples）；`v111-test` 80 项中 79 通过，唯一失败 `unit/m1_initial_group_real_test binary missing`——该测试文件于 18:56 在本次构建期间被并行 lane 新增，make 解析时尚未存在、runner 运行时发现 → 自动发现竞态，非 CIC。
- 19:04（test 树继续新增测试）：`v111-plugins` `PLUGINS_RC=0`；`v111-test` **80/82 通过**（unit 26/28、negative 39/39、adversarial 15/15）；2 项失败均为 `binary missing`：`unit/m1_auth_service_test`、`unit/m1_initial_resolve_test`（均在本次构建期间由并行 lane 新增，未及编译）；**CIC 20 项（unit 4 / negative 13 / adversarial 3）全部 PASS**，既有测试全部 PASS。
- 20:01（m1-types 修复 `m1_type_hook_test` 后；当前持久日志 `/var/tmp/lv-mps-m1-cic-final-evidence.log`）：
  - `v111-plugins`：**`PLUGINS_RC=0`**，7 初材 wrapper（含 `kplug_decider_cic.so`，29,328B）+ 7 examples 全部构建成功；
  - `v111-test`：**110/118 通过**（unit 36/37、negative 51/57、adversarial 23/24）；**CIC 20 项（unit 4 / negative 13 / adversarial 3）全部 PASS**；
  - 8 项失败**均在新落盘的 m1-types 测试/类型系统侧**，非 CIC：`unit/m1_type_cic_binding_test`（`cic_problem_rejected_not_registered`：type_system 统计 `cic_problem 0->1` 已收到 PROBLEM，但返回/后续 `get=E_OUT_OF_SCOPE` 与测试期望不符；`cic_deep_model_unjudged_preserves_budget`：`cic_undecidable 0->1`，`err=E_UNJUDGED`、`get=E_OUT_OF_SCOPE`，len=4603 深度模型）、6 个 `neg_m1_type_*`（`base_after_seal`、`cic_problem`、`missing_decider`、`self_member`、`unrooted_checker`、`zero_budget`：期望退出 1，实际退出 2 且无输出，疑为测试 setup/断言路径）、`adv_m1_type_concurrent_hook`（`type_count=13 want 36`，并发注册可见性）。
  - 说明：类型系统统计已计到 CIC PROBLEM/UNDECIDABLE，说明 decider 的 verdict 送达；上述失败属 m1-types 类型系统/测试集成，交由其 owners 处理。
- **20:24 最终全绿复跑（m1-types 修复 8 项后；持久日志 `/var/tmp/lv-mps-m1-cic-final-evidence.log`；BUILD=/var/tmp/lv-mps-m1-cic）**：
  - `v111-plugins`：**`PLUGINS_RC=0`**，7 初材 wrapper（含 `kplug_decider_cic.so`）+ 7 examples 构建成功；
  - `v111-test`：**118/118 PASS**（unit 37/37、negative 57/57、adversarial 24/24），**`TEST_RC=0`**；
  - **CIC 20 项（unit 4 / negative 13 / adversarial 3）全部 PASS**（输出逐项见日志）；
  - m1-types 修复说明：CIC 两例改为在 get_type/stats 前捕获 diag（PROBLEM→E_TYPE_MISMATCH/TYPE_MISMATCH；140 层模型命中 CUT_DEPTH→E_UNJUDGED/DEPTH_EXCEEDED/DEPTH）；6 个 neg 同步修复；concurrent_hook 改用唯一 checker/type 名。测试树已停写。

此前运行记录（2026-12-18 17:38 前后，BUILD=/var/tmp/lv-mps-m1-cic，日志当时位于 /tmp，易失已不保留）：

```text
[v111] contract check
[v111] header self-containment check
PASS unit/cic_decider_test exit=0 (7ms)
PASS unit/cic_model_codec_test exit=0 (6ms)
PASS unit/cic_plugin_test exit=0 (17ms)
PASS unit/cic_workspace_test exit=0 (12ms)
... (M0 原 39 项 + CIC 20 项)
PASS negative/neg_cic_budget_bytes exit=1 reason=BUDGET_EXHAUSTED side_effect=0
PASS negative/neg_cic_budget_depth exit=1 reason=DEPTH_EXCEEDED side_effect=0
PASS negative/neg_cic_budget_steps exit=1 reason=BUDGET_EXHAUSTED side_effect=0
PASS negative/neg_cic_capacity exit=1 reason=CAPACITY side_effect=0
PASS negative/neg_cic_empty_model exit=1 reason=MISSING_COVERAGE side_effect=0
PASS negative/neg_cic_facts_rejected exit=1 reason=OUT_OF_SCOPE side_effect=0
PASS negative/neg_cic_ill_formed_decl exit=1 reason=TYPE_MISMATCH side_effect=0
PASS negative/neg_cic_missing_const exit=1 reason=MISSING_COVERAGE side_effect=0
PASS negative/neg_cic_model_malformed exit=1 reason=TYPE_MISMATCH side_effect=0
PASS negative/neg_cic_model_noncanonical exit=1 reason=TYPE_MISMATCH side_effect=0
PASS negative/neg_cic_proof_mismatch exit=1 reason=TYPE_MISMATCH side_effect=0
PASS negative/neg_cic_unsupported_construct exit=1 reason=MISSING_COVERAGE side_effect=0
PASS negative/neg_cic_wrong_codec exit=1 reason=VERSION_MISMATCH side_effect=0
PASS adversarial/adv_cic_budget_sweep exit=0 (9ms)
PASS adversarial/adv_cic_concurrency exit=0 (17ms)
PASS adversarial/adv_cic_forged_verdict exit=0 (5ms)
[run-v111-tests.py] summary suites=unit:21/21,negative:30/30,adversarial:12/12 total=63 passed=63 failed=0
```

- 63/63 PASS = M0 原 43 项 + CIC 新增 20 项（unit 4、negative 13、adversarial 3）；CIC 测试在 v111-test 中自动发现/编译/运行，链接顺序 `liblvmps_v111.a libcic.a` 正常。
- 该次运行于包装源移出 `src/v111/cic/` 之前（当时 `cic_plugin.c` 仍在库中）。**包装源移出后复跑**（2026-12-18 17:47→17:49，同一 BUILD，日志 `/tmp/m1-cic-v111-test-rerun.log`）：`suite summary suites=unit:21/21,negative:30/30,adversarial:12/12 total=63 passed=63 failed=0`，`RC=0`；包装源不在 `src/v111/cic/`、`cic_plugin_test` 通过 `#include` 包装源覆盖 init/fini/bind。
- **初材包装 `.so` 手工验证（lead 冻结口径，尚未等 `make v111-plugins` 落盘）**：
  ```sh
  gcc <V111 flags> -fPIC -shared src/v111/plugins/initial/kplug_decider_cic.c -o /var/tmp/.../kplug_decider_cic.so
  # nm -D: T lvmps_kernel_plugin_v1, T lvmps_decider_cic_v1; U lvmps_*/lvcic_* only (no lz2_*)
  # host: -rdynamic -Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -ldl -lm -pthread
  # 运行 host probe dlopen(so): init rc=0; lvmps_decider_cic_v1() pre-init NULL / post-init set;
  #   judge decide(minimal model) rc=0 verdict=LEGAL; fini rc=0, post-fini NULL.
  ```
  证据脚本/探针在 `/var/tmp/lv-mps-cic-m1/host.sh`、`host_probe.c`（临时目录，未入库）。`make v111-plugins` 目标与 `.so` 进入初材组装配由 build owner/初材组/独立验证覆盖（§5.4）。

### 5.3 测试覆盖

| 套件 | 用例 | 覆盖 |
|---|---|---|
| unit | `cic_model_codec_test` | 最小模型/编码/哈希/解码往返；不同构图等价字节（去重/不可达/重排）；元数据/级别/证明/义务顺序哈希敏感性；构建器与校验拒绝（空 meta、标志、越界、环、未用字段）；编码容量无部分写；截断/尾随/magic/版本/重复节点拒绝；最大深度；解码=原模型 |
| unit | `cic_workspace_test` | limits 校验与尺寸；初始化前条件/对齐/过小；reset 代际与 arena gen；翻译表/cid=100+/arena 局部句柄有效/Const cid 解析；声明后 pool 解析与类型一致；reset 后重建；双 workspace 独立与字节/哈希无 workspace 依赖；Fix/Ind→OUT_OF_SCOPE；arena 容量→E_ARENA_FULL；pool 容量→E_ARENA_FULL |
| unit | `cic_decider_test` | judge 绑定后 LEGAL/PROBLEM/UNDECIDABLE 全路径：id/约束同模型、最小模型、空模型、多项式恒等、LetIn、透明/opaque δ、错证、非法声明、缺声明、Fix/Ind；steps/depth/bytes 边界与最小预算；codec/facts/截断/非规范/空 view/错 kind；无 decider→E_UNJUDGED；证据/统计一致 |
| unit | `cic_plugin_test` | 描述符/id/hash/abi/deps；judge 缺失→E_NOT_READY 且不发布；正常 init 绑定+经 judge 判定 LEGAL；重复 init 拒绝；fini 解绑+幂等+可重 init；judge 已有绑定→绑定失败清理；第二 judge 正常 |
| negative | 13 项 | 损坏/非规范/版本/facts/空模型/缺声明/Fix+Ind/证明不符/非法声明/steps/depth/bytes/容量：精确退出码 1 + 具名原因 + 断言无 LEGAL 且证据描述所判字节 |
| adversarial | `adv_cic_forged_verdict` | 证明节点逐字节两模式变异（全不 LEGAL）、义务引用变异、全前缀截断（含空）、伪造请求字段（reserved/mode/NULL/超长/depth/steps/direct NULL）、PROBLEM 吸收 UNDECIDABLE（两种义务顺序）、透明/opaque 交替无跨判定泄漏、证据与所判字节一致；控制：未改模型 LEGAL |
| adversarial | `adv_cic_budget_sweep` | steps 0..40（id）与 0..30（deep8）逐次：消耗≤请求、0 步不 LEGAL、低步 UNDECIDABLE/BUDGET_EXHAUSTED；depth 0..10 对深度 8 模型：<8 DEPTH_EXCEEDED、≥8 LEGAL；bytes 边界（min-1 拒绝、min 通过）；统计一致 |
| adversarial | `adv_cic_concurrency` | 4 线程×100 次经同一 judge/decider 混合 LEGAL(id/LetIn) 与 PROBLEM 模型：逐结果/证据校验、无错误、decisions=400、legal/problem=200/200、resets=401、obligations_checked=400、declarations_checked=500 |

### 5.4 未覆盖/未执行

- 未运行 CIC 自带 132 项测试（T2 已记录基线；本轮只编译其生产源）；未将 CIC 测试通过作为 lv-MPS 证据。
- 未做独立验证（m1-verifier task-19 另做）；本报告不是 MPS-41–44 或 M1 出口的通过证据。
- 未做覆盖率/ASan/TSan/Valgrind；并发测试为功能级（4 线程×100 次），未做压力/性能/故障注入。
- 未做持久缓存/恢复/判定池/多实例池；未做 CIC 归纳/消去/递归/Fix 判定；未做 operation facts 语义。
- 未通过仓库 `make v111-plugins` 构建/装载初材组（该目标由 build owner 承接；本轮仅手工按冻结口径构建 `.so` 并用 host probe dlopen 验证，见 §5.2）；未覆盖 `lvmps_boot_load_initial_group` 七件初材顺序/回滚（初材组/独立验证）。
- 未在 Windows 验收；未改 external/D13/旧树/公共头/Makefile。

## 6. 未完成、限制与风险

1. **M2 范围未做**（按计划留给 M2）：IND/CONSTRUCT/CASE/FIX 翻译与判定；用户类型/检查链的 CIC 判定集成；判定实例池（多 workspace 并发/轮换/自检/漂移）；规范模型/判定结果的持久缓存与恢复重验；与类型版本/检查器版本的完整绑定；CIC commit/config digest 进入映像与缓存键（已记录为需求）。
2. **depth 预算限制**：见 §4.3；M1 不声称运行时归约深度逐次精确受限。若独立验证以“depth=N 时 CIC 内部递归绝不超过 N”为判据，需要 CIC 侧支持；当前以规划深度/128 上限/CUT_DEPTH 映射为准。
3. **FNV-1a 64**：content_hash 为 FNV（沿用 D13 64 位 interface_hash 与 m1-contract 的 `lvmps_fnv1a64(bytes,len)` 口径）；非抗碰撞。缓解：规范字节逐字节比较、解码后重编码比对、证据携带整段规范字节；缓存键/类型版本仍建议在 M2 评估 SHA-256 或双哈希（需所有者/契约变更）。
4. **插件单例/静态 workspace**：M1 包装源 `src/v111/plugins/initial/kplug_decider_cic.c` 用 48KiB 静态对齐缓冲与单实例状态（内核材料单例；重复 init 失败）。这偏离“无文件作用域可变全局状态”的长期规则，已在 README/本报告登记；M2 应移入装配管理的插件实例状态/判定池。构建形态按 lead 冻结裁定执行：初材 `.so` 不链接两库、宿主 `-rdynamic` + whole-archive 导出 `lvmps_*/lz2_*`；包装源引用的 `lvmps_*` 在 dlopen 时由宿主解析（手工 probe 已证，见 §5.2）。
5. **CONSTRAINT 判定**：M1 与 TYPE 共用同一模型/证明检查引擎（要求 ≥1 条义务）；未实现“约束命题语言/区间/额度”语义（按 CIC-001，本就不由 CIC 自动判定）。
6. **证据 data 指针**：证据指向调用方 `view` 缓冲（按 common.h “borrowed for the call”）；调用方若在 judge 返回后仍持有 evidence.data，应保证 view 缓冲存活或仅用 digest/len。证据无 CIC 句柄/内部指针。
7. **插件动态符号/许可/clean commit**：见 §4.5、§4.6；CIC-001 待所有者裁定，未关闭前 M2 完整 CIC 判定与发布不得宣称。
8. **测试互操作**：m0-contract 的测试链接顺序/头路径按消息落实；本报告集成结果以实际 `make` 日志为准（§5.2）。

## 7. 复跑命令

```sh
# 1) 独立构建/测试（推荐；不依赖 Makefile/libcic.a；复制 CIC 到 /var/tmp）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && bash tests/v111/unit/cic_independent_run.sh'

# 2) 仓库集成（L0/m0-contract 的 libcic.a 已接入；使用独立 BUILD）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-m1-cic v111-test' | tee /tmp/m1-cic-v111-test.log

# 2b) 初材插件构建（build owner 落盘 v111-plugins 后）
#     make BUILD=/var/tmp/lv-mps-m1-cic v111-plugins  # -> $(BUILD)/v111/kplug/kplug_decider_cic.so

# 3) 只跑 CIC 三套件（构建产物在 BUILD/v111/tests）
export LVMPS_V111_FIXTURE_DIR=/var/tmp/lv-mps-m1-cic/v111/tests/fixtures
export LVMPS_V111_BUILD_DIR=/var/tmp/lv-mps-m1-cic/v111
python3 scripts/run-v111-tests.py --suite all --build /var/tmp/lv-mps-m1-cic/v111
```

## 8. 交接/后续

- **m1-contract / type_system**：按 §3 的 view_codec/facts_codec/预算/期望 verdict 调用；`content_hash` 必须与 bytes 一致；模型缺失/损坏/版本不符→不注册/阻断，不默认通过。
- **base_types**：用 `cic/cic.h` 的 `lvcic_model_build_minimal` + `lvcic_model_encode` + `lvcic_model_hash` 生成最小模型与 content_hash（或按 README 规范独立实现；`m1-samples.txt` 的 minimal_legal 为 107 字节样例）；每个基础类型可共用最小模型但须登记各自 model scope/abstractions/residuals。
- **startup/m0-contract**：决定 `kplug.decider_cic` 的构建形态（静态链入或 `.so`+导出符号）；加载顺序 type_system 之后、base_checkers 之前；init 失败即启动失败关闭；`lvmps_decider_cic_v1()` 供 `lv_initial_services.type_decider`/独立观察。
- **m1-verifier**：规范与样例路径 `src/v111/cic/README.md`、`src/v111/cic/m1-samples.txt`（已发消息）。
- **lead**：本任务不提交；如需 APR/合并由 lead 处理；CIC-001 中本轮新增证据（构建 flags、-Wswitch-enum 冲突、obj_declare out 要求、Fix/indexed/depth/许可）已在 §4 汇总。
