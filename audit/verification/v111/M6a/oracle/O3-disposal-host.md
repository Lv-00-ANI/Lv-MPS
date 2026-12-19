# Oracle O3 — 处置宿主：绑定解析、插件校验、重试、期限、回退、审计与不可放行

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的 M6a 切片。
依据：D13 §8.7、§9.5、§10.3、§10.6、§12.5；T5 MPS-52/54；冻结 `kernel/disposal.h`（强制顺序、绑定状态语义、错误 token）、`plugin/disposal.h`（v1/ext/provider 校验/允许动作集）、`kernel/binding.h`（DisposalBinding 字段/校验）、`kernel/retire.h`、`kernel/fault.h`。探针：M6a-P03。

## 规则（oracle）

1. **未知 fact 先拒**：`handle` 对不存在 fault_id → `LV_E_STALE_HANDLE / LV_REASON_HANDLE_STALE / disposal.fault_unknown`，零插件调用，结果 original_blocked=1。
2. **顺序**：事实已记录且默认 containment 已施加后才调用插件。探针在 provider 回调内以公共 `find_fact` 确认 fact 可读（fact_seen=1），ext 请求 `default_containment_applied==1`。原事实在整个 handle 前后字段（fault_id/category/phase/default_action/actual_action/flags）不变。
3. **绑定解析**（探针用 CELL scope 的 DisposalBinding，key=(scope CELL, realm=subject.realm, domain=fact.domain.instance, cell=subject)；fixture 按宿主的公开 key 规则用头字段构造并经真实 store put_binding 写入）：
   - 无记录 → `LV_OK`、default_applied=1、flags DEFAULT_APPLIED|BINDING_ABSENT|STILL_BLOCKED、无 FALLBACK_DEFAULT、followup=0、attempts=0、插件零调用、default_action=表(category,mode,phase)、actual=default、binding_state=ABSENT、original_blocked=1；`get_binding` → `LV_E_NOT_READY`、state=ABSENT；审计有 DEFAULT_DISPOSITION。
   - ACTIVE + KERNEL_DEFAULT 记录 → `LV_OK`、default_applied=1、flags EXPLICIT_DEFAULT（且无 BINDING_ABSENT）、binding_state=ACTIVE、binding_kind=KERNEL_DEFAULT、followup=0、attempts=0、plugin 零调用。显式默认 ≠ 缺失。
   - EXPIRED（expires_at_ns 已过）→ `LV_OK`、default_applied=1、flags BINDING_EXPIRED、state=EXPIRED、无插件调用、无 followup、attempts=0。
   - REVOKED（binding flags REVOKED）→ `LV_OK`、default_applied=1、flags BINDING_REVOKED、state=REVOKED、无插件调用、无 followup、attempts=0。
   - **解析顺序**：同一 fact 所属 domain 只有 DOMAIN scope 的显式默认记录、subject 无 CELL 记录时 → 回落 DOMAIN（EXPLICIT_DEFAULT，非 ABSENT）；当 subject 另有 CELL plugin binding 时 → CELL 优先（调用插件 HANDLED，无 EXPLICIT_DEFAULT flag）。探针用独立 domain 单元格验证（不共享前序 CELL 绑定）。
   - CORRUPT / store-unavailable 的注入未在公共 ABI 黑盒中覆盖（见 acceptance-plan 未覆盖）；行为规则按头：走默认并记录对应 flag，不 fallback 到插件/旧代。
4. **PLUGIN provider 校验**：`resolve_provider` 返回 v1/ext ops；宿主按绑定校验 provider_id_hash、provider_version、api_version、path_class、categories∩fact.category；以 `lv_retire_hold`（target kind=DISPOSAL_PROVIDER，count≥1）获取守卫，调用后释放。HANDLED 正例 → holds+1、releases+1。
   - provider 版本不匹配 → 非 OK、flags PROVIDER_MISMATCH、detail `disposal.provider_mismatch`、fallback_used=1、followup_fault_id≠0、零插件调用（host 不调错误 provider）、actual=default。
   - provider categories 与 fact 无交集 → 同上（mismatch/fallback/followup/零调用）。
   - resolver 不可用 → 非 OK、flags PROVIDER_UNAVAILABLE、detail `disposal.provider_unavailable`、fallback_used=1、followup≠0、零调用。
5. **v1 HANDLED**：`LV_OK`、outcome=HANDLED、original_blocked=1、default_applied=0、fallback_used=0、timed_out=0、attempts=1、plugin_calls=1、provider_id_hash/version/path 反映被调 provider、flags PLUGIN_HANDLED|STILL_BLOCKED（无 DEFAULT_APPLIED）、actual_action=default_action（v1 无 action 声明时保留默认 containment）、followup=0；审计含 PLUGIN_ATTEMPT 和 PLUGIN_RESULT；原 fact 不变。
6. **v1 FAILED（无 RETRYABLE）**：`LV_E_NOT_READY / LV_REASON_NOT_READY / disposal.plugin_failed`、fallback_used=1、default_applied=1、original_blocked=1、attempts=1、calls=1、flags FALLBACK_DEFAULT|PLUGIN_FAILED|FOLLOWUP_RECORDED、actual=default；followup fact：category=DISPOSAL_PLUGIN_FAILED、related_fault_id=原 fault、fallback_used=1、phase/effect_state 与原 fact 一致、default_action/actual_action=表(DISPOSAL_PLUGIN_FAILED,mode,phase)（BLOCKED→BLOCK；EFFECTIVE/BYPASS→ISOLATE；UNKNOWN→PENDING）、flags FALLBACK_USED、disposition_plugin_id_hash/version=被调 provider；原 fact 不变；审计含 PLUGIN_FAILED、FALLBACK_DEFAULT。
7. **有界重试**：v1 返回 FAILED+RETRYABLE、provider.max_retries=2、host.max_attempts_cap=3、request.max_attempts=0 → calls=attempts=3、fallback_used=1、flags RETRY_EXHAUSTED|PLUGIN_FAILED；request.max_attempts=1 → calls=attempts=1。上限 = min(request.max_attempts（0 时 provider.max_retries+1）, max_attempts_cap)；每次尝试前检查期限；HANDLED/DEFERRED 不重试；不递归。
8. **响应期限**：`request.deadline` / fact.response_deadline / default_timeout_ns 三者取先非零；now>=deadline（同 boot generation）→ 零插件调用、timed_out=1、fallback_used=1、flags PLUGIN_TIMEOUT、followup≠0、FALLBACK 记录、original_blocked=1。插件在调用中耗尽时间并返回 HANDLED（时钟推进越过 deadline）→ 视为 timeout：calls=1、timed_out=1、fallback_used=1、attempts=1、followup≠0、original_blocked=1。期限不解决事实、不重新分类。
9. **ext 路径**（resolver 优先返回 ext ops；api_version=1、version=7、path_class=SLOW、categories 含 fact.category、plugin_id_hash=FNV(id)）：
   - HANDLED + action=ISOLATE（允许集）→ `LV_OK`、outcome=HANDLED、default_action=BLOCK、actual_action=ISOLATE（≠default）、original_blocked=1、calls=1、attempts=1、无 fallback；请求 default_containment_applied=1。
   - HANDLED + action=BLOCK（禁止：BLOCK/FAIL_CLOSED/RECOVER/REBUILD 非插件可选）→ fallback_used=1、followup≠0、actual=default、flags PLUGIN_FAILED、original_blocked=1。
   - DEFERRED → `LV_OK`、outcome=DEFERRED、flags PLUGIN_DEFERRED、original_blocked=1、calls=attempts=1、无 PLUGIN_HANDLED；不视为完成、不重试。
10. **重入**：provider 回调内再次调用同一 host 的 `handle` → 被拒 `LV_E_NOT_READY/…/disposal.reentrant`（flags REENTRANT|STILL_BLOCKED），外层继续完成且仍 original_blocked=1。
11. **followup 不可记录**：事实表满时，插件失败触发的 followup emit 失败 → handle 返回 `LV_E_ARENA_FULL`、fallback_used=1、followup_fault_id=0、flags FOLLOWUP_UNRECORDED（无 FOLLOWUP_RECORDED）、original_blocked=1、calls=1；绝不声称失败已记录。事实表/审计表满失败关闭不覆盖既有。
12. **不可放行/不可删**：宿主结果无 allow/unblock/exempt/continue 字段或 outcome；`original_blocked` 恒 1；`STILL_BLOCKED` 恒置；插件动作/结果只能来自允许集，越权（BLOCK 等）回落为失败；事实/审计无删除接口（P06 静态核对 ABI）。

## 负例与反例（必须出现）

- 无绑定却调用插件；缺 fact 仍调用；插件失败/超时/不可用却无关联事实或无 fallback；无界/递归重试；超期仍采信 HANDLED；插件 action=BLOCK 被接受为放行/默认被改写；重入放行；followup 失败却称已记录；plugin 调用前无默认 containment。

## 歧义/裁定

- plugin 路径审计是否同时记 DEFAULT_DISPOSITION：冻结头文字列出五类事件；实现仅在默认路径写 DEFAULT_DISPOSITION，plugin HANDLED 路径写 PLUGIN_ATTEMPT/PLUGIN_RESULT。oracle 只要求 plugin 路径含 attempt+result（不强制额外 DEFAULT_DISPOSITION），默认路径要求 DEFAULT_DISPOSITION。
- v1 无 action 字段，`actual_action=default_action`（默认 containment 仍在）；ext 的 action 才可替换为允许的动作；均不改 default_action 字段。
- followup fact 的 default_action 取 `DISPOSAL_PLUGIN_FAILED` 类别+phase 的内核表（实现报告 §5 已登记；lead 接受）；本 oracle 按表断言。
