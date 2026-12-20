# v1.11 M10 WP-11 任务角色修复报告（G-28-1：lv_task_spec.roles）

- 日期：2026-12-20
- 任务：task-86（M10.WP11 / G-28-1）；独立验证方：m10-mps28-22-verifier（task-77）
- 状态：实现与实现侧测试已完成，待 lead 审查与独立验证 signoff；**未提交**
- 依据：D13 v1.11 §17.1、§17.4、§6、MPS-28、T5 §3.4；`audit/verification/v111/M10/wp11-12/GAP-ANALYSIS.md` G-28-1/G-28-3/G-28-4；lead 裁定（追加字段、不新增 in-place 角色变更 API）

## 1 变更范围

只修改本任务写区内的文件；未改其他公共头、旧树、`external/`、D13，未提交。

| 文件 | 摘要 |
|---|---|
| `include/lvmps/kernel/lifecycle.h` | `lv_task_spec` 末尾追加 `uint32_t roles`；新增 `LVMPS_TASK_SPEC_V1_SIZE`（旧布局大小，等于 `offsetof(lv_task_spec, roles)`，本 ABI 为 248）；补充 ABI/错误映射与角色语义注释：合法位集合 `LVMPS_ROLE_MASK`、零值/旧调用默认 `LVMPS_ROLE_TASK`、结果始终包含 `TASK`、未知位 `E_INTERNAL`/`lifecycle.args`、roles 仅结构前提/观察位非权限、角色固定于 Cell 创建（角色变化=新 Cell 身份）。 |
| `src/v111/kernel/lifecycle/lifecycle_task.c` | `create_task` 接受当前 `sizeof(lv_task_spec)` 或 `LVMPS_TASK_SPEC_V1_SIZE`；旧 struct_size 不读取 `roles` 字段，按 0 处理；新调用者校验 `roles & ~LVMPS_ROLE_MASK == 0`（在加锁/建 Cell/占任务槽之前，失败无任何副作用）；`task_roles = requested | LVMPS_ROLE_TASK`；`cspec.roles = task_roles`。其余创建/计划/生命周期逻辑不变。 |
| `tests/v111/unit/m10_task_roles_test_util.h` | 新测试辅助头：真实 arena/handles/CellCore/fault log/gate/lifecycle + 真实 `protocol_system`（同 CellCore/realm）；测试用独立 auth gate（真实 `lv_gate`，AUTH hook 可控）与实例创建/发布封装；无桩。 |
| `tests/v111/unit/m10_task_roles_test.c` | 正例/并发/失败关闭测试（64 项检查）：旧布局 pin、默认 TASK、显式 `PROTOCOL_INSTANCE` 任务经真实 `protocol_system.create_instance` 成功并可 publish、全 mask 组合、旧 struct_size（尾随垃圾不读）、非法 struct_size、未知角色位零副作用、roles 不替代 gate 绑定/AUTH hook（缺失/允许/拒绝对照）、额外角色不改变 mode/quota/父关系/独立停止边界、8 线程并发（混合合法/非法 roles）。 |
| `tests/v111/negative/neg_m10_task_roles_unknown_bits.c` | 负例：`roles = PROTOCOL_INSTANCE | (1u<<10)` → `E_INTERNAL`/`LV_REASON_INTERNAL`/`lifecycle.args`，无 Cell、无任务槽、计数/子节点不变；首行声明 `reason=E_INTERNAL exit=1 side_effect=0`。 |
| `tests/v111/negative/neg_m10_task_roles_protocol_scope.c` | 负例：默认 TASK 任务调用 `protocol_system.create_instance` → `E_OUT_OF_SCOPE`/`protocol.scope`，实例计数不变；首行声明 `reason=E_OUT_OF_SCOPE exit=1 side_effect=0`。 |
| `tests/v111/adversarial/adv_m10_task_roles_no_smuggle.c` | 对抗：子任务不隐式继承父任务 roles（默认仅 TASK；显式申请才可承担协议实例）；旧 struct_size 尾随有效/非法位不能夹带角色；非法 mask 不部分生效且不泄漏 Cell/槽/子节点；全角色任务缺 AUTH hook 仍被 gate 拒绝（0 回调）；8 线程合法/非法混合并发后计数精确且每个 PI 任务可真实成为协议实例。 |

## 2 行为契约（修复后）

| 输入 | 结果 |
|---|---|
| `struct_size = sizeof(lv_task_spec)` (256)，`roles = 0` | `LV_OK`；任务 Cell roles = `LVMPS_ROLE_TASK`（默认） |
| `struct_size = sizeof(lv_task_spec)`，`roles` 为 `LVMPS_ROLE_MASK` 内任意位集合 | `LV_OK`；roles = `roles | LVMPS_ROLE_TASK`（显式请求不能去掉 TASK） |
| `struct_size = LVMPS_TASK_SPEC_V1_SIZE` (248，旧调用者) | `LV_OK`；不读取 `roles` 字段；roles = `LVMPS_ROLE_TASK`；尾随字节（若存在）被忽略 |
| `struct_size` 为其他值（含 0、248±非对齐、sizeof+4 等） | `LV_E_INTERNAL` / `LV_REASON_INTERNAL` / `lifecycle.args`；无 Cell/任务槽/计数副作用 |
| 新 struct_size 且 `roles & ~LVMPS_ROLE_MASK != 0` | `LV_E_INTERNAL` / `LV_REASON_INTERNAL` / `lifecycle.args`；拒绝发生在加锁与任何 Cell/槽分配之前，无副作用 |
| 任务携带 `LVMPS_ROLE_PROTOCOL_INSTANCE` 后调用 `protocol_system.create_instance` | 满足结构前提，可成功构造并 publish（仍受 governance 校验）；默认仅 TASK 的任务仍被 `E_OUT_OF_SCOPE`/`protocol.scope` 拒绝 |
| 任意 roles 组合（含 `LVMPS_ROLE_MASK` 全位） | 不授予任何权限：gate 仍要求该 Cell 自己的版本绑定与 AUTH hook 判定；缺失/拒绝时 0 回调；mode、quota、parent/owner、独立 effect/stop 边界不变 |
| `get_task` / `get_info` / CellCore `get` 观察 | 均返回实际 Cell roles（含自动 TASK 与显式附加位）；销毁后不再以 roles 为观察依据 |

语义边界：roles 是结构前提与观察位，不是授权；本修复不新增任何 in-place 角色授予/修改 API，角色变化仍等于新 Cell 身份（G-28-2 的裁定口径）。未改 `protocol_system` 的 `PROTOCOL_INSTANCE` 位检查（G-28-3：由公共头注释明确其“结构前提非权限”含义）。

## 3 验证证据

环境：WSL2 Ubuntu，GCC 11.4.0，CPython 3.10；仓库 HEAD `4963737` 加上多代理未提交工作树（本报告只对上述写区文件负责）。

| 检查 | 命令（仓库根，WSL） | 结果 |
|---|---|---|
| v1.11 库构建 | `make -j8 BUILD=/var/tmp/lv-mps-task-roles v111-build` | 退出 0；生成 `liblvmps_v111.a`（含本修复） |
| 公共头自包含 | `bash tests/v111/harness/check-headers.sh` | PASS：53 个公共头独立编译通过 |
| 契约检查 | 直接以 Makefile 同口径 flags 编译 `tests/v111/harness/contract_check.c` 并运行 | PASS：179 checks |
| ASCII 检查 | `bash scripts/check-ascii.sh` | OK：192 files |
| 新测试（官方 runner 协议校验） | 以临时 mini-root 经 `python3 scripts/run-v111-tests.py --suite all --root <miniroot> --build <minibuild>/v111 --timeout 60` 运行本任务 4 个测试 | `summary suites=unit:1/1,negative:2/2,adversarial:1/1 total=4 passed=4 failed=0`（退出 0） |
| 现有 lifecycle 回归 | 直接编译/运行 `tests/v111/unit/m3_lifecycle_core_test.c` | `passed=57 failed=0` |
| 现有 lifecycle END/transfer 回归 | 直接编译/运行 `tests/v111/unit/m3_lifecycle_end_transfer_test.c` | `passed=61 failed=0` |
| 现有 lifecycle retire 回归 | 直接编译/运行 `tests/v111/unit/m3_lifecycle_retire_test.c` | `passed=42 failed=0` |
| 现有 protocol system 回归 | 直接编译/运行 `tests/v111/unit/m3_protocol_system_test.c` | `checks=76 failed=0` |

`v111-test` 全套（含其他 lane 当前未提交改动）在构建锁释放后已执行；结果见 §3.1。

### 3.1 全套 `v111-test` 结果

命令：`make -j8 BUILD=/var/tmp/lv-mps-task-roles v111-test`（完整日志 `/var/tmp/lv-mps-task-roles/v111-test.log`）。

- 汇总：`summary suites=unit:123/126,negative:211/211,adversarial:62/62 total=399 passed=396 failed=3`；make 因 3 个 unit 失败退出非 0。
- 本任务 4 项在完整套件中均 PASS：`unit/m10_task_roles_test exit=0`、`negative/neg_m10_task_roles_protocol_scope exit=1 reason=E_OUT_OF_SCOPE side_effect=0`、`negative/neg_m10_task_roles_unknown_bits exit=1 reason=E_INTERNAL side_effect=0`、`adversarial/adv_m10_task_roles_no_smuggle exit=0`。
- 同次 `v111-test` 中 `contract_check` 179 checks 通过、53 公共头自包含检查通过。
- 3 个失败均在其他 lane 的 unit 测试，与本任务写区/roles 无关（未修改这些文件与对应实现）：
  1. `unit/m10_a1_real_test`：`legacy exec==NULL must fail with E_NOT_READY`；
  2. `unit/m10_a1_unknown_test`：`injected store failure was reached after git commit`；
  3. `unit/m10_assembly_stage8_test`：`advance to 7 failed err=11 detail=protocol.definition loc=register_definition` 等。
  初步判断为其他 lane 当前未提交工作树的既有失败，需对应 owner/lead 复核；不得据此把整套 v111-test 计为全绿。

## 4 未覆盖 / 风险 / 交接

- 本报告仅为实现侧证据，不替代独立验证；`tests/v111/independent/m10/wp11-12/probes/m10_mps28_probe.c` 需由 m10-mps28-22-verifier 在其写区按新契约更新（原预检断言的 `ti.roles==0` 已过时），并在冻结点用 `--mode signoff` 新 run-id 复跑。
- 验证范围限于 roles 追加/透传/校验与其直接结构边界；跨进程/持久化/重启后角色恢复不在本切片，未宣称覆盖。
- in-place 角色变更/授予 API 按 lead 裁定未实现；`ctrl_role_change` 继续按“新 Cell 身份沿用同一状态机”口径验证。
- 测试直接链接本构建目录的 `liblvmps_v111.a` 与既有只读 CIC 构建产物（`external/level-cic-kernel` 未改）；因仓库构建锁在测试期间被其他 lane 长时间持有，聚焦回归采用与 Makefile 相同的 flags/链接口径直接编译，未修改 Makefile。
- 未提交、未 push；交由 lead 审查后按审批流程处理。
