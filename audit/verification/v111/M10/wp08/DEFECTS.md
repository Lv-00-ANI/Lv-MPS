# M10 WP-08 预检缺陷与修复复验记录

- 首轮预检：`runs/20261220-wp08-preflight-02`（修复前，快照 source_tree sha256 `0a02e7d6…`，lib sha256 `89096164…`）：139 pass / 9 fail / 2 blocked。
- r2 修复后复验：`runs/20261220-wp08-precheck-r2-02`（source_tree sha256 `353ad533a0b45690a69f5d589b4dffb6de830c63da6ac66abea1573c5f167050`，978 files；lib sha256 `815d2f4a922ac3449e5ca8620ff6aec1c95436b4925eb4af8683a5e6b4bec48d`；build rc=0；git dirty status_sha256 `579de5d1…`）：149 pass / 0 fail / 2 blocked（仅 C9 不可注入子项 blocked）。
- 结论：3 个实现缺陷均已在 r2 修复并由独立探针复验通过；不是正式 signoff（待 lead 新冻结 15 项 SHA 后在新 BUILD 复跑签发）。

## D-WP08-01（高，已修复并复验）谎报 NOT_APPLICABLE 被接受

- **首轮证据**（`runs/20261220-wp08-preflight-02/raw/M10-WP08-P04.log`）：
  - `lie_auth_not_applicable_required_dimension_all_ready_zero` fail：all_ready=1（应 0），AUTH N/A 被当成通过。
  - `lie_type_not_applicable_with_declared_pin_all_ready_zero` fail：TYPE 有声明 pin 却 N/A，all_ready=1。
  - `lie_disposal_not_applicable_with_declared_version_all_ready_zero` fail：DISPOSAL 已声明却 N/A，all_ready=1。
  - `lie_mode_not_applicable_required_dimension_all_ready_zero` / `lie_constraint_not_applicable_required_dimension_all_ready_zero` fail：all_ready=1。
  - `lie_auth_not_applicable_with_error_status_not_coerced_ready` fail：N/A+E_NOT_READY 被强改 OK，all_ready=1。
  - `stage8_lie_type_not_applicable_declared_pin_rejected` fail：stage8 接受谎报 TYPE N/A（已声明 pin），gate tuple type_version=0 并发布。
- **修复**（m10-assembly r2，见实现报告 §5.1）：N/A 仅 TYPE 无 pin / DISPOSAL 未声明且 status=OK、reason=NONE、期望/观测=0 时合法，清 REQUIRED 并写 `item.diag.location` 判据（`not_applicable.type_pin_absent`/`not_applicable.disposal_undeclared`）；必需/已声明维 N/A → UNDECIDABLE + 非 OK 具名原因；N/A+非 OK 状态不升格为 OK；未声明维报 READY 也 fail closed。
- **复验通过**（`runs/20261220-wp08-precheck-r2-02/raw/M10-WP08-P04.log`，P04 32/32 pass）：
  - 上述 5 个 N/A 谎报均 `all_ready=0`，对应维 state=6（UNDECIDABLE）、首失败维分别为 2/1/3/4/5；非 OK 状态保持 E_NOT_READY 不再升格。
  - `stage8_lie_type_not_applicable_declared_pin_rejected`：stage8 在 stage=8 以 E_UNJUDGED/assembly.binding 拒绝，无 tuple/view。
  - 合法 N/A：`normalize_legal_not_applicable_undeclared_dims_ok_with_location` all_ready=1、TYPE/DISPOSAL state=7、obs=0、location 判据正确；`lie_ready_for_undeclared_type_disposal_fail_closed` all_ready=0。
  - 显式 verifier 合法报告 stage8/9 仍成功，tuple auth=42/type=1/disp=4；P05 9/9 配置校验通过。

## D-WP08-02（高/中，已修复并复验）失败 attempt 无旧版本时 gate tuple 未清除

- **首轮证据**（`runs/20261220-wp08-preflight-02/raw/M10-WP08-P03.log`）：
  `attempt3_stage8_installs_undone_no_admission_left` fail：stage9 因第二 provider 非 RUNNING 失败并 ABORTED/residual=0，但 gate_get_versions(Q/R) 仍 LV_OK（constraint get_binding 已 E_NOT_READY）。违反 assembly.h M10 C2“失败 attempt 不发布 admission tuple/view、恢复旧版本”。
- **修复**：m10-assembly r2 §5.2 新增内部 `lvmps_gate_clear_versions`，`asm_rollback` 对无旧 allow binding 的 admission 在 uninstall 后清 gate tuple；有旧版本仍重装旧 view 并恢复旧 tuple（view_epoch 用新绑定值、constraint_version 保持）。stage8 安装后即时失败清理同样处理。
- **复验通过**（`runs/20261220-wp08-precheck-r2-02/raw/M10-WP08-P03.log`，P03 27/27 pass）：
  - `attempt3_stage8_installs_undone_no_admission_left`：gate Q=E_NOT_READY R=E_NOT_READY，constraint Q=E_NOT_READY R=E_NOT_READY；两新实例 state=1（CONSTRUCTED，非 PUBLISHED）；attempt ABORTED residual=0；旧版本 A 仍 PUBLISHED 且 tuple 不变；两存储报告仍可读 all_ready=1。
  - 有旧版本路径 `attempt4_rollback_restores_old_view_version_and_tuple_values`：旧 view=1/1、旧 constraint_version=1/1，auth/type/disposal/service/binding/task 值保持，gate view_epoch=5 与新重装 binding epoch=5 一致（旧 epoch=1 已按语义前进）；旧实例 A 仍 PUBLISHED，新 E 未发布；失败报告分别保留。
  - `attempt2` auth 版本不符 stage8 具名失败、旧 view/tuple/实例保留，`get_verification` 失败报告可读且不可续跑；全部通过。

## D-WP08-03（中，已修复并复验）verify_admission 预检耗尽 constraint view 槽

- **首轮证据**（`runs/20261220-wp08-preflight-02/raw/M10-WP08-P02.log`）：
  `verify_admission_repeated_300_stays_ready_no_capacity_leak` fail：first_fail_at=226，item status=E_POOL_FULL，detail=assembly.binding；默认 verifier 每次预检调用 constraint compile 占 view 槽，之后有效预检/装配失败。
- **修复**：m10-assembly r2 §5.3 新增内部 `lvmps_constraint_peek_compile`（同校验/排序/hash/容量检查但不发布 view、不写 entry_pool、不增 stats）；仅 `verify_admission` 默认 verifier 路径走 peek，stage8 仍真实 compile+install；其余四维只读。
- **复验通过**（`runs/20261220-wp08-precheck-r2-02/raw/M10-WP08-P02.log`）：
  - `verify_admission_repeated_300_stays_ready_no_capacity_leak`：first_fail_at=-1，last_all_ready=1，300 次连续有效预检均 READY。
  - 同 run 中随后 `stage8_with_active_default_disposal_binding_ok` / `stage8_gate_tuple_disposal_real_observed_and_report_flags` 成功（stage8 仍真实安装 view/tuple）；`stage8_user_auth_gate_tuple_uses_provider_auth_version` 成功（tuple auth=5）。
  - 说明：独立探针复验“300 次预检仍 READY 且随后 stage8 成功”；constraint stats 前后不变的具体数字由实现侧 hardening 单测记录（独立探针未读取内部 stats 结构，不作越界声明）。

## 非缺陷 / 未覆盖（不计通过，不冒称）

- **AUTH corrupt / provider-unavailable 注入**（P02 2 blocked）：公开黑盒 ABI 不能持久化损坏 AuthBinding 记录，也无公开 provider-unavailable 注入；按 gap-plan C9 记录 blocked/未覆盖，不计通过。其余 AUTH 真实 M1/M4 用例（缺失、域绑定无本地 B、用户插件 READY、真实过期、真实撤销、期望版本/代际不符）均已独立通过。
- **旧独立 M3-P03 探针**：未改动，在 D-5 新语义下因自身 setup 未给 assembly parent Cell 安装显式授权快照，stage3 失败（E_NOT_READY/assembly.binding）；属旧 fixture 过期，不计 WP-08 实现缺陷（兼容说明见 summary.md/PLAN.md）。带 parent 真实 M1 快照的旧式请求在 P06 8/8 通过。
- **默认 verifier 缺服务、TYPE checker/view 损坏注入、UNRESTRICTED 全流程 stage8 发布**：公开 ABI/既有 constraint 边界限制，列于 ORACLE.md“未覆盖/阻断”，不冒称通过。

## final6 正式 signoff 关闭确认（2026-12-20）

- lead final6 冻结清单 `audit/verification/v111/M10/freeze-sha-final6.txt`（25 项，list sha256 `35462cf4…`）；权威 run `runs/20261220-wp08-signoff-final6-04`：全新私有 BUILD 与 lead 冻结 BUILD 的 25 项 SHA 均 25/25 匹配；P01–P06 结果 149 pass / 0 fail / 2 blocked(C9)。
- D-WP08-01/02/03 在 final6-04 均再次 pass（P04 32/32、P03 27/27、P02 的 300 次重复预检 case pass 且 stage8 真实安装成功）。3 缺陷正式关闭。
- 仍未覆盖/不计通过：AUTH corrupt / provider-unavailable 注入（2 blocked，C9）、缺服务/损坏注入/UNRESTRICTED 完整 stage8 发布等（见 ORACLE.md）。
- 完整 signoff 报告见 `SIGNOFF.md`。
