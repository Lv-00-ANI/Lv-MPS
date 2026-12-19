# M4 授权/模式/关键绑定——独立验收计划（M4.V / task-45）

| 项 | 内容 |
|---|---|
| 报告人 / 角色 | m4-verifier（M4 独立验证子代理；与 m4-contract / m4-auth / m4-modes 实现 lane 分离） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M4 切片：内核默认授权模型 P/T/B/L、多来源委托/独立、撤销/到期/响应期限、策略版本/决策计划、跨对象修改、授权插件绑定与失败关闭、非受限模式授予与跨模式、关键绑定结构记录与恢复不升级；对应 MPS-33/34/39/40/46/51/54 的 M4 切片 |
| 权威 | 用户指示 > D13 v1.11（§6.1–6.7、§7、§8、§9.5、§10.4/10.6、§12.1/12.5、§19.1–19.4；附录 C）> P-013（D3/D4/D7/D9）> T5（MPS-33/34/39/40/46/51/54 与 §1–§2）> 架构报告 §6/§8/§10/§18 > M4 冻结 5 头与 `v111-m4-contract-review.md` 裁定 > M1/M2 冻结公共头 |
| 写区 | 仅 `audit/verification/v111/M4/**`、`tests/v111/independent/m4/**`；不改实现/公共头/Makefile/scripts/harness/旧树/external/D13；不提交 |
| 证据边界 | M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据；不关闭任何 MPS 整项或 G3/G4/G5 门；旧 309 项、旧 `tests/negative/expected.json`、实现方测试预期表不计入；planning/自检 run 不是验收证据 |

## 1 目标与判定原则

1. **独立**：探针只 include `include/lvmps/**` 公共头与探针本地头；链接真实 `liblvmps_v111.a + libcic.a`（whole-archive + `-rdynamic`）与真实 7 个 `kplug_*.so`；通过公共 loader 加载初材并用 `lvmps_plugin_loader_resolve` 解析 `lvmps_kernel_auth_model_ops_v1` / `lvmps_mode_ops_v1`；用户授权 provider 夹具为探针本地实现（经 `bind_provider` 公开 ABI 传入 `lv_auth_ops` / `lv_auth_m4_ops`），不读 `src/v111/internal/**`、实现测试或实现预期表。
2. **异源 oracle**：`oracle/O1–O10` 由本代理从 D13/T5/P-013/架构报告/冻结 5 头独立推导；契约头只对齐可观察入口与错误映射，不替代 D13/T5 语义。契约与 D13/T5 冲突时以 D13/T5 判缺陷并报告 lead。
3. **失败关闭口径**：拒绝必须同时满足：返回码/具名 reason 精确（契约钉住处）；零目标回调；零预留/零 in-flight 变化；无外部效果（探针计数/trace）；允许时须有阳性对照（同一路径合法输入成功）。超时、信号、启动失败、编译失败不算成功拒绝。
4. **独立字节 oracle**：binding 规范字节与 FNV-1a 64 由探针独立实现（按 `kernel/binding.h` 公开布局），对实现 `lvmps_binding_encode/decode/validate/content_hash` 逐字节对照；安全判定不依赖 FNV 抗碰撞。
5. **不复用实现预期**：不读取 `tests/v111/{unit,negative,adversarial}` 的预期、旧 309 或 m4-auth/m4-modes 的测试断言作为 oracle；实现方报告只用于对齐公开符号/入口，不作为通过依据。
6. **不做外推**：M4 只声明真实 ABI 观测；未执行项记 `未执行/阻断`；不把 M4 切片写成 MPS 整项通过；不把 planning/自检当验收；真实 ABI signoff 必须在 M4 实现 lane 停写、lead 冻结快照通知后以新 run-id 执行。

## 2 验收单元（EU）与探针映射

| 单元 | 内容 | 探针 | 主 MPS |
|---|---|---|---|
| **EU1 内核默认模型 P/T/B/L 与签发不越权** | P 安装/取回/空 Cp 显式空集；T 独立资源所有者/域所有者/内核与父委托签发；Ct⊆Cp/父 Ct、额度上限、目标实例一致；父不可委托/父缺失/非父子/越界/签发者无权拒绝；B 第二次绑定（subject/target/p_ref/mode 匹配、代际单调）；L 只读；缺 facts/未知 flags 失败关闭；M1 显式默认不回归 | M4-P01 | MPS-33/40/39 |
| **EU2 多来源委托/独立、父不可借用、独立可超父** | 同一主体持父委托 + 独立授权；独立授权可超父级范围；逐项生效/撤回；父撤回委托不影响独立授权；父/兄弟授权不进入子请求；父不可借用子域独立授权；`explain` 逐来源；显式拒绝优先、缺覆盖未判定 | M4-P02 | MPS-33/40 |
| **EU3 撤销/到期/响应期限/策略版本/决策计划** | 仅签发者/有权上级可撤销、CAS；撤销终态；到期边界 `now >= expires` 与 boot 代际失效；response_deadline 记录/不延期新准入；supersede 前驱/版本；policy 版本单调/同版异哈希冲突/降版拒绝；新策略使旧计划 stale、旧计划请求 `E_CONSTRAINT_CHANGED`；plan_compile 重判 | M4-P03 | MPS-33/40/46 |
| **EU4 跨对象修改与无隐式特权** | 任意插件经授权 + 受治理流程可改他对象；缺流程/REQUIRE_PROCESS 无 required_process 拒绝；"仅所有者可改" 硬规则不得出现；元/内核/名称身份无隐式权限；REVISION_BOUND 0 失败关闭；目标/owner/权威 facts 透传；CROSS_OBJECT 事实与 query flag 一致；跨对象允许/拒绝均零副作用可观察 | M4-P04 | MPS-40/34 |
| **EU5 关键绑定规范字节/缺失/损坏/显式默认/恢复不升级** | 四类记录独立规范编码（LE、无填充、排序 checker pins、尾随 FNV）；encode/decode/validate 往返、确定性、短缓冲零写、篡改/截断/尾随/坏版本/坏哈希拒绝；状态 ACTIVE/EXPIRED/REVOKED；显式默认 vs 缺失可区分（`binding.default` vs `binding.absent`）；缺失/损坏失败关闭、损坏当前代不静默选旧/新代；provider 切换显式新代、无自动升级；恢复同绑定 | M4-P05、M4-P06 | MPS-54/39 |
| **EU6 用户授权插件绑定/失败关闭/内核边界/strict-hot** | 多套用户 provider 按 CELL/COMPONENT/DOMAIN 绑定并存、路由正确；provider 失败/异常/非 LEGAL/超预算/缺失 m4 cap 失败关闭且不回退内核默认；显式默认绑定走模型；用户不能绑定内核组件/不能冒充内核授权/不能自绑/不能解绑内核；slow provider 在 strict-hot 被拒或失败关闭；成功/失败均有对照 | M4-P06、M4-P07 | MPS-39/51/33 |
| **EU7 模式授予/权威/禁自授/受限父与独立授予/跨模式/恢复同模式/模式≠信任** | 默认受限、M0 `cell_core_add` 仍拒非受限；非受限须显式 ModeGrant（内核路径/域所有者/域授权插件+owner basis）；checker/type 插件声明拒绝；自授拒绝；受限父自动/派生拒绝；受限父下由合法独立权威显式授予可建非受限子；句柄模式标签/跨模式/能力洗白拒绝；非受限不绕类型/所有权/授权；模式按 Cell 代不可变、恢复同模式/时间授予跨 boot 代失效；模式≠信任可观察（无信任字段/权限不因模式自动成立） | M4-P08、M4-P09、M4-P10 | MPS-51/33 |
| **EU8 生命周期与独立授权** | 父停止子域权利失效、独立账保留不借用；同代移交独立 T 延续、父委托不延续、不自动延续授权；新代/新映像/REAUTH 旧 T/B stale 需重签；DESTROYED 丢 B/L 保留独立账；notify 幂等；与 gate/CellCore 生命周期检查一致 | M4-P11 | MPS-46/33/40 |
| **EU9 静态面、独立性与范围诚实** | 公共头自包含/面隔离；探针仅公共/本地/标准头；不读实现内部/旧 expected/旧 309；oracle 溯源；范围诚实（M4 切片/不关闭 MPS/未覆盖）；运行器与诊断诚实自检 | M4-P12、M4-P13 | — |

**MPS 切片映射（仅切片，不关闭整项）**：

| MPS | M4 切片 | 探针 |
|---|---|---|
| MPS-33 每项授权不越签发者权限、子域独立授权与内核边界 | 签发边界/Ct⊆Cp/父委托上限/独立可超父/父与兄弟不可借用/内核组件仅内核默认与内核路径/无隐式特权/失败关闭 | P01、P02、P06、P07、P11 |
| MPS-34 所有权有主、转移无双主 | 仅授权连续性面：同代移交独立 T 延续/父委托不延续/新代重签/撤销不因移交恢复；五类所有权、双确认、义务结清归 M3/M5/M6b | P04、P11 |
| MPS-39 授权插件绑定与内核授权边界 | 多套用户绑定/显式默认 vs 缺失/失败关闭不回退/用户不可替换内核/自绑拒绝/恢复同绑定/慢路径 | P05、P06、P07 |
| MPS-40 多来源独立授权与跨对象修改 | 多来源逐项生效撤回/独立可超父/无借用/父撤回不影响独立/跨对象须授权+流程/无元身份特权/无 "仅所有者" 硬限制 | P01、P02、P03、P04、P11 |
| MPS-46 生命周期所有权与独立授权 | 父停止零权利/不借用/独立账保留/同代移交独立延续/父委托不延续/新代重签/终止不撤销独立账 | P02、P03、P11 |
| MPS-51 受限/非受限两模式与显式授予 | 默认受限/显式授予权威/禁自授/受限父不自动/独立授予/跨模式与洗白/非受限不绕类型/恢复同模式/模式≠信任 | P08、P09、P10 |
| MPS-54 关键绑定持久化与存储降级 | 记录层：规范字节、显式默认 vs 缺失、损坏/过期/撤销、只增代际、同绑定恢复、TypeBinding 精确 pin；持久化/崩溃/断电/降级能力归 M6b | P05、P06 |

## 3 探针清单

### M4-P01 内核默认模型 P/T/B/L 与签发不越权（EU1）
- P：`capability_install` 分配 snapshot_version/内容哈希、确定性；空 Cp=显式空集（非无限）；未知 snapshot 取回拒绝；`capability_get` 逐字段。
- T 正例：资源所有者（issuer_cell=resource_owner）独立授权 Ct⊆Cp；域所有者（同 realm 根 Cell）独立授权；内核路径 root；父委托（父 T 带 DELEGABLE、pin 父版本、issuer 为父/祖先、Ct⊆父 Ct、额度≤父、目标/P 一致）；Ct 通配/上限；grant_get/list（subject/全部）。
- T 负例：未知 P；父授权缺失/未标记可委托/非父子/目标 P 不一致；子 Ct 超父、额度超父、资源上限超 P；空 Ct 合法但决策拒绝；issuer 无权威（伪造资源所有者/域所有者/内核身份）；predecessor 缺失/版本不符；参数/未知 issuer_kind。
- B/L：`task_bind` 成功（subject 属 T、target_instance/p_ref/mode 匹配）；subject 不属 T→拒绝；mode 不符；缺 B；重绑 effective_generation 递增、旧 B stale；`ledger_get` 初值；`explain` 逐来源；M1 显式 v1 绑定仍可建立/决策（回归对照）。
- 观察：返回码+reason/detail、记录字段、stats 增量、`decide` 三态+原因。

### M4-P02 多来源委托/独立、父不可借用、独立可超父（EU2）
- 构造父 Cell P0（域所有者/资源所有者）→ 子 Cell C（subject）；父 T（DELEGABLE，范围 S1）委托给 C；独立 T 由资源所有者/域所有者直接签发 C（范围 S2 含 S1 之外 target/effect）；B 绑定。
- 正例：S1 内两者皆可→ALLOW；S2\S1 仅独立→ALLOW（独立可超父）；`explain` 列出两项来源与 source_kind DELEGATED/INDEPENDENT。
- 撤回：父撤销自己的委托→S1 命中仅剩独立仍 ALLOW；S2 仍 ALLOW；独立来源撤回后 S2 拒绝、S1 若委托仍在则 ALLOW。
- 不可借用：C 的兄弟 C2 持独立/委托，C 请求 C2 权利→拒绝（不因同父/同签发者继承）；父 P0 请求 C 的独立权利→拒绝/父自身无 B；C2 请求 C 权利→拒绝；T.subject 非 C 的授权不进入 C 决策。
- 显式拒绝：任一来源 DENY 覆盖其他 ALLOW→PROBLEM/AUTH_DENIED；缺覆盖→UNDECIDABLE/AUTH_MISSING；空 Ct→显式拒绝。
- 生命周期：父停止（CellCore 祖先检查/notify）后 C 权利不可用，独立账保留且父/兄弟不可用（与 P11 对接）。

### M4-P03 撤销/到期/响应期限/策略版本/决策计划（EU3）
- 撤销：仅 issuer/有权上级；非授权者拒绝；CAS 不符→`E_CONSTRAINT_CHANGED`；撤销后决策拒绝、新 B/新准入拒绝；撤销终态不复活；父撤委托仅影响委托链。
- 到期：`expires_at` 边界前有效、`now >= expires` 失效（探针以零/过去/未来时间验证精确边界）；boot_generation 不同→失效；`expiry_action` RECLAIM/ESCALATE 可观察；到期后新准入拒绝、已准入旧票按 response_deadline 收敛（约定范围）。
- 期限：response_deadline 写入 T/plan；不延长新准入；撤销/策略变化后旧在途记录/收敛计数可观察（协议/效果结算归 M6a，登记边界）。
- 策略/计划：`policy_install` 新版本→generation 递增、同版本同哈希幂等、同版本异哈希 `auth.policy_conflict`、降版 `auth.version_changed`；新策略后旧 plan/decide 返回 `E_CONSTRAINT_CHANGED`（无新效果）；`plan_compile` 产生新 plan_version/更新 B；`plan_get` 缺失/更新；旧 plan 不得发起新效果；supersede 前驱/版本/旧版 stale。

### M4-P04 跨对象修改与无隐式特权（EU4）
- 正例：主体 C 对非自有目标（target_owner=P0）持覆盖目标 effect_kind/target_type 的 T + 流程（REQUIRE_PROCESS 且 required_process 非零、process_version 匹配）→ ALLOW；证明无 "仅所有者可改" 硬限制；目标 owner/revision/authority_ref 经 facts 透传；受治理流程结果（目标回调成功一次/效果记录）若经 gate 可观察则核对零/一次。
- 负例：无授权→AUTH_MISSING；有授权但 REQUIRE_PROCESS 且 required_process=0→PROBLEM/AUTH_DENIED（auth.process_required）；REVISION_BOUND 且 target_revision=0→UNDECIDABLE；query flag CROSS_OBJECT 与 OP flag 不一致→失败关闭；未知 OP flags/facts codec→失败关闭；目标类型与 target handle 不符→auth.target_mismatch；元/内核/角色身份但无 T→拒绝；仅所有者身份/名称无授权→拒绝。
- 反例对照：同一主体有授权+流程通过；移除流程/授权逐项拒绝且零目标效果。

### M4-P05 关键绑定规范字节/状态/验证（EU5）
- 独立编码器按 `binding.h` 布局：AUTH_BINDING（显式 kernel default / user plugin，含 proof）、DISPOSAL_BINDING（kernel default/plugin）、MODE_GRANT（domain/cell/kernel component，conditions/proof/relations）、TYPE_BINDING（1..16 checker pins 升序）。
- 正例：`lvmps_binding_encode` 与独立字节逐字节一致且尾随哈希为独立 FNV；`decode` 往返逐字段（借用指针在缓冲内）；`content_hash` 一致；`validate` ACTIVE；size-query/短缓冲零写+required；同记录两次编码一致。
- 负例：bad format/record_version/kind/flags/key scope/未使用 key 字段非零/非法 authority/provider 组合/user 绑内核组件/用户冒充内核 provider 哈希/自绑/checker-type 插件声明/proof 超限/pin 降序或重复/缺 pin/condition 长度/codec 不一致/reserved 非零/截断/尾随/改字节/改哈希/内容哈希不符 → 精确拒绝且 out 清零/不写。
- 状态：REVOKED flag→REVOKED；`expires_at` 到界→EXPIRED；boot 代际不同→EXPIRED；`now=NULL` 对有期限记录→E_INTERNAL；无期限→ACTIVE 跨重启；TypeBinding 精确 `(type_id,type_version,content_hash)` + pins，不取 latest。

### M4-P06 provider 绑定宿主/显式默认 vs 缺失/恢复不升级（EU5/EU6）
- 显式 kernel default：`bind_provider` 写入 KERNEL_DEFAULT_EXPLICIT 记录（provider 哈希/API/FAST/caps=0/authority/issuer）；`get_provider_binding` 返回 ACTIVE；无记录→`E_NOT_READY/binding.absent`（与 `binding.default` 可区分）；显式默认绑定后 AUTH 决策可运行（对照）。
- 缺失/损坏失败关闭：无 AuthBinding 的任务/请求→AUTH hook 失败关闭（AUTH_MISSING / E_UNJUDGED 映射），不默认放行；损坏记录/当前代损坏→失败关闭，不选旧/新代；未指定不被当默认。
- 用户 provider：`bind_provider` 校验 provider ops（api/version/hash/path_class/caps/decide）；记录 provider_caps 与 m4_ops 一致；多套绑定（CELL/COMPONENT/DOMAIN）各自路由；provider 切换=新代、旧 B/决策 stale（E_CONSTRAINT_CHANGED）、不自动升级；`unbind_provider` CAS/授权；kernel scope 不可被用户解绑；`list_provider_bindings`。
- 恢复/不升级：同一记录重复绑定幂等；重绑同内容不产生自动版本升级；新 provider 版本须显式新代；未绑定的 provider 不接管；绑定损坏时不静默回退内核默认。持久化/崩溃/存储降级归 M6b（登记未覆盖）。

### M4-P07 用户授权插件路由/失效失败关闭/内核边界/strict-hot（EU6）
- 用户 provider 正例：v1-only provider 处理普通查询 ALLOW/LEGAL→请求通过一次；M4-capable provider 处理跨对象/模式授予查询；多 provider 按范围路由；provider 非 OK/非法 verdict/UNDECIDABLE/异常/超预算→失败关闭、零效果、无回退内核默认（记录故障事实若可观察）。
- v1-only + M4-special：跨对象/模式授予查询→`AUTH_UNAVAILABLE/auth.provider_unsupported`，不发送给 v1 decide、不放行。
- 内核边界：用户 provider 绑定 KERNEL_COMPONENT / 使用内核材料→`binding.user_manages_kernel`；provider_id 声称 `kplug.kernel_auth` 哈希→`binding.user_replaces_kernel`；域授权插件自绑/provider_id==issuer_id_hash→`binding.self_binding`；用户不能解绑内核 scope；内核组件请求仍由内核授权处理。
- strict-hot/慢路径：SLOW provider 在 strict-hot 下绑定被拒或决策失败关闭（`SLOW_PATH_DISALLOWED`/`auth.provider_slow`，不调用/不放行）；非 strict 下 slow 可运行并计入慢路径；fast provider 在 strict-hot 正常；不宣称 fast 无分配/系统调用（完整插桩归 M8，登记）。
- 引用保护：若当前树 M3 `lv_retire_guard_ops`/`resolve_symbol` 可用，观察已绑定 provider 卸载被 `E_DRAINING/retire.refs` 拒绝、解绑后可卸载；依赖 M3 未落盘时登记 blocked/uncovered（不假通过）。

### M4-P08 模式授予/权威/禁自授/受限父与独立授予/恢复（EU7）
- 默认受限：新 Cell 默认 RESTRICTED；M0 `lvmps_cell_core_add` 仍拒绝 UNRESTRICTED；`cell_add` restricted 无需授予；`cell_add` unrestricted 无授予→`mode.grant_missing` 且零 Cell。
- 授予权威正例：内核组件/内核材料（KERNEL_PATH+KERNEL_MATERIAL）；用户域 DOMAIN_OWNER（同 realm 根 Cell 为 grantor）显式授予；DOMAIN_AUTH_PLUGIN（AuthBinding + CAP_MODE_GRANT + ALLOW/LEGAL + owner basis + proof）通过；`cell_add` 成功创建非受限 Cell（新 Cell 代）；`grant_get/grant_check/cell_mode` 观察 ACTIVE/UNRESTRICTED。
- 负例：为 RESTRICTED 发授予→`mode.restricted_not_granted`；checker/type 插件声明→`mode.plugin_declares`；自授（grantor==subject cell/component/provider；域插件对 SELF/INSTALLED/BOUND 主体）→`mode.self_grant`；受限父派生（parent_grant_generation!=0 或父 Cell 作为授权者）→`mode.restricted_parent`；scope 不覆盖→`mode.grant_scope`；域插件无 owner basis/proof→`mode.owner_basis`；provider 无 CAP_MODE_GRANT→`mode.plugin_unsupported`；内核 scope 无内核路径→`mode.kernel_path_required`；用户 scope 用内核路径→`mode.user_authority_required`；未知 Cell→`mode.cell_unknown`；CAS 不符→`binding.generation`。
- 受限父 + 独立授予（冻结裁定 §6.3）：受限父 P 存在；由域所有者/内核路径对子 Cell 显式独立授予（parent_grant_generation=0、非父授予）→ 允许创建非受限子 Cell；父不继承模式、父不因此获得非受限；对照：由受限父作为授权者/派生授予→拒绝。
- 生命周期/恢复：授予撤销→新准入阻断（`mode.grant_revoked`）；到期→`LV_E_LEASE_EXPIRED/mode.grant_expired`；损坏→`mode.grant_corrupt`；时间受限授予跨 boot 代失效；无期限授予恢复同模式；非受限 Cell 缺/损/过期/撤销授予→`cell_mode`/准入失败关闭，不静默降级；Cell 模式不可原地修改（无 API；同 Cell 代模式不变）。

### M4-P09 跨模式/句柄模式洗白/模式≠信任（EU7）
- `cross_check`：same-mode 通过；requested_mode != target_mode→`mode.launder`；target.mode != target_mode（伪造/篡改句柄标签）→`mode.tag_mismatch`；restricted actor + unrestricted target/request 或 direction RESTRICTED_TO_UNRESTRICTED→`mode.cross_denied`；CAPABILITY_TRANSFER 把非受限目标传入受限 destination→`mode.capability_launder`；direction 与权威模式不一致→`mode.launder`；unrestricted→restricted 仅边界检查通过（执行仍由类型/授权/门决定）。
- 句柄/门：`lvmps_handle_issue` 模式标签由句柄表权威；受限 actor 请求/使用非受限目标在 gate 被拒（M0 语义）；请求 mode 与目标 mode 不符拒绝；非受限能力不得传入受限域；洗白尝试零目标回调、零预留。
- 模式≠信任：公共头/ABI 无 "trusted" 字段或由模式推导信任/隔离的 API；非受限 Cell 无 T 授权仍拒绝（模式不代替授权）；非受限仍受类型/所有权/门/处置约束（受限/非受限均需通过类型与 B）；静态核对模式未自动授予信任/隔离/其他权限；不可信隔离证据归 M8（登记未覆盖），不宣称模式提供隔离。

### M4-P10 非受限 Cell 创建与 gate mode hook 强制执行（EU7）
- 正例：合法授予 + `cell_add` 创建非受限 Cell（CellCore 记录 mode=UNRESTRICTED）；有效 T/B + 授权视图（非受限不需 allow-set 覆盖）+ gate 准入成功一次、正常结算；对照受限 Cell 需 allow-set。
- 撤销/到期/缺失：grant_revoke/到期/损坏后新准入在 mode hook 失败关闭（`mode.grant_revoked`/`mode.grant_expired`/缺失），目标回调 0 次、预留不变、BLOCKED 事实（若可观察）；旧在途按 response_deadline 收敛（结算可完成）。
- 非受限不绕授权：非受限 actor 无 T/B→AUTH 失败关闭（不放行）；非受限 actor 用受限目标/模式标签不符→mode hook/gate 拒绝；非受限仍需有效处置/类型（若 M6a disposal hook 尚未就绪，按当前 gate 配置登记边界，不假通过）。
- 模式 hook 为 fast（gate stats slow_hook_calls 不因模式检查增加）；stats `cells_created_unrestricted`、`checks`、`cross_denied` 等可观察。

### M4-P11 生命周期与独立授权连续性（EU8）
- `notify_lifecycle`（auth model/mode）：父停止/ADMISSION_CLOSED→子请求/新准入失败关闭、独立 T 账保留且父/兄弟不可借用；同一事件重复幂等；未知 Cell→`E_STALE_HANDLE`。
- OWNER_TRANSFERRED + SAME_GENERATION：独立 T 按原签发者延续（决策仍 ALLOW）；父委托 T 不延续（拒绝）；服务权/控制权转移不转移授权；不出现双主授权。
- NEW_GENERATION/NEW_IMAGE/REAUTH_REQUIRED：旧 T/B stale（`E_CONSTRAINT_CHANGED`/失败关闭），须签发者重签；不自动延续/自动重授。
- DESTROYED：B/L 清除、独立授权账保留（issuer 侧可见/不可被父使用）；FAILED：新工作失败关闭、未结责任保留（效果/清理归 M6a，登记边界）。
- 与 M3 集成边界：不把模型事件测试当 M3 生命周期/交接完整证据；M3 未落盘时登记未覆盖，M4 只验证 auth/mode 消费语义与 gate/CellCore 可观察组合。

### M4-P12 静态面、独立性与范围诚实（EU9，Python）
- 探针仅 include 公共/本地/标准头；不引用 `src/v111/internal`、实现测试、旧 `tests/negative/expected.json`、旧 309；配置探针齐全；oracle 文件齐全；范围声明 M4 切片/不关闭 MPS；无旧 309 计数；公共头自包含与 API 面（复用/兼容 v111-check 口径，静态检查不替代运行）；M4 符号/ops 公开面存在核对；oracle 溯源（D13/T5，不引实现预期表）。

### M4-P13 运行器/诊断诚实自检（EU9，Python；非验收）
- 零判据/空检查失败；超时/信号/启动失败分类；负例四条件；计数公式；run 目录只增不覆盖；blocked-only→blocked；变异对照（构造假 pass 被后置校验拒绝）。

## 4 环境、命令与证据

- 环境：WSL2 Ubuntu（按 T4/M1/M2：GCC 11.4、Python 3.10、GNU Make 4.3、git 2.34）；独立 ext4 BUILD（如 `/var/tmp/lv-mps-m4v`）；探针/夹具日志写 `/var/tmp`，不改仓库构建产物。
- 真实 ABI 构建（实现 lane 停写、lead 冻结快照后）：
  ```sh
  make -j8 BUILD=/var/tmp/lv-mps-m4v/lib v111-build v111-cic v111-plugins
  python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m4v
  ```
- 规划/自检（非验收）：`--backend planning`；只跑 M4-P12/P13。
- 证据：`audit/verification/v111/M4/runs/<run-id>/`（`env.md`、`result.json`、`summary.md`、`raw/`），append-only；记录 commit/tree_hash/lib SHA/探针二进制 SHA、命令、环境、每探针 case、退出判据、MPS 切片、未覆盖、`legacy_309_counted=false`。
- **当前状态**：M4 实现 lane（m4-auth/m4-modes）尚在落盘；本计划/oracle/探针骨架先落盘。真实 ABI 结果待实现落盘、lane 停写与 lead 冻结快照通知后以新 run-id 记录；在真实 run 之前，M4 结论为“未执行/未完成”，不得写成通过。

## 5 验收门与签收条件（M4 切片）

1. M4-P01–P11 全部 pass（无 fail/error/blocked/timeout/signal/start_error），每探针 expected>0、计数公式成立；P12/P13 pass。
2. 每个 EU1–EU9 均有至少一个真实 ABI 正例 + 负例/对照；关键负例具名 reason/detail 与零效果同时成立；故障/并发/原子性项有独立 case（并发/压力完整证据归 M8）。
3. 异源 oracle 可追溯（每 case 注释 oracle 编号）；静态面/独立性检查通过；不使用实现预期表/旧 309。
4. 真实 ABI signoff 以 lead 冻结快照（tree/lib/kplug SHA）与停写通知为准；signoff run 的 `result.json` 为判定权威；run 只增不改。

## 6 未覆盖与不能外推（计划口径）

- 不关闭 MPS-33/34/39/40/46/51/54 整项或 G3/G4/G5 门；M4 只验证授权/模式/绑定切片的真实 ABI 行为。
- 持久化/恢复编排/崩溃/断电/存储降级（M6b）与 outbox/效果结算（M6a）不在 M4；M4 验证记录层/消费语义与同绑定恢复/不升级的契约面。
- M3 生命周期/交接/retire guard/user plugin loader 完整实现未落盘时，相关集成点（真实卸载保护、真实 user plugin 解析、真实父停止/移交编排）登记 blocked/uncovered；M4 以公开 ABI 可观察面（model/mode ops notify、bind_provider 指针、gate/CellCore）验证消费语义，不冒充 M3 证据。
- 跨进程/隔离/信任锚/性能分位/fast 无分配无系统调用插桩、不可信原生隔离归 M8；M4 只验证 fast/slow 分类、strict-hot 拒绝与模式≠信任的可观察部分。
- 用户授权插件语言/桥（M7）、真实内核更新/自举（M6c）不在 M4。
- 旧 309/旧 expected/实现预期表不计入；planning run 不计验收。
