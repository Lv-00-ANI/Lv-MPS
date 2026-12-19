# lv-MPS M4.1 契约与公共头报告（授权 / 模式 / 关键绑定 / 多来源 / 非受限）

| 项 | 内容 |
|---|---|
| 任务 | task-33：M4.1 M4 契约与公共头（授权/模式/绑定/多来源/非受限） |
| 执行者 | m4-contract（L0 委托） |
| 日期 | 2026-12-19 |
| 状态 | **已冻结（lead 评审 2026-12-19，见 `audit/implementation/v111-m4-contract-review.md`）；本代理停写；未提交、未推送** |
| 依据 | AGENTS.md；D13 v1.11（§6.1–6.7、§7、§8.2–8.5、§9.5、§10.4/10.6、§12.1/12.5、§19.1–19.4、附录 B/C）；P-013（D1/D3/D4/D7/D9）；架构报告 §3.4/§6/§8/§10/§15/§18；T5 MPS-33/34/39/40/46/51/54；M2 出口评审；冻结 M0/M1/M2 头；M3/M6b 落盘头（对接） |
| 写区 | `include/lvmps/kernel/auth.h`、`include/lvmps/kernel/binding.h`（新）、`include/lvmps/kernel/modes.h`（新）、`include/lvmps/plugin/auth.h`、本报告 |
| 未改动 | README、`tests/v111/harness/**`、Makefile、scripts、M1/M2 其他已有头（common/abi/type/gate/cell/constraint/meta/initial/type/checker/plugin/disposal 等）、M3/M6b 头、旧 `src/`/`tests/`/`examples/`、`external/`、D13/提案正文；未执行 git commit/push/reset/checkout |
| 实现边界 | 本任务只定稿 M4 公共 ABI 与契约，**不写实现/桩**；M4 实现、持久化/恢复、独立验证由后续 lane 落地；M0/M1/M2 证据与旧 309 项不计入 M4 |

## 0 结论摘要

1. **公共头：新增 2 个、追加扩展 2 个**。新增 `kernel/binding.h`（关键绑定结构记录、规范编码/校验、恢复/不自动升级规则）与 `kernel/modes.h`（模式授予/权威/跨模式/受限父规则）；追加 `kernel/auth.h`（M4 完整内核默认授权模型 P/T/B/L、多来源、委托/独立、撤销/到期、策略/计划、响应期限、绑定宿主、跨对象接口、生命周期）与 `plugin/auth.h`（M4 授权插件扩展：绑定语义、特殊查询 flags/facts、`lvmps_auth_m4_v1` 可选扩展与 caps）。当前公共头总数为 41（26 M1/M2 + M3 新增 10（含 M3.2 后续新增 `kernel/unit.h`）+ M4 新增 2 + M6b 新增 3；M4 落盘时为 40，最新快照为 41）。
2. **不改变 M1/M2 冻结语义**：`LVMPS_KERNEL_AUTH_API_VERSION`、`LVMPS_AUTH_API_VERSION` 均保持 **1**；`LVMPS_KERNEL_AUTH_OPS_SYMBOL`、`lv_kernel_auth_ops`、`lv_auth_ops`、`lv_auth_query`、`lv_auth_result`、`lv_auth_binding_record` 的布局/字段/常量/错误映射不变；M1 的显式默认绑定与 AUTH hook 语义保留。M4 全部为**追加式**：新结构、新可选 ops 符号、新 detail token；错误码与 `lv_reason` 闭集不扩。
3. **完整内核默认授权**：`lv_kernel_auth_model_ops`（`lvmps_kernel_auth_model_ops_v1`）给出 P（能力快照 Cp）/T（授权 Ct、签发者、主体、目标实例、有效/到期、响应期限、到期动作、前驱/父授权）/B（本地绑定）/L（运行账）；支持父级委托与多来源独立授权、逐项生效/撤回、签发者边界、到期/响应期限、策略版本/代际与决策计划、跨对象修改查询、逐来源 explain、提供者绑定宿主与生命周期重签。
4. **用户授权插件 ABI/绑定**：AuthBinding 结构记录区分**显式 kernel default**（`LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT`，provider 为 `kplug.kernel_auth`）与**用户插件**（`LV_BINDING_AUTH_USER_PLUGIN`）；**缺失/损坏/不可用失败关闭，绝不回退默认放行**；“未指定”须在装配/域所有者绑定阶段物化为显式默认记录（运行时 ABSENT 即缺失）。支持多套用户插件按 CELL/COMPONENT/DOMAIN 作用域并存；内核组件仅内核路径/内核默认；用户插件不能替换/接管/自绑内核授权；provider 失效/超预算/慢路径违规/卸载失败均失败关闭并记录；引用保护经 M3 retire guard。
5. **模式授予（受限/非受限）**：默认受限；非受限须显式 ModeGrant；权威仅内核路径（内核组件）、域所有者/装配路径/域绑定授权插件（用户域，后者须保留域所有者依据并经 `LV_AUTH_M4_CAP_MODE_GRANT` 决策）；禁止自授（自身/自身安装/自身绑定的组件，checker/type 插件声明直接拒绝）；受限父域不得自动产生/派生非受限子域；模式按 Cell 代际不可变、变更须新代/重新授权；恢复同模式/同一授予、时间受限授予跨启动代失效；句柄/能力模式标签以句柄表为准，非受限能力不得传入受限域，跨模式只经受治理入口；非受限不绕过类型/所有权/门/处置，只移除允许集合覆盖要求；模式与信任/隔离两轴独立。
6. **关键绑定结构记录**：统一 `lv_binding_record`（kind：AUTH_BINDING / DISPOSAL_BINDING / MODE_GRANT / TYPE_BINDING），键为 `(kind, lv_binding_key)`；显式默认/缺失/损坏/过期/撤销状态可区分；`record_generation` 按逻辑键单调、只增历史、不可回退/覆盖；规范字节（format/kind/version/key/元数据/kind 载荷/尾随 content_hash）与 `lvmps_binding_encode/decode/content_hash/validate` 定义；TypeBinding 固定 `(type_id,type_version,content_hash)` 及 checker pins（即 TypePin + checker 绑定），绝不取 latest；恢复同绑定、不自动升级。store.h（M6b）已按此对接。
7. **跨对象修改/多来源接口**：`lv_auth_op_facts`（含 target owner/object/revision、required_process、authority_ref、policy_version、response_deadline）与 query flags 表达跨对象修改；任意插件（含元/用户授权插件）取得授权并通过受治理流程即可修改其他对象，无“仅所有者可改”硬规则，元/名称/来源/内核身份无隐式权限；流程缺失/`required_process==0` 时拒绝；多来源按项计算（`explain` 暴露逐来源），显式拒绝优先、缺覆盖不通过、父/兄弟不可借用。
8. **错误映射**：M4 全部用既有 `lv_err`/`lv_reason` 闭集 + 稳定 `lv_diag.detail` token（`auth.*`/`mode.*`/`binding.*`）；各头注释给出逐操作映射，本报告 §2.6 汇总。
9. **自测与证据**：WSL Ubuntu/GCC 11.4.0 实跑：`check-headers` **41 公共头 PASS**（独立包含、C17 -Werror、user/kernel 隔离）；ad hoc 自测 **M4_SELFTEST_OK headers=41 provider_hash=f04b5d7ad3765230**（全 41 头联合包含 + M4 常量/布局静态断言 + helper/ops 函数指针签名 + provider id FNV 对照）；`check-ascii` **100 files OK**；M3/M6b 联合包含 `COMBINED_OK`；`v111-check` **PASS（RC=0；`[contract-check] PASS: 104 checks`、`[headers] PASS: 41 public headers`，M1/M2 lib + libcic + contract_check 全部构建通过，含 M1 `auth_service.c`/`initial_group.c` 在新头下编译）**；`check-doc` **PASS（RC=0）**。说明：首轮 `v111-check` 曾因 m7-bridge 正在编辑的 `src/v111/kernel/bridge/bridge_handover.c` unused-but-set-variable 中止；m7 修正后复跑通过，最终以复跑为准。**未**跑 M4 实现/独立验证/全量测试。
10. **已裁定/已冻结**：lead 于 2026-12-19 接受 task-33 并冻结 5 头/L0-M4-01..07，13 项裁定见 `v111-m4-contract-review.md` 与本报告 §10；`lvmps_auth_m4_v1` 获取面由 M3.2 `lv_meta_loader_ext_ops.resolve_symbol` 提供（缺失仍失败关闭）；实现拆分为 m4-auth/m4-modes/m4-verifier，README/harness 由 lead task-42 统一整合；本代理保持停写。未关闭任何 MPS 或 G 门。

## 1 交付物与头清单

| 文件 | 变更 | 大小 | 说明 |
|---|---|---:|---|
| `include/lvmps/kernel/binding.h` | **新增** | 34,911 B | 关键绑定记录（AuthBinding/DisposalBinding/ModeGrant/TypeBinding）、键/作用域/权威/状态/生命周期事件、规范字节布局、`lvmps_binding_content_hash/encode/decode/validate`、缺失/损坏/显式默认/恢复不升级规则、detail token |
| `include/lvmps/kernel/modes.h` | **新增** | 19,470 B | 模式服务 ops（`lvmps_mode_ops_v1`）、授予/查询/撤销/校验/带授权建 Cell/模式读取/跨模式检查/生命周期通知/统计；权威/自授/受限父/句柄模式标签/恢复/信任两轴规则与错误表 |
| `include/lvmps/kernel/auth.h` | **追加** | 55,657 B | 保留 M1 全部声明；追加 P/T/B/L、多来源/委托/独立、撤销/到期/响应期限、策略/决策计划、跨对象 OP facts 规则、提供者绑定宿主、生命周期通知、模型 ops（`lvmps_kernel_auth_model_ops_v1`）、AUTH hook 行为与错误表 |
| `include/lvmps/plugin/auth.h` | **追加** | 19,080 B | 保留 M1 `lv_auth_ops` 等全部声明；追加 M4 绑定/多来源/跨对象/模式参与语义、query/result flags、facts codec、`lv_auth_op_facts`、`lv_auth_mode_grant_facts`、facts 编解码 helper、`lvmps_auth_m4_v1`（`lv_auth_m4_ops` + caps） |
| `audit/implementation/v111-m4-contract-report.md` | 新增 | — | 本报告 |

**M1 兼容性实查**：

- M1 常量/符号未变：`LVMPS_KERNEL_AUTH_API_VERSION=1`、`LVMPS_KERNEL_AUTH_OPS_SYMBOL="lvmps_kernel_auth_ops_v1"`、`LVMPS_AUTH_API_VERSION=1`、`LVMPS_AUTH_SYMBOL="lvmps_auth_v1"`、`LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH` 与 `kplug_kernel_auth.c` 中 `0xf04b5d7ad3765230` 一致（自测复算 FNV 通过）。
- 既有 `lv_kernel_auth_ops`、`lv_auth_ops`、`lv_auth_query`、`lv_auth_result`、`lv_auth_binding_record`、`lv_initial_services`、`lv_cell_spec`、`lv_gate_request` 等结构**未改字段/布局**；`meta_loader.c` 对 v1 auth ops 的校验（`flags == 0`、`provider_id/hash` 等）仍成立。
- `kernel/auth.h` 新增 include（`plugin/auth.h`、`kernel/binding.h`、`kernel/constraint.h`）不引入循环；M1 `auth_service.c`、`initial_group.c` 在新头下编译通过（见 §5）。
- 未改 `tests/v111/harness/contract_check.c` 与 required 头集合；既有 M1 静态断言（`LVMPS_AUTH_API_VERSION==1`、`LVMPS_KERNEL_AUTH_API_VERSION==1`、`LVMPS_KERNEL_AUTH_OPS_SYMBOL`）仍满足。**harness/README 的 M4 增量（当前 41 头、M4 断言/口径）由 lead 整合**（§6.12）。

## 2 关键契约决策

### 2.1 完整内核默认授权模型（P/T/B/L、多来源、委托/独立、撤销/到期、策略/计划、响应期限）

- **定位**：P/T/B/L 是**内核默认授权插件**（`kplug.kernel_auth`）的参考模型（D13 §6.1/§19.2），不是对所有授权插件的强制结构；用户插件继续通过 `plugin/auth.h` 的 `decide/observe` 实现任意结构（grant/ACL/capability/RBAC 自由）。
- **P 能力快照**：`lv_auth_capability_snapshot`（`snapshot_version` 服务分配、`content_hash`、`type_content_hash`、`impl_version`、`param_limit_units`、`compiled_rule_version`、`cp_view_id/version`、`cp_count/cp_format/cp`、`source_ref`）。Cp 复用 M1 编译允许视图 entry 语义（`(effect_kind,target_type)`、`DENY/ALLOW`、`ANY`/target 0 通配、`max_units`，空集=显式空能力范围而非无限）。
- **T 授权**：`lv_auth_grant`（`grant_id/auth_version`、`issuer_domain`、`issuer_kind`、`source_kind`、`issuer_cell/issuer_id_hash`、`subject`、`principal`、`target_instance`、`resource_owner`、`predecessor_ref`、`parent_auth_ref/parent_auth_version`、`p_ref`、`resource_limit_units`、`ct_view_id/version`、`ct_count/ct_format/ct`、`expiry_action`、`valid_from/expires_at/response_deadline`、`authority_proof`、`content_hash`）。T 为短期授权，不写入结构仓库；崩溃/恢复后重新取得。
- **多来源**：同一主体可持多项 T。`issuer_kind`：
  - `PARENT_DELEGATE` → `DELEGATED`：必须钉住父 T 的 `parent_auth_ref`+`parent_auth_version`，父 T 当前、ACTIVE、带 `LV_AUTH_GRANT_FLAG_DELEGABLE`；签发者 Cell 须为 subject 的父/祖先；子 Ct ⊆ 父 Ct、子资源上限 ≤ 父、目标实例/p_ref 一致；父未标记可委托即拒绝。
  - `RESOURCE_OWNER` / `DOMAIN_OWNER` / `KERNEL` / `OTHER_AUTHORITY` → `INDEPENDENT`/`ROOT`：不经过父级，可超出父级范围；分别校验资源所有者（`issuer_cell==有效 resource_owner`）、域所有者（同 realm 根 Cell 或配置所有者）、内核路径、其他权威（须非空 `authority_proof` 并由宿主权威登记核验）；Ct ⊆ P.Cp、额度不超 P.param 与 `resource_limit_units`。
  - **不可借用**：只评估 `subject == query.subject` 的 T 与 B 引用的 T；父/兄弟 T 不进入子请求；T 的 subject 不可改写；独立 T 的签发者账务在子域停止/销毁后保留但不被父级使用。
  - **逐项生效/撤回**：父级撤回自己的委托只影响该 T 及其委托后代（父链校验失败），不影响其他签发者的独立 T；任一生效 T 覆盖且无显式拒绝即可执行；显式拒绝（匹配 DENY、空 Ct、超额、被撤销/到期的被钉住 T）优先；缺覆盖/无有效 T 为 `UNDECIDABLE/AUTH_MISSING`；显式拒绝为 `PROBLEM/AUTH_DENIED`。
- **撤销/到期/版本**：
  - `grant_revoke`：仅签发者或有权上级可撤回；CAS `expected_auth_version`；撤回终止该版本；不删除独立账本。
  - 到期边界 `now >= expires_at`（同 boot generation）；过期或时钟依据失效（boot generation 不同）→ 失效，不依赖定时器；`expiry_action` 取 `RECLAIM/ESCALATE`（来自任务，无全局硬编码期限）。
  - `supersede`：`predecessor_ref` + 期望版本；同 `grant_id` 新 `auth_version = old+1`；旧版 `SUPERSEDED` 不再用于新准入；旧在途按旧 T 的 `response_deadline` 收敛。
- **策略版本/决策计划**：`policy_install`（`policy_version` 内容版本非降、`policy_generation` 单调递增；同版本同哈希幂等、同版本异哈希 `auth.policy_conflict`、回退 `auth.version_changed`）；新策略使所有计划 stale；`plan_compile` 在当前策略下重判 B（新 `plan_version`，更新 B）；`plan_get`；旧计划的请求返回 `LV_E_CONSTRAINT_CHANGED`（out.status），旧票可结算但不得发起新效果；响应期限约束旧在途收敛。
- **B/L**：`lv_auth_local_binding`（subject/instance、binding_gen/task_gen、grant/auth_version、p_ref、effective_generation、service_protocol_version、compiled_view、provider_binding_hash、policy/plan 版本、mode）；`lv_auth_runtime_ledger`（in_flight/reserved 镜像 CellCore/gate、consumed、pending_convergence_ops、response_deadline、disposal_ref）。单任务只用自身 B 与局部账；L 不写回 P/T。
- **模型 ops**：`capability_install/get`、`grant_issue/get/list/revoke`、`task_bind/unbind/get_binding`、`ledger_get`、`policy_install/plan_compile/plan_get`、`decide/explain`、`bind_provider/get/unbind/list_provider_bindings`、`notify_lifecycle`、`stats`。`decide` 要求 `OP_V1` facts（由 AUTH hook 从 gate 请求构造）；模型判定规则在 `kernel/auth.h` “Normative model rules” 注释中逐条固定。
- **M1 兼容**：v1 显式默认绑定继续有效；M4 AUTH hook 接受匹配的 v1 绑定并按 M1 失败语义处理；当完整 B 存在时 B 权威、不一致失败关闭。**M4 实现须保留 v1 ops 行为**。

### 2.2 用户授权插件 ABI、绑定与失败关闭

- **绑定记录**：AuthBinding 是 `kernel/binding.h` 的结构记录；`auth_kind` 二选一：显式 kernel default（provider=`kplug.kernel_auth`，记录 `LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH`、provider_version、API=1、path_class=FAST、caps=0）或 user plugin（provider_id/hash/version/api/path_class/caps 与 ops 一致）。`provider_caps` 记录插件声明的 M4 caps（与 `lvmps_auth_m4_v1` 一致；缺失为 0）。
- **缺失 vs 显式默认 vs 未指定**：运行时 ABSENT = 缺失 = 失败关闭（`AUTH_MISSING`/`E_NOT_READY binding.absent`）；显式默认是有效记录（`binding.default`）；“未指定”是装配/域所有者的配置态，必须在绑定阶段写成显式 kernel-default 记录。**不存在运行时隐式回退**（P-013 D3；D13 §12.5）。损坏（decode/hash/字段不符）失败关闭；当前代损坏不得静默选用旧/新代。
- **多套并存与作用域**：不同用户插件可分别绑定到 CELL/COMPONENT/DOMAIN；解析顺序 CELL > COMPONENT > DOMAIN > KERNEL_COMPONENT；内核组件仅内核默认+内核路径，用户绑定或用户 provider 冒充 `kplug.kernel_auth` 直接拒绝（`binding.user_manages_kernel`/`binding.user_replaces_kernel`）；域授权插件不能自绑（`binding.self_binding`）。
- **失败关闭**：user provider 非 OK/非 LEGAL/UNDECIDABLE/超预算/异常/不可用/绑定损坏 → 其治理域失败关闭并记故障事实；**绝不回退内核默认放行**，也不尝试其他 provider；provider 切换/版本更新必须显式新绑定代（无自动升级）；旧绑定决定的请求 stale（`E_CONSTRAINT_CHANGED`）直到重判/重绑；绑定中的 provider 卸载受 M3 retire guard 保护（live hold → `E_DRAINING/retire.refs`），失效则失败关闭。
- **热/慢路径**：fast 必须有界（无分配/阻塞/系统调用/声明预算）；slow 在提交锁外调用并计入；strict-hot 拒绝 slow 绑定或失败关闭；绑定记录持久化 path_class 以便恢复时校验。
- **M4 特殊查询**：普通查询仍走 v1 `decide`；跨对象/模式授予查询仅发给导出 `lvmps_auth_m4_v1` 且具相应 `LV_AUTH_M4_CAP_*` 的 provider，否则失败关闭（`auth.provider_unsupported`）；只支持 v1 的插件**不会收到** M4 特殊查询，也不得放行。M4 host 用 M3.2 `lv_meta_loader_ext_ops.resolve_symbol(load_id, LVMPS_AUTH_M4_SYMBOL, &out)` 解析该可选符号（仅 ACTIVE 插件；缺符号→caps=0；指针仅在 loaded 期间有效、不得跨 unload 缓存），并记入 AuthBinding `provider_caps`。`decide_m4` 不得在错误/预算耗尽/未知 flags/facts/信息不足时 ALLOW。
- **facts**：`lv_auth_op_facts`（codec 1）统一普通与跨对象操作；`lv_auth_mode_grant_facts`（codec 2）用于域授权插件参与模式授予；事实结构含 `struct_size`/flags/reserved 校验与编解码 helper（`lvmps_auth_op_facts_encode/decode`、`lvmps_auth_mode_grant_facts_encode/decode`）。
- **策略版本**：`result.policy_version` 必须等于 `query.policy_version` 才可 ALLOW；变更须重判，旧许可不随新策略生效。

### 2.3 模式授予与跨模式

- **默认受限**：新 Cell/任务/绑定默认受限；`ModeGrant` 仅记录 `LV_MODE_UNRESTRICTED`（受限是缺省，不建授予记录；为受限模式发授予拒绝 `mode.restricted_not_granted`）。
- **权威**：
  - 内核组件/内核材料：`KERNEL_PATH` + `LV_BINDING_FLAG_KERNEL_MATERIAL`，仅内核路径；用户插件/用户权威不得授予内核组件。
  - 用户域：`DOMAIN_OWNER`、`ASSEMBLY`（域所有者配置路径）、或域绑定的 `DOMAIN_AUTH_PLUGIN`（须有域所有者依据：非空 `authority_proof` + 匹配的 AuthBinding hash，且 provider 具 `LV_AUTH_M4_CAP_MODE_GRANT` 并返回 ALLOW/LEGAL）。
  - checker/type 插件：`LV_BINDING_AUTHORITY_CHECKER_PLUGIN/TYPE_PLUGIN` 仅用于识别并拒绝（`mode.plugin_declares`）；永不合法。
- **禁止自授**：grantor 不得等于 subject Cell/组件/provider；`DOMAIN_AUTH_PLUGIN` 不得对 `subject_relation` 含 SELF/INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR 的主体授予（这些关系由发行权威从安装/绑定记录推导，不由受授者自报）；服务必须核验安装/绑定记录，无法证明时失败关闭。
- **受限父域**：
  - 每个新 Cell 都必须有自己的显式授予；父级模式或父级授予**不继承**；非受限父域不自动授予子域。
  - 无授予、或由受限父域自动产生、或派生授予（`parent_grant_generation != 0`）且父域受限/父 Cell 作为授权者 → 拒绝（`mode.restricted_parent`）。
  - 由合法权威（内核路径/域所有者/装配/域授权插件+owner basis）签发、**显式**指向该子域/子域范围的独立授予可在受限父域下创建非受限子 Cell；父级不是授予者、不继承模式。该口径见 §6.3 待裁。
- **Cell 代际与恢复**：模式按 Cell 代际不可变，无原地改模式 API；变更须新 Cell 代 + 新授予/重授权；M0 `lvmps_cell_core_add` 行为不变（仍拒绝 unrestricted），M4 `cell_add` 是受治理路径（校验授予后经 CellCore 扩展建 Cell）；恢复同模式/同一授予，不自动升级；受期限授予跨启动代失效；非受限 Cell 缺失/损坏/过期/撤销授予 → 新工作失败关闭（不静默降级、不放行）；受限缺省无授予为正常受限态。
- **句柄/能力模式标签**：`lv_handle.mode` 由句柄表持有，请求模式须等于目标模式；受限 actor 不能用非受限目标/入口；非受限能力不得传入受限域；`cross_check` 对边界（槽位/通道/桥/转移）给出 `mode.cross_denied`/`mode.capability_launder`/`mode.launder`/`mode.tag_mismatch`；gate/句柄表仍权威；`LVMPS_MODE_ANY` 仅查询，不授权。
- **非受限语义边界**：非受限不绕过类型、所有权、门、处置与效果记录；仅移除逐操作编译允许集合覆盖（`constraint` 允许视图）；受限热路径仍只用编译本地视图；非受限仍需显式 T 授权与有效 ModeGrant。模式≠信任/隔离：非受限不等于可信/已隔离，受限不等于物理隔离；不可信原生仍须独立进程/最小 OS 权限/实际资源入口（M8/MPS-51）。
- **实现对接**：模式服务随 `kplug.kernel_auth` 导出 `lvmps_mode_ops_v1`，并注册 fast gate hook 复核非受限 actor 的 ModeGrant 有效性（撤销/到期/缺失即阻断）；M0/M1 受限路径不受影响；M4 实现需给 CellCore 增加内部扩展入口与模式 hook；约束服务需对非受限 actor 不要求 allow view 覆盖（详见 §4）。

### 2.4 关键绑定结构记录、规范编码与恢复

- **记录种类**：`lv_binding_kind`：AUTH_BINDING=1、DISPOSAL_BINDING=2、MODE_GRANT=3、TYPE_BINDING=4；统一 `lv_binding_record`（`struct_size/kind/record_version/flags/key/record_generation/content_hash/issued_at_ns/expires_at_ns/boot_generation` + 联合载荷）。`lv_binding_key`（scope、realm、domain、cell、instance、component_id_hash/version）组成逻辑键 `(kind,key)`；作用域 DOMAIN/COMPONENT/KERNEL_COMPONENT/CELL/INSTANCE 的字段约束固定。
- **载荷**：AuthBinding（kind、authority、provider path/API/version/caps/id、issuer、proof）；DisposalBinding（kernel default | plugin、provider、issuer、proof）；ModeGrant（mode、authority、scope_flags、subject_relation、grantor、authority_binding_hash、parent_grant_generation、conditions、proof）；TypeBinding（format、type_id/version/content_hash、model hash、checker pins：id/hash/version/path_class/content_hash，排序唯一，1..16）；TypePin 与 `type.h` 的 `lv_type_pin` 字段对应，不重复定义；checker pin 对应 `lv_checker_binding`。
- **版本化/只增**：`record_generation` 按逻辑键单调（≥1）；同键仅一个当前代；旧代保留历史、不得覆盖/回退/复活；同代异内容拒绝（`binding.generation`/`E_CONSTRAINT_CHANGED`）；`record_version=1`/`format=1`/`codec=1`；未知版本拒绝。
- **规范字节**：小端无填充；字段顺序见 `binding.h` 注释；字符串=u32 长+字节；slice/evidence 带长度；checker pins 按 `(checker_id bytes, checker_version)` 升序；尾部 u64 `content_hash = FNV-1a64(前导全部字节)`。`lvmps_binding_encode` 输出含尾随 content_hash 的规范载荷；`decode` 校验并令指针借用输入；`validate` 重算哈希、检查字段/权威/时间状态（`ACTIVE/EXPIRED/REVOKED`；损坏返回错误）；服务请求记录用 `record_generation=0/content_hash=0/issued_at=0`，由服务校验后赋值再持久化。
- **缺失/损坏/显式默认/恢复表**：

| 记录 | ABSENT（缺失） | CORRUPT | EXPIRED/REVOKED | 显式默认 | 恢复/升级 |
|---|---|---|---|---|---|
| AuthBinding | 失败关闭（`AUTH_MISSING`/`E_NOT_READY`），不默认放行 | 失败关闭 | 失败关闭 | 有效记录 kind=KERNEL_DEFAULT_EXPLICIT，`binding.default` | 同绑定/同 provider 版本；不自动升级；provider 切换需新代 |
| DisposalBinding | 内核默认处置 + 报告记录“默认处置” | 默认处置 + 记录损坏 | 默认处置 + 记录 | kind=KERNEL_DEFAULT 显式记录 | 同绑定；用户插件失效回默认并追加事实（M6a） |
| ModeGrant | 受限缺省（非受限 Cell 则失败关闭/阻断） | 失败关闭/阻断 | 失败关闭/阻断 | 不适用（受限无需授予） | 同模式/同一授予；时间受限跨启动代失效；不自动升级 |
| TypeBinding | 阻断（不取 latest） | 阻断 | 阻断 | 不适用 | 精确类型版本+checker pins；缺失/不符阻断；不升级 |
| 通用 | 不合成默认记录；`binding.absent` | `binding.corrupt` | `binding.expired`/`binding.revoked` | 仅 Auth/Disposal 有显式默认语义 | 当前代损坏不静默选旧/新代 |

- **与 store.h 对接**：M6b `store.h` 已 include `binding.h`，持久化 envelope（`LVMPS-BR` 64B + payload=`lvmps_binding_encode` 规范字节）；`put_binding` 要求代际单调/只增、同代同字节幂等；`get_binding` 区分 ABSENT/CORRUPT/EXPIRED/REVOKED/ACTIVE（`binding.absent/corrupt/expired/revoked`），缺记录绝不默认；`list_bindings` 坏记录报 `binding.corrupt` 不静默跳过。恢复编排（M6b recovery）按上述表核验并恢复同绑定。

### 2.5 跨对象修改与多来源接口

- **表达**：普通与跨对象操作统一用 `lv_auth_query` + `LV_AUTH_QUERY_FLAG_CROSS_OBJECT` + `lv_auth_op_facts`（`target_owner`、`target_object_id`、`target_revision`、`required_process`、`process_version`、`authority_ref`、`policy_version`、`response_deadline`、`units`、`effect_kind/target_type`）；跨对象时 OP flag `LV_AUTH_OP_FLAG_CROSS_OBJECT` 与 query flag 须一致。
- **规则**：任何插件（普通/任务/协议实例/元协议/元内容/用户授权插件）取得相应 T（覆盖目标 effect_kind/target_type/units）且满足受治理流程即可修改其他对象/协议/域关系；默认模型不设“只有所有者/元协议能改”的硬限制；元/名称/来源/内核身份不带来隐式权限；无授权/越界/未过流程零效果。若 OP flag `REQUIRE_PROCESS` 且 `required_process==0`（或 provider 无法核验流程）→ 拒绝（`auth.process_required`）；`REVISION_BOUND` 且 revision=0 → 失败关闭；实际目标 revision/代际须在真实受治理资源入口复核（gate/资源协议，不只任务开始检查一次）。
- **多来源观察**：`decide` 返回三态+原因+policy 版本+证据+flags；`explain` 逐项列出每个生效 T 的 `source_kind/verdict/matched/grant_id/auth_version/issuer`；聚合规则见 §2.1；父/兄弟借用不可能通过构造发生。
- **反例覆盖口径**：无授权/元身份/内核身份/名称来源 → `AUTH_MISSING` 零效果；无流程 → 拒绝；跨对象有授权+流程 → 允许并记录；仅所有者能改的硬规则不得出现（若实现把非所有者一律拒绝，违反契约）。实际流程/协议校验属 M3/M5 与用户授权插件；M4 契约只固定事实字段、模型规则与失败语义。

### 2.6 错误 / 原因 / detail 映射汇总

错误码闭集与 `lv_reason` 不扩；detail 为稳定借用字符串。各头注释有逐操作表；下表为跨头汇总（主契约是 status+reason，detail 用于细分）。

| 场景 | status / reason | detail token |
|---|---|---|
| 参数/struct_size/flags/容量参数非法 | `E_INTERNAL` / `INTERNAL` | `auth.args`、`mode.args`、`binding.args` |
| 表/容量耗尽；编码缓冲不足 | `E_POOL_FULL`/`CAPACITY`；`E_ARENA_FULL`/`CAPACITY` | `auth.capacity`、`mode.capacity`、`binding.capacity` |
| 绑定缺失（查询/存储读取） | `E_NOT_READY`/`NOT_READY` | `binding.absent` |
| 绑定损坏/哈希/格式/字段不符 | `E_TYPE_MISMATCH`/`TYPE_MISMATCH` | `binding.corrupt`（auth/mode 侧 `auth.binding_corrupt`/`mode.grant_corrupt`） |
| 绑定过期 / 撤销 / 代际冲突 | `E_LEASE_EXPIRED`；`E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`；`E_CONSTRAINT_CHANGED`/`BINDING_STALE` | `binding.expired`、`binding.revoked`、`binding.generation` |
| 显式默认 vs 缺失 | 显式默认成功并记录；缺失失败关闭 | `binding.default` vs `binding.absent` |
| 用户插件绑定内核组件 / 冒充内核授权 / 自绑 | `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE` | `binding.user_manages_kernel`、`binding.user_replaces_kernel`、`binding.self_binding` |
| 授权签发：P 未知 / 父授权缺失 / 父不可委托 / 非父子 / 越界或超限 / 签发者无权 / 签发者不可用 | `E_OUT_OF_SCOPE`（MISSING_COVERAGE/OWNER_MISMATCH/OUT_OF_SCOPE/AUTH_UNAVAILABLE）或 `E_STALE_HANDLE` | `auth.cp_unknown`、`auth.parent_grant_missing`、`auth.parent_not_delegable`、`auth.not_parent`、`auth.delegation_exceeds`/`auth.resource_limit`、`auth.issuer_unauthorized`、`auth.issuer_unavailable` |
| 授权版本/前驱/撤回 | `E_CONSTRAINT_CHANGED`/`VERSION_MISMATCH`；`E_STALE_HANDLE`/`HANDLE_STALE`；`E_OUT_OF_SCOPE`/`OWNER_MISMATCH` | `auth.version_changed`、`auth.grant_stale`、`auth.grant_revoked`、`auth.grant_expired`、`auth.grant_unknown`、`auth.revoke_unauthorized` |
| B 绑定：subject 不属 T / 缺绑定 / provider 不符 | `E_OUT_OF_SCOPE`/`OWNER_MISMATCH`；`E_NOT_READY`；`E_OUT_OF_SCOPE` | `auth.subject_mismatch`、`auth.binding_missing`、`auth.binding_corrupt`、`auth.wrong_provider` |
| 策略/计划 | 同版本异哈希 `E_TYPE_MISMATCH`/`VERSION_MISMATCH`；降版 `E_CONSTRAINT_CHANGED`；计划缺失 `E_NOT_READY`；stale `E_CONSTRAINT_CHANGED`/`CONSTRAINT_CHANGED` | `auth.policy_conflict`、`auth.version_changed`、`auth.plan_missing`、`auth.plan_stale` |
| 模型决策（返回 LV_OK + 决策） | 无源/缺覆盖：`UNDECIDABLE`+`AUTH_MISSING`；显式拒绝/空集/超额/被撤/到期/缺流程：`PROBLEM`+`AUTH_DENIED`；stale：`out.status=E_CONSTRAINT_CHANGED`；facts/target 不一致：`UNDECIDABLE`+`MISSING_COVERAGE`；mode 不符：`PROBLEM`+`MODE_VIOLATION`；签发者不可用：`UNDECIDABLE`+`AUTH_UNAVAILABLE` | `auth.binding_missing`、`auth.facts`、`auth.target_mismatch`、`auth.process_required`、`auth.mode_mismatch`、`auth.plan_stale`、`auth.grant_revoked/expired` |
| provider 能力/失败 | 无 M4 cap/失败/超预算/异常 → 失败关闭（`AUTH_UNAVAILABLE`/`AUTH_DENIED`） | `auth.provider_unsupported`、`auth.provider_unavailable`、`auth.provider_failed`、`auth.provider_version`、`auth.provider_slow` |
| 模式：为受限发授予 / 插件声明 / 自授 / 受限父 / 缺授予 / 撤销 / 过期 / 损坏 | `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE` 或 `MODE_VIOLATION`；过期 `E_LEASE_EXPIRED`；损坏 `E_TYPE_MISMATCH` | `mode.restricted_not_granted`、`mode.plugin_declares`、`mode.self_grant`、`mode.restricted_parent`、`mode.grant_missing`、`mode.grant_revoked`、`mode.grant_expired`、`mode.grant_corrupt` |
| 模式：内核/用户权威错位 / owner basis / 插件不支持 / 作用域 / 未知 Cell | `E_OUT_OF_SCOPE`（`MODE_VIOLATION`/`OWNER_MISMATCH`）；`E_STALE_HANDLE` | `mode.kernel_path_required`、`mode.user_authority_required`、`mode.owner_basis`、`mode.plugin_unsupported`、`mode.grant_scope`、`mode.cell_unknown` |
| 跨模式/能力洗白/标签 | `E_OUT_OF_SCOPE`/`MODE_VIOLATION` | `mode.cross_denied`、`mode.capability_launder`、`mode.launder`、`mode.tag_mismatch` |
| 生命周期通知 | 未知 Cell `E_STALE_HANDLE`/`HANDLE_STALE`；参数 `E_INTERNAL`；事件幂等 | `mode.cell_unknown` / `binding.args` 等 |

说明：`decide` 的 LEGAL/PROBLEM/UNDECIDABLE 均以 `LV_OK` 返回并填 `lv_auth_result`；仅参数/内部错误直接返回非 OK。AUTH hook 映射：PROBLEM→`E_OUT_OF_SCOPE`、UNDECIDABLE→`E_UNJUDGED`、out.status 非 OK→传播该 status（含 `E_CONSTRAINT_CHANGED`），与 M0 gate 映射一致。

### 2.7 ABI / 符号 / 常量与契约变更登记（建议 L0-M4-01..07）

| 编号 | 变更 | 兼容性/影响 |
|---|---|---|
| **L0-M4-01** | 新增 `kernel/binding.h`：`lv_binding_record/key/kind/scope/authority/state/validation/revoke/lifecycle`、`lv_checker_pin`、`lvmps_binding_content_hash/encode/decode/validate`、规范格式/恢复表/detail token | 新增头；不依赖 M3/M6b；M6b `store.h` 已 include；当前 41 头 |
| **L0-M4-02** | 新增 `kernel/modes.h`：`lvmps_mode_ops_v1`（`LVMPS_MODE_API_VERSION=1`）、`lv_mode_service_ops`、`lv_mode_check_result`、`lv_mode_cross_check`、`lv_mode_stats`、`mode.*` token | 新增头；由 `kplug.kernel_auth` 可选导出；不改变 M0 CellCore/gate 公共语义 |
| **L0-M4-03** | `kernel/auth.h` 追加：M4 模型类型/ops、`LVMPS_KERNEL_AUTH_MODEL_API_VERSION=1`、`lvmps_kernel_auth_model_ops_v1`、`auth.*` token、M3 provider 获取/guard 对接注释、生命周期事件、跨对象规则 | 追加式；M1 常量/结构/符号/错误映射不变；M1 源码可重编 |
| **L0-M4-04** | `plugin/auth.h` 追加：M4 query/result flags、facts codec、`lv_auth_op_facts`、`lv_auth_mode_grant_facts`、facts helpers、`lv_auth_m4_ops`、`lvmps_auth_m4_v1`（`LVMPS_AUTH_M4_API_VERSION=1`）、模式 flags/关系位、绑定语义 | 追加式；M1 `LVMPS_AUTH_API_VERSION=1` 与 `lv_auth_ops`/query/result 布局不变；v1-only 插件仍可绑定，仅普通查询 |
| **L0-M4-05** | harness/README 待 lead 整合：`contract_check.c` 增 `binding.h/modes.h` include 与 M4 断言、`check-headers.sh` required 集与 41 头计数（或最终头数）、`include/lvmps/README.md` M4 摘要、`tests/v111/README.md` | 非 ABI；本任务不改共享 README/harness |
| **L0-M4-06** | M3↔M4 对接：v1 ops 经 `lv_meta_loader_ext_ops.get_hook_ops`；M4 ops `lvmps_auth_m4_v1` 经 M3.2 `lv_meta_loader_ext_ops.resolve_symbol`（已落盘）；retire guard hold/release；`lv_lifecycle_event`→`lv_binding_lifecycle_event` 映射 | 需 M4 实现按此调用；缺符号时 `provider_caps=0`、M4-special 查询失败关闭 |
| **L0-M4-07** | helper 符号归属：`lvmps_binding_*`、`lvmps_auth_*_facts_*` 由 M4 实现（m4-auth）提供；M6b store 调用 `lvmps_binding_encode/decode/validate` | 需 lead 在 M4/M6b 任务中明确；本任务只声明不实现 |

**未改动的公共面**：`common.h`、`abi.h`、`type.h`、`bridge.h`、`control.h`、`kernel/{fixed_point,judge,channel,cell,gate,fault,mechanism,plugin,image,git,boot,type,constraint,meta,initial}.h`、`plugin/{plugin,checker,disposal}.h` 以及 M3/M6b 头均未由本任务修改。

### 2.8 与 M1/M2 冻结语义的兼容性说明

- **M1**：`kernel/auth.h` 原有 1–108 行声明（enum/记录/ops/symbol）逐字保留；`plugin/auth.h` 原有 1–134 行声明保留；`LVMPS_AUTH_API_VERSION=1`、`LVMPS_KERNEL_AUTH_API_VERSION=1` 不变。M1 显式默认绑定与 AUTH hook 语义不变；v1 `bind/get_binding/unbind/stats` 仍须工作。M1 中“非受限模式不属于 M1”仍成立（v1 `bind` 对非受限 task 仍按 M1 拒绝；M4 经新模型 ops/绑定路径支持）。
- **M2**：未改 `type.h`/`kernel/type.h`/`kernel/cic.h`；`LVMPS_TYPE_SYSTEM_API_VERSION=2`、`LVMPS_CIC_EVIDENCE_VERSION=2` 不变；`lv_type_pin`、`lv_checker_binding` 原样使用。M4 TypeBinding 是 `lv_type_pin` 的持久化包装 + checker pins，不改变 M2 TypePin 语义。
- **M0/M1 gate/cell**：M0 `lvmps_cell_core_add` 仍拒绝 unrestricted；M0 gate 仍拒绝受限 actor 使用非受限目标；M4 仅新增受治理的 unrestricted 创建路径与 mode hook，不改变既有拒绝路径/映射。M1 受限任务绑定配方（allow view + auth v1 bind + gate）继续有效。
- **M1 v1 与 M4 模型共存**：M4 AUTH hook 优先使用完整 B；仅存在 v1 显式绑定时按 M1 语义接受；两者冲突/不一致失败关闭。M4 实现须在测试中同时覆盖 M1 回归与 M4 新路径。

## 3 M4 需求覆盖（对照 T5 MPS-33/34/39/40/46/51/54，仅契约面）

| 要求 | M4 契约落点 | 边界/不宣称 |
|---|---|---|
| **MPS-33** 每项授权不越签发者权限、子域独立授权与内核边界 | `kernel/auth.h`：delegated/independent 签发规则、Ct⊆Cp/父 Ct、额度上限、签发者可用/撤回、父/兄弟不可借用、`explain`；AuthBinding KERNEL_COMPONENT 仅内核默认+内核路径；无隐式特权；生命周期重签；本报告 §2.1/§2.2 | 实现/探针/独立验证属 M4 实现与 M4 verifier；父停止对子域权利的最终阻断由 gate 祖先检查 + M3 lifecycle 共同实现；MPS-33 整项关闭待 M9 |
| **MPS-34** 所有权有主、转移无双主 | 仅授权连续性面：`lv_binding_lifecycle_event` 的 SAME_GENERATION 移交保留独立 T、不延续父委托；NEW_GENERATION/REAUTH 需重签；DESTROYED 保留独立账本；撤销授权不因移交恢复 | 五类所有权记录、转移双确认、未决义务结清/移交、并发转移属 M3 lifecycle/slots 与 M5/M6b；本契约不声称覆盖 MPS-34 整项 |
| **MPS-39** 授权插件绑定与内核授权边界 | AuthBinding（显式默认/用户插件/多套/作用域）、缺失/损坏失败关闭、用户不能替换/接管/解绑内核、内核组件仅内核默认、用户插件版本显式更新、失效失败关闭+故障、绑定切换/恢复同绑定、M3 retire guard、provider caps/facts、路径分类 | 内核授权插件自身不可用/更新走内核级恢复与 M6c 内核更新/自举路径（非用户回退）；M4 实现需覆盖接收/切换/恢复；MPS-39 整项待验证 |
| **MPS-40** 多来源独立授权与跨对象修改 | 多 T 逐项生效/撤回、独立可超父、父撤回不影响独立、父终止阻断、`explain`；OP facts+跨对象规则（无 owner-only、元/内核无隐式、缺流程拒绝）、`decide` 聚合、revoke-inflight 收敛/响应期限；生命周期通知 | 受治理流程/协议执行在 M3/M5 与用户授权插件；revoke 在途的实际结算由 gate/effects（M6a）配合；MPS-40 整项待验证 |
| **MPS-46** 生命周期所有权与独立授权 | `lv_binding_lifecycle_event` 映射与 auth/mode `notify_lifecycle` 规则；同代移交独立 T 延续/父委托不延续；新代/新映像重签；父停止/销毁不撤销独立账本、不借用；终止不误报外部效果（效果面 M6a） | 生命周期所有权记录、移交双方确认、END/排空、单主约束属 M3；外部效果撤回/补偿属 M6a；MPS-46 整项待联合验证 |
| **MPS-51** 受限/非受限两模式与显式授予 | `kernel/modes.h` + binding：默认受限、ModeGrant、权威（内核路径/域所有者/域授权插件+owner basis）、禁自授、checker/type 不能声明、受限父不自动/不继承、独立显式授予、Cell 代际不可变、恢复同模式、句柄模式标签/跨模式/能力洗白、非受限不绕类型/所有权、模式≠信任/隔离 | 不可信代码隔离/OS 权限/真实资源入口属 M8；实际“宿主/原始能力”目标与 socket/syscall 资源入口需实现与 M8 证据；MPS-51 整项待验证 |
| **MPS-54** 关键绑定持久化与存储降级 | `kernel/binding.h`：显式默认 vs 缺失、损坏/过期/撤销、只增代际、规范字节/hash、恢复同绑定/不自动升级；TypeBinding/TypePin；DisposalBinding 缺失=默认+记录；与 M6b store.h/恢复对接；非持久/存储能力/AT 由 M6b 定义与证明 | 存储能力声明/AT0–AT4/崩溃切面/fsync/断电属 M6b 与 U3 外部证据；M4 只固定记录层与消费规则；MPS-54 整项待 M4+M6b 验证 |

**不宣称**：本报告不关闭任何 MPS 或 G 门；M4 契约不替代 M4 实现、独立验证与 M9 证据；旧 309 项与 M1/M2 证据不计入 M4。

## 4 对接

### 4.1 M0/M1 机制与受限闭环

- **v1 授权**：M1 `lv_kernel_auth_ops`（bind/get/unbind/stats）与 fast AUTH hook 保留；M4 模型 ops 与之并存。M4 hook 在仅有 v1 显式绑定时按 M1 语义（版本元组匹配）接受；有 B 时以 B 为准。
- **允许视图/约束**：M1 受限热路径继续由 `kplug.constraint` 允许视图 + type CHECK + v1 auth 完成；M4 **不改** `kernel/constraint.h`。受限域仍要求允许集合覆盖（缺键/空集区分由 M1 保持）。非受限域：M4 实现须让约束/模式路径跳过 allow-set 覆盖要求（仅此一项），类型/所有权/门/处置继续执行；建议在 `kplug.constraint` 的 CHECK hook 中对 unrestricted actor 返回 LEGAL/不适用（或由 M4 模式 hook/独立视图处理），并在 M4 实现测试中验证非受限仍被类型/所有权拒绝。
- **CellCore/gate**：M0 `lvmps_cell_core_add` 不变（unrestricted 仍拒绝）；M4 `mode_ops.cell_add` 校验 ModeGrant 后经 CellCore 内部扩展建 unrestricted Cell。gate `gate_check_target` 已检查 request.mode == target.mode、受限 actor 拒绝 unrestricted 目标；unrestricted actor 可过该检查（CellCore 记录 mode=UNRESTRICTED 后）。M4 模式服务另注册 fast gate hook 复核 ModeGrant 有效性与模式标签；gate/句柄表仍权威，不需要改 gate.h/cell.h 公共声明。M1 负例（`neg_cell_mode_escalation`、`neg_gate_mode_laundering`、`neg_fp_handle_mode` 等）应保持通过。

### 4.2 M2 类型/CIC/TypePin

- `lv_type_binding_payload` 的 `type_id/type_version/type_content_hash` 与 `type.h` `lv_type_pin` 一一对应；`checker_pins` 对应类型记录的 `lv_checker_binding`（主检查器及依赖闭包，精确 id/version/content_hash/path_class）。恢复/校验时：type 通过 `lvmps_type_system_ops.verify_type_pin` 精确核验（不取 latest），checker pins 对注册表逐项核验；缺失/不符阻断（`pin.missing/pin.mismatch` 或 `binding.absent/corrupt` + checker 口径由实现细节确定，主契约为精确匹配与阻断）。
- M2 快照/视图/CIC 未改；TypeBinding 不进入类型快照（独立结构记录），与 M2 说明一致；CIC 仅供类型层/CIC 判定，不参与 M4 授权。

### 4.3 M3 接口（已落盘）

- **provider ops 获取**：v1 `lv_auth_ops`/disposal/checker 经 `lv_meta_loader_ext_ops.get_hook_ops(load_id, hook_kind)`（`kernel/retire.h`，可选符号 `lvmps_meta_loader_ext_ops_v1`）；仅 ACTIVE；未知 load id `E_STALE_HANDLE`、未声明/非 ACTIVE `E_NOT_READY`；指针在 loaded 期间有效。**M4 可选 ops**：M3.2 已在 `lv_meta_loader_ext_ops` 末尾追加 
  `resolve_symbol(ctx, load_id, const char *symbol, void **out, diag)`（可选通用符号解析；仅 ACTIVE；未知 load id `E_STALE_HANDLE`、非 ACTIVE `E_NOT_READY`、缺符号 `E_OUT_OF_SCOPE/MISSING_COVERAGE`、空参 `E_INTERNAL`；不解释符号、调用方校验版本/ABI；指针在 loaded 期间有效、不得跨 unload 缓存）。M4 host 用它解析 `lvmps_auth_m4_v1`：存在则校验 `api_version/struct_size/caps/flags/decide_m4` 并记入 `provider_caps`；缺失则 `provider_caps=0`、M4-special 查询失败关闭；不修改 M3 既有字段/语义。
- **引用保护**：M4 绑定 provider 时须 `lv_retire_guard_ops.hold`（`LV_RETIRE_TARGET_AUTH_PROVIDER`/`DISPOSAL_PROVIDER`，provider id/hash/version + load_id/cell）；解绑/排空后 `release`；`get_hook_ops`/`unload_checked` 对 live hold 返回 `E_DRAINING`（`retire.refs`），插件保持 ACTIVE；只有 release 后才允许 unload/fini；缺失/损坏绑定仍按 M4 失败关闭。
- **生命周期事件映射**（M3 `lv_lifecycle_event` → M4 `lv_binding_lifecycle_event`）：
  - `TASK_CREATED` + `NEW_GENERATION`/`NEW_IMAGE` 或 `REAUTH_REQUIRED` → `LV_BINDING_LIFECYCLE_REAUTH_REQUIRED`（flags NEW_GENERATION/NEW_IMAGE；cell/generation/new_generation/image_ref）；旧 T/B 失效，须签发者重签。
  - `STOP_REQUESTED`/`ADMISSION_CLOSED` → 对应 M4 kind；带 `PARENT_STOP`/`CHILD` 标志（CellCore 祖先检查已拒后代新准入；子域授予/绑定不可用；独立账保留；不借用）。
  - `OWNER_TRANSFERRED` + `SAME_GENERATION` → `LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED` + SAME_GENERATION：独立 T 按原签发者继续有效；父委托不随移交延续，需新父级重新签发；`from_owner/to_owner` 仅生命周期所有权，非授权转移。
  - `END_TERMINAL`/`FAILED`/`DESTROYED` → 对应 M4 kind；DESTROYED 丢 B/L、保留独立账；FAILED 新工作失败关闭；不把终止当外部效果已撤回（M6a）。
  - `PLAN_REVISED`/`ACTIVATED`/`DRAINED` 等与授权无直接关系的事件可忽略或仅记录；映射由 M4 host 适配器实现（M3 的 observer 回调转发）。
- **移交/重签**：M3 `lv_lifecycle_transfer` 仅同代移交（保持 realm/instance/generation/映像）；M4 按 SAME_GENERATION 语义保留独立 T、失效父委托；新代/新映像经新 Cell/TASK_CREATED+REAUTH_REQUIRED 表达，M4 要求签发者重新签发，不自动延续。
- **协议/装配**：跨对象修改的受治理流程/协议由 M3 protocol/assembly 与用户授权插件实现；M4 只固定 facts 中的 `required_process/process_version` 与“缺失/不能核验即拒绝”的模型规则；M4 实现/验证需与 M3 流程配合（MPS-40 pos_cross_object_modify）。

### 4.4 M6a / M6b / M7 / M8

- **M6a 处置/故障**：DisposalBinding 记录由 binding.h 定义；缺失 → 内核默认处置并记录“默认处置”，损坏/失效 → 默认 + 记录；不删除故障事实；处置插件 ops 经 M3 `get_hook_ops(DISPOSAL)` 获取并受 retire guard 保护；M6a 实现消费 binding.h 语义（本任务不实现）。
- **M6b 存储/恢复**：`store.h` 已 include `binding.h` 并完成联合编译（当前 41 头 PASS）；持久化 envelope `LVMPS-BR` + payload=`lvmps_binding_encode`；`put_binding/get_binding/list_bindings` 按 `(kind,key)` 只增、代际单调、区分 ABSENT/CORRUPT/EXPIRED/REVOKED/ACTIVE；恢复编排（recovery.h）在 `now` 非空时调用 `lvmps_binding_validate` 并按 §2.4 表恢复同绑定、不自动升级；类型快照权威仍归 M2/M6b，不以缓存重建、不以缺绑定当默认。store.h 现有实现针对 binding.h 00:18 版编译；本任务后续仅改 lifecycle 事件字段/注释（canonical/record 布局未变），已通知 m6b 重新联合编译，m6b 复跑确认（store/recovery 独立编译 OK、40 头 PASS、check-ascii 98 OK）。
- **M7 Python 桥**：用户授权/处置插件可为 Python（慢路径）；经 bridge + 用户插件 ABI 提供 v1/m4 ops；path_class=SLOW，strict-hot 拒绝；失败/超时/异常失败关闭并报告；不因语言获得信任/权限；M7 实现不在本任务。
- **M8 跨进程/隔离/性能**：非受限≠可信/已隔离；不可信原生仍须独立进程/最小 OS 权限/实际资源入口；同进程非受限仅宿主已信任；跨进程句柄模式标签/能力传递需在通道/桥边界执行 `cross_check` 等价检查（M8 实现与探针）；M4 只固定语义与 helper。
- **M4 实现 lane（待启）**：需导出 `lvmps_kernel_auth_model_ops_v1`、`lvmps_mode_ops_v1`、`lvmps_auth_m4_v1`（用户示例）、实现 binding/facts helpers、AUTH/mode gate hook、CellCore 扩展、authority/安装关系核验、provider 宿主 + retire guard、生命周期适配、存储接线；并保留 M1 v1 行为与 M1 测试通过。

## 5 契约检查与 WSL 实跑证据（2026-12-19）

环境：WSL Ubuntu（仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`）；`cc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`；`git HEAD=e1f1a39dc7b5057e`，工作树 dirty（65 项未提交，含全 wave 进行中产物）；未提交/未推送。头文件 SHA-256（最终头状态，与 §5 自测/检查一致）：

- `kernel/binding.h`：`8d1a58f01b5e7a3bdd1dd23ae3ff4a19c6e947d608330d47f6b9f9c9a7eb1a34`（34,911 B）
- `kernel/modes.h`：`9555a5c3199ab4ec7f6a3c9c57829d38af7114a4993885cf7fbfd9c0c1ac7918`（19,470 B）
- `kernel/auth.h`：`489c4741624a17a93d69da0c75d91f2d14e7fd79b2f389abbb7ddff33d16daf3`（55,657 B）
- `plugin/auth.h`：`8e492abb08a7c3e10d94a3dc98f1d526207bdab566c4cbd8a4f8b7d0fd8f75b5`（19,080 B）

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `bash tests/v111/harness/check-headers.sh` | **PASS**：`[headers] PASS: 41 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated`（RC=0） |
| 2 | ad hoc 自测（全 41 头联合包含 + M4 常量/布局 `_Static_assert` + ops/helper 函数指针签名 + provider id FNV 对照；源码临时生成，未入库） | **PASS**：`M4_SELFTEST_OK headers=41 provider_hash=f04b5d7ad3765230`（RC=0） |
| 3 | `make check-ascii` | **PASS**：`OK ascii: 100 files`（RC=0；M4 头 ASCII/LF） |
| 4 | 联合包含 `auth.h+modes.h+binding.h+lifecycle.h+retire.h+store.h+plugin/auth.h`（`cc -fsyntax-only`） | **COMBINED_OK**（M3/M6b 头与 M4 头无命名/类型冲突） |
| 5 | `make BUILD=/var/tmp/lv-mps-m4c-check2 v111-check`（m7 修正后复跑） | **PASS（RC=0）**：
  `[contract-check] PASS: 104 checks`；`[headers] PASS: 41 public headers compile standalone`；M1/M2 lib、`libcic.a`、`contract_check` 构建/链接通过（含 `auth_service.c`、`initial_group.c` 在新头下编译）。首轮曾因 m7-bridge WIP 的 `bridge_handover.c:192-193` unused-but-set-variable 失败（与本任务头无关）；复跑通过，以复跑为准 |
| 6 | `make check-doc` | **PASS（RC=0）**：`OK docs: current v1.11 layout consistent`（文档/提案/版本/无待审块/归档路径检查） |
| 7 | M1/M2 测试与独立验证 | **未执行（本任务）**：`v111-test`/`v111-harness`/`v111-plugins`/`lock-test` 未跑；M1/M2 实现测试回归与 M4 实现/独立验证由 lead/M4 lanes 负责 |

**自测覆盖与限制**：自测验证的是头可独立/联合编译、M4 常量/枚举/布局前缀、M1 常量未变、函数指针签名一致、provider id hash 与 `kplug_kernel_auth.c` 一致；**不**验证 M4 运行时行为/编解码/权限判定（无实现）；不将编译通过当语义通过。

**未执行（显式）**：M4 实现（模型/模式/binding codec/facts/宿主/生命周期/hook）、M4 测试与负例、独立验证、MPS 证据；`v111-test`（M1/M2 回归）、`v111-harness`、`v111-plugins`、`lock-test`；旧 309 项未计入。`v111-check`/`check-doc` 已复跑通过（见 #5/#6），但只是契约/构建/文档检查，不等于 M4 语义通过。

## 6 待 lead 审核 / 裁定事项（已于 2026-12-19 裁定；见 §10）

> 以下 13 项为冻结前提出的问题，已由 lead 在 `audit/implementation/v111-m4-contract-review.md` 逐项裁定；保留原文作为追溯，裁定结果与实现要求见 §10。

1. **冻结 M4 公共头与 L0-M4-01..07**；确认 M1 常量（`LVMPS_KERNEL_AUTH_API_VERSION=1`、`LVMPS_AUTH_API_VERSION=1`）保持 1，M4 以新可选符号/结构追加；确认 M1 回归与 M4 新路径共存策略（§2.8）。
2. **“未指定 vs 缺失”口径**：本契约按 D13 §12.5/P-013 D3 钉住：运行时无记录 = 缺失 = 失败关闭；“未指定”在装配/域所有者阶段物化为显式 `KERNEL_DEFAULT_EXPLICIT` 记录。若 lead/verifier 期望“从未绑定的用户组件在运行时自动走内核默认”，与 MPS-54 `neg_missing_as_default` 冲突；建议维持本口径，请确认。
3. **受限父域 + 显式独立授予**：本契约允许合法权威（域所有者/装配/域授权插件+owner basis/内核路径）对受限父域下的子域/子 Cell 签发**显式独立** ModeGrant（父级不是授予者、不继承）；禁止自动/派生/父级自授（`mode.restricted_parent`）。若按更严格读法“受限父域下任何非受限子域都拒绝”，只需在 `mode_ops.cell_add` 规则中把受限父一律拒绝（一行规则变更）；建议保留当前语义（否则新用户域无法显式获得非受限），请裁定。
4. **`lvmps_auth_m4_v1` 获取面（已补，确认使用）**：M3.2 已在 `lv_meta_loader_ext_ops` 追加 `resolve_symbol(ctx, load_id, symbol, out, diag)`（见 `kernel/retire.h`）；M4 头/报告已登记：M4 host 用其解析 `LVMPS_AUTH_M4_SYMBOL`，存在则校验 `lv_auth_m4_ops` 并写 `provider_caps`，缺失则 `provider_caps=0`、M4-special 查询失败关闭；指针不跨 unload 缓存，绑定持有者用 retire guard 保护。请确认此用法与 M4 实现分工（`resolve_symbol` 由 m4-auth 调用，`get_hook_ops` 保留 v1 语义）。
5. **模式 ops 导出者**：建议 `lvmps_mode_ops_v1` 由 `kplug.kernel_auth` 导出（P-013 D1：模式授予归 kernel_auth）；若拆独立内核插件，需在 initial/装载路径登记。请确认。
6. **权威核验口径**：域所有者 = 同 realm 根 Cell 或宿主配置所有者（`grantor_cell`/`grantor_id_hash`）；域授权插件 = 该域 AuthBinding 的 USER_PLUGIN provider + 域所有者依据 `authority_proof`/`authority_binding_hash`；“自身安装/自身绑定”的 `subject_relation` 由装配/安装/绑定记录推导，无法证明时失败关闭。请确认或给更具体登记来源（M3 安装/绑定记录）。
7. **helper 实现归属**：`lvmps_binding_content_hash/encode/decode/validate` 与 `lvmps_auth_*_facts_encode/decode` 由 m4-auth（M4 实现）实现，M6b store 调用；避免 M6b 与 m4-auth 重复实现。请指派并在任务中写明（若 m6b 先行实现 binding codec，m4-auth 复用亦可，但单一所有者）。
8. **`decide` facts 要求**：模型 `decide` 要求 `OP_V1` facts（AUTH hook 由 gate 请求构造）；M4 verifier 直接调用模型时需用 facts helper 编码。若希望空 facts 兼容 M1 风格，需另定（当前失败关闭更安全）；请确认。
9. **M1 v1 与完整 B 共存**：v1 显式绑定继续被 M4 hook 接受；完整 B 存在时 B 权威；两者不一致失败关闭。请确认 M1 测试/探针无需改语义（仅编译期/头集合更新）。
10. **模式 gate hook 形态与 strict-hot**：建议模式服务注册 fast hook（AUTH 或独立 CHECK）复核非受限 ModeGrant；具体 hook kind/与 auth hook 顺序由 M4 实现定；strict-hot 必须拒绝 slow 绑定/失败关闭。如 lead 需要固定 hook kind，请指示（当前契约未固定，避免改动 gate.h）。
11. **时间/恢复口径**：非到期记录（`expires_at_ns==0`）跨重启恢复同模式/同绑定；时间受限记录在 boot generation 变化时失效（失败关闭/不升级）；`grant_get` 的 EXPIRED 标志按服务当前时钟计算。请确认（MPS-51 recovery_same_mode/MPS-54 以无到期记录或同 boot 恢复为主）。
12. **harness/README 整合**：请 lead 在 `contract_check.c` 增 `binding.h/modes.h` include 与 M4 常量/布局断言，`check-headers.sh` required 集/计数更新为 41（或最终头数），`include/lvmps/README.md` 增 M4 摘要与 L0-M4 登记，`tests/v111/README.md` 增 M4 口径/未覆盖；本任务未改共享 README/harness。
13. **M4 实现任务拆分建议**：可拆为（a）binding codec + binding/type/disposal 记录与 store 接线；（b）kernel default model（P/T/B/L、多来源、策略/计划、provider 宿主）；（c）mode service + CellCore 扩展 + gate hook + 跨模式；（d）M4 独立 verifier（MPS-33/34/39/40/46/51/54）。请 lead 按 lane 排期；本报告可作为契约输入。

## 7 未完成 / 未覆盖与风险（显式保留）

1. **无实现/无独立验证**：本任务只落盘契约与头，无 M4 实现/桩/测试用例/探针；不改 `src/v111`、`tests/v111`（除本报告外不写测试）；不宣称 M4 通过或任何 MPS/G 门关闭。
2. **契约本身未覆盖的实现面**：binding/facts 编解码实现；模型 P/T/B/L/策略/计划/多来源/explain；provider 宿主与路由、失败关闭故障事实；retire guard 接线；mode 服务/CellCore 扩展/gate hook/cross_check；域所有者/装配/安装关系核验；生命周期事件适配与重签；store/recovery 持久化与恢复编排；DisposalBinding 消费（M6a）；Python/桥慢路径（M7）；跨进程/隔离/性能（M8）；内核更新/自举（M6c）。
3. **MPS 覆盖边界**：MPS-34 所有权记录/双主/未决义务属 M3/M5/M6b；MPS-54 存储耐久/AT/断电属 M6b+U3；MPS-51 隔离/信任/真实资源入口属 M8+部署；MPS-47 交接兼容属 M3/M6c；MPS-33/39/40/46 整项需 M4 实现+独立验证+联调。
4. **环境/证据限制**：`v111-check`/`check-doc` 最终复跑通过（RC=0），但首轮曾因 m7-bridge WIP 文件失败（非 M4 头），该失败记录保留为历史；worktree dirty 且多 lane 并行，M3/M6b 头可能继续变化；联合编译/自测证据针对 2026-12-19 快照（41 头）。WSL 非断电/非目标硬件；旧 309 项、M1/M2 证据不计入 M4。
5. **风险**：
   - M4 契约面大（模型 21 个 ops + 模式 9 个 ops + binding codec + 4 headers），实现与验证工作量大；若 M4 实现发现字段/规则不可实现或需简化，须走显式契约变更（L0-M4）并通知 verifier/M6b，不得静默偏离。
   - `lvmps_auth_m4_v1` 获取面已由 M3.2 `resolve_symbol` 提供；若 M4 实现未接线或缓存跨 unload 指针，用户授权插件特殊决策会失败关闭（安全但功能缺失）；仍须 M4 实现按契约调用并测试。
   - 受限父域显式独立授予口径、未指定/缺失口径若与 lead/verifier 预期不一致，会导致 pos/neg 用例分歧；已在 §6.2/§6.3 请裁定。
   - 模式 gate hook 若设计不当可能影响 M1 负例/热路径；M4 实现须保留 M0/M1 所有拒绝路径与 `lvmps_cell_core_add` 语义，并在 M1 测试回归上验证。
   - 当前代绑定损坏时的回退策略（本契约：失败关闭，不静默选旧/新代）可能与“尽可能恢复旧绑定”的运维期望不同；按 D13 §12.5“缺/损/旧版不得覆盖/默认放行”取安全优先，请确认。
   - FNV-1a 64 非密码学：binding content_hash 只作完整/追溯；权威仍靠结构/权威核验/类型根/CIC/门；对抗性重算哈希的伪造由结构/根/权威拒绝（需 M4 实现/verifier 反例证明）。
   - 头文件大小与维护：`kernel/auth.h` 约 55 KB（含 M1 冻结段 + M4 规则/表）；后续变更走显式 L0 并同步 README/harness/verifier。
   - 未提交：按规则无 commit/push；待 lead 冻结与用户审批；冻结后字段/语义改动须登记 L0-M4 并通知 M4/M6b/M3/verifier。

## 8 复跑命令

~~~sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
bash tests/v111/harness/check-headers.sh
make check-ascii
make BUILD=/var/tmp/lv-mps-m4c-check v111-check
# 可选（lead/各 lane 冻结后）：M1/M2 回归与新 M4 测试
make BUILD=/var/tmp/lv-mps-m4c-test v111-test
make BUILD=/var/tmp/lv-mps-m4c-harness v111-harness
make BUILD=/var/tmp/lv-mps-m4c-plugins v111-plugins
make check-doc
~~~

ad hoc 自测源码为临时生成（不在仓库）；其要点为：包含全部 41 个公共头、M4 常量/枚举/布局 `_Static_assert`、ops/helper 函数指针签名赋值、`LVMPS_KERNEL_AUTH_PROVIDER_ID` 的 FNV-1a 64 与 `LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH` 对照，然后 `cc -std=c17 -Wall -Wextra -Werror -Wswitch-enum ... -Iinclude` 编译运行。建议 lead 将其关键断言并入 `tests/v111/harness/contract_check.c`（L0-M4-05）。

## 9 头落盘与通知记录

- 已落盘：`include/lvmps/kernel/binding.h`（新）、`include/lvmps/kernel/modes.h`（新）、`include/lvmps/kernel/auth.h`（追加）、`include/lvmps/plugin/auth.h`（追加）、本报告。
- 已通知：
  - `m3-contract`：写区划分；v1 ops 经 `get_hook_ops`、retire guard、`lv_lifecycle_event`→`lv_binding_lifecycle_event` 映射；`lvmps_auth_m4_v1` 获取缺口 → M3.2 已补 `lv_meta_loader_ext_ops.resolve_symbol`，本报告/头已登记并据此更新。
  - `m6b-contract`：binding 记录命名/字段/helper/键/状态/规范字节；shared store 边界；后续 lifecycle 字段/注释更新通知其重新联合编译；store.h 已按 binding.h 落地并联合编译通过（当时 40 头，当前 41 头）；m6b 复跑确认（store/recovery 独立编译 OK、当时 40 头 PASS、check-ascii 98 OK）。
- task-33 已完成（lead 2026-12-19 接受）；公共头与契约冻结；本代理停写；未提交/未推送/未改他人写区。
- 冻结后仅在本报告追加 §10 裁定补记；5 个头文件不再改动（最终 SHA-256 见 §5）。
- 最终头状态复跑（2026-12-19）：`check-headers` 41 PASS、自测 `M4_SELFTEST_OK headers=41`、`check-ascii` 100 OK、`check-doc` PASS、`v111-check` PASS（contract-check 104、41 headers；m7 修正后复跑）。

## 10 冻结与 13 项裁定补记（lead，2026-12-19；报告-only 追加，头不再改）

审核文件：`audit/implementation/v111-m4-contract-review.md`；结论：**M4 公共头与契约冻结**（5 头：`kernel/binding.h`、`kernel/modes.h`、`kernel/auth.h`、`plugin/auth.h` + 本报告；L0-M4-01..07 冻结）。审核复跑：`check-headers` 41 头 PASS、`M4_SELFTEST_OK`、`check-ascii` 100 files、`check-doc`、`v111-check` RC=0（104 checks、41 headers；M1/M2 lib 构建通过）；未提交。

| # | 裁定（lead） | 契约落点/实现要求 |
|---:|---|---|
| 1 | 冻结 M4 头与 L0-M4-01..07；`kernel/auth.h`/`plugin/auth.h` 保持 API=1/旧结构/符号/错误映射，M4 全追加；错误码/`lv_reason` 闭集不扩，用 `auth.*`/`mode.*`/`binding.*` detail token | §2.7/§2.8；M4 实现不得改 M1 冻结语义；头已冻结，后续变更走 L0 并通知 m4-auth/m4-modes/m4-verifier |
| 2 | 运行时 ABSENT=失败关闭，不隐式回退；“未指定使用内核默认”须由装配/域所有者物化为显式 `KERNEL_DEFAULT_EXPLICIT` 记录；缺失/损坏≠未指定 | §2.2/§2.4；binding.h 显式默认 vs 缺失表、`binding.absent`/`binding.default`；实现不得在缺记录时默认放行 |
| 3 | 允许**显式独立授予**（合法独立权威：域所有者/授权插件/内核路径，非父授予）创建非受限子 Cell；禁止父自动/派生/继承；仅有父级委托或堡垒式声明不得产生；授予须为结构记录且带权威证据；检查/类型/用户插件不得自声明 | §2.3/§2.4/§6.3；modes.h `cell_add` 规则按此实现（独立授予 allowed；derived/parent grantor/自动→`mode.restricted_parent`；checker/type→`mode.plugin_declares`）；“堡垒式声明”等无权威证据的声明一律拒绝 |
| 4 | 接受 M3.2 `lvmps_meta_loader_ext_ops.resolve_symbol`；缺失→`provider_caps=0`、M4 专用功能失败关闭，不静默回退 | §2.2/§4.3/§6.4；m4-auth 用 `resolve_symbol(load_id, LVMPS_AUTH_M4_SYMBOL, &out)` 解析；指针不跨 unload 缓存；绑定以 retire guard 保护 |
| 5 | 模式 ops 由 `kplug.kernel_auth` 导出 `lvmps_mode_ops_v1`；模式服务与内核默认授权同插件、共享域/控制权威边界；可拆模块，包装导出由 m4-auth 统一集成 | §2.3/§4.4/§6.5；m4-auth 负责包装导出，m4-modes 提供模块 |
| 6 | 域所有者/安装关系核验来源=内核/装配/结构记录/控制代/域表与绑定权威证据；不由被授予者/其检查/类型插件自报；无权威证据→拒绝；独立授予可超父但仍受目标资源所有者上限/域治理范围约束 | §2.1/§2.2/§2.3；modes.h `authority_proof/authority_binding_hash`、`subject_relation` 须由权威记录推导；实现不得采信受授者自报；独立 T/Ct 仍受 P.param/`resource_limit_units` 与资源所有者上限 |
| 7 | binding/facts helper 归 m4-auth：`lvmps_binding_content_hash/encode/decode/validate` 与 auth facts 编解码；M6b 调用，不重复实现；规范字节/代际/缺失/损坏/显式默认映射按 binding.h | §2.4/§6.7/L0-M4-07；m6b store 调用 helper；规范字节以 binding.h 为准 |
| 8 | M4 完整授权 decide 要求 `OP_V1` facts（含跨对象/模式授予 facts）；缺 facts/不支持 codec→失败关闭；**M1 最小 kernel_default 路径保持兼容**（无 facts 的最小调用仅用于 M1 兼容，不用于 M4 多来源/跨对象判定） | §2.1/§2.5/§6.8；m4-auth 实现 model decide 时对 M4 查询强制 OP facts；v1 M1 hook 路径不受影响（M1 语义保持）；verifier 需区分 M1 兼容用例与 M4 判定用例 |
| 9 | M1 显式 kernel_default 最小绑定与 M4 AuthBinding/DisposalBinding/ModeGrant/TypeBinding 共存；v1 记录不丢失；新域/安装按 M4 记录；恢复同绑定、不自动升级；旧 M1 记录语义不静默改变 | §2.2/§2.4/§2.8；m4-auth 的 AUTH hook 继续接受匹配的 v1 绑定（M1 语义）；M4 B 存在时以 B 为准；恢复/切换不自动升级 |
| 10 | 模式检查在门/句柄边界以 fast/有界方式执行；strict-hot 不得调用慢路径；模式不绕过类型/所有权/授权；模式≠信任/隔离；**`TRIAL_ONLY` 仍不宣称强制（M6a/后续）** | §2.3/§4.1；m4-modes 的 gate hook 须 fast/有界；strict-hot 拒绝 slow 绑定/失败关闭；M4 契约只定义 RESTRICTED/UNRESTRICTED，不含 `TRIAL_ONLY` 语义；若后续引入试运行语义，不得宣称强制，归 M6a/后续 |
| 11 | 到期边界 `now >= expires`；monotonic 带 boot_generation；恢复同模式/同授予，不延期旧票据、不恢复已撤回授权；时钟/重启不比较跨代；持久化由 M6b 结构层/绑定记录承载 | §2.1/§2.3/§2.4；binding.h EXPIRED 规则（`expires_at_ns==0` 无到期、跨 boot 的时间受限记录失效）；m4-auth/m4-modes 不得延期旧票据或复活已撤/已过期授予；M6b 持久化与恢复编排 |
| 12 | README/harness/contract_check 由 lead 在 task-42（m0-contract）统一整合为当前 41 头、required/user-surface、M3/M4/M6b 断言、L0 登记；本任务不改 | §6.12/L0-M4-05；本代理未改 README/harness；待 lead task-42 |
| 13 | 实现拆分：`m4-auth`（auth model/provider/binding helper/facts/多来源/决策计划 + kplug_kernel_auth 包装与 mode ops 导出）；`m4-modes`（mode service/cell modes/cross-check/notify_lifecycle/gate hook 模块）；`m4-verifier`（独立验收 P/T/B/L/多来源/独立/撤销/到期/自授拒绝/受限父/绑定/模式/恢复）；M6b 负责持久化/恢复编排 | §6.13/§4.4；本报告作为契约输入；三 lane 分工按裁定；M4 头冻结后变更走 L0 |

**补记边界**：本节仅为文档补记；5 个 M4 头文件在冻结后未再修改（SHA-256 见 §5），实现/验证/持久化/README/harness 由 m4-auth/m4-modes/m4-verifier/M6b/task-42 落地；本报告仍不关闭任何 MPS/G 门，不替代 M4 实现与独立验证证据。

