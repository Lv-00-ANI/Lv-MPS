# M10 WP-09 类型派生注册与快照首差异实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-82（M10.WP09 类型 derived 注册 + 快照比较/首差异实现；C3） |
| 日期 | 2026-12-20 |
| 状态 | 实现完成；实现侧正例/负例/对抗测试通过；待 lead 审核与独立验证；**未提交** |
| 工作树 | 仓库 `C:/Users/xingg/Desktop/lv-MPS`（WSL `/mnt/c/Users/xingg/Desktop/lv-MPS`），HEAD `4963737ba9fff1c252fcb73857815bbb903683f6` + 其他 lane 未提交改动；本代理仅改下列写区内文件 |
| 依据 | `docs/proposals/P-013-v111-architecture-contract.md` D2/C3、`audit/implementation/v111-m10-contract-review.md` D-6、`v111-m10-contract-report.md` §2.3、`v111-m10-gap-plan.md` WP-09、冻结 `include/lvmps/kernel/type.h`（API=3） |
| 对接 | `m10-assembly`（WP-08）已在 `assembly_verify.c` include `internal/type/type_service_lookup.h` 并调用 `lvmps_type_service_lookup(cells,gate,&ops,&diag)`；其 `v111-build` 与本次官方库构建均通过 |

## 1. 变更文件（写区内）

| 文件 | 变更 |
|---|---|
| `src/v111/internal/type/type_state.h` | `ts_state` 追加实例查找键 `service_cells` / `service_next`；声明 `ts_compare_snapshot`；补 `cell.h` include |
| `src/v111/internal/type/type_service_lookup.h`（新） | 轻量内部头：`lvmps_type_service_lookup(const lv_cell_core*, const lv_gate*, const lv_type_system_ops**, lv_diag*)`；非公共 ABI |
| `src/v111/kernel/type/type_system.c` | `ts_register_type` 增加派生模式/继承 checker 分支（其余治理校验同一路径）；新增 `ts_op_register_derived_type`；ops 尾部接线；内部实例注册表与 `lvmps_type_service_lookup`；init/fini 登记/注销；文件头版本注记 |
| `src/v111/kernel/type/type_snapshot.c` | 抽出 `snap_export_payload`/`snap_build_container`（导出与比较共用规范字节）；新增纯函数 `lvmps_type_snapshot_first_diff`、anchor 容器校验 `snap_validate_anchor`、`ts_compare_snapshot` |
| `src/v111/kernel/type/README.md` | 更新为 M1+M2+M10 C3；登记 API=3、新 ops、内部查找 helper 与证据报告 |
| `tests/v111/unit/m10_type_test_util.h`（新） | 测试侧 derived 请求构造/导出一致性/统计 helper（观测用局部 diag，不覆盖操作 diag） |
| `tests/v111/unit/m10_type_derived_snapshot_test.c`（新） | 47 项正例/负例/边界测试 |
| `tests/v111/unit/m10_type_service_lookup_test.c`（新） | 11 项实例查找/失败关闭/生命周期测试 |
| `tests/v111/negative/neg_m10_type_derived_unknown_parent.c`（新） | 未知父类型拒绝 |
| `tests/v111/negative/neg_m10_type_derived_duplicate_conflict.c`（新） | 同 (id,version) 异内容冲突 + 同内容幂等 |
| `tests/v111/negative/neg_m10_type_compare_bad_anchor.c`（新） | malformed/version/hash 坏 anchor、坏参数拒绝 |
| `tests/v111/negative/neg_m10_type_derived_self_member.c`（新） | 自引用成员拒绝 |
| `tests/v111/adversarial/adv_m10_type_snapshot_diff.c`（新） | 6 项：纯 helper 穷举、hash-valid 变异扫描、篡改拒绝零变更、并发 compare×派生注册 |
| `audit/implementation/v111-m10-type-report.md`（本文件） | 报告 |

未改公共头、Makefile、scripts、harness、旧树、external、D13、M6b recovery 写区；未提交/未 push。

## 2. 实现要点

### 2.1 版本与旧 API 兼容

- `LVMPS_TYPE_SYSTEM_API_VERSION` 为 3（头已冻结），`LVMPS_TYPE_SYSTEM_API_VERSION_M2` 仍为 2；本实现不重定义常量。
- `lv_type_system_ops` 旧 14 个函数指针顺序/布局不动；`register_derived_type`、`compare_snapshot` 追加于尾部，init 时接线；`api_version=3`、`struct_size=sizeof`。
- M1/M2 既有注册/快照/视图/TypePin 语义未改；`ts_register_type` 非派生调用传 `derived_mode=0`、`inherit_checker=0`，原错误映射保持；`ts_export_snapshot` 保留原两段契约（size-query 返回 `E_ARENA_FULL/CAPACITY` + `out.len` 所需大小 + `info` 已填；成功输出规范字节）。M1/M2 类型测试（unit 7/7、negative 10/10、`adv_m2_type_view_race`）定向复跑通过。

### 2.2 `register_derived_type`（type.h §M10 C3）

- 位置：`src/v111/kernel/type/type_system.c`（`ts_op_register_derived_type` 行 2023；`ts_register_type` 行 1365）。
- 参数校验：`reg==NULL` / `struct_size` / `flags!=0` / `reserved` / `reserved2` / 零 `type_id`/`type_version`/`handle_type_tag` / `inherit_checker` 非 0/1 / `evidence.len>0 && data==NULL` → `E_INTERNAL`（`LV_REASON_INTERNAL`），失败仅递增既有 `rejected_types` 计数，不改记录/generation/视图。
- 父类型：`(parent_type_id,parent_type_version)` 必须已是注册记录（base 或 user，含 SUPERSEDED 历史版本）；未知 → `E_OUT_OF_SCOPE/MISSING_COVERAGE`。在 registry 锁内复制父记录**规范 CIC model bytes + format/encoding/len/content_hash** 后释放锁再进入统一注册路径；不接受调用方 model 字节（derived 结构本身无 model 字段）。
- 新身份：`origin=USER`、`flags=0`、沿用 `register_type` 的 USER 范围/非 base id/tag>=0x2000/非 `base.` 名/tag 不与其它 type_id 冲突等检查；成功追加记录并递增 registry generation。
- checker：
  - `inherit_checker=1`：忽略 `reg->checker`，从父记录 binding 取 checker 引用；`ts_register_type` 在锁内核对 checker 槽恰为父记录 `checker_index` 且为已 rooted 的 USER checker，否则拒绝；仍执行依赖闭包/根/版本与成员构成对应检查。父为 base 时继承 base-root checker 会被既有 USER 类型“不得绑定 base-root checker”规则拒绝（`E_OUT_OF_SCOPE/OUT_OF_SCOPE`），以保持 M1 规则与快照导入的 origin 一致性；base 父类型可用 `inherit_checker=0` + 新 USER checker 成功派生（测试覆盖）。
  - `inherit_checker=0`：`checker` 必须指向已注册 rooted USER checker，且按 `register_type` 绑定到新 `(type_id,type_version)`；复用父 checker 但身份不匹配 → `E_TYPE_MISMATCH/TYPE_MISMATCH`。
- 其余治理：CIC 模型经 `ts_judge_model_ex` 以同一固定点 judge/同一预算重判（LEGAL 才成功；PROBLEM→`E_TYPE_MISMATCH`，UNDECIDABLE/缺 decider→`E_UNJUDGED` 并保留 reason/budget）；scope/composition/ownership 完整性；成员链必须已注册、非自引用、覆盖 checker 根 base 与依赖绑定类型；确定性内容哈希（新身份参与）；compiled check view 成功后才发布类型槽；父记录/base 根不修改。
- 幂等/冲突：同 `(type_id,type_version)` 同内容（内容哈希相同）返回 `LV_OK`（无新增 generation/记录/视图）；异内容 → `E_TYPE_MISMATCH/VERSION_MISMATCH`。容量不足沿用 `E_POOL_FULL/CAPACITY` 与既有失败回滚。
- `evidence`：只做非空 data 基本校验，不保留调用方指针；类型记录无 evidence 字段，快照/记录中不持久化（CIC evidence triple 仍来自真实判定）。
- 零状态回滚：所有失败路径均发生在发布前；`ts_register_type` 发布时若视图编译失败会恢复 generation、释放 model、清槽；测试断言失败前后 `type_count/checker_count`、规范导出字节一致。

### 2.3 `lvmps_type_snapshot_first_diff` 与 `compare_snapshot`

- `lvmps_type_snapshot_first_diff`（type_snapshot.c 行 667）：无状态/无分配；保留调用方 `struct_size`/`flags` 输入并清空填全部输出；NULL `out` 或非零长度却 NULL 的 `a`/`b` → `LV_E_INTERNAL`，其余 `LV_OK`。`common_prefix`=首个不同字节下标/较短长度；`equal`=字节全等；`kind`=EQUAL（offset 0）/CONTENT（offset=common_prefix）/LENGTH（offset=较短长度）；`anchor_hash`/`current_hash`=各自全串 FNV-1a 64；`anchor_snapshot_hash`/`current_snapshot_hash`=0；`reserved`=0。
- `snap_validate_anchor`（行 717）：按 LVMPS-TS 容器结构校验：长度 64..MAX、magic、format/schema/contract、reserved flags=0、checker/type 计数上界、`payload_len==len-64`、`payload_hash`、`snapshot_hash`。magic/长度/计数/长度字段不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH` + `snapshot.malformed`；版本不符 → `E_TYPE_MISMATCH/VERSION_MISMATCH` + `snapshot.version`；哈希不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH` + `snapshot.hash`。
- `ts_compare_snapshot`（行 774）：先校验活性/参数/anchor，再调用与 `export_snapshot` **完全共用**的 `snap_export_payload` + `snap_build_container` 重导出当前 registry 规范字节（不读写视图、不改 registry/generation），再调用纯 helper 比对；成功 `LV_OK` 并补 `anchor_snapshot_hash`（已校验的 anchor 头值）与 `current_snapshot_hash`（当前 info.snapshot_hash）。`out==NULL`/`struct_size` 非 0 且非 sizeof/`flags!=0`/`anchor.ptr==NULL && len>0` → `E_INTERNAL` + `snapshot.args`，输出不变；未初始化/不活动实例 → `E_NOT_READY/NOT_READY`。
- 等价性：未变 registry 重导出的 `anchor_len/current_len`、FNV、容器 snapshot_hash 与 `export_snapshot` 全等；真实派生注册后 generation 先变，首个差异字节为 header offset 24，`compare_snapshot` 精确报告；将 anchor 导入全新真实 registry 后重导出逐字节等于 anchor，`compare_snapshot` 得 `equal=1`。
- 与 M6b recovery：未改 `src/v111/kernel/recovery/**`；`compare_snapshot` 的首差异语义/字节序与 recovery 现有 `lvmps_recovery_bytes_equal` 对齐（0-based，前缀取较短长度），可供后续/独立验证按需调用，不重开其写区。

### 2.4 内部 type 服务实例查找（对接 m10-assembly）

- 头：`src/v111/internal/type/type_service_lookup.h`（轻量，非公共 include/lvmps）；符号：`lvmps_type_service_lookup(const lv_cell_core *cells, const lv_gate *gate, const lv_type_system_ops **out_ops, lv_diag *diag)`（type_system.c 行 2457）。
- 实例在 `lvmps_type_plugin_init` 成功 add hook 并置 active 后登记；`lvmps_type_plugin_fini` 先失活、再从全局表摘除。lookup 在全局互斥锁下按 `(env->cells, env->gate)` 精确匹配活动实例：恰 1 个 → `LV_OK` 且 `*out_ops=&state->ops`；0 个或多于 1 个/非活动 → `LV_E_NOT_READY/LV_REASON_NOT_READY`；`cells`/`gate`/`out_ops` 为 NULL → `LV_E_INTERNAL`；失败路径 `*out_ops=NULL`。不返回半初始化/已 fini 实例，不修改 registry/视图。
- 多实例测试：两个真实 env 各自解析到自己 ops（ctx 不同）；错配 cells/gate 失败关闭；fini 后该实例不可解析而存活实例仍可解析。m10-assembly 已在 `assembly_verify.c` 接入并确认其 `v111-build` RC=0。

## 3. 验证证据（WSL Ubuntu，2026-12-20）

环境：`wsl.exe -d Ubuntu`，Linux 6.18.33.2-microsoft-standard-WSL2 x86_64，`cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；独立构建目录 `/var/tmp/lv-mps-m10-type-official`。

| # | 命令（要点） | 结果 |
|---:|---|---|
| 1 | `cc <V111_CFLAGS> -Iinclude -Isrc/v111 -Iexternal/level-cic-kernel/src -fsyntax-only` 对 type_system.c / type_snapshot.c / type_view.c / type_retire.c | 4/4 RC=0 |
| 2 | 对 2 个新 unit、4 个新 negative、1 个新 adversarial 源做同 flags `-fsyntax-only` | 7/7 RC=0 |
| 3 | `make BUILD=/var/tmp/lv-mps-m10-type-official -j8 v111-build` | RC=0；生成 `liblvmps_v111.a`（含 assembly 对 lookup helper 的接线） |
| 4 | `make BUILD=/var/tmp/lv-mps-m10-type-official -j8 v111-check` | RC=0；`contract-check PASS: 179 checks`；`headers PASS: 53 public headers ... required set (53)` |
| 5 | `make BUILD=/var/tmp/lv-mps-m10-type-official -j8 v111-unit > unit.log` | 121/124；`PASS unit/m10_type_derived_snapshot_test (12ms)`、`PASS unit/m10_type_service_lookup_test (4ms)`；3 个失败均为 `m10_a1_real_test`/`m10_a1_retain_test`/`m10_a1_unknown_test`（A0 `update.args`，属 m10-a1 lane，不在本 WP 写区） |
| 6 | `make ... v111-negative > neg.log` | 210/211；4 个新负例均 `PASS ... exit=1 reason=... side_effect=0`；唯一失败 `neg_m10_a1_legacy`（A1 lane） |
| 7 | `make ... v111-adversarial > adv.log` | 61/62；`PASS adversarial/adv_m10_type_snapshot_diff exit=0`；唯一失败 `adv_m2_type_snapshot_atomicity`（见 §4 残余：既有并发导出测试的 size-query/二次导出窗口竞争；baseline 对照亦复现） |
| 8 | 定向重跑新测试（官方 archive 或 patched archive） | `m10_type_derived_snapshot_test` 47/47；`m10_type_service_lookup_test` 11/11；`adv_m10_type_snapshot_diff` 6/6；4 负例全部协议通过 |
| 9 | M1/M2 类型回归定向（独立 archive 重编 4 个 type 对象） | `m1_type_cic_binding_test`/`m1_type_hook_test`/`m1_type_multi_instance_test`/`m1_type_registry_test`/`m2_type_ownership_test`/`m2_type_snapshot_test`/`m2_type_views_test` 7/7 PASS；10 个 M1/M2 type 负例全部正确协议退出 1；`adv_m2_type_view_race` PASS；`adv_m2_type_snapshot_atomicity` 定向运行多次中多数 PASS、偶发 1 次失败（同 §4） |
| 10 | `bash scripts/check-ascii.sh` | `OK ascii: 192 files` |
| 11 | `git diff --check -- src/v111/kernel/type src/v111/internal/type` | 无输出（通过） |

补充：新 unit 详细断言包含：API=3 且 `_M2=2`、旧 ops 在、新 ops 非 NULL；真实 parent pair → anchor A 规范容器；equal comparison 全字段；纯 helper 内容/长度/空串/NULL；派生成功且父记录/base 不变、type_count+1/checker_count 不变、model 字节等于父、view VALID、经真实 gate 调起继承 checker；B 导出 generation+1 且 exact first diff offset=24；幂等、冲突 `VERSION_MISMATCH` 零变更；显式新 USER checker 成功、复用父 checker 作为显式 checker 失败；base 父类型 + 新 checker 成功、base 父类型 inherit=1 失败；7 类注册负例零状态；坏参数 5 类；CIC UNDECIDABLE/PROBLEM wrapper 失败关闭且恢复后成功；真实新 env 导入 anchor 后重导出逐字节相同且 compare equal。

## 4. 未覆盖 / 残余 / 风险

1. **独立验证未执行**：本报告仅实现侧测试；C3 要求的真实第二合法 registry 首差异正例需由独立验证方仅用公共头+真实库/插件复跑（正例：真实用户类型经 `register_derived_type` 构造 B；`compare_snapshot` 得精确 offset；导入回放 equal）。实现侧测试不替代独立证据，不宣称 MPS-14/42 整项通过。
2. **既有 M2 并发导出测试偶发失败（task-97 已定位并修复对应测试）**：`adv_m2_type_snapshot_atomicity` 的 `concurrent_exports_consistent_and_valid` 在并发注册时，其 `m2ty_export` helper 先 size-query 再 malloc 再二次 export；若两次调用间 registry 增长，第二次按契约返回 `E_ARENA_FULL` 且 `out.len` 更新为新所需大小，helper 未重试而判失败。task-97 已在 adv 测试内以 `adv_export_retry` 按契约处理 `E_ARENA_FULL`；详见 §6。`tests/v111/unit/m2_type_test_util.h` 的通用 `m2ty_export` 仍为单次重试（不在 task-97 写区），建议 owner 后续统一加固。
3. **recovery 未重跑/未接线**：未运行 M6b recovery 全量（属其他写区）；`compare_snapshot` 未接入 `recovery_service.c`，仅语义对齐并可供调用。
4. **容量上限路径未在新增测试中打满**：派生注册的 `E_POOL_FULL/CAPACITY` 复用 `ts_register_type` 已有发布前容量检查；未构造 128 条类型填满测试（M2 既有类型/视图容量测试覆盖，独立验证可补）。
5. **继承 checker 的退役交互**：继承的 checker 仍绑定祖先 `(type_id,type_version)`；`register_derived_type` 允许父为历史/派生记录，不修改 checker 记录。`retire_type`/`retire_checker` 与派生记录同时存在时的 live-ref/退役约束由 M3 retire guard 判定，本 WP 未新增专项测试，留 WP-16/17/18 联调。
6. **anchor 语义校验范围**：`compare_snapshot` 按冻结契约校验容器头/长度/双哈希（magic/format/schema/len/hash）；不重新解析 payload 语义、不导入 anchor。若 anchor 为 hash 合法但 payload 语义非法容器，比较仍按字节给出首差异；结构合法性以 `import_snapshot` 为准。
7. **未执行完整 `v111-test`**：`v111-test` 由 lead/集成跑；本 WP 运行了 `v111-build`/`v111-check`/三个套件（其中其他 lane 的失败见 §3）及定向测试。未提交、未 push。

## 5. 给 lead / verifier 的交接

- 公共入口：`lv_type_system_ops.register_derived_type`、`lv_type_system_ops.compare_snapshot`、`lvmps_type_snapshot_first_diff`（符号已在 `liblvmps_v111.a`，`-rdynamic` 可解析）。
- 内部对接：`#include "internal/type/type_service_lookup.h"` → `lvmps_type_service_lookup(cells,gate,&ops,&diag)`；已由 m10-assembly 接入。
- 独立验证建议直接复跑：`make BUILD=<独立目录> v111-check`、定向 `m10_type_*` 与 `v111-test`；C3 正例使用真实 base roots + 真实 USER parent type（模型由现有合法注册产生）→ `register_derived_type` → B 导出 → `compare_snapshot(A)`；再以全新真实 env 导入 A 验证 equal。
- 本代理完成后通知 lead/m10-assembly 并 complete task-82；未执行 commit。

## 6. task-97：并发 flake 排查与修复（2026-12-20）

### 6.1 复现（同一冻结库 SHA）

- 复现库：`/var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111/liblvmps_v111.a`，SHA-256 `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`（与 `audit/verification/v111/M10/freeze-sha-final6.txt` 一致）；测试二进制为 final6-02 BUILD 中的原产物（10:53）。
- m0-m1-verifier 原始证据：`audit/verification/v111/M0/m10-4-flaky-evidence/`（`isolated-v111-test-make-attempt02-build.log` 第 825 行 view_race fail；`isolated-adversarial-snapshot-atomicity-fail.log` 第 36 行 snapshot fail）。
- 单独顺序跑 30 次（`/var/tmp/lv-mps-lead-final6`：两测试均 0/30）不复现；在**16 路并行**同库压力下 120 次/测试复现：
  - `adv_m2_type_snapshot_atomicity`：**4/120 fail**，失败行 `concurrent_exports_consistent_and_valid: valid=0 seen=1 errors=0 exports=60`。
  - `adv_m2_type_view_race`：**14/120 fail**，失败行 `race_outcomes_only_ok_or_stale: success=0 stale=60 other=0 badreason=0 violations=0`。
- 因此 flake 与 CPU 调度/并发增长窗口相关，确属测试侧脆弱性扩展；没有发现 type 实现状态破坏（见 6.2/6.3）。

### 6.2 `adv_m2_type_snapshot_atomicity` 根因与修复

- **根因（测试 helper 使用不符合 size-query 契约）**：`m2ty_export`（`tests/v111/unit/m2_type_test_util.h`）只做“cap=0 size-query → malloc → 二次 export”一次流程。测试主线程在并发注册（`conc_worker` 注册 10 对 checker/type）时调用它；两次 export 之间 registry 可合法增长，第二次 `export_snapshot` 按冻结契约返回 `E_ARENA_FULL/CAPACITY` 并把 `out.len` 设为新的所需大小。`m2ty_export` 未处理第二次 `E_ARENA_FULL`，直接返回错误，测试把 `ee != LV_OK` 记为 `all_valid=0`；并非导出的快照内容/数量校验失败。
- **证据**：对测试副本加打印后 16 路压力复现，输出 `DBG snapshot export fail i=0 ee=E_ARENA_FULL b=(nil) bl=0`（80 次压测失败 1 次）；未出现 `DBG counts` 行（header 计数条件从未触发）。实现侧 `export_snapshot` 在 `snap_export_payload` 持锁得到一致 payload，cap 不足时按契约只填 `out.len` 并返回 `E_ARENA_FULL`，没有半写/半导出。
- **修复（仅对应测试）**：在 `tests/v111/adversarial/adv_m2_type_snapshot_atomicity.c` 增加局部 `adv_export_retry`：循环（上限 32 次）调用 `export_snapshot`；仅当返回 `E_ARENA_FULL` 且 `out.len` 在 `1..LVMPS_TYPE_SNAPSHOT_MAX_BYTES` 时按新 `out.len` 重新分配并重试；其它错误、非法/零长度一律原样返回；每次重试都是新的完整规范快照。原有容器校验（magic/format/schema/长度/双哈希）、计数区间校验、原子性/导入回放断言全部保留，未改类型实现、未弱化断言。
- **修复后**：同冻结库上 16 路并行 120 次 **0/120 fail**；32 路并行 100 次 0/100；顺序 50 次 0/50；单 CPU 顺序 30 次 0/30；单 CPU 32 路并行 40 次 0/40。单次输出 `passed=9 failed=0`。

### 6.3 `adv_m2_type_view_race` 根因与修复

- **根因（测试 liveness 同步不足导致 worker 饥饿，不是 view 状态竞态）**：原测试主线程做 40 轮 invalidate→revalidate；仅在第 1 轮且 `observed==0` 时自旋等待 worker 看到 stale，之后每轮立刻 revalidate→下一轮 invalidate，不再给 worker 落在 VALID 窗口的机会。高 CPU 争用下 worker 只在主线程被抢占的 stale/重判窗口运行，60 次调用全部得到 `E_CONSTRAINT_CHANGED`（`success=0 stale=60`），而实现侧视图状态与计数正确：verifier 原始失败日志中 `race_cycles_completed`、`snapshot_independent_of_views`、`final_gate_admission_after_race`、`final_view_valid_and_stats_consistent` 全部 PASS，仅 `race_outcomes_only_ok_or_stale` 的 `success>=1` liveness 前提失败（同一次失败日志实见）。
- **证据**：16 路并行 120 次复现 14 次，全部为 `success=0 stale=60 other=0 badreason=0 violations=0`，其它断言均 PASS；顺序 30 次 0 fail。未出现 stale 原因/计数不一致（`state_rejects == stale`）或 final gate 失败。
- **修复（仅对应测试，保留全部断言并加强同步）**：在 `tests/v111/adversarial/adv_m2_type_view_race.c`：
  - 增加有界等待 `race_wait_at_least`（`clock_gettime(CLOCK_MONOTONIC)` + 100us `nanosleep`，上限 `RACE_WAIT_MS=5000ms`，超时返回 0 并使测试失败，不静默通过）；
  - 前 2 轮每轮：invalidate 后等待 `stale` 计数实际 +1，revalidate 后等待 `success` 计数实际 +1，保证 VALID 窗口确实被 worker 观察到；其余 38 轮保持原样不等待，使 invalidate 仍与在途 admission 竞争；
  - worker 仍为 60 次调用上限（`RACE_INVOKES=60`，低于 gate ticket 池上限 64 与 handle 表 512），每次调用后 5ms `nanosleep` 让出 CPU，避免主线程等待期间 worker 一次性耗尽调用预算；
  - 原 `race_cycles_completed`、`snapshot_independent_of_views`、`race_outcomes_only_ok_or_stale`（仍要求 success>=1、stale>=1、other==0、bad==0、viol==0）、final gate、最终 stats 一致断言全部保留；新增 `race_stale_and_valid_windows_observed` 断言等待窗口全部成功，单次输出 `passed=8 failed=0`。
- **修复后**：同冻结库 16 路并行 120 次 **0/120 fail**；32 路并行 100 次 0/100；顺序 50 次 0/50；单 CPU 顺序 30 次 0/30；单 CPU 32 路并行 40 次 0/40。

### 6.4 修复后产物与残余

- 修复后测试二进制（对冻结 `liblvmps_v111.a` SHA `85f461b0…18a3` 重新链接，未改实现库）：`adv_m2_type_snapshot_atomicity` SHA-256 `053f4decf68f3485fb4cae25e4a59c816fc87a688d40982198f488cd56d93cf1`；`adv_m2_type_view_race` SHA-256 `71f7741d9a7b69c5f2ef962ae9854ff4363dc6c908f0f1689c0407b2e9219fed`（构建目录 `/var/tmp/lv-mps-m10-type-flake-fix`）。
- 类型实现（`src/v111/kernel/type/**`、`src/v111/internal/type/**`）在 task-97 中**无需改动**；task-82 产物与 API 语义不变。
- 残余（不在 task-97 写区）：`tests/v111/unit/m2_type_test_util.h` 的 `m2ty_export` 仍是单次重试；当前只有 `adv_m2_type_snapshot_atomicity` 在并发注册期间调用它，已在该测试内修复。建议 lead 后续将该 helper 统一改为按 `out.len` 重试，以免未来新增并发导出测试复踩。
- 未改 verifier 冻结证据目录/冻结库；未提交；建议用新测试重新冻结后重跑 M0 P06 / v111-test。

