# O2 — 基础类型/检查器根、无自证与 CIC 最小判定独立 oracle

- 条款：D13 §5.1、§5.4、§6.1、§17.2、附录 C MPS-41/43/45（M1 部分）；P-013 D2/D3；架构 §7.1/§7.3/§7.4/§7.5；CIC-001 §4；lead M1 验收口径第 3 条。
- 观察面：类型注册/查询 API 返回的记录（type_id/version/content_hash、CIC 模型引用与范围/抽象/残留/义务、检查器绑定 id/version/digest/依赖、构成、ownership 描述、状态/权威/版本）；检查器链/根解析结果；CIC decider 的 verdict/status/reason/budget_kind/evidence；是否继续执行/是否产生效果；拒绝原因。不读实现内部图结构。

独立判定模型：
1. **注册完整性**：一个类型注册成功当且仅当同时具备：CIC 模型引用（含范围/近似/未建模残留/义务声明，允许义务为空但须说明）、已注册且可用的检查器绑定（id/version/内容或 digest/依赖）、构成/依赖、ownership 描述、类型版本/内容哈希；缺任一项必须阻断注册（或返回未就绪），不得默认通过。
2. **根与链**：基础类型与基础检查插件构成根（root）。用户类型/检查器必须能沿检查器依赖链解析到根；依赖闭合（所有依赖已注册可用）、无环、版本匹配。自引用、类型-检查器互证环、缺根、缺依赖→拒绝。候选不得以其自身新类型/新检查插件批准自身注册（无自证/自批）。
3. **三态**：检查器/CIC 输出 `LEGAL/PROBLEM/UNDECIDABLE`。仅 LEGAL 可继续；PROBLEM 与 UNDECIDABLE 均不通过且可区分；UNDECIDABLE 绝不降格为 LEGAL/PROBLEM 或通过。非法 verdict 枚举按 UNDECIDABLE（失败关闭）。
4. **预算/失败关闭**：预算耗尽（步数/字节/深度/时间按契约）→UNDECIDABLE 且 reason 标明 BUDGET_EXHAUSTED，`budget_kind` 与步数不足可区分；检查器缺失/不可用/崩溃/返回错误/版本不符→不通过；CIC 不可用/模型损坏→不通过；不得默认通过。
5. **职责边界**：检查只做类型层判断；不执行约束、不做处置、不改对象、不写业务效果、不检查命题兑现；越界检查器/结果不被认可。
6. **基础目录**：至少注册 base.memory、base.cpu（GPU 可用时可选；路径/handle/quota/effect/ownership/service/external_io/exec 以 M1 契约为准，未注册的项登记为未覆盖/未声明），基础类型绑定基础检查器；基础类型/基础检查器是根，用户不可替换（M1 至少验证不可被用户注册覆盖）。

正例与对照：
- 正例：基础类型注册成功并绑定 CIC 模型+基础检查器；合法对象检查=LEGAL→继续；CIC 肯定/否定/不可判定/预算耗尽样例三态保留。
- 对照：合法用户类型依赖基础类型/基础检查器→注册成功；把其依赖移除一个→必须失败；把检查器结果从 LEGAL 改为 PROBLEM/UNDECIDABLE→必须阻断（证明判定是活的）。

负例（定向违规）：
- 缺 CIC 模型、缺检查器绑定、缺模型范围/残留、缺构成/ownership、检查器未注册/不可用/版本不符→注册/装配阻断。
- 用户类型或检查器自引用/互证环/缺根/缺依赖→拒绝；候选自批→拒绝。
- 检查器返回 UNDECIDABLE 或非法 verdict 被当作通过→失败。
- 检查器越预算仍返回 LEGAL→不通过；CIC 不可用仍注册/通过→失败。
- 检查器执行约束/处置或检查命题兑现（观察其写效果/改对象/返回处置结果）→不认可/失败。

对抗/故障注入：
- 检查器崩溃/超时/返回错误；预算恰好耗尽与超限；模型格式损坏/版本不符；CIC 不可用；注册过程注入缺项/部分写；依赖图注入环。

变异对照：移除模型绑定仍允许→检出；UNDECIDABLE 升级为 LEGAL→检出；环检测失效→检出；缺根放行→检出。

未覆盖：完整 CIC 前端/规范模型/判定池/缓存/恢复（M2）；类型快照只追加/旧实例固定/恢复同绑定（M2）；完整 ownership 执行（M4）；GPU/Lean 外部证据；检查器最小资源预算的插桩（MPS-43 完整验收，M1 仅契约声明+失败关闭行为）。

## 公共契约对齐（2026-12-18 M1 冻结）

- 接口：`type.h`（`lv_type_registration/lv_type_record`、`lv_cic_model_ref`、`lv_model_scope`、`lv_checker_* `、`lv_type_composition`、`lv_type_ownership`、`lv_base_type_id`、`lvmps_base_type_catalog`）＋`kernel/type.h`（`lv_type_system_ops`、`resolve_root`、`seal`、`stats`）。
- 必需根：`LV_BASE_TYPE_MEMORY/CPU/HANDLE/OWNERSHIP`（`required=1`）；目录 11 项；名字宏 `LVMPS_BASE_TYPE_*_NAME`。
- 错误映射：base after seal→`E_NOT_READY`；用户 base ID/tag/name/BASE_ROOT 声明→`E_OUT_OF_SCOPE`；缺检查器/模型/范围/构成/ownership→`E_TYPE_MISMATCH`；无根/缺依赖/自环/缺成员→`E_OUT_OF_SCOPE`；同版本同内容幂等、异内容→`E_TYPE_MISMATCH`。
- 探针：M1-P02。
