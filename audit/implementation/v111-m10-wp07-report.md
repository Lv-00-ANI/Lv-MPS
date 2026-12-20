# lv-MPS v1.11 M10 WP-07 实现报告：内核插件包装器与清单一致性（C6）

- 日期：2026-12-20
- 任务：task-90 / M10.WP07（MPS-30 主、MPS-53；45、49）
- 依据：AGENTS.md；D13 v1.11 §18/§19；P-013 D1；T5 §3.0；`audit/implementation/v111-m10-contract-report.md` §2.6；`v111-m10-contract-review.md` D-9/D-10；`v111-m10-gap-plan.md` WP-07；冻结头 `include/lvmps/kernel/initial.h`（未修改）。
- 环境：WSL2 Ubuntu，GCC 11.4.0，CPython 3.10.12；独立构建目录 `/var/tmp/lv-mps-wp07`（BUILD=/var/tmp/lv-mps-wp07）。
- 未提交：工作区修改，无 git commit/push。

## 1. 交付范围

| 类别 | 文件 |
|---|---|
| 新 kplug 包装器（9） | `src/v111/plugins/initial/kplug_effects.c`、`kplug_outbox.c`、`kplug_faults.c`、`kplug_store.c`、`kplug_recovery.c`、`kplug_artifact.c`、`kplug_diag.c`、`kplug_bridge.c`、`kplug_bridge_python.c` |
| 清单实现 | `src/v111/kernel/initial/kernel_plugin_manifest.c`：`lvmps_kernel_plugin_manifest`（25 条静态声明） |
| 快照/核对实现 | `src/v111/kernel/initial/kernel_plugin_snapshot.c`：`lvmps_kernel_plugin_loaded_snapshot`、`lvmps_kernel_plugin_manifest_check` |
| 包装器宿主访问器 | `src/v111/kernel/initial/initial_host_ops.c`、`src/v111/internal/initial/initial_host_ops.h` |
| loader 内部枚举 | `src/v111/internal/initial/initial_loader_internal.h`；`src/v111/boot/plugin_loader.c` 追加只读内部函数 `lvmps_initial_loader_snapshot_records`（不改公共头/loader 公共语义） |
| 测试 | `tests/v111/unit/m10_manifest_test.c`、`tests/v111/unit/m10_manifest_test_util.h`、`tests/v111/unit/m10_kplug_wrappers_test.c`；fixtures `tests/v111/fixtures/m10_manifest_fixture_{unlisted,optional,wrong_version,wrong_kind}.c`；negative `tests/v111/negative/neg_m10_manifest_{missing,not_active,mismatch,unlisted,duplicate}.c`、`neg_m10_kplug_bad_version.c`；adversarial `tests/v111/adversarial/adv_m10_manifest_forged_pass.c` |
| 报告 | 本文件 |

未修改：公共头（含 `initial.h`）、Makefile、scripts、tests/v111/harness、旧树 `src/runtime`、`external/`、D13/提案、已有 14 个包装器文件。`kplug_resource.c` 为 WP-10 已落盘文件，本任务未编辑。

## 2. 实现要点

### 2.1 完整清单（25 条，id 1..25，规范 id 序）

- 7 个 M1 初始材料 + `kplug.boot_update` + 既有 5 个内核服务包装（protocol_system/lifecycle/slots_handover/deps/control）+ 9 个新包装器 = **22 条 REQUIRED|AVAILABLE**。
- `kplug.resource`（23）：`AVAILABLE`（无 REQUIRED，WP-10 包装器已存在但按 D-9 不纳入冻结 required 集）。
- `kplug.scheduler`（24）：仅声明，flags=0（无包装器）。
- `kplug.verify_hooks`（25）：`OPTIONAL`，class=`OPTIONAL_VERIFY`。
- 每条包含 `struct_size`、id、class、flags、plugin_id、FNV-1a 64 hash、expected_version=1、artifact_name（`kplug_<name>.so`）、ops_symbol、声明式 depends_on（均为更早的 catalogue id；初始 7 项依赖与 M1 catalogue 完全一致）。
- `ops_symbol`：7 初始材料/既有包装器沿用各自公共符号；新包装器 effects=`LVMPS_EFFECT_OPS_SYMBOL`、outbox/faults/store/recovery/artifact 各自 ops 符号、diag=NULL、bridge/bridge_python=`LVMPS_BRIDGE_SYMBOL`、resource=`LVMPS_OWNERSHIP_OPS_SYMBOL`、scheduler/verify_hooks=NULL。
- `lv_initial_catalog` 语义未变：仍为 8 条（7 required/available + reserved boot_update），M1 plan 校验不变。

### 2.2 9 个新包装器

均按现有包装器模式：独立 `.so`，经真实 `lvmps_plugin_loader_load`（dlopen + descriptor 校验 + Cell 创建 + init）装载；init 只接收/校验宿主服务表并发布，单映射单实例（重复 init → LV_E_NOT_READY）；fini 清空发布指针；不持有服务实现状态，不新增固定点/不增权限。

- **kplug.effects**：导出 `lvmps_effect_ops_v1` 与 `lvmps_revocation_ops_v1`（同一装载生命周期，对应 M5/M6a 既有约定）。
- **kplug.outbox / kplug.faults / kplug.store / kplug.recovery / kplug.artifact**：导出各自 ops；校验 api_version、struct_size 与关键入口非空；服务句柄仍由 ops->open()/provider 创建。
- **kplug.diag**：无公共 ops 符号（manifest 中 NULL）；init 通过对宿主诊断观察面 `lvmps_perf_snapshot` 取快照并校验来真实绑定宿主 diag 设施，设施缺失/异常即失败关闭；不改变任何判决/计数。
- **kplug.bridge**：导出 `LVMPS_BRIDGE_SYMBOL`（host Python bridge ops 表）及额外 `lvmps_bridge_c_identity_v1`（C 恒等桥）；校验 api/语言/路径等级/bridge_id hash/invoke/init/fini。
- **kplug.bridge_python**：导出 `LVMPS_BRIDGE_SYMBOL` 及 `lvmps_bridge_python_service_v1`（均返回宿主 Python 桥 ops，language=PYTHON、path=SLOW）；不拥有 CPython 解释器生命周期（仍在桥实现会话 init/fini）。
- 由于包装器必须导出与宿主访问器同名的规范符号，包装器 init 通过 `initial_host_ops.h` 中**不同名**的宿主访问器（如 `lvmps_initial_host_effect_ops`）取得表，避免依赖 ELF 符号抢占（interposition）；宿主实现仍是唯一权威。

### 2.3 装载记录枚举与清单核对

- `lvmps_initial_loader_snapshot_records`（boot/plugin_loader.c 内部）：在 loader 锁下复制全部 used 记录（含 FAILED/UNLOADED/UNLOAD_FAILED/LOADING），按 load_id 升序返回；out==NULL/cap==0 为计数查询；不改 loader 状态、不调用插件回调、不加载/卸载。
- **loaded_snapshot**：枚举全部真实记录；id 按 plugin_id 精确匹配清单（未列→0）；flags：UNLISTED（含 plugin_id==NULL 的早期失败尝试）、ID_MISMATCH（hash 或 kind 不符：仅 decider_cic 期望 DECIDER，其余 GENERIC）、VERSION_MISMATCH、DUPLICATE（同一 manifest id 记录数>1 时对相关记录置位）；manifest_matches 仅当已列且 hash/kind/version 全匹配；manifest_expected_version 对未列为 0。容量不足填 cap 条、*out_count=总数、返回 LV_E_ARENA_FULL/LV_REASON_CAPACITY；count 查询返回 LV_OK；bad args/loader NULL→LV_E_INTERNAL。输出按 load_id 升序确定。
- **manifest_check**：只读。`matched` 按 `matched==manifest_required` 的合同等式统计 REQUIRED 中具有匹配 ACTIVE 记录的条目；`missing`=REQUIRED 零记录；`not_active`=REQUIRED 有记录但无任何 ACTIVE；`mismatched`=身份/hash/kind/version 不符的已列记录数；`unlisted`=无清单条目的记录数（含 NULL 身份失败尝试）；`duplicate`=每个 manifest id 的 record_count-1（含 FAILED/UNLOADED 历史）；`optional_loaded`=OPTIONAL 中匹配 ACTIVE 的条目数。`manifest_ok=1` 当且仅当 missing/not_active/mismatched/unlisted/duplicate 全 0 且 matched==manifest_required。
- `first_error/reason` 固定优先级：missing（OUT_OF_SCOPE/MISSING_COVERAGE）→ not_active（NOT_READY/NOT_READY）→ mismatched（TYPE_MISMATCH/**VERSION_MISMATCH** 或 TYPE_MISMATCH）→ unlisted（OUT_OF_SCOPE/OUT_OF_SCOPE）→ duplicate（TYPE_MISMATCH/TYPE_MISMATCH）；`first_missing_id/plugin`、`first_unlisted_plugin` 均填写；`diag.detail` 指向首个违规 plugin id（缺失时用清单静态串，unlisted 来自 loader-owned 串，NULL 身份时用通用静态串 `unlisted kernel plugin record`），该串在下次 loader 操作前稳定。check 返回 LV_OK 表示比较完成（即使 manifest_ok=0）。
- 错误码只用既有闭集；无新增 lv_err/lv_reason。

## 3. 验证证据（WSL Ubuntu，GCC 11.4，BUILD=/var/tmp/lv-mps-wp07）

| 检查 | 命令 | 结果 |
|---|---|---|
| 主机库 + 包装器构建 | `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-build v111-plugins` | 成功；`[kplug] built 23 wrapper(s)`（14 既有 + 9 新）；-Werror 全部通过 |
| 新增单测 | `m10_manifest_test` / `m10_kplug_wrappers_test`（runner 环境变量） | `ok m10_manifest_test: 1087 checks`（重开后 1104 checks）；`ok m10_kplug_wrappers_test: 177 checks`；exit 0 |
| 新增负例 | 6 个 `neg_m10_*` | 均 `LVMPS-NEG-RESULT exit=1 ...`，实际 exit=1：MISSING_COVERAGE / NOT_READY / VERSION_MISMATCH / OUT_OF_SCOPE / TYPE_MISMATCH / VERSION_MISMATCH |
| 新增对抗 | `adv_m10_manifest_forged_pass` | `adv_m10_manifest_forged_pass: PASS` |
| v111 unit 全量回归 | `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-unit` | `summary suites=unit:131/131 total=131 passed=131 failed=0`（含新增 2 个 unit 与既有 14 包装器/M1/M3/M4/M6/M7/M8 测试） |
| v111 negative 全量回归 | `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-negative` | `summary suites=negative:224/224 total=224 passed=224 failed=0`（含新增 6 个 neg_m10_*） |
| v111 adversarial 全量回归 | `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-adversarial` | `summary suites=adversarial:67/67 total=67 passed=67 failed=0`（含 `adv_m10_manifest_forged_pass`） |
| ASCII/LF | `bash scripts/check-ascii.sh` | `OK ascii: 205 files ...` |
| 手工核验 | 9 新包装器逐个真实 dlopen 装载、解析 ops、卸载/重载、清单核对；wrappers test 检查 ops 表入口与 9 条 manifest identity 匹配（mismatched=0） | 通过 |

覆盖的具体场景：
- 空 loader：manifest_ok=0，missing=22，first_missing_id=1，first_missing_plugin=kplug.meta_loader，diag.detail 具名。
- 22 个 REQUIRED 包装器全部真实装载：manifest_ok=1、matched=22、loaded_count=22、无 unlisted/mismatch/duplicate；snapshot 每条 ACTIVE/READY Cell、load_id 升序、manifest_matches=1。
- snapshot 容量不足：填 cap 条、out_count=总数 22、LV_E_ARENA_FULL/CAPACITY、不写越界。
- 卸载 kplug.effects → UNLOADED/Cell DESTROYED，manifest_ok=0、not_active=1、matched=21、duplicate=0。
- 重载 kplug.effects → 新增 ACTIVE 记录，老记录保留，duplicate=1、matched=22、manifest_ok=0（依据“同一 manifest id 多于一条装载记录即 duplicate”的冻结头口径）。
- 重复装载尝试 → 第二条记录 FAILED，duplicate=1、manifest_ok=0。
- 版本不符 fixture（kplug.effects v2 ACTIVE）→ VERSION_MISMATCH flag、mismatched=1、matched=21、manifest_ok=0、reason=VERSION_MISMATCH。
- kind 不符 fixture（kplug.meta_loader 声明为 DECIDER）→ ID_MISMATCH flag、mismatched=1、manifest_ok=0、reason=TYPE_MISMATCH。
- 未列 fixture（kplug.unlisted_fixture）→ UNLISTED/id=0、unlisted=1、manifest_ok=0；失败加载 NULL 身份记录同样计 unlisted。
- optional fixture（kplug.verify_hooks）→ optional_loaded=1，22 个 required 全部匹配时 manifest_ok 仍为 1（optional 非必需）。
- 对抗：21 required + optional 仍 missing=1；22 required + optional + unlisted 仍 unlisted=1；卸载后用错误版本 ACTIVE 顶替 → mismatched+duplicate、不通过；重复 check 只读且结果稳定。

## 4. 未覆盖项、口径说明与残余风险

1. **resource/scheduler**：按 D-9 不设 REQUIRED；resource 包装器由 WP-10 提供且本任务未编辑，scheduler 仍无包装器。两者不阻塞 WP-07 manifest 核对；后续 WP-10/调度器工作包落地后由 lead 决定是否升级为 REQUIRED。
2. **duplicate 口径**：按冻结头“more than one load record for the manifest id / 无 duplicate”严格计入所有 loader 记录（含 FAILED/UNLOADED），因此同一 loader 内卸载后重载会保留审计记录并使 manifest_ok=0；全新 loader 仅一次装载才可 manifest_ok=1。若后续验证方认为 duplicate 只应统计 ACTIVE 记录，需要 lead 明确修订，不在本任务私改。
3. **matched 口径**：matched 只统计 REQUIRED 条目（以 `matched==manifest_required` 等式为准）；OPTIONAL / 非 REQUIRED 已装载仅体现在 optional_loaded 或 loaded_count。故 optional 已装载不会使 manifest_ok 变为 0；若生产部署要求 optional_loaded==0，应作为额外部署检查，不在本 API 的公式内。
4. **依赖顺序**：manifest 的 depends_on 为声明式静态信息（所有依赖均为更早 id，初始 7 项与 M1 catalogue 一致）；manifest_check 只核对 declared vs loaded 身份/版本/kind/状态/重复，不验证实际装载先后（loader 记录本身不强制顺序）。WP-07 独立验证可另设顺序探针。
5. **包装器服务实现复用**：9 个新包装器是绑定/身份 shim，实际服务逻辑仍由既有宿主库实现（不复制、不改写）；其功能正确性由既有 M1–M7 测试与本任务 wrapper/manifest 测试覆盖。未做资源/断电/跨进程等外部证据（U 项）声明。
6. **bridge 身份**：`kplug.bridge` 导出 `LVMPS_BRIDGE_SYMBOL`（Python ops）与 `lvmps_bridge_c_identity_v1`；`kplug.bridge_python` 导出 `LVMPS_BRIDGE_SYMBOL` 与 `lvmps_bridge_python_service_v1`。这是按现有公开桥入口与 M7 服务面最直接的映射；未改桥实现。
7. 未修改公共头/Makefile/scripts/harness/旧树/external/D13；未提交。

## 5. 最终补充（回归套件结果）

- `v111-unit`：`[run-v111-tests.py] summary suites=unit:131/131 total=131 passed=131 failed=0`（含 `PASS unit/m10_manifest_test`、`PASS unit/m10_kplug_wrappers_test` 以及既有 M1 初始组、M3/M4/M5/M7/M8 包装器与加载测试）。
- `v111-negative`：`[run-v111-tests.py] summary suites=negative:224/224 total=224 passed=224 failed=0`；日志确认 `PASS negative/neg_m10_kplug_bad_version exit=1 reason=VERSION_MISMATCH`、`neg_m10_manifest_duplicate TYPE_MISMATCH`、`neg_m10_manifest_mismatch VERSION_MISMATCH`、`neg_m10_manifest_missing MISSING_COVERAGE`、`neg_m10_manifest_not_active NOT_READY`、`neg_m10_manifest_unlisted OUT_OF_SCOPE`。
- `v111-adversarial`：`[run-v111-tests.py] summary suites=adversarial:67/67 total=67 passed=67 failed=0`；日志确认 `PASS adversarial/adv_m10_manifest_forged_pass exit=0`。
- 日志位置（本轮临时）：`/tmp/wp07-neg.log`、`/tmp/wp07-adv.log`（位于 WSL 临时目录，不属于仓库产物；以上摘要为可复跑命令输出）。

## 6. 重开修订：清单依赖自检与命名消歧（2026-12-20，task-94 静态发现后）

- **核查**：逐条核对 25 条 manifest 的 `.depends_on`：全部依赖满足 `1 <= dep < entry.id` 且存在于更早条目；`kplug.meta_loader` 为 `depends_on=NULL / dependency_count=0`；`kplug.lifecycle` 的依赖为 `kernel_auth(2)`、`type_system(3)`、`constraint(7)`，不含自身 id=10。静态单测原本也有 `dep < m[i].id` 的逐项断言。
- **误读根因与消歧**：原依赖数组按“被依赖项”命名（如 `k_dep_meta_loader={1}` 实际仅被 `kernel_auth` 引用；`k_dep_lifecycle={2,3,10}` 实际仅被 `slots_handover`/`deps`/`control` 引用），按数组名扫描会误把 id 归到同名条目。已全部改为按**消费者**命名：`k_deps_kernel_auth`、`k_deps_type_system`、`k_deps_decider_cic`、`k_deps_base_checkers`、`k_deps_base_types`、`k_deps_slots_handover`、`k_deps_deps`、`k_deps_control` 等；不再存在 `k_dep_meta_loader` / `k_dep_lifecycle` 这种可按名误归属的数组。
- **运行时 fail-closed 校验**：新增 `src/v111/internal/initial/initial_manifest_internal.h` 与 `lvmps_initial_manifest_validate_dependencies`（实现在 `kernel_plugin_manifest.c`）；`lvmps_kernel_plugin_manifest` 在返回清单前校验，任何畸形依赖使 API 返回 `LV_E_INTERNAL`（`manifest_check` / `loaded_snapshot` 因依赖 manifest API 随之失败关闭）。拒绝规则：NULL/空表、id 非规范递增或重复、`dependency_count>0` 但 `depends_on==NULL`、依赖为 0、自依赖（`dep==id`）、未来 id（`dep>id`）、不存在于更早条目的 id、同一条目重复依赖。
- **新增测试**：`m10_manifest_test.c` 增加 `test_dependency_validator`（用合成条目分别覆盖合法、自依赖、未来 id、未知 id、0 依赖、重复依赖、缺数组、非递增/重复 id、NULL/0 参数均拒绝）及 `kplug.meta_loader` 空依赖、`kplug.lifecycle` 精确依赖集的显式断言。`m10_manifest_test` 由 1087 checks 增至 **1104 checks**。
- **修订后验证（重开复跑结果，2026-12-20）**：
  - `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-unit`：`summary suites=unit:132/132 total=132 passed=132 failed=0`；日志确认 `PASS unit/m10_manifest_test`（1104 checks）、`PASS unit/m10_kplug_wrappers_test`（177 checks）。132 含本轮期间其他并行任务新增的 unit 测试。
  - `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-negative`：`summary suites=negative:224/224 total=224 passed=224 failed=0`。
  - `make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-adversarial`：`summary suites=adversarial:67/67 total=67 passed=67 failed=0`。
  - `bash scripts/check-ascii.sh`：`OK ascii: 205 files`。
  - 本轮日志（WSL 临时）：`/tmp/wp07-r2-unit.log`、`/tmp/wp07-r2-neg.log`、`/tmp/wp07-r2-adv.log`。

- 复跑命令（WSL Ubuntu）：
  ```sh
  cd /mnt/c/Users/xingg/Desktop/lv-MPS
  make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-build v111-plugins
  make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-unit
  make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-negative
  make BUILD=/var/tmp/lv-mps-wp07 -j8 v111-adversarial
  ```
