# O8 跨模式、句柄模式洗白与模式≠信任

- 依据：D13 §6.7（句柄/能力模式标记、跨模式经受治理入口、不可洗白）、§11.2（信任/隔离两轴独立）、§19.4；T5 MPS-51；P-013 D4；架构 §8.4；冻结 `kernel/modes.h`、`kernel/handle.h`、`kernel/gate.h`。
- 论域：cross_check 辅助契约、句柄模式标签权威、gate 模式检查、模式与信任/权限两轴；不可信隔离部署归 M8。

## 不变量

1. **权威标签**：句柄/能力模式标签由句柄表（`lv_handle.mode`）持有，非调用方断言、非请求字段派生；篡改/伪造/缺失标签→stale/mode-violating。
2. **不洗白**：requested_mode 必须等于 target_mode（否则 `mode.launder`）；target.mode 必须等于权威 target_mode（否则 `mode.tag_mismatch`）；受限 actor 使用/请求非受限目标或 direction=RESTRICTED_TO_UNRESTRICTED→`mode.cross_denied`；CAPABILITY_TRANSFER 把非受限目标传入受限 destination→`mode.capability_launder`；direction 与权威模式派生不一致→`mode.launder`；`LVMPS_MODE_ANY` 仅查询，不授权。
3. **跨模式经受治理入口**：受限域不能调用非受限入口；非受限→受限调用仅作边界检查通过，实际执行仍由类型/所有权/授权/门/处置决定；gate 自身模式检查（request.mode==target.mode；受限 actor 非受限目标拒绝）不被 M4 削弱。
4. **非受限不绕类型/所有权/授权**：非受限仅移除受限允许集合覆盖要求（约束视图覆盖）；类型/所有权/门/处置/授权仍强制；非受限 actor 无 T 仍拒绝；模式不代替授权、不授予额外对象权利。
5. **模式≠信任/隔离**：公共 ABI 无“模式→可信/已隔离”字段或 API；非受限不等于可信；受限不等于物理隔离；信任不因模式/语言/名字/来源/签名自动成立；把非受限给不可信代码仍需隔离（M8，登记未覆盖）。
6. **恢复不变**：模式/授予恢复一致；不允许借重启把受限能力洗成非受限或反之。

## 可观察面

- mode ops `cross_check` 返回码/detail；`stats.cross_denied/capability_launder_denied`；`lvmps_handle_issue/require` 模式字段；gate 拒绝码/零回调/零预留/故障事实；CellCore 模式；公共头静态面（无 trust 推导 API/字段）；非受限 actor 的 AUTH 失败关闭。

## 正例/对照

- same-mode 边界检查通过；unrestricted→restricted 边界检查通过（执行仍需授权）；合法句柄标签（mode 与创建一致）通过 gate；非受限 actor 持有效 T→ALLOW 一次（对照：无 T→拒绝）。

## 负例/反例

- requested_mode≠target_mode 仍通过；句柄标签被改/伪造仍通过；受限 actor 使用非受限目标；非受限能力经 CAPABILITY_TRANSFER 传入受限域；direction 伪造；gate 绕过 cross_check 把非受限能力传入受限域；非受限 actor 无 T 被放行；非受限绕过类型/所有权；以模式推断可信/隔离；`LVMPS_MODE_ANY` 被当作授权。

## 故障注入

- 在途跨模式调用遇撤销/到期；句柄跨域/代际失效；重启恢复后标签/模式一致；并发标签校验（小规模）。

## 判定

- 所有洗白/错向/跨模式越权被精确拒绝且零目标效果；合法跨模式仅经受治理入口；模式≠信任/隔离可静态与动态佐证（无字段/无自动权限）；非受限不绕类型/授权。
