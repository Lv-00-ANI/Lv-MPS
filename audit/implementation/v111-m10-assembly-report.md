# lv-MPS M10 WP-08 装配 stage 8/9 深层核验实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-81 / M10.WP-08（owner: m10-assembly） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | 实现与实现侧测试完成；已按独立验证首轮 3 个真实缺陷重开修复（§5），待独立验证复签 |
| 依据 | AGENTS.md；D13 v1.11；P-013；`v111-m10-gap-plan.md` §4 C2 / §7 WP-08；`v111-m10-decisions.md` C2；`v111-m10-contract-review.md` D-4/D-5；`include/lvmps/kernel/assembly.h`（冻结）；m10-type 提供的 `internal/type/type_service_lookup.h` |
| 写区 | `src/v111/kernel/assembly/**`、`src/v111/internal/assembly/**`、`tests/v111/{unit,negative,adversarial}/*m10_assembly*`、本报告；经 lead 明确裁定扩写：`src/v111/internal/protocol/service_registry.{h,c}`、`src/v111/kernel/auth/auth_service.c`、`src/v111/kernel/modes/modes_service.c`、`src/v111/kernel/disposal/disposal_host.c` 的最小实例键 lookup/注册，以及 `tests/v111/unit/m3_assembly_test*.{c,h}` 按 D-5 适配。未改公共头、Makefile、scripts、harness、旧树、`external/`、D13；未提交 |

## 1 交付摘要

1. **stage 8 真实五维核验**：`asm_stage8` 对每个 admission 获取 `lv_assembly_verify_report`（TYPE/AUTH/DISPOSAL/MODE/CONSTRAINT），仅当规范化后全部 READY/NOT_APPLICABLE 才编译并安装 allow view 与写 gate tuple；任一失败具名 status/reason/diag.detail=`assembly.binding`，反向撤回本 attempt，旧 view/tuple 保留。
2. **默认 verifier（config.verifier == NULL）**：`assembly_verify.c` 通过真实服务解析并核验：type system（`lvmps_type_service_lookup` + `verify_type_pin`/`get_checker`/`resolve_root`/`get_check_view` VALID 及版本/内容/闭包字段）、真实 auth（M4 本地绑定 B 及其 AuthBinding 记录，或 M1 已安装显式内核默认快照；`lvmps_auth_service_observe_actor`）、DisposalBinding（活动 disposal host 的 store `get_binding` + 真实 binding validate；显式 KERNEL_DEFAULT 带 DEFAULT_BINDING|FALLBACK_DEFAULT；插件 provider 不可用具名）、Cell 实际 mode 与 `ModeGrant`（UNRESTRICTED 经真实 mode 服务 `cell_mode`）、constraint 服务/allow view 编译与 gate 绑定。服务缺失均为非 READY 项（失败关闭）。
3. **显式 verifier 与观察面**：`lv_assembly_service_config.verifier` 校验 api_version/struct_size/verify（非法 configure 返回 `E_INTERNAL/assembly.args`）；实现 `verify_admission`（只读预检，不安装 view/不写 tuple/不改 attempt；默认 verifier 仅编译校验 allow view，属有界服务存储）与 `get_verification`（失败/中止/完成后仍可读的存储报告）。`asm_normalize_report` 独立重算 all_ready/首失败维度，校验维度顺序、状态/status 一致性、期望版本/真实观测版本、AUTH/Type/Disposal/Constraint 非零观测；verifier 谎报 all_ready=1、READY 但观测 0 或假版本均被改为失败关闭。
4. **移除合成 auth_version=1**：gate tuple 的 `auth_version` 取报告中的真实观测值（非零）；admission.auth_version==0 采用观测值，非 0 必须精确相等；binding_gen/task_gen 不符按 BINDING_STALE 失败。协议治理记录（`asm_make_gov`）改为通过真实 auth 观测取得 `auth_version`、真实 Cell mode，不再写常量 1/RESTRICTED；无法观测则阶段失败关闭。
5. **stage 9 全量就绪才发布**：发布前对全部 entry 预检（provider RUNNING、realm、stage8 已安装且有 all_ready==1 报告、定义已注册、实现覆盖、slot 服务/槽位状态与重复 slot、内容 hash 重复、治理 actor 真实授权快照）；任一不就绪则零 entry 发布并反向撤回（含 stage8 安装）。新增 stage9 资源/槽位重复检测与全 admission 报告复核。
6. **反向撤回修复**：advance 失败调用 `asm_rollback(st,a,stage)`（包含失败阶段内部已产生的部分安装）；stage8 在 install 前捕获旧 allow binding 与旧 gate tuple，失败时 uninstall 并重新安装旧 view、恢复旧 tuple；stage 9 失败同样撤回 stage 8 并保留旧版本。
7. **真实实例键查找（lead 裁定扩写）**：扩展 `lv_host_service_kind` 为 AUTH/MODES；auth/modes 服务 create 成功后注册、destroy 注销并暴露实例键 lookup；disposal_host 增加打开 host 注册表及 `lvmps_disposal_host_lookup_binding`（按 arena 唯一 host，真实 store get_binding + provider 可用性检查）；type 服务通过 m10-type 的 `lvmps_type_service_lookup(cells, gate, &ops, &diag)`（键 cells+gate）。
8. **修复装配服务的栈未初始化缺陷**：`asm_build_def/build_group/build_impl` 中传给协议系统的栈上 struct 数组未清零，`lv_protocol_method.reserved/reserved2` 等残留导致跨 env 的 `register_definition` 报 `protocol.definition`；已对所有数组 memset 清零（不改语义，严格性不减）。
9. **旧 M3 assembly 测试适配（D-5）**：`m3_assembly_test.c`/`m3_assembly_test_util.h` 启动真实 auth 服务并为 root/prov 绑定显式内核默认授权；gate tuple 断言改为等于 auth 服务观测 auth_version（非 0 非合成）。历史 audit/verification/M3 证据未改。

## 2 修改文件清单

| 文件 | 变更 |
|---|---|
| `src/v111/kernel/assembly/assembly_service.c` | M10 C2 stage8/9、verify_admission/get_verification、报告存储/规范化、真实 gov、回退/旧版本保留、lookup 接线、栈数组清零 |
| `src/v111/kernel/assembly/assembly_verify.c`（新） | 默认五维 verifier（785 行） |
| `src/v111/internal/assembly/assembly_verify_internal.h`（新） | 默认 verifier context/原型 |
| `src/v111/internal/assembly/assembly_lookup.h`（新） | 内部 lookup/观测结构声明 |
| `src/v111/internal/protocol/service_registry.h/.c` | 新 kind AUTH=5、MODES=6 |
| `src/v111/kernel/auth/auth_service.c` | 实例注册/注销、`lvmps_auth_service_ops_for`、`lvmps_auth_service_observe_actor`（M4 B/M1 快照/绑定错误具名） |
| `src/v111/kernel/modes/modes_service.c` | 实例注册/注销、`lvmps_mode_service_ops_for` |
| `src/v111/kernel/disposal/disposal_host.c` | 打开 host 注册表、`lvmps_disposal_host_lookup_binding`、PLUGIN provider 可用性检查 |
| `src/v111/kernel/constraint/constraint_service.c`、`src/v111/internal/constraint/constraint_internal.h` | 新增 `lvmps_constraint_peek_compile`：与 compile 同校验/同规范 hash/容量检查的只读预检，不分配 view、不增计数、不改状态（§5） |
| `src/v111/kernel/cell/gate.c`、`src/v111/internal/cell/gate_internal.h` | 新增内部 `lvmps_gate_clear_versions`：失败 attempt 无旧版本时摘除该 Cell gate tuple（§5） |
| `tests/v111/unit/m3_assembly_test.c`、`m3_assembly_test_util.h` | D-5 真实授权/观测 tuple 适配 |
| `tests/v111/unit/m10_assembly_test_util.h`（新） | 真实 type/CIC/基础 checker+type/auth/mode/constraint/slots/protocol/assembly + 真实 faults 与 public-ABI 内存 binding store fixture |
| `tests/v111/unit/m10_assembly_stage8_test.c`（新） | 五维正例、auth 缺失/版本/代际、type pin 缺失/不符、disposal 缺失/代际、mode 不符、部分安装回滚与旧版本保留、stored report、UNRESTRICTED ModeGrant 合法路径 |
| `tests/v111/unit/m10_assembly_disposal_states_test.c`（新） | DisposalBinding corrupt/expired/revoked/plugin provider unavailable 真实状态 |
| `tests/v111/negative/neg_m10_assembly_{auth_missing,type_mismatch,disposal_absent,mode_mismatch,auth_version}.c`（新） | 定向负例：具名拒绝、报告、零发布/旧状态核对、精确退出码 |
| `tests/v111/adversarial/adv_m10_assembly_lying_verifier.c`（新） | 谎报 all_ready/READY 零观测/假版本/未声明 disposal、verifier 失败传播、非法 verifier 配置 |
| `tests/v111/adversarial/adv_m10_assembly_stage9_atomic.c`（新） | stage8 全过后 provider 非 RUNNING，stage9 预检拒绝、零 entry 发布、stage8 反向撤回（view+tuple 清除）、报告保留 |
| `tests/v111/unit/m10_assembly_verify_hardening_test.c`（新） | §5 三项缺陷回归：非法 NOT_APPLICABLE 全维拒绝、合法 N/A 非 OK 不升格、谎报 TYPE N/A stage8 拒绝且零发布、320 次 verify_admission 幂等零占用且后接 stage8 成功、无旧版本失败 attempt 清 tuple |

## 3 测试与证据（WSL2 Ubuntu 22.04，GCC 11.4.0）

- 环境：`wsl.exe -d Ubuntu -- bash -lc ...`；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；独立 BUILD `/var/tmp/lv-mps-m10-asm`。
- 首轮官方 `make -j8 BUILD=/var/tmp/lv-mps-m10-asm v111-build` 成功（lib SHA-256 `5771c41c...`）；重开修复后新一轮 `make -j8 BUILD=/var/tmp/lv-mps-m10-asm-r2 v111-build` 成功，RC=0，`liblvmps_v111.a` SHA-256 `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`。
- 下表中的所有测试均在 r2 最终官方归档上重新编译/运行通过（旧 5771 归档仅保留为首轮证据）。

| 测试 | 结果 |
|---|---|
| `unit/m10_assembly_stage8_test.c` | PASS，61 checks / 0 failed，RC=0 |
| `unit/m10_assembly_disposal_states_test.c` | PASS failures=0，RC=0 |
| `unit/m10_assembly_verify_hardening_test.c`（重开新增） | PASS failures=0，RC=0（320 次预检；非法 N/A 全维拒绝；tuple 清除） |
| `unit/m3_assembly_test.c`（适配后） | checks=64 failed=0，RC=0 |
| `negative/neg_m10_assembly_auth_missing.c` | exit=32 reason=E_NOT_READY，LVMPS-NEG-RESULT 正常，RC=32 |
| `negative/neg_m10_assembly_type_mismatch.c` | exit=33 reason=E_TYPE_MISMATCH，RC=33 |
| `negative/neg_m10_assembly_disposal_absent.c` | exit=32 reason=E_NOT_READY，RC=32 |
| `negative/neg_m10_assembly_mode_mismatch.c` | exit=31 reason=E_OUT_OF_SCOPE，RC=31 |
| `negative/neg_m10_assembly_auth_version.c` | exit=43 reason=E_CONSTRAINT_CHANGED，RC=43 |
| `negative/neg_m3_assembly_{bad_config,conflict_definition,missing_admission}.c` | 退出码/具名原因符合声明（31/33/32），RC 对应 |
| `adversarial/adv_m10_assembly_lying_verifier.c` | PASS failed=0，RC=0 |
| `adversarial/adv_m10_assembly_stage9_atomic.c` | PASS failed=0，RC=0（含 view 与 gate tuple 清除断言） |
| `adversarial/adv_m3_assembly_concurrent_begin.c` | PASS，RC=0 |

命令为直接 `gcc` 编译/链接（`-Wl,--whole-archive liblvmps_v111.a libcic.a --no-whole-archive -rdynamic` + CPython embed libs）；测试均真实启动 type/CIC/auth/mode/constraint/slots/protocol/assembly 服务。`scripts/check-ascii` 等价检查对全部本 lane 新/改文件为 ASCII_OK。

## 4 能力边界、残余与未覆盖

1. **独立验证未执行**：本报告仅为实现侧自测，不关闭 MPS-43/04/47/41/42/45/49 整项或任何 G 门；独立探针须在冻结树新 BUILD 复跑。
2. **AUTH M4 高级状态的实现侧真实用例**：默认 verifier 已接入 `lvmps_auth_service_observe_actor`（M4 B + 真实 AuthBinding resolve，支持 user-plugin/expired/revoked/corrupt/provider-unavailable 映射到具名 status/reason），实现侧单测覆盖 M1 快照正例/缺失/版本/代际；M4 provider binding 绑定、过期、撤销、损坏的完整真实用例未在本 lane 单测中构造（依赖 M4 模型/provider 夹具），建议独立验证方优先覆盖并与 lead 的 `m10-auth-unit-gaps` 对齐。
3. **UNRESTRICTED 完整 stage8 发布**：MODE 维已通过真实 `ModeGrant`+`cell_mode` 验证 READY（`verify_admission` 正例）；但冻结 constraint 服务的 `install` 仍按 M1 仅接受 RESTRICTED Cell，因此 UNRESTRICTED 的 assembly 在 stage8 的 CONSTRAINT 安装处会失败关闭（不会部分发布）。这是 M4 约束覆盖与 M1 constraint ABI 的既有边界，非本任务可改；独立验证若要求 UNRESTRICTED 全流程发布，需要 lead 裁定 WP-16 协调 constraint/mode 接口。
4. **默认 verifier 预检副作用（已修复）**：首轮 verify_admission 的 CONSTRAINT 校验会调用 constraint `compile` 占用视图槽；重开后已改为 `lvmps_constraint_peek_compile` 只读预检（与 compile 同校验/同 hash/容量检查，不分配 view、不增计数），320 次连续预检后 constraint stats 不变且 stage8 仍可成功（见 §5）。
5. **全量 make 构建**：最终 `v111-build` 已在本 BUILD 通过；全量 `v111-test`（含其他 lane 用例）未在本 lane 执行，需 lead 在冻结快照复跑（本报告新用例与 m3_assembly 已单独通过）。
6. 未提交、未推送；旧树、external、D13、公共头、Makefile/scripts/harness 未修改。

## 5 独立验证首轮缺陷修复（重开 task-81）

首轮独立验证给出 139 pass / 9 fail / 2 blocked；本 lane 针对其中 3 个实现真实缺陷修复如下：

### 5.1 NOT_APPLICABLE 严格化
- **缺陷**：`asm_normalize_report` 曾把任意 `NOT_APPLICABLE` 视为 ok，且将 N/A + 非 OK 强改为 LV_OK；`verify_admission` 因而可被谎报 AUTH/TYPE(有 pin)/DISPOSAL(已声明)/MODE/CONSTRAINT 为 N/A 而返回 all_ready=1；stage8 可凭 TYPE N/A 成功安装并发布 type_version=0。
- **修复**：仅当 admission 真正不要求该维度时 N/A 合法：TYPE 仅当 `type_pin.type_id==0`；DISPOSAL 仅当 `disposal_version==0`；AUTH/MODE/CONSTRAINT 始终必需。合法 N/A 还需 status==LV_OK、reason==NONE、expected/observed_version==0，清除 REQUIRED 标志并在 `item.diag.location` 写判据（`not_applicable.type_pin_absent` / `not_applicable.disposal_undeclared`）。任何必需/已声明维度的 N/A 改为 `UNDECIDABLE` + 具名非 OK 状态/原因（fail closed）；合法 N/A 的非 OK 状态原样保留为失败，绝不升格为 OK。其他状态下 READY 且观测版本不符/为零仍被拒绝。
- **测试**：`m10_assembly_verify_hardening_test.c::test_na_lying_verifier` 逐维谎报 N/A 全部拒绝；合法 N/A 非 OK 状态不升格；谎报 TYPE N/A（有 pin）的 stage8 失败且无 view/tuple。

### 5.2 失败 attempt 的 gate tuple 清除 / 旧版本恢复
- **缺陷**：回滚仅 uninstall allow view；当 admission 之前没有旧版本时，首个 admission 已写入的 gate version tuple 未清除，`lvmps_gate_get_versions` 仍返回 LV_OK。
- **修复**：新增内部 `lvmps_gate_clear_versions`（gate.c/gate_internal.h），控制面持锁从版本链摘除该 Cell 节点，幂等、不分配；`asm_rollback` 在 admission 无旧 allow binding 时 uninstall + 清 tuple；有旧版本时保持原逻辑重新安装旧 view 并恢复旧 tuple（view_epoch 用新绑定值、constraint_version 保留）。stage8 安装后的即时失败清理也按无旧版本清 tuple/有旧 tuple 恢复处理。`adv_m10_assembly_stage9_atomic` 与新 hardening 测试均断言失败 attempt 后 view 与 tuple 都不存在。
- **测试**：`test_failed_attempt_clears_tuple`（两 admission，第二失败，第一无旧版本：view 与 tuple 均须 E_NOT_READY）；旧版本保留仍由 `test_partial_rollback`/`test_auth_failures` 覆盖。

### 5.3 verify_admission 纯预检 / 多次幂等
- **缺陷**：默认 verifier 在 verify_admission 中调用 constraint `compile`，每次占一个 view 槽；约 226 次后 E_POOL_FULL/assembly.binding。
- **修复**：新增 `lvmps_constraint_peek_compile`（constraint_service.c / constraint_internal.h），与 compile 使用同一校验、规范排序/内容 hash、view 表与 entry pool 容量检查，但只读加锁、不发布 view、不写 entry_pool、不增任何 stats。`lvmps_assembly_verify_env.precheck_only` 仅在 `asm_verify_admission` 默认 verifier 路径置 1；默认 verifier 的 CONSTRAINT 维在该模式调用 peek，stage8 仍调用真实 compile 并在 all_ready 后安装。`verify_admission` 其他四维均为只读查询/观测，无状态变更。
- **测试**：`test_precheck_idempotent` 连续 320 次 verify_admission 全部 LV_OK/all_ready=1，constraint `views_compiled/installed_views/checks` 前后相同、get_binding 仍未安装；随后同一 assembly 的 stage8 成功并写入真实 tuple。

### 5.4 说明与残余
- 首轮独立验证提到的旧 M3 独立 P03 stage3 因 fixture 无 parent auth 快照失败属 D-5 新语义预期（带 parent M1 快照的 P06 8/8 通过），本 lane 未改旧独立探针/证据。
- 其他首轮失败/阻断项未在本次 lead 指派中列明；如仍有与本 lane 相关失败，请 verifier 提供具体项。M4 高级 auth 真实用例与 UNRESTRICTED 全流程限制同 §4。
