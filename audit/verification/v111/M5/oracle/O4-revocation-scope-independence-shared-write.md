# O4 撤销单位、唯一执行权、冻结屏障、独立性证据与共享写（M5-P04）

依据：`kernel/revocation.h` L1–311/L327–760（公共契约）；`kernel/effect.h` L871–1111（贡献状态/独立性证据字段）；P-013 D8；T5 MPS-09/38；m5-revocation 报告 §3“实现裁定”仅用于登记已知歧义（隔离项类别、同域 OOB、非 OK 钩子带 PENDING 结果等），不作预期来源。

## 0 探针边界
- 探针自建 `lv_effect_ops` 测试替身：只实现 `get_contribution/get_template/dispose/resolve` 及必需结构大小；贡献记录/模板字段按 effect.h 公共语义填充；dispose 的可控结果由探针按“真实 M6a 语义类别”脚本决定（成功需 VERIFIED+证据+状态 UNDONE；失败/拒绝/未知等按 effect.h 状态）。记录每次 dispose 调用与参数。
- 另建 `lvmps_revocation_ops_v1()` 真实服务（公共导出符号、RTLD 全局）。钩子 authorize/freeze/probe/collect/collect_independence/isolate/compensate/query 由探针提供，计数可观察。
- 所有请求 op 非零、boot_generation 正确、requester/id_hash 非零、now/deadline boot 一致。

## 1 configure 与 begin（参数/授权/唯一执行权）
- 未 configure 调 begin/run/get → E_NOT_READY/NOT_READY/`revocation.config`（或 `revocation.args` 视头；头表：未 configure → retention.config）。
- configure 缺 authorize/freeze/probe/collect/collect_independence 任一、缺 effects/effects_handle → E_NOT_READY/NOT_READY/`revocation.config`。二次 configure → 同。
- 越界配置 max_revocations>32/max_items>1024/max_pairs>256/max_retries>8 → E_INTERNAL/INTERNAL/`revocation.args`。
- begin 缺授权：authorize 返回 PROBLEM → E_OUT_OF_SCOPE/OUT_OF_SCOPE/`revocation.unauthorized`，零记录、零钩子副作用（除 authorize）；UNDECIDABLE → E_UNJUDGED/UNDECIDABLE/`revocation.unauthorized`；无记录。
- begin 其余参数非法（struct_size/flags/枚举/op 零/auth_version 零/requester 空/requester_id_hash 零/policy 保留位/contributions 含 0 或重复、责任范围却带 contributions）→ E_INTERNAL/INTERNAL/`revocation.args`，无记录、authorize 不应被调用（参数先校验）。
- 合法 begin（CONTRIBUTIONS 选中 {A}，默认 policy）→ LV_OK，报告 phase≥REQUESTED、revocation_id 非零、scope 与请求一致、items_total/各栏合理；begin 不执行任何效果（dispose/compensate/isolate 调用计数=0）。
- 重复 begin 同 op 同内容（同 scope/subject/actor/contributions/policy/auth_version 等）→ 返回同一 revocation_id（幂等），记录数不增，不再调用 authorize 或至多一次不影响结果；同 op 异内容 → E_TYPE_MISMATCH/TYPE_MISMATCH/`revocation.duplicate`，原记录与报告不变，无新记录。
- 未知 revocation id 的 run/get/list/export → E_STALE_HANDLE/HANDLE_STALE/`revocation.unknown`。

## 2 冻结-排空-收集屏障（责任范围 CONTRIBUTIONS 除外）
- scope=CONTRIBUTIONS：不调用 freeze/probe/collect（计数=0）。
- scope=TASK：run 调 freeze（一次或幂等重试）后 probe；probe 返回 in_flight=2（或 delayed_writes/background 任一非零）→ run 返回 LV_OK、报告 phase=FREEZING、complete=0、drain_counts 反映非零、不调用 collect、不执行任何 dispose/compensate/isolate（全计数 0）。
- 再次 run，probe 返回 delayed_writes=1 → 仍 FREEZING、报告更新 counts；仍不 collect/dispose。
- 再次 run，probe 返回 background=3 → 仍 FREEZING；不得因时间/两次查询而冻结。
- 再次 run，probe 全零 → 调用 collect：out_complete=1、ids={A,B} → phase 推进到 DISPOSING 并执行；报告 frozen_digest 非零且两次不同冻结集摘要不同（可选）。
- ALREADY_FROZEN flag：不跳过 probe；仍按 probe 全零才冻结；非零仍 FREEZING（若头语义为“不调 freeze 但仍 probe”，只断言仍 probe 且未 collect）。
- collect 不完整（out_complete=0）→ run 返回 LV_OK、报告 phase=REFUSED、verdict=REFUSED、scope_incomplete=1、complete=0、无任何项 UNDONE、dispose/compensate/isolate 计数 0；统计 scope_refusals 增。
- collect 超容量（out_count>cap 或返回 E_ARENA_FULL）→ 同上 REFUSED/scope_incomplete=1，零执行。
- collect 返回重复 id 或零 id → REFUSED/scope_incomplete=1，零执行。
- collect 钩子返回非 OK（例如 E_NOT_READY）→ run 返回非 OK 并传播 detail `revocation.scope`（或头表对应 token），零执行、记录保留、不完成。
- freeze 或 probe 钩子返回错误 → run 非 OK，detail `revocation.freeze`/`revocation.probe`，零执行；记录保留且不完成。

## 3 独立性证据策略（仅 CONTRIBUTIONS；默认 DENY；ISOLATE 备选）
设置冻结集：选中 A；未选中未结清 B（remaining=1，required_pairs=1）。collect_independence 输出 1 条证据；测试以下变体（每项独立场景/同一服务可用不同请求与不同的 collect_independence 行为）：
1. 完整合法证据（PROVEN、scale=4、所有 mandatory flags 与 9 个显式字段一致为 1、shared_write=0、alias_detected=0、tests_run 含全部 TEST_REQUIRED|OBSERVABLE_EQUIV|LOCAL_RESULTS、evidence 非空、observer 非空、a/b 分别落在选中/未选中、required=covered=1）→ 默认 policy 允许选择性撤销：A 被 dispose 一次并 UNDONE，最终 COMPLETED、verdict COMPLETE、complete=1、undone=1、其余栏 0。
2. status=NOT_PROVEN 或 UNKNOWN → 默认 DENY：run LV_OK、phase=REFUSED、verdict=REFUSED、complete=0、选中项全部 REFUSED（basis `revocation.basis_independence_unproven` 或对应 conflict token）、undone=0、dispose/compensate/isolate 计数 0。
3. status=CONFLICT → 默认 DENY：REFUSED，项 basis conflict 或 unproven（oracle 允许两者之一，记录实际），零执行。
4. 缺 mandatory flag（例如去掉 LOCAL_RESULTS_UNCHANGED 或 flags 与显式字段矛盾：flag=1 而 forward_commutative=0）→ 未证明 → REFUSED 零执行。
5. alias_detected=1 或 flags 含 ALIAS → 未证明（别名不得推断独立）→ REFUSED 零执行。
6. shared_write=1 且 exclusive_recovery_right=0 → 未证明 → REFUSED 零执行；shared_write=1 且 exclusive_recovery_right=1 且 flags 一致 → 可证明。
7. tests_run 缺 required 位或含保留/未知位 → 未证明 → REFUSED。
8. covered_pairs<required_pairs 或 out_count!=covered 或 required != selected*remaining，或返回 E_ARENA_FULL/非 OK → 未证明（钩子错误也按未证明处理或返回错误—头表 L292：证据不可用/超容量→未证明；钩子非 OK 若实现传播错误，则要求不执行且非 COMPLETE，记录实际并登记）→ 默认 DENY 拒绝且零执行。
9. a/b 同时属于选中集、或都不属于选中集、或 a==b、或 evidence 空、或 observer 空 → 未证明 → REFUSED 零执行。
10. 重复证据对/other 数与 remaining 不符/总对数不符 → 未证明 → REFUSED 零执行。
11. policy independence_mode=ISOLATE 且证据未证明：调用 isolate(COMBINATION, 选中项) 一次；成功（返回 OK+非空证据）→ phase=ISOLATED、verdict=ISOLATED、complete=0、各项标 REFUSED+`revocation.basis_isolated`（隔离非 undone；实现裁定 1 允许该类别）或按头不列出 UNDONE，counts.undone=0；isolation_mode=LV_REVOCATION_ISOLATE_COMBINATION；不调用 dispose。
12. ISOLATE 但 isolate 钩子未配置/返回错/返回 OK 但证据为空 → 不得报 ISOLATED 成功：FAILED（或钩子非 OK 时 run 传播非 OK 且不完成），dispose=0。
- 不存在“部分已证子集执行”：上述任一未证明场景，选中的任何项均不得 UNDONE。

## 4 共享写/别名策略（所有范围）
- 贡献 A flags 含 SHARED_WRITE（或 ALIASED）且无 EXCLUSIVE_RECOVERY_RIGHT，状态 APPLIED，默认 shared_write_mode=REFUSE：默认/task 范围或 CONTRIBUTIONS 独立证据通过后，处理 A：不调用 dispose（零执行）；报告 A 项 REFUSED（basis `revocation.basis_shared_write`）；最终 phase=FAILED、verdict=FAILED、complete=0、undone=0、refused≥1；统计 shared_write_refusals 增。
- 同一冻结集含独立项 B 与共享写 A（REFUSE）：B 仍可被 UNDONE；A 被拒绝 → 整体 FAILED、complete=0、undone=1、refused=1；四栏和计入补偿/pending 之外仍不等于成功。
- shared_write_mode=ISOLATE：A 不 dispose，调用 isolate(mode=LV_REVOCATION_ISOLATE_COMBINATION) 一次；成功 → phase=ISOLATED、verdict=ISOLATED、complete=0、isolation_mode=COMBINATION。失败 → FAILED。
- shared_write_mode=SEQUENTIAL_REBUILD：调用 isolate(mode=LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD)；成功 → ISOLATED、isolation_mode=SEQUENTIAL_REBUILD；失败 → FAILED。
- SHARED_WRITE 且带 EXCLUSIVE_RECOVERY_RIGHT：交 effect dispose；若替身返回成功 UNDONE+VERIFIED+证据+状态 UNDONE → 项 UNDONE；替身返回 REFUSED（SHARED_WRITE_BLOCKED）→ 项 REFUSED、整体 FAILED（不绕过 effect 规则）。
- ALIASED 且无排他权 → 同共享写策略（REFUSE/ISOLATE）。

## 5 说明
- 隔离项类别/ basis：按头文字“phase ISOLATED → 各项 REFUSED + basis isolated”与实现裁定登记；oracle 断言 phase/verdict/complete/isolation_mode/undone=0，项类别允许 REFUSED 且 basis 属于 {basis_isolated}（不接受把隔离项标 UNDONE 或 SKIPPED）。
- 统计字段按头：dispose_calls/compensation_calls/isolate 计数为服务统计（isolates）；独立性检查/失败计数。请求错误不产生记录。

## MPS 映射

- MPS-09（选择性撤销：独立证据/共享写/唯一执行权/未知不完成）、MPS-38（独立性证据充分性、撤销报告）；不覆盖 M6a 贡献记录字段本体。

## 验证后澄清（V-M5-06，见 report）

- P04 实际执行的独立性负例：NOT_PROVEN、CONFLICT、缺 mandatory flag、flag/显式字段矛盾、alias_detected、shared_write 无排他、covered_pairs 不足、out_count 不符、evidence 为空、both-sides-selected、collect_independence 钩子错误、超容量、ISOLATE 三态（成功/钩子失败/空证据），以及合法 PROVEN 允许选择性撤销。
- 受公共记录上限（最大 32 revocation）与单进程一次 configure 约束，未在 P04 执行的计划项：缺 tests_run 位、空 observer、重复证据对、pair 未选中/未选中、非法测试位（裁剪）；已显式列未覆盖，不计通过。多选“已隔离项类别”按头/裁定断言 REFUSED+basis isolated；实现通过。
- 共享写/别名：REFUSE 混合独立项、纯别名、ISOLATE、SEQUENTIAL_REBUILD、排他交 dispose 成功、排他但 effect 拒绝均通过。
