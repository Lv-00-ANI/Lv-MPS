# O7 模式授予权威、禁自授、受限父与独立授予、恢复同模式

- 依据：D13 §6.7（默认受限/显式授予/授予权威/受限父不能自动产生非受限子域/检查类型插件不能声明/恢复同模式）、§12.5、§19.3；T5 MPS-51；P-013 D4；架构 §8.4；冻结 `kernel/modes.h`、`kernel/binding.h`、M4 冻结裁定 §6.3。
- 论域：ModeGrant 记录与服务、cell_add 非受限创建、cell_mode/grant_check、恢复同模式；句柄/门执行见 O8。

## 不变量

1. **默认受限**：新 Cell/任务/绑定默认 RESTRICTED；受限无需授予；M0 `lvmps_cell_core_add` 仍拒绝 UNRESTRICTED（公共语义不变）；非受限 Cell 只能经 M4 `cell_add` 受治理路径创建。
2. **显式授予**：非受限须显式 ModeGrant（kind=MODE_GRANT，mode=UNRESTRICTED，key 匹配域/Cell）；为 RESTRICTED 发授予拒绝（`mode.restricted_not_granted`）；无授予创建非受限→`mode.grant_missing` 且零 Cell。
3. **权威**：内核组件/内核材料仅 KERNEL_PATH+KERNEL_MATERIAL；用户域仅 DOMAIN_OWNER（同 realm 根 Cell）或 ASSEMBLY（需实例登记）或域绑定 DOMAIN_AUTH_PLUGIN（须 owner basis：非空 authority_proof、匹配 AuthBinding hash、provider CAP_MODE_GRANT 且返回 ALLOW/LEGAL；否定/未判定/失败不得转为授予）；内核路径不能用于用户域（`mode.user_authority_required`），非内核权威不能用于内核 scope（`mode.kernel_path_required`）；checker/type 插件声明→`mode.plugin_declares`。
4. **禁自授**：grantor 不得等于 subject Cell/组件/provider；DOMAIN_AUTH_PLUGIN 不得对 subject_relation 含 SELF/INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR 的主体授予（关系由发行权威从安装/绑定记录推导）；自授记录→`mode.self_grant`，不落授予/不建 Cell。
5. **受限父**：父模式/父授予不继承；由受限父自动产生/派生（`parent_grant_generation != 0`）或受限父作为授权者→`mode.restricted_parent`；每个新 Cell 需自己的显式授予。
6. **独立授予可存在于受限父下**：由合法独立权威（内核路径、域所有者/装配、带 owner basis 的域授权插件）显式指向子域/Cell、`parent_grant_generation=0`、父非授予者的授予，可在受限父域下创建非受限子 Cell；父不继承模式、不因此获得非受限；父仍持生命周期所有权。
7. **生命周期/恢复**：模式按 Cell 代不可变、无原地改模式 API；变更须新 Cell 代+新授予；恢复同模式/同一授予、不自动升级；时间受限授予跨 boot 代失效（boot_generation 不同→EXPIRED）；非受限 Cell 缺/损/过期/撤销授予→`cell_mode`/新准入失败关闭，不静默降级；受限缺默认为正常受限。
8. **授予状态**：grant_revoke 仅 grantor/有权上级；CAS 代际；REVOKED 终态；到期 `now >= expires_at`；grant_issue 幂等/新代规则；`grant_check` 的可区分状态。

## 可观察面

- mode ops：`grant_issue/get/revoke/check`、`cell_add`、`cell_mode`、`stats`；`lv_mode_check_result` state/mode/status/reason；`lv_binding_record` ModeGrant 字段；CellCore `get`/mode；`diag.detail`（`mode.*`）；无 Cell 创建/无授予落库的零副作用。

## 正例/对照

- 默认受限 Cell 创建成功（无授予）；内核路径对内核材料授予并建非受限 Cell；域所有者根 Cell 对子域显式授予并建非受限 Cell；域授权插件（CAP_MODE_GRANT+ALLOW+basis）授予成功；受限父存在时域所有者/内核路径对子域独立授予并建非受限子 Cell（对照：父仍受限）；无期限授予跨 boot 代仍 ACTIVE，时间受限授予跨代 EXPIRED。

## 负例/反例

- 受限父自动产生/派生非受限子；父 Cell 作为授权者；自授（自身 Cell/组件/provider、SELF/INSTALLED/BOUND）；checker/type 插件声明；为受限发授予；授权错位（内核 scope 用用户权威/用户域用内核路径）；无 owner basis/无 proof/无 CAP_MODE_GRANT 的域插件；scope 不覆盖；未知 Cell；CAS 不符；到期/撤销/损坏后仍放行；恢复自动升级/静默降级；非受限 Cell 缺授予仍可准入。

## 故障注入

- 授予撤销/到期/损坏/缺失；boot 代变化；Cell 生命周期停止/销毁；域插件失败/拒绝/无 cap；并发授予/撤销（小规模）。

## 判定

- 默认受限；非受限只经合法显式授予；自授/插件声明/受限父派生/权威错位全部精确拒绝；独立授予在受限父下合法且不继承；恢复同模式不升级；失败关闭且零副作用。
