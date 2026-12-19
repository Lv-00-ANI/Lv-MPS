# lv-MPS M2.1 契约与公共头报告（M2 公共 ABI 增量，供 lead 审核冻结）

| 项 | 内容 |
|---|---|
| 任务 | task-27：M2.1 M2 契约与公共头（类型快照/恢复/视图/重验/CIC 池） |
| 执行者 | m2-contract（L0 委托） |
| 日期 | 2026-12-18 |
| 状态 | **待 lead 审核冻结**；公共头/契约未由本代理冻结；未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§5.1/§5.4/§6.3/§7/§10.2/§10.5/§11/§12/§17–§19、附录 B/C）；P-013（D2/D3/D7/D9）；架构报告 §7/§11/§18（M2）；T5 MPS-41/42/43/45/47；M1 冻结头/评审/出口评审；CIC-001；五份审计/规划 |
| 写区 | `include/lvmps/**`、`tests/v111/harness/**`、`tests/v111/README.md`、本报告 |
| 未改动 | 旧 `src/`/`tests/`/`examples/`；`external/`；D13 正文/提案正文；`Makefile`/`scripts/**`；`src/v111/**` M1 实现；`tests/v111/independent/**`；未执行 git commit/push/reset/checkout |
| 实现边界 | 本任务只定稿 M2 公共 ABI 增量与契约检查，**不写实现/桩**；M2 服务由 m2-types/m2-cic 落地、m2-verifier 独立验证；旧 309 项与 M1 证据不计入 M2 |

## 0 结论摘要

1. **公共头 26 个**（M1 25 + M2 新增 `kernel/cic.h`）。M1 的 25 个头全部保留；M2 为**追加式增量**：`type.h` 增 M2 常量/上界/诊断 token、ownership 扩展、规范类型快照、TypePin、编译检查视图；`kernel/type.h` 增 9 个 M2 操作（`LVMPS_TYPE_SYSTEM_API_VERSION=2`）；`kernel/cic.h` 新内核层头（CIC 判定池/缓存/配置版本/边界能力观察面）；`kernel/meta.h`/`kernel/constraint.h` 仅注释澄清；`kernel/judge.h`、`plugin/*`、`common.h`、`abi.h`、`gate.h` 等**未改**。
2. **错误码/原因闭集不扩**：M2 新操作的细分拒绝用“`status` + `lv_reason` + 稳定 `diag.detail` token”三元组表达（`LVMPS_DETAIL_*` / `LVMPS_CIC_DETAIL_*`），不新增 `lv_err`/`lv_reason` 值；M1 操作映射与 detail 口径不变。
3. **类型快照**：规范字节容器（64B 头 + 确定性 payload；小端/无填充/无指针/无句柄；checker 按 (id,version)、type 按 (type_id,version) 升序；FNV-1a 64 可用公共 `lvmps_fnv1a64` 独立复算）；导出确定性、不写状态、`lv_bytes_out` 语义；导入全量校验+原子应用，**不创建 checker/base 根**、**只增合并**、**禁止回退/重新激活/改版本/复活短生命周期对象**、CIC 重判、闭包自包含、`VERIFY_ONLY` 干跑；空表导入还原 generation（同绑定→同字节）。
4. **编译检查视图/重验/view_epoch**：视图是派生缓存（可重建、不可自证），注册 type 自动编译；`compile/get/invalidate/revalidate/stats`；类型新版本**不使旧版本视图失效**（MPS-42 旧实例固定）；显式失效/CIC 证据变化/绑定丢失→门 hook 以 `LV_E_CONSTRAINT_CHANGED` 拒绝（零回调/零预留/BLOCKED 事实）；重验成功产生新视图/epoch。类型侧 `view_epoch`（视图集 epoch）与门 Cell `lv_gate_versions.view_epoch`（任务绑定 epoch）**双域、不数值比较**；门版本元组仍由 gate commit 与 M1 constraint hook 复核。
5. **TypePin/current/supersede**：`lv_type_pin` 精确 `(type_id,type_version,content_hash)`，不取 latest；`get_current_type`；supersede 仅标记旧 current 为 SUPERSEDED，不删/不改/不失效旧版本、旧 pin、旧视图；M2 不提供 checker/type unregister/retire/delete（引用保护卸载归 M3/MPS-45；tombstone/复活归 M3/M6b，显式登记未覆盖）。
6. **所有权与基础目录**：`lv_type_ownership` 追加可选 M2 扩展（逐维 holder/derivation + flags、动作→维度规则、效果归属）；全零=精确 M1 档与 M1 content_hash；存在即须完整（dim_decls 按位覆盖全部声明维一次 + effect_attribution 非空；action_rules 可空）；11 项基础类型 ID/名称/必需集不变，base_types 为全部 11 项填完整扩展；扩展变化→新 content_hash→须新版本。
7. **CIC 公共面**：`lvmps_decider_cic_v1` 与 `kernel/judge.h` 不变；M2 由 kplug.decider_cic 可选导出 `lvmps_decider_cic_ops_v1`（`get_config_info/configure/get_pool_stats/get_cache_stats/invalidate_cache`）；`LVMPS_CIC_EVIDENCE_VERSION=2`（`LV_EVIDENCE_CIC` 的 `evidence.version`；M1 为 1）；池默认单实例/队列 8、缓存默认关闭（M1 兼容），`configure` 仅首次判定前一次；缓存键=model/facts/codec/预算/judge kind/config·evidence digest（**不含绑定/view_epoch**，由类型视图层负责），失效 scope 仅 `ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG`；不新增 keyed decide、不改 `judge.h`；边界能力（FIX 判定边界、indexed/nested positivity）显式登记、绝不 LEGAL。
8. **契约检查**：`contract_check.c` 增 M2 编译期断言与符号/诊断 token/布局检查；`check-headers.sh` 必需头集含 `kernel/cic.h`（26 头）并保持 user/kernel 隔离；`tests/v111/harness/README.md`、`tests/v111/README.md` 更新。WSL 实跑：`make check-ascii` OK（72 files）；`make BUILD=/var/tmp/lv-mps-m2c-check v111-check` RC=0（contract-check **104 checks**；26 headers PASS）。**未**跑 M2 实现/独立验证；v111-harness 未在本任务复跑（见 §7）。
9. **登记 L0-04–L0-07**（`type.h`、`kernel/type.h`、`kernel/cic.h`、harness/文档）；全部在 `include/lvmps/README.md` 契约变更登记与本文 §3。
10. 通知：m2-types（已按本头开工，5 点澄清已答复）、m2-cic（池/缓存/版本/键方案已答复）、m2-verifier（可观察面/反例口径已答复）；**待 lead 冻结**后正式通知三 lane 并重跑基线。

## 1 交付物与头清单（26 头）

| 文件 | M2 变更 | 说明 |
|---|---|---|
| `type.h` | 追加：M2 caps、诊断 token、ownership 扩展、快照容器/信息/导入选项/结果、TypePin、编译检查视图（spec/info/filter/result/stats）；注释更新 | M1 字段与语义不变；纯共享声明数据，无 kernel 依赖 |
| `kernel/type.h` | `API_VERSION` 1→2；`lv_type_system_ops` 末尾追加 9 操作；M2 语义/错误映射/快照/视图/hook/user 路径注释 | M1 9 操作签名/语义不变；不新增头文件依赖 |
| `kernel/cic.h` | **新增** | 内核层；CIC 配置/版本、判定池、缓存、失效、能力/边界；不暴露 lz2_* |
| `kernel/meta.h` | 仅注释：M2 用户类型/检查插件路径与 checker ops 生命周期 | ABI 不变（M1 测试断言 `sizeof(lv_meta_loader_ops)` 保持） |
| `kernel/constraint.h` | 仅注释：M2 允许视图不变；`view_epoch` 与类型视图双域说明 | ABI/语义不变 |
| `kernel/judge.h`、`kernel/gate.h`、`kernel/plugin.h`、`kernel/boot.h`、`kernel/image.h`、`kernel/initial.h`、`kernel/auth.h`、`kernel/cell.h`、`kernel/fault.h`、`kernel/fixed_point.h`、`kernel/channel.h`、`kernel/git.h`、`kernel/mechanism.h` | 未改 | M1/M0 冻结面 |
| `common.h`、`abi.h`、`bridge.h`、`control.h`、`plugin/{plugin,checker,auth,disposal}.h` | 未改 | 闭集/三态/用户 ABI 不变 |
| `README.md` | 更新：26 头、分层表、M2 契约摘要、L0-04–07 | 供 lane/验证引用 |
| `tests/v111/harness/contract_check.c` | 增 `kernel/cic.h` include；M2 静态断言；M2 字符串/token/布局运行期检查 | 104 checks |
| `tests/v111/harness/check-headers.sh` | 必需头集加 `kernel/cic.h`；注释 26 头 | 26 headers PASS |
| `tests/v111/harness/README.md`、`tests/v111/README.md` | M2 口径、测试约定、未覆盖登记 | 文档 |
| 本报告 | 新 | 冻结/后续证据 |

**M1 兼容性**：25 个 M1 头未删除；M1 结构前缀/字段/枚举值/错误映射不变；`lv_type_ownership` 末尾追加字段导致 `lv_type_registration/record` 尺寸增大，但 M1 调用方以 `sizeof`/指定字段初始化并重编后兼容；M1 档（扩展全零）**content_hash 与 M1 算法完全一致**；M1 `kernel/type.h` 操作签名未变；`LVMPS_TYPE_SYSTEM_API_VERSION=2` 与 `LVMPS_CIC_EVIDENCE_VERSION=2` 是 M2 显式契约变更（L0-05/L0-06），M1 服务实现（m2-types/m2-cic）须同步；M1 测试/探针中硬编码 `LVMPS_TYPE_SYSTEM_API_VERSION==1` 或 evidence.version==1 的断言需按 L0 变更同步（实查 M1 测试：无 type_system api_version 断言；`cic_decider_test` 断言内部 `LVCIC_DECIDER_VERSION`，由 m2-cic 同步；`contract_check` 已更新）。

## 2 关键契约决策

### 2.1 类型快照格式与哈希（`type.h` + `kernel/type.h`）

- 容器 64B 头：magic `"LVMPS-TS"`、format=1、schema=1、type_contract=1、flags=0、generation、checker_count、type_count、payload_len、`payload_hash=FNV(payload)`、`snapshot_hash=FNV(header[0..55]||payload)`；offset/字段顺序见 `type.h` 注释。
- payload：`checker_section || type_section`；checker 按 (checker_id bytes, checker_version) 升序、type 按 (type_id, type_version) 升序；所有整数小端、无填充；`str=u32 len+bytes`、`str_list=u32 count+str[]`；所有计数/字符串受 M2 caps（`LVMPS_TYPE_*_MAX`）约束；payload 必须恰好在 payload_len 结束；每 type_id 恰一个 status=REGISTERED（current）；导出含全部 checker/type（含 SUPERSEDED），快照自包含（被引用 checker、依赖、成员、base 根都在快照内）。
- 哈希：FNV-1a 64（与 M1 一致；非密码学）；结构/根/CIC 重判才是权威；导出确定性、同状态同字节；重建字节不等时由调用方比较并报告首个差异偏移（M2 不静默择一）；持久化/存储/恢复编排归 M6b。
- 导出 `export_snapshot`：不改状态；`lv_bytes_out`（容量不足零写入、`out->len=required`、`E_ARENA_FULL/CAPACITY`、detail `snapshot.size`；`buf=NULL,cap=0` 查大小）；`info` 可 NULL。
- 导入 `import_snapshot` 规则（完整表见 `kernel/type.h`）：
  - 校验顺序：args → magic/format/schema/contract → payload_len/边界/规范顺序/重复/保留字段 → payload_hash/snapshot_hash → record（type content_hash 规范化重算；checker binding 与 checker 记录逐项一致；model hash=FNV(bytes)；budget 非零；scope/composition/ownership 完整；M2 扩展完整性）→ 闭包（快照自包含）→ base 根核验 → 根/自证/环（含合并后 registry）→ CIC 重判（新增 type 逐条经当前 judge；非 LEGAL 拒绝）→ merge 计划 → 原子应用。
  - **checker 不来自快照**：每个快照 checker 必须在已注册 registry 中逐项一致（base 由初始材料重装；用户 checker 由其插件路径先 `register_checker`）；缺失→`E_TYPE_MISMATCH/MISSING_COVERAGE (snapshot.checker)`，不一致→`E_TYPE_MISMATCH/TYPE_MISMATCH (snapshot.checker)`。结果字段 `verified_checkers`，不追加 checker 记录。
  - **base 根**：缺失（未 bootstrap/未安装）→`E_NOT_READY/NOT_READY (snapshot.base)`；不一致/伪造/未知 base→`E_OUT_OF_SCOPE/OUT_OF_SCOPE (snapshot.base)`；快照省略被引用 base/checker/依赖/成员→`E_TYPE_MISMATCH/MISSING_COVERAGE (snapshot.closure)`。
  - **merge/current**：既有 (id,version) 同内容幂等、异内容 `E_TYPE_MISMATCH/VERSION_MISMATCH (snapshot.conflict)`；记录不删不改；current：R 缺→S current；S==R→不变；仅当快照含 R 标 SUPERSEDED 且 S 不在 registry 时前移（R→SUPERSEDED，S 追加为 current）；快照不含 R：接受且不回退，S 等追加为 SUPERSEDED（`new_current_types=0`）；若快照声称前移但 S 已是 registry 非 current（分叉/重新激活）→ `snapshot.conflict`；旧快照永不回退 current；`VERIFY_ONLY` 出计划、零变更。
  - **generation**：空表导入还原 snapshot.generation（同绑定→重导出同字节）；非空合并不变则保持，有变化 `max(cur,snap)+1`。
  - **不可复活**：快照只含 type/checker 定义，不含 function 指针/pin/Cell/任务/租约/授权/故障/缓存/视图；导入不创建/复活任何短生命周期对象或任务授权；不设置 gate 绑定；不删除记录；不改 type_version。
  - **原子性**：所有校验与计划完成前不写状态；失败后 registry/generation/视图不变；容量不足 `E_POOL_FULL/CAPACITY (snapshot.capacity)`。
  - **视图**：成功应用后为新增 type 版本编译有效视图（使用本次重判 CIC 证据）；既有记录视图不被 import 清除；`VERIFY_ONLY` 不编译视图。
  - **错误码**：全部映射到既有闭集，见 §2.6 表。

### 2.2 编译检查视图、重验、缓存与 view_epoch

- 视图 `lv_check_view_info`：格式/表示版本、state、view_id/view_version/view_epoch、type id/version/content_hash、checker id/hash/version/path_class/content_hash/budget、model hash/format/encoding、closure_hash/closure_count（绑定 checker + 传递依赖按 (id,version) 排序的 FNV）、root depth/id/version/checker、CIC 证据三元组（kind/version/digest）、stale_reason、content_hash（不含 id/version/epoch/state）、created/validated generation。
- 注册 type 成功即编译有效视图；`compile_check_view` 在最新视图 VALID 且内容哈希匹配时幂等返回（hit），否则新建（id/version/epoch 单调递增，旧 VALID→STALE，重判 CIC 并绑定新证据）；`invalidate_check_views(filter, reason, result)` 显式置 STALE（reason 须已知非 NONE；无效→`E_INTERNAL (view.args)`）；`revalidate_check_views(filter, result)` 对每个所选 (type,version) 最新视图重验：不变→still_valid；显式失效/证据变化且新判定 LEGAL→新视图（recompiled，旧→STALE）；绑定缺失或新判定非 LEGAL→INVALID（failed/invalidated，保留映射错误/预算），继续处理其余，返回 `LV_OK`（逐视图失败在 result）；旧（非最新）视图不复活。
- **新类型版本不使旧版本视图失效**：旧版本仍 VALID、可过门（旧实例固定旧版本；MPS-42）。仅显式 invalidate、CIC 证据三元组变化（重验）、绑定丢失/重验失败、或请求版本元组与已安装/有效绑定不符时拒绝。
- **view_epoch 双域**：类型侧 `view_epoch`=视图集 epoch（编译/失效时递增）；门 `lv_gate_versions.view_epoch`=Cell 任务绑定 epoch（M1 constraint install 赋值）。二者不数值比较；门 hook 把 request.view_epoch 原样写入 checker query（M1 语义）并绑定进视图证据；门 commit 与 constraint hook 继续精确复核 Cell 版本元组；视图 stale/失效 → 类型 hook 返回非 OK status，经 gate 传播为 `E_CONSTRAINT_CHANGED`（或 INVALID 的具体绑定失败码），零回调/零预留/BLOCKED 事实。
- **hook 映射**：未知 tag/version→M1 `E_UNJUDGED/MISSING_COVERAGE`；缺 checker→M1 `E_UNJUDGED/CHECKER_UNAVAILABLE`；STALE/缺失视图→`E_CONSTRAINT_CHANGED`（reason=stale_reason 默认 VERSION_MISMATCH；detail `view.stale`）；INVALID→存储的精确失败码/reason（detail `view.invalid`）；VALID→M1 检查器调用（facts 空、budget、view_epoch 透传、证据透传）；不执行约束/处置、不写效果、不修改状态。
- **缓存**：视图即派生缓存；`check_view_stats` 暴露 count/valid/stale/invalid/view_epoch/compiles/compile_hits/invalidations/revalidations/revalidate_ok/recompiled/revalidate_failed/state_rejects；视图可重建，缓存命中不替代绑定校验；CIC 缓存另见 §2.3。
- **CIC 证据三元组**：视图绑定 judge LEGAL 判定的 `evidence.{kind,version,digest}`；要求 `kind=LV_EVIDENCE_CIC`、`version=LVMPS_CIC_EVIDENCE_VERSION(2)`、`digest=FNV(model bytes)`；若 kind==NONE 可合成（kind=CIC, version=2, digest=FNV(model)）；重验比较三元组，version 变化→重编视图（旧→STALE）。m2-cic 须把证据版本置 2 并同步内部常量/测试。

### 2.3 CIC 判定池/缓存公共面（`kernel/cic.h`）

- **不变项**：`lvmps_decider_cic_v1`（`const lv_decider *`）、`kernel/judge.h`、`lv_decider`、M1 判定语义/三态/预算/证据（除 evidence.version 升 2）。**不新增 keyed decide**；type system 仍只经 judge.decide；CIC 缓存只按模型/配置/预算键控，绑定/view_epoch 由类型系统视图/重验层负责（避免旁路绑定核验）。
- **可选 ops**：`lvmps_decider_cic_ops_v1` → `const lv_cic_decider_ops *`（`get_config_info/configure/get_pool_stats/get_cache_stats/invalidate_cache`）；与 decider 同实例；M1 插件可不导出（M2 观察面不可用，不作为 M1 调用错误）。
- **配置/版本**：`lv_cic_config_info`（adapter/decider/codec/schema/cache format/key/evidence 版本；capabilities/boundaries；max_*；`cic_commit_hash`、`cic_config_digest`、`config_digest`）；所有 digest 非零、同构建稳定、覆盖输入变则变。
- **能力边界**：IND/CONSTRUCT/CASE/LETIN 支持；FIX 可翻译但判定边界（无 WellFounded 环境）；indexed/nested positivity 边界；边界项绝不 LEGAL（不支持→OUT_OF_SCOPE/MISSING_COVERAGE；可翻译不可判→UNDECIDABLE/MISSING_COVERAGE 或预算原因），detail token `cic.fix_wellfounded`/`cic.indexed_positivity`/`cic.nested_positivity`。
- **池**：`configure` 仅首次判定前一次（后置→`E_NOT_READY/NOT_READY (cic.configure_order)`）；默认 instances=1、queue_max=8、cache 关闭、limits 默认 1536/16/64；`lv_cic_runtime_config` 嵌套 pool/cache；越界→`E_TYPE_MISMATCH/MISSING_COVERAGE (cic.config)`；args/struct_size→`E_INTERNAL (cic.args)`；api_version 不符→`E_TYPE_MISMATCH/ABI_INCOMPATIBLE`；每实例独立工作区/翻译表；自检/隔离/排空/替换计数；无健康实例→`E_UNJUDGED/CHECKER_UNAVAILABLE (cic.pool_unavailable)`；队列满→`E_POOL_FULL/CAPACITY (cic.pool_full)`；decide 的 verdict 均 UNDECIDABLE。
- **缓存**：默认关闭；capacity 1..64；键含 model hash+逐字节、format/encoding/schema、view_codec、facts codec/hash、完整预算（steps/bytes/depth）、judge kind、evidence/cic/config digest、cache format/key 版本；命中=整键匹配+条目校验；INC 只按该预算缓存；不替代类型/绑定/视图/门校验；失效 scope `ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG`；`stale_rejects/verify_failures` 观察被拒缓存；持久缓存/恢复/跨进程校验=M6b。
- **stats**：`lv_cic_pool_stats`（instance_count/busy/waiting/queue_depth/queue_peak/queue_max/queue_rejected/drift_checks/drift_failures/self_checks/decisions/completed/failed/quarantined/replaced）；`lv_cic_cache_stats`（capacity/entries/hits/misses/stores/evictions/invalidations/stale_rejects/verify_failures/inc_entries/last_key_digest）。

### 2.4 TypePin / current / supersede / 生命周期边界

- `lv_type_pin{struct_size,format=1,type_id,type_version,content_hash,reserved}`；`verify_type_pin` 精确核验（缺失→`E_OUT_OF_SCOPE/MISSING_COVERAGE (pin.missing)`；hash 不符→`E_TYPE_MISMATCH/TYPE_MISMATCH (pin.mismatch)`；参数→`E_INTERNAL (pin.args)`）；不取 latest；pin 不入快照（独立结构记录，M4/M6b）。
- `get_current_type` 返回唯一 current；注册新版本使旧 current→SUPERSEDED；旧版本、旧 checker 绑定、旧视图、旧 pin 保持不变。
- **M2 无** checker/type unregister/retire/delete；替换=新 checker 版本+新 type 版本；引用保护卸载、checker plugin 生命周期=M3（MPS-45）；tombstone/删除/恢复撤销=M6b；M2 报告/README 显式登记未覆盖。检查器重注册同 (id,version) 异内容：M1 拒绝 `E_TYPE_MISMATCH/TYPE_MISMATCH`（不变）。

### 2.5 所有权扩展、基础目录、用户类型/检查路径

- **ownership 扩展**：`dim_decls`（dimension 单 bit、flags `SEPARABLE/COATTACHED/NON_TRANSFERABLE/END_ON_TERMINATE`，SEPARABLE 与 COATTACHED 互斥、default_holder/derivation_rule 非空）、`action_rules`（action 非空唯一、dimension_mask 非零子集、flags 0）、`effect_attribution_rules`（非空）。全零= M1 档；present（任一非零/非 NULL）须完整：dim_decl_count==popcount(dimensions) 且逐位一次、effect_attribution 非空、action_rules 可空；部分扩展拒绝。类型层只判声明；执行归内核。
- **content hash**：M1 档与 M1 逐字节同算法；present 时在 M1 输入后追加 `LVMPS_TYPE_OWNERSHIP_HASH_MARKER=0x4d324f57`（"M2OW" LE）+ dim_decl_count + 每 dim(dimension u32, flags u32, holder str, rule str) + action_rule_count + 每 action(action str, mask u32, flags u32) + effect_attribution str；任何扩展变化→新 hash→新 type_version。
- **基础目录**：11 项 ID 0x1001–0x100B/名称/保留区间/必需集（memory/cpu/handle/ownership）不变；base_types 为 11 项填完整 M2 扩展；GPU 等条目=类型层描述可用，不表示无 GPU 环境已具备执行证据（U7）；base 类型/检查器仅内核路径、快照/用户不能新增/替换。
- **用户类型/检查路径**：M1 用户 ABI 不变：`meta_loader.load_user(HOOK_CHECKER)` → `get_checker_ops` → `register_checker(USER)`（依赖/预算/fast/type 绑定）→ `register_type(USER)`（rooted checker、成员链到 base、构成-依赖对应：每个直接依赖 checker 绑定 type 与 root base type 须在成员链可达）；type hook 只宿主 fast checker（SLOW 注册拒绝 `E_OUT_OF_SCOPE/SLOW_PATH_DISALLOWED`）；已注册 checker ops 须保持有效，M2 不卸载 checker；装载/绑定不是权限，效果仍过门。
- **模型范围**：`lv_model_scope` 字段/枚举不变；M2 仅按既有规则校验（summary/residual_note 必填、列表有界/非空、flags/reserved=0）并在快照导入/视图编译时重验；未新增字段。

### 2.6 M2 诊断/错误映射汇总

| 场景 | status / reason | detail token |
|---|---|---|
| 快照参数/容量查询不足 | `E_INTERNAL/INTERNAL`；`E_ARENA_FULL/CAPACITY` | `snapshot.args`；`snapshot.size` |
| 坏 magic | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.magic` |
| format/schema/contract 不支持 | `E_TYPE_MISMATCH/VERSION_MISMATCH` | `snapshot.version` |
| 截断/尾随/非规范/重复/保留非零/坏计数 | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.malformed` |
| 外哈希不匹配（篡改/损坏） | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.hash` |
| 记录 content_hash/binding/model hash/预算/字段不一致 | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.record` |
| 闭包不完整（依赖/成员/base 被引用但快照缺） | `E_TYPE_MISMATCH/MISSING_COVERAGE` | `snapshot.closure` |
| checker 未注册（ops 未重提供） | `E_TYPE_MISMATCH/MISSING_COVERAGE` | `snapshot.checker` |
| checker 已注册但元数据不一致 | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.checker` |
| base 根未安装/未 bootstrap | `E_NOT_READY/NOT_READY` | `snapshot.base` |
| base 不符/伪造/未知 base | `E_OUT_OF_SCOPE/OUT_OF_SCOPE` | `snapshot.base` |
| 根/自证/环/未根 checker/多根 | `E_OUT_OF_SCOPE/OUT_OF_SCOPE` 或 `MISSING_COVERAGE` | `snapshot.root` |
| 用户记录在 seal 前/base 阶段违规 | `E_NOT_READY/NOT_READY` | `snapshot.phase` |
| CIC 重判 PROBLEM | `E_TYPE_MISMATCH/TYPE_MISMATCH` | `snapshot.cic` |
| CIC 重判 UNDECIDABLE/缺 decider/预算 | `E_UNJUDGED` + reason/budget_kind 保留 | `snapshot.cic` |
| 既有 (id,version) 异内容/回退/重新激活/分叉/expectation 不符 | `E_TYPE_MISMATCH/VERSION_MISMATCH` | `snapshot.conflict` |
| 注册表容量不足 | `E_POOL_FULL/CAPACITY` | `snapshot.capacity` |
| 视图参数/格式/未知类型/缺 checker/CIC/容量 | `E_INTERNAL`；`E_TYPE_MISMATCH/VERSION_MISMATCH`；`E_OUT_OF_SCOPE/MISSING_COVERAGE`；`E_UNJUDGED/CHECKER_UNAVAILABLE`；`E_TYPE_MISMATCH/TYPE_MISMATCH`；`E_UNJUDGED`+预算；`E_POOL_FULL/CAPACITY` | `view.args`/`view.unknown`/`view.checker_missing`/`view.cic_problem`/`view.cic_undecidable`/`view.capacity` |
| 门 hook：视图 STALE/缺失 | `E_CONSTRAINT_CHANGED` + reason（默认 VERSION_MISMATCH） | `view.stale` |
| 门 hook：视图 INVALID | 存储的精确绑定失败码/reason（CHECKER_UNAVAILABLE/MISSING_COVERAGE/TYPE_MISMATCH/UNJUDGED+budget…） | `view.invalid` |
| TypePin 参数/缺失/不符 | `E_INTERNAL`；`E_OUT_OF_SCOPE/MISSING_COVERAGE`；`E_TYPE_MISMATCH/TYPE_MISMATCH` | `pin.args`/`pin.missing`/`pin.mismatch` |
| CIC 配置 args/api/越界/顺序 | `E_INTERNAL`；`E_TYPE_MISMATCH/ABI_INCOMPATIBLE`；`E_TYPE_MISMATCH/MISSING_COVERAGE`；`E_NOT_READY/NOT_READY` | `cic.args`/`cic.config`/`cic.configure_order` |
| CIC 池满/无实例 | `E_POOL_FULL/CAPACITY`；`E_UNJUDGED/CHECKER_UNAVAILABLE`（verdict UNDECIDABLE） | `cic.pool_full`/`cic.pool_unavailable` |
| CIC 边界（FIX/indexed/nested） | 不支持→`E_OUT_OF_SCOPE/MISSING_COVERAGE`；可翻译不可判→`E_UNJUDGED/MISSING_COVERAGE` 或预算原因 | `cic.fix_wellfounded`/`cic.indexed_positivity`/`cic.nested_positivity` |

说明：detail 是 `lv_diag.detail` 借用字符串；M2 操作拒绝时必带表中 token；`status/reason` 为主契约。M1 操作不变（不承诺 token）。

### 2.7 契约变更登记（L0-04–L0-07）

| 编号 | 变更 | 影响/兼容 |
|---|---|---|
| **L0-04** | `type.h` M2 追加：caps/诊断 token、`lv_type_ownership` M2 扩展、快照容器/信息/导入选项/结果、`lv_type_pin`、编译检查视图（spec/info/filter/result/stats） | 追加式；M1 字段/前缀不变；M1 档 content_hash 不变；扩展存在时 marker+扩展块；M1/M2 误用可区分 |
| **L0-05** | `kernel/type.h`：`LVMPS_TYPE_SYSTEM_API_VERSION=2`；`lv_type_system_ops` 末尾追加 9 操作；快照/视图/TypePin/current/supersede/view_epoch/hook 语义与错误表 | M1 9 操作不变；调用方按 api_version/struct_size 探测；M1 实现（m2-types）须报告 2/新 sizeof；`initial_group`/base_* 用宏同编 |
| **L0-06** | 新头 `kernel/cic.h`；可选符号 `lvmps_decider_cic_ops_v1`；`LVMPS_CIC_EVIDENCE_VERSION=2`；池/缓存/配置/边界/失效语义 | 新增头（26）；M1 `lvmps_decider_cic_v1`/`judge.h` 不变；m2-cic 须置 evidence.version=2 并同步内部测试；M1 插件可不导出 ops（仅 M2 观察面不可用） |
| **L0-07** | harness（`contract_check.c`/`check-headers.sh`/`README`）、`tests/v111/README.md`、本报告与 `include/lvmps/README` | 非 ABI；26 头/104 checks/M2 口径/未覆盖登记 |

## 3 M2 需求覆盖（对照 T5 MPS-41/42/43/45/47，仅契约面）

| 要求 | M2 契约落点 | 说明/边界 |
|---|---|---|
| MPS-41 类型注册绑定 CIC 模型+检查器；三态；模型范围/残留；根/自证 | M1 已有（不变）；M2 所有权扩展/基础目录补全、快照与视图重验绑定 CIC 证据三元组；快照/视图拒绝默认不通过 | 完整 CIC IND/CONSTRUCT/CASE/FIX/池属 task-28（m2-cic）；验证 task-30 |
| MPS-42 版本化/快照只追加/旧实例固定/恢复同绑定/缓存失效/首差异 | 快照容器+导出导入规则（只增、回退/复活拒绝、generation、同绑定同字节、CIC 重判）；视图版本化、重验、新版本不使旧视图失效；`lv_type_pin` 精确版本；CIC 缓存键含 config/evidence/model/budget | 持久快照存储/结构库/恢复编排/首差异落盘归属 M6b；M2 提供字节/API/规则 |
| MPS-43 检查器依赖/构成对应/根/无环/预算/最小资源/失败关闭 | M1 已有（依赖闭合/版本/根/构成对应/fast 预算）；M2 用户检查路径说明、视图绑定 budget/path_class、SLOW 拒绝、缓存/重验失败关闭；测试命名与契约口径 | 基础检查器无分配/无阻塞/无系统调用插桩（MPS-43 完整验收）与慢路径部署属后续验证；M2 不改检查器实现 |
| MPS-45 统一生命周期与内核/半内核角色（部分） | 旧版本/旧 pin/旧视图保留、不可静默替换、基础类型/检查器仅内核路径；M2 **无** unregister/retire；视图固定 checker 版本；快照不能替换 base/checker | 检查器插件卸载引用保护、共享生命周期、内核更新路径归 M3/M6c/MPS-45 整项；显式未覆盖 |
| MPS-47 交接中的类型/检查/授权兼容（部分） | `lv_type_pin` 精确 `(id,version,content_hash)` 不取 latest；视图/证据绑定；旧实例固定旧版本；显式失效→`E_CONSTRAINT_CHANGED`；类型版本不可变、旧 checker 保留 | 交接编排、候选兼容核验、双准入、服务权/生命周期归 M3/M6c；M2 提供 pin/view/拒绝语义 |

**不宣称**：M2 契约不关闭任何 MPS 整项或 G3/G4/G6；M2 通过（实现+独立验证）前不宣称 M2 完成；本任务无实现、无独立验证证据。

## 4 契约检查与 WSL 实跑证据（2026-12-18）

环境：WSL Ubuntu（仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`），独立 BUILD `/var/tmp/lv-mps-m2c-check`；GCC/flags 同 M1（C17 `-Werror` 集）。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `make check-ascii` | RC=0：`OK ascii: 72 files`（含新 `kernel/cic.h`） |
| 2 | `make BUILD=/var/tmp/lv-mps-m2c-check v111-check` | RC=0：`[contract-check] PASS: 104 checks`；`[headers] PASS: 26 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated`；M1 源码（含 base_checkers/base_types/initial_group 等）按新头重编并链接通过 |
| 3 | 独立包含编译 `cc ... -fsyntax-only` `<lvmps/kernel/cic.h>` | 通过（修复一处注释内 `*/` 后） |
| 4 | `make check-doc` | RC=0：`OK docs: current v1.11 layout consistent`（含本报告落盘后） |
| 5 | `cc ... -c tests/v111/harness/contract_check.c` + `bash tests/v111/harness/check-headers.sh`（最终头状态） | 通过：`CONTRACT_OBJ_OK`；`[headers] PASS: 26 public headers...` |
| 6 | `v111-check` 二次复跑（报告落盘后） | 失败于 **m2-cic 并发编辑中的** `src/v111/cic/cic_translate.c`（`-Werror` 警告，非本任务头/契约；同一 BUILD 在 #2 时 RC=0）；本任务只改 `include/lvmps/**`、`tests/v111/harness/**`、`tests/v111/README.md`、本报告；契约头/harness 独立编译见 #5；集成复跑由 lead 在 lane 稳定后执行 |

未执行（显式）：`v111-harness`（m0-contract 维护的 24 项构建自检；含 v111-test/plugins/legacy 隔离等，耗时且涉及其他 lane 构建产物，本任务只改契约头/检查脚本，未由本代理复跑——建议 lead 冻结复跑时一并执行）；`v111-test`（M1 118 项实现测试；新头重编应由 m2-types/m2-cic 与 lead 复跑确认全绿）；`v111-plugins`；`lock-test`；`make check-doc`（依赖本报告落盘后由 lead 复跑）；M2 实现/独立验证（task-28/29/30）。

**M1 兼容性风险实查**：`m1_auth_plugin_wrapper_test`/`m1_constraint_plugin_wrapper_test`/`m1_loop_meta_loader_test` 断言 `sizeof(lv_kernel_auth_ops/lv_constraint_ops/lv_meta_loader_ops)`——本任务**未**扩展这三者，保持通过；`lv_type_system_ops` 无 M1 sizeof 断言（仅 `initial_group` 检查 `< sizeof` 与 api_version==宏），追加安全；`lv_type_ownership/registration/record` 无 M1 sizeof 断言（均以 `sizeof` 设置 `struct_size`），追加字段 M1 指定初始化零化→M1 档；`m1_initial_group_real_test` 的 `svc.struct_size==sizeof(lv_initial_services)` 未变（`lv_initial_services` 未改）；`cic_decider_test` 断言 `LVCIC_DECIDER_VERSION`（内部常量），m2-cic 升 evidence.version=2 时同步该内部常量即可；`adv_cic_forged_verdict` 断言 `evidence.digest==FNV(view)`（本契约保持 digest 规则不变）；`contract_check` 已改为 type_system=2/evidence=2。

## 5 协调记录（2026-12-18）

- **lead（委托）**：要求先读 AGENTS/P-013/M1 出口评审/架构 §7/§11/§18/T5；M2 公共 ABI 增量（快照/视图/重验/view_epoch/所有权/基础目录/CIC 池缓存/用户类型检查路径）；保持 M1 兼容；尽快落盘头并通知冻结；不写实现/桩、不改旧树/external/D13、不提交；交付本报告。
- **m2-types（task-29）**：开工即对接；提出 A–C 草案与 5 个澄清（current 规则 a–d、base 缺失、ownership 扩展存在性、CIC 证据三元组、api_version=2）。已逐条答复并按其反馈收紧 ownership 扩展完整性；其已开始实现，待 lead 冻结后重 diff/复跑。
- **m2-cic（task-28）**：提出 5 项需求（配置/版本、池/缓存配置统计、失效/重验、绑定键方案、ops 符号）。已裁定：不改 judge.h、不加 keyed decide；绑定/view_epoch 归类型视图；CIC 缓存键=model+facts+codec+预算+config/evidence；失效 scope 4 项；ops 5 函数；evidence.version=2；池/缓存字段按 `kernel/cic.h`。
- **m2-verifier（task-30）**：给出 A–G 观察面/反例清单；已确认：checker 先重注册再导入、旧快照接受不回退（非 conflict 条件）、base 缺失映射、独立 loader+judge 配置路径、M2 无 unregister/tombstone、视图旧版本不因新版本失效、CIC 证据版本/cache scope、旧 view_epoch 由 gate/constraint 复核。待冻结后按其 P01–P09 骨架对齐。

## 6 待 lead 审核/裁定事项

1. **冻结 M2 公共头**（26 头）与 L0-04–07；确认 `LVMPS_TYPE_SYSTEM_API_VERSION=2`、`LVMPS_CIC_EVIDENCE_VERSION=2` 的基线影响（M1 测试/探针仅编译期同步，无需改语义断言）。
2. 确认 **CIC 绑定键方案**：不改 `judge.h`、不新增 keyed decide；CIC 缓存键不含 type/checker/view_epoch，绑定/视图/重验由 kplug.type_system 负责；CIC 缓存只复用同键证据。若后续 M3/M4 需要 keyed 缓存，另立契约变更。
3. 确认 **快照 merge/current 规则**（旧快照接受不回退；仅“含 R 标 SUPERSEDED 且 S 新”前移；S 已非 current 或分叉→conflict；base/checker 不来自快照；闭包自包含）。
4. 确认 **视图语义**：新类型版本不使旧版本视图失效（MPS-42 旧实例固定）；显式失效/CIC 证据变化/绑定丢失→`E_CONSTRAINT_CHANGED`；INVALID 保留具体绑定失败码；`view_epoch` 双域不数值比较。
5. 确认 **M2 范围边界**：无 checker/type unregister/retire/delete（M3/MPS-45）；无持久缓存/恢复编排（M6b）；检查器插件卸载引用保护归 M3。若 lead 认为 M2 需提前纳入 checker retire/tombstone，请指示（将作为 L0 变更另议，当前契约与 m2-types 实现按无 retire 推进）。
6. 确认 **ownership 扩展必填范围**：base_types 11 项须填完整扩展；用户类型可选（M1 档允许）；扩展存在须完整（dim_decls 覆盖全部维 + effect_attribution 非空）。
7. 冻结后由 lead/各 lane 复跑 `v111-check`/`v111-test`/`v111-harness`/`v111-plugins`/`check-doc` 并留证据；本报告 §4 仅记录契约检查；M2 实现与独立验证证据另见 task-28/29/30 报告与 `audit/verification/v111/M2/`。

## 7 未完成/未覆盖与风险（显式保留）

1. **实现未开始（本任务）**：`export_snapshot/import_snapshot/get_current_type/verify_type_pin/compile_check_view/get_check_view/invalidate_check_views/revalidate_check_views/check_view_stats`、ownership 扩展校验/canonical hash、base_types 完整 ownership、CIC 池/缓存/ops/evidence=2 均由 m2-types/m2-cic 落地；本任务不写实现/桩，不宣称 M2 通过。
2. **未验证**：未跑 M2 实现/独立探针；未跑 `v111-test`/`v111-harness`/`v111-plugins`/`check-doc`/`lock-test`；未关闭任何 MPS/G 门。M1 现有 118 项测试在新头下是否全绿需 lead/m2 复跑确认（本报告仅确认 M1 源码编译链接与 contract/header 检查）。
3. **M2 切片外/未覆盖**：类型/检查器 retire/delete、引用保护插件卸载、共享生命周期（M3/MPS-45）；持久快照/结构库（git）/恢复编排/崩溃切面/首差异落盘/outbox/授权恢复（M6b/M3）；跨进程/隔离/性能（M8）；CIC 内核改动/许可/版本（CIC-001/external 只读）；GPU/Lean 执行（U7）；完整 CIC 前端/IND/CONSTRUCT/CASE/FIX 判定与判定池实现（task-28；契约只定公共面与边界，能力声明以 m2-cic 实现为准）；检查器最小 CPU/内存无分配/无阻塞/无系统调用插桩（MPS-43 完整验收，后续验证）。
4. **风险**：
   - `LVMPS_CIC_EVIDENCE_VERSION=2` 要求 m2-cic 同步修改 `LVCIC_DECIDER_VERSION`/证据 version 及内部测试（`cic_decider_test` 等）；若不同步，视图绑定/重验将不匹配或 M1 测试失败；已通知 m2-cic。
   - 快照/视图契约较完整，m2-types 实现量大（规范编解码、merge/current、原子性、view 状态机、ownership 哈希兼容）；若 m2-types 发现不可实现/需简化，须走 L0 变更并通知 verifier。
   - FNV-1a 64 非密码学：快照/缓存/证据哈希仅作完整性/追溯；安全依赖结构校验、根、CIC 重判、绑定与门；对抗性重算哈希的伪造由结构/根/CIC 拒绝（契约要求），但需 m2-types 实现与 verifier 反例证明。
   - “旧快照接受不回退”与“重新激活/分叉拒绝”的边界需实现严格按表；verifier 反例将据此构造。
   - `lv_type_record` 尺寸因 ownership 扩展增大；跨版本二进制兼容不在 M2 目标（同源码/同 ABI 构建；结构布局非跨版本线格式）；M1 证据/构建需同头重跑。
   - 未提交：按规则无 commit/push；头/契约待 lead 冻结；冻结后任何字段/语义改动须显式 L0 变更并通知 m2-types/m2-cic/m2-verifier。

## 8 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make BUILD=/var/tmp/lv-mps-m2c-check v111-check
# 可选：冻结基线（lead/各 lane）
make BUILD=/var/tmp/lv-mps-m2c-test v111-test
make BUILD=/var/tmp/lv-mps-m2c-harness v111-harness
make BUILD=/var/tmp/lv-mps-m2c-plugins v111-plugins
make check-doc
```

## 9 头落盘与通知记录

- `include/lvmps/type.h`、`include/lvmps/kernel/type.h`、`include/lvmps/kernel/cic.h`（新）、`include/lvmps/kernel/{meta,constraint}.h`（注释）、`include/lvmps/README.md` 已落盘；`tests/v111/harness/{contract_check.c,check-headers.sh,README.md}`、`tests/v111/README.md` 已更新；本报告落盘。
- 已通知 m2-types / m2-cic / m2-verifier：头落盘、契约要点、待 lead 冻结后复 diff/冻结通知；未宣称冻结。
