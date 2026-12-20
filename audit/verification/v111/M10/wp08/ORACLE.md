# M10 WP-08 独立验证 oracle（装配 stage 8/9 深层核验）

- 任务：task-92（M10.WP08V，子代理 m10-assembly-verifier）
- 写区：本目录、`audit/verification/v111/M10/wp08/**`、`tests/v111/independent/m10/wp08/**`
- 依据：D13 v1.11（§5.2、§6、§9.1、§12.5、§14、§19.3）；P-013 D3/D4/D7/D9；`v111-m10-gap-plan.md` C2/WP-08；`v111-m10-contract-review.md` D-4/D-5；`v111-m10-decisions.md` C2；`include/lvmps/kernel/assembly.h` M10 C2 声明与错误映射；`v111-m10-assembly-report.md`（仅作被测声明，不作期望值来源）。
- 独立性：探针只包含 `include/lvmps/**` 公共头、探针本地头与既有独立验证 lane 的 M4 公共 ABI 夹具（`tests/v111/independent/m4/probes/m4_fixture.*` 等，只用公共头）；不包含 `src/v111/**`、`internal/**`、实现单测、`tests/v111/negative/expected.json` 或旧 309 证据。运行器静态面检查记录并断言这一点。
- 状态词沿用 T5 §1.4：通过 / 失败 / 阻断 / 未执行 / 需外部证据 / 不适用；blocked 与未覆盖不计通过。

## O8-1 五维核验（默认 verifier = 真实服务；显式 verifier = 配置回调）

默认 verifier（`cfg.verifier == NULL`）对每个 admission 取得 `lv_assembly_verify_report` 五维：
1. **TYPE**：仅当 `type_pin.type_id != 0` 时必需。合法 pin 必须由真实 type registry 命中且 `type_id/type_version/content_hash` 完全一致；checker 注册存在、版本/内容哈希一致、路径类 FAST、预算非零、root 闭包可解析、`get_check_view` 为 VALID 且闭包计数覆盖 checker 依赖。无 pin 时合法状态为 `NOT_APPLICABLE`（观测 0）。
   - 非法 pin：非 READY，具名 status/reason，stage 8/verify_admission 不得把它算作 READY；头允许映射集合：缺席目标/缺 checker → `E_OUT_OF_SCOPE/MISSING_COVERAGE` 或 `E_UNJUDGED/CHECKER_UNAVAILABLE`；版本/内容不符 → `E_CONSTRAINT_CHANGED/VERSION_MISMATCH` 或 `E_TYPE_MISMATCH/TYPE_MISMATCH`。
2. **AUTH**：始终必需且观测版本非零；不得合成 `auth_version=1`。显式内核默认 M1 快照（`DEFAULT_BINDING` 标志）或真实 M4 AuthBinding + 本地 B（用户插件 `USER_BINDING` 标志）为 READY，观测版本等于真实绑定/提供者版本。缺失=`ABSENT,E_NOT_READY,AUTH_MISSING`；过期=`MISMATCH,E_LEASE_EXPIRED,LEASE_EXPIRED`；撤销=`MISMATCH,E_OUT_OF_SCOPE,AUTH_DENIED`；admission 期望版本不符=`MISMATCH,E_CONSTRAINT_CHANGED,VERSION_MISMATCH`；代际不符=`MISMATCH,E_CONSTRAINT_CHANGED,BINDING_STALE`；损坏/提供者不可用按头映射（但公开黑盒 ABI 无法注入，见“未覆盖”）。
   - admission.auth_version 语义：0 采用真实观测；非 0 必须精确等于观测，否则 stage 8 失败关闭；gate tuple 写真实观测值。
3. **DISPOSAL**：仅当 `admission.disposal_version != 0` 时必需；否则 `NOT_APPLICABLE`（观测 0）。通过真实 disposal host 的 store lookup + binding validate 观察：活动显式内核默认（`DEFAULT_BINDING|FALLBACK_DEFAULT`）或活动插件绑定（`USER_BINDING`，provider 可解析）为 READY，观测版本=record_generation 且必须等于声明值；缺失=`ABSENT,E_NOT_READY,DISPOSAL_UNAVAILABLE`；损坏=`CORRUPT,E_TYPE_MISMATCH,TYPE_MISMATCH`；过期=`MISMATCH,E_LEASE_EXPIRED,LEASE_EXPIRED`；撤销=`MISMATCH,E_OUT_OF_SCOPE,OUT_OF_SCOPE`；版本不符=`MISMATCH,E_CONSTRAINT_CHANGED,VERSION_MISMATCH`；provider 不可用/store 不可用=`UNAVAILABLE,E_UNJUDGED,DISPOSAL_UNAVAILABLE`。存在活动 CELL 绑定时以 CELL 为准；无 CELL 记录时可回退 DOMAIN 键（实现额外明确的查找顺序，由探针验证）。
4. **MODE**：observation 必须等于 CellCore 实际 mode；admission.mode 与实际不符=`MISMATCH,E_OUT_OF_SCOPE,MODE_VIOLATION`。RESTRICTED+实际 RESTRICTED 为 READY（观测 0）；UNRESTRICTED 要求真实 mode 服务 `cell_mode` 返回 ACTIVE ModeGrant 且观测 generation 非零；grant 撤销/缺失/过期 fail closed。模式标签本身不授予类型/授权/所有权权限。
5. **CONSTRAINT**：allow view 必须能经真实 constraint 服务编译/校验且观测版本非零；stage 8 在全部 READY 后才 install view 并写 gate tuple；编译失败取 constraint 自身具名 status/reason；安装后报告 summary 的 constraint_version/view_epoch 必须等于实际安装 binding，而不是 verifier 自报值。
6. 报告 summary：`all_ready==1` 仅当每个必需维 READY、合法缺省维 NOT_APPLICABLE；首失败维/status/reason/diag 取首个非 READY 维度；`auth_version` 在 READY 时必须非零；type/disposal 仅在声明时非零；`mode` 为实际观测。

## O8-2 报告规范化与防谎报

配置显式 verifier 时，引擎必须独立重算/校验，不得直接信任 `all_ready` 或维度自报：
- `all_ready` 按 item 状态重算（低报且全 READY → 1；高报但有失败 item → 0 并具名首失败）。
- 必需维度 READY 必须观测非零：AUTH/Type(声明)/Disposal(声明)/Constraint；AUTH/Type/Disposal 的观测版本还必须等于 admission 期望。
- **NOT_APPLICABLE 的合法性**：仅 TYPE 无 pin、DISPOSAL 未声明时合法；合法 N/A 要求 status=OK、reason=NONE、期望/观测=0，并清除 REQUIRED、在 `item.diag.location` 写入判据（`not_applicable.type_pin_absent` / `not_applicable.disposal_undeclared`）。AUTH/MODE/CONSTRAINT 及已声明 TYPE/DISPOSAL 的 N/A 一律为非法谎报，规范化为 `UNDECIDABLE` + 非 OK 具名 status/reason；合法 N/A 携带非 OK 状态不得被升格为 OK。未声明维被报 READY 为不一致，fail closed。
- 结构非法（struct_size 非 0/sizeof、flags 非 0、维度顺序错、state=NONE/越界）→ `E_INTERNAL/INTERNAL` fail closed（verify_admission 与 stage 8）。
- verifier 回调返回非 LV_OK → 以其错误 fail closed；stage 8 存下失败报告（all_ready=0, first_status/reason），可 get_verification 读取；diag detail 为 `assembly.binding`。
- 显式 verifier 配置校验：api_version/struct_size/verify 非法 → `E_INTERNAL/INTERNAL/assembly.args` 且不产生半配置；合法配置一次后再次 configure → `E_NOT_READY/NOT_READY/assembly.phase`。

## O8-3 stage 8/9 与旧版本保留

- stage 8 仅当全部 admission 的规范化报告 `all_ready==1` 才逐个 install allow view + 写 gate tuple（真实观测值）；失败时本次 attempt 反向撤回，attempt ABORTED（无残留）或 ISOLATED（有残留），旧版本 view/tuple 保留。
- **旧版本恢复**：若该 Cell 已有旧 allow binding 与旧 gate tuple，失败回滚必须重新安装旧 view 并恢复旧 tuple 的值（auth/type/disposal/service/binding/task/constraint 版本保持；view_epoch 随重装时可前进并与 gate tuple 一致）。若此前无旧版本，失败 attempt 的 view 与 gate tuple 必须被清除（get_binding 与 gate_get_versions 均非 LV_OK），不得留下“ABORTED/residual=0 但 tuple 可见”的半发布。
- stage 9 先检查全部 entry 就绪（provider RUNNING、同 realm、stage 8 admission 已装且报告 all_ready==1、定义/实现覆盖、entry slot 合法/无重复 content hash 或 slot、真实治理 actor 授权快照），全部就绪后才发布/绑定；任一不就绪 → 零 entry 发布、本次 stage 8/9 安装全部撤回、旧版本保留、具名错误（assembly.relation/binding）。
- 协议治理记录（domain/definition/group/impl 撤回等）使用真实观测的 Cell 授权版本与实际 mode，不写常量 1/RESTRICTED。
- 报告存储：stage 8 每次验证（成功/失败）均存入 assembly 记录；失败/中止后 get_verification 仍可读取；未知 assembly → `E_STALE_HANDLE/HANDLE_STALE/assembly.unknown`；未验证 Cell → `E_NOT_READY/NOT_READY/assembly.relation 或 phase`；坏参数 → `E_INTERNAL/assembly.args`。

## O8-4 只读预检与兼容

- `verify_admission` 与 stage 8 使用同一核验语义，但纯只读预检：不安装 view、不写 gate tuple、不改变 attempt；默认 verifier 的 CONSTRAINT 校验使用只读校验路径，不分配 view 槽、不增加 constraint stats；连续 300 次有效预检后仍全部 READY 且随后 stage 8 仍可成功。
- 旧 M3 兼容：无 pin、未声明 disposal、显式期望 auth_version=真实 M1 快照版本、PROTOCOL_ONLY 与 slot 绑定 entry 的旧式请求可完成九阶段并发布/绑定；gate tuple auth_version 为真实观测（>1 时证明非合成 1），type/disposal 为 0，报告对应维为 N/A。旧 M3 独立探针 P03 自身 setup 未装父 Cell 授权快照，在 D-5 新语义下 stage 3 失败属预期语义收紧（见兼容性说明），不计为 WP-08 缺陷。

## 未覆盖 / 阻断（不得计通过）

- AUTH 真实 AuthBinding **corrupt** 与 **provider-unavailable** 黑盒注入：公开 ABI 无法持久化损坏 AuthBinding 记录，也无公开 provider-unavailable 注入；gap-plan C9 明确此限制。探针记为 blocked/未覆盖，不冒称通过。
- 默认 verifier 在真正“缺少约束/类型/授权服务实例”下的缺服务 fail-closed 路径：单进程启动必需 7 项初始材料且 kplug 装配服务单实例，公开 ABI 无法在同一进程构造“已启动但缺某服务”的装配上下文；仅静态审阅与实现测试覆盖，不计独立通过。
- TYPE checker 缺失/根闭包破坏/view 损坏注入：无公开黑盒持久化注入，独立探针覆盖合法 base type 的真实 checker/root/closure/view 正例及 pin 版本/哈希/不存在目标负例；损坏注入未覆盖。
- UNRESTRICTED stage 8 完整发布：MODE 维真实 ModeGrant 正/撤销负例与 verify_admission 通过；但冻结 constraint 服务 install 仅接受 RESTRICTED Cell，UNRESTRICTED 全流程 stage 8 安装会失败关闭（不会半发布）；属既有 M4/M1 constraint 边界，独立探针不冒称其完成发布。
- 真实多进程/断电/持久化恢复（U3/U6 等）不在 WP-08 独立范围。
