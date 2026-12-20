# M10 WP-11/12 预检报告（MPS-28 / MPS-22）

| 项 | 内容 |
|---|---|
| 任务 | task-77（m10-mps28-22-verifier） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **预检完成；不是 signoff**。正式 signoff 待 lead 冻结树后以新 run-id 复跑 |
| 有效预检 run | `20261220-wp1112-preflight-05-snapshot/`（`summary.md`/`result.json`/`env.md`/`raw/`） |
| 结论 | MPS-28：47 case，46 pass / **1 fail**（缺口 G-28-1） / 0 blocked；MPS-22：27 case，26 pass / 0 fail / **1 blocked**（G-22-1，不计通过） |
| 说明 | 预检在**并发修改中的 dirty 工作树**上执行，使用 07:58（本地）已构建的 lib 快照；**不能**作为正式 signoff 或整项通过证据 |

## 0 lead 裁定与当前状态（2026-12-20）

- **MPS-28：partial（fail G-28-1）**。G-28-1 判为真实缺口必修：派 `m10-task-roles` 在 `lv_task_spec` 末尾追加 `roles`（默认/自动含 `LVMPS_ROLE_TASK`）；`create_task` 传递 roles 到 Cell；任务可承担协议实例角色；roles 仅结构前提、不授予权限。**不要求**新增 in-place 角色变更 API（G-28-2/3 记录为契约澄清，未来需要另行提案）。修复完成前本 plan/oracle 保持不变，不得将 fail 改判通过。
- **MPS-22：partial（blocked G-22-1）**。G-22-1（组退出崩溃/重启）归 WP-17；G-22-2/3 记录 partial：组退出以 `remove_group` 为当前口径，真实 slot/deps 绑定集成归 WP-16。
- task-77 保持 **in_progress**；等待 `m10-task-roles` 修复与 lead 新冻结树通知后，以 `--mode signoff` 新 run-id 正式复跑并签收。预检结果不变。
- **2026-12-20 修复后更新（G-28-1）**：`m10-task-roles`（task-86）已在公共头/实现落盘 `lv_task_spec.roles`、`LVMPS_TASK_SPEC_V1_SIZE=248`、默认/自动 TASK、`create_task` 透传与非法位拒绝。独立探针已更新并按新契约预检：**`20261220-wp1112-postfix-02-ownbuild`（独立全新 BUILD，build_rc=0，lib sha `f4d83e6e…c077`，dirty=True）**：MPS-28 **53/53 pass，0 fail/0 blocked**；MPS-22 仍 26 pass / 0 fail / 1 blocked（G-22-1）。另 `postfix-01-foreignbuild` 用 m10-task-roles 构建的同源库（sha `b04e7e67…ddb3f`）得到相同结论。**当前仍记 MPS-28 partial（修复已独立预检通过，待 lead 冻结树后正式 signoff）；MPS-22 partial（blocked）**；task-77 保持 in_progress。

## 1 环境与快照

- 验收环境：WSL Ubuntu（Linux 6.18.33.2-microsoft-standard-WSL2 x86_64）、gcc 11.4.0、GNU Make 4.3、Python 3.10.12；按 AGENTS §8 Linux-only 验收，不使用 Windows 测试作验收。
- git HEAD：`4963737ba9fff1c252fcb73857815bbb903683f6`；预检时 `git status --short` 失败/超时（首次 20s 超时；后续 180s 得到 dirty=True 与 80+ 行改动）。runner 在 git status 不可得时 conservatively 记 dirty=True（已修复）。
- 库快照：`/var/tmp/lv-mps-m10-wp1112-pre/lib/v111/liblvmps_v111.a`（lib sha256 `643f263647ca73029aab6cd72334d57b0f978351e714186ef3b3d43bfeedc092`，libcic `360eb27c…aa83`），构建时间 2026-12-20 07:58:10（Asia/Shanghai）。preflight-02 与 preflight-05 的 header SHA 对比**无差异**（cell/protocol/lifecycle/effect/auth/deps/gate/update/assembly/initial/ownership.h）；但 07:58 之后其他 workstream 修改了若干 `src/v111/**`（如 cell_core.c、gate.c、auth_service.c、effect_service.c、assembly_service.c、handle.c、ownership/** 等）——因此本预检是 **07:58 库 + 当前头/探针**的预检快照，不是冻结树，不构成 signoff。kplug SHA 见 `env.md`。
- 运行器：`tests/v111/independent/m10/wp11-12/scripts/run_all.py`（selftest 通过：`runner selftest ok`）；探针源 SHA 见 `result.json`。

## 2 执行命令与 run 记录（append-only）

最终预检命令（WSL，仓库根）：
```sh
python3 tests/v111/independent/m10/wp11-12/scripts/run_all.py \
  --mode preflight --run-id 20261220-wp1112-preflight-05-snapshot \
  --build-root /var/tmp/lv-mps-m10-wp1112-pre --skip-build
```

| run-id | 结果 | 说明 |
|---|---|---|
| `20261220-wp1112-preflight-01` | aborted（非证据） | 首次运行被外层工具 120s 超时中断，仅创建空 `raw/`；已加 NOTE.md，不计结果 |
| `20261220-wp1112-preflight-02` | blocked_build_failed | 全新 BUILD 尝试；全局 build-lock 被其他构建占用，`[lock] timeout after 180s`、make rc=2；未执行探针；非通过/非拒绝 |
| `20261220-wp1112-preflight-03-snapshot` | failed / blocked | 预检快照；runner summary 表 case 名称为空（已修复）且 git status 20s 超时被误记 dirty=False（已修复） |
| `20261220-wp1112-preflight-04-snapshot` | failed / blocked | 修复 summary 名称与 git 不可得记 dirty；git 仍 20s 超时；有效数据 |
| **`20261220-wp1112-preflight-05-snapshot`** | **failed / blocked** | **有效预检证据**：git timeout 180s，dirty=True（status rc=0）；summary 表 case 名完整；MPS-28 46/47，MPS-22 26 pass + 1 blocked |

注：预检期间其他代理的构建大量占用 `scripts/build-lock.sh` 全局锁，导致 -02 全新构建超时；在正式冻结时应保证独立构建窗口/无并发构建，否则 signoff 会因无法构建而 blocked（不能算通过）。

## 3 结果摘要（run-05-snapshot）

### MPS-28 — `M10-WP11-P01`（status: failed；47 cases：46 pass / 1 fail / 0 blocked）

- 失败项：`pos_roles_same_cell.task_takes_protocol_instance_role` — 对 lifecycle 创建的任务 Cell 调用 `protocol_system.create_instance` 得 `err=20 (E_OUT_OF_SCOPE)`、`detail=protocol.scope`；`lv_task_info.roles=0x0`。见 GAP-ANALYSIS G-28-1/4。
- 通过项包括：角色位叠加与身份区分；同实现多 Cell 声明；business-only Cell 亦不可创建实例；roles 稳定且不授权（全角色未绑定→gate 拒/0 回调；role=0+正确 binding→允许）；meta 角色不自动授权、过期 control_gen 拒绝；协议定义非 Cell；任务不继承父授权、独立 allow view 可超父；任务 effect 域独立（子贡献 1/父 0；未结贡献关域被拒 `effect.domain_state`；清洁子域关闭后父仍 OPEN）；停任务仅关闭其准入、父/兄弟继续；在途票据存在时停任务→新准入拒且票据可结算→drain；子失败隔离；祖先停止阻断后代准入；PROPAGATE_CHILDREN 传达子任务；显式双方确认交接保持任务身份并更换 lifecycle owner。

### MPS-22 — `M10-WP12-P01`（status: blocked；27 cases：26 pass / 0 fail / 1 blocked）

- blocked 项：`fault_concurrent_group_exit.crash_restart_persistence` — `protocol_system`/`deps` 无持久/重启面；T5 的“组退出时崩溃/重启”未执行、**不计通过**（G-22-1，需 lead 归口 WP-17/M6b）。
- 通过项包括：同一实现同属 G1/G2（evaluate MEMBER、classify 各恰 1 行）；同一 Cell 发布两个实例；两个消费者经 deps 解析为 SATISFIED→X；有 published 关系且 att=NULL 删组被拒 `protocol.relation`；撤销实现声明后两组成员消失但 Cell/实例存活、重登记恢复一次；8 线程并发（2 remove G1 + 2 classify G2 + 2 resolve + 2 evaluate）→恰 1 个 remove 成功、其余 6 观察成功、G1 退出后 G2 实例/Cell/消费者绑定继续；G1 移除后 classify/evaluate=protocol.unknown、stats.groups=1；重新注册 G1 成员恰一次；最后使用者撤回依赖/提供者→resolve 不再 SATISFIED→实例 withdraw/retire（需 att）→无关系后 remove_group G2 不需 att；剩余组移除后实例仍 PUBLISHED、Cell RUNNING；显式 withdraw/retire 实例不销毁 Cell；显式 CellCore DRAINING→DRAINED→DESTROYED 成功。

### 计数/退出码

- M10-WP11-P01：summary `expected=47, checked=47, passes=46, failures=1, blocked=0`；探针退出码 1（有 fail）；未超时。
- M10-WP12-P01：summary `expected=27, checked=26, passes=26, failures=0, blocked=1`；探针退出码 2（仅 blocked，无 fail）；未超时。
- runner 校验 `checked=passes+failures`、`expected=total_cases`、blocked `checked=0`；两探针均满足公式（result.json 内 status=failed/blocked 由 cases 决定）。

## 4 覆盖边界/未覆盖

- 未执行/不作为通过：组退出崩溃/重启持久化（blocked）；真实多进程/隔离/TSan/压力与槽位 handover 集成（WP-16/18、U6）；U1–U10 全部未提供；本切片不关闭 MPS-28/MPS-22 整项或 G1/G2。
- 预检的“已通过”仅指当前 07:58 库快照+公开头下对应 oracle 条件成立；冻结树/最终 ABI 上的正式结果须以 `--mode signoff` 新 run-id 重跑。
- 本代理只写：`audit/verification/v111/M10/wp11-12/**`、`tests/v111/independent/m10/wp11-12/**`；未改实现/公共头/Makefile/scripts/旧树/external/D13；未提交。

## 5 需 lead 处置（摘要，详见 GAP-ANALYSIS.md）

1. G-28-1：任务不能承担协议实例角色（需修 `lv_task_spec`/`create_task` roles 或裁定验收口径）。
2. G-28-2/3：无 in-place 角色变更/显式角色授予 API；roles 的结构前提 vs 无权限语义需在头/验收口径对齐。
3. G-22-1：crash/restart 子项 blocked，归 WP-17/M6b；MPS-22 不得据此标 pass。
4. G-22-2/3：group exit=remove_group 的口径与“活跃绑定仅靠 attestation”的边界须确认。
5. 冻结树确定后通知本代理正式 signoff 复跑（新 run-id、清洁树、独立构建窗口）。
## 6 修复后独立预检（G-28-1 修复落盘后）

`m10-task-roles`（task-86）交付后，独立探针已按新契约更新并复跑：

| run-id | 库来源 | 结果 | 说明 |
|---|---|---|---|
| `20261220-wp1112-postfix-01-foreignbuild` | m10-task-roles 构建的 `/var/tmp/lv-mps-task-roles/v111`（lib sha `b04e7e67…ddb3f`） | MPS-28 passed（53/53）；MPS-22 blocked（26 pass / 1 blocked） | 过渡复核；库为对方构建产物，不作为独立 signoff 构建 |
| **`20261220-wp1112-postfix-02-ownbuild`** | **本 runner 独立全新 BUILD** `/var/tmp/lv-mps-m10-wp1112-postfix-own`；build_rc=0；lib sha `f4d83e6e16ff3e0235255579abd687764e63bf6a767eb59d0d34bc576f28c077` | **MPS-28 passed（53/53，0 fail/0 blocked）；MPS-22 blocked（26 pass / 0 fail / 1 blocked）** | dirty=True（G-28-1 未提交的 worktree）；仍是 preflight，不是冻结 signoff |

新增/更新的 MPS-28 契约 cases（postfix-02 全部 pass）：
- `pos_roles_same_cell.task_created_as_child_cell`：默认任务 `ti.roles == LVMPS_ROLE_TASK (0x2)`（旧 `roles==0` 断言已按新契约替换）。
- `pos_roles_same_cell.default_task_lacks_protocol_role`：默认任务（仅 TASK）create_instance 仍 `E_OUT_OF_SCOPE/protocol.scope`。
- `pos_roles_same_cell.task_takes_protocol_instance_role`：`spec.roles=PROTOCOL_INSTANCE(0x4)` → 任务 roles=`TASK|PROTOCOL_INSTANCE(0x6)`；activate 后 create_instance+publish 成功（state=PUBLISHED，cell=task）。
- `pos_roles_same_cell.legacy_task_spec_defaults_to_task_only`：旧 `struct_size=LVMPS_TASK_SPEC_V1_SIZE(248)` 不读 roles，创建成功且 roles=TASK，不能 create_instance。
- `pos_roles_same_cell.child_task_does_not_inherit_parent_roles`：多角色父 `shared` 下默认任务 roles 仅 TASK。
- `pos_roles_same_cell.invalid_task_roles_and_size_rejected_no_side_effect`：未知 roles 位 `E_INTERNAL/LV_REASON_INTERNAL/lifecycle.args`、无 Cell 生成；错误 struct_size 亦 `lifecycle.args`；父 children 数前后不变。
- `neg_role_grants.task_all_roles_without_auth_denied`：全角色任务无自身 auth binding → gate 拒绝、0 回调。
- `ctrl_role_change.task_all_roles_with_auth_behaves_as_ordinary_cell`：同任务加普通 allow view+binding 后 gate 允许（roles 非授权也非阻断）。

MPS-22 结论不变：26 pass / 1 blocked（`fault_concurrent_group_exit.crash_restart_persistence`，G-22-1 归 WP-17），不把 blocked 计为通过。

**未完成**：正式 `--mode signoff` 必须在 lead 新冻结的清洁树上以新 run-id 复跑（独立全新构建、记录冻结 SHA、全部 expected=checked）；当前 dirty worktree 预检不构成签收。