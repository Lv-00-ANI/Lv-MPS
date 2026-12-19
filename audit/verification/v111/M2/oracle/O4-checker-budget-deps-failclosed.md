# O4 检查器预算、依赖、fast/slow 与失败关闭

- 依据：D13 §5.4（半内核、最小 CPU/内存、预算/依赖/失败）、§6.3（检查+占用同提交、失败关闭）、§7.3、§14；P-013 D3；T5 MPS-43；架构 §7.3；M1 冻结 `plugin/checker.h`/L0-03 与 M2 契约。

## 不变量

1. 每个检查器声明非零 budget（steps/bytes/depth）；零/缺预算拒绝注册（MISSING_COVERAGE）。
2. 预算耗尽是 UNDECIDABLE + BUDGET_EXHAUSTED（或契约具名），带 budget_kind；超预算/超时/错误/缺失/版本不符绝不为 LEGAL/通过。
3. fast/slow：M2 类型检查 hook 只宿主 fast checker；SLOW checker 在 register_checker 即被拒绝（E_OUT_OF_SCOPE/SLOW_PATH_DISALLOWED，零注册）；合法 checker 的 binding/record 暴露 path_class=FAST 与预算。gate 的 STRICT_HOT 慢 hook 拒绝路径属 M0/M1 gate 语义（M2 无需注册 slow checker 即不适用）；不把“注册被拒”说成“慢路径可运行”。
4. 失败关闭矩阵（经真实 gate 与类型检查 hook）：缺检查器、checker 返回 error、UNDECIDABLE、非法 verdict、未知类型/版本、类型/检查器版本变化、依赖闭合失败→不通过、零目标回调、零预留/零 in-flight 增量、BLOCKED 故障事实；允许路径恰执行一次并正确结算。
5. 半内核职责：检查器只回答三态；不执行约束/处置、不产生业务效果、不改写对象、不删故障事实；拒绝路径故障事实 append-only 且原因可观察。
6. 依赖：闭合、无环、版本匹配、根到 base、与构成对应；缺失/不匹配/未知/不对应→注册或编译视图拒绝；错误可区分于普通通过。

## 可观察面

- lv_checker_record/binding（budget/path_class/deps/content_hash）；gate stats（admitted/rejected/callbacks_invoked/reserved_units/in_flight/slow_hook_calls/fault_emit_failures）；fault log count/记录字段；目标回调计数与 trace；type stats（cic/拒绝计数）；diag.reason/budget_kind。

## 正例/对照

- 合法 fast checker 预算内 LEGAL→执行一次；合法 slow checker 非 strict→执行并计入 slow；检查器观察到 query（type_id/version/content_hash/budget/mode/view_epoch/target）；PROBLEM→E_OUT_OF_SCOPE 零回调；UNDECIDABLE→E_UNJUDGED 零回调；BUDGET→E_UNJUDGED/BUDGET_EXHAUSTED；error→E_INTERNAL 或契约码；非法 verdict→E_UNJUDGED；未知 type_version→失败关闭；缺失/依赖不符→失败关闭；STRICT_HOT+slow→拒绝。

## 负例/反例

- 零预算注册成功；checker 报 LEGAL 同时超预算/错误被当通过；依赖版本不满足却注册成功；构成-依赖不对应却通过；slow checker 在 STRICT_HOT 被调用；拒绝后目标回调/预留/效果非零；故障事实被删/被覆盖；检查器“执行约束”产生目标效果（以目标 trace 证明无效果）。

## 故障注入

- checker 返回错误/非法 verdict/自报预算耗尽/卡死（超时须由探针超时判定为失败而非成功拒绝）；故障日志满时仍失败关闭（M1 语义，M2 仅核对相关路径）；并发准入下预留/在途守恒（按 M1 P06 模式，小规模）。

## 判定

- 所有拒绝路径零效果且具名；允许路径有对照；fast/slow 分类可观察；M2 契约若对 fast 检查器的“无分配/无系统调用”提供插桩观察面则核对，否则登记为静态/未覆盖（完整插桩归 M8/MPS-43）。
