# O3 deps 扩展宿主边界（M5-P03）

依据：`include/lvmps/plugin/dependencies.h` L1–107/L120–350（公共用户 ABI）；`include/lvmps/plugin/plugin.h`（`lvmps_user_plugin_v1`、hooks、OUTBOUND）；m5-deps 报告 §2.5 仅用于了解宿主集成面；宿主导出的 `lvmps_deps_host_*` 符号公共头未声明，属非公共集成面，探针在本地头登记签名并黑盒调用（不计作公共 ABI 稳定性证据）。

## 1 注册与身份/ABI 校验（fail closed）
通过宿主 `resolve` 回调返回探针构造的 ACTIVE 记录、base descriptor、ext descriptor、instance_state。
- 无扩展符号（resolve 返回 E_OUT_OF_SCOPE/MISSING_COVERAGE）→ 注册成功但声明/暴露/补偿均为 0（不默认放行）。
- 扩展 `api_version` 错、`struct_size` 过小、`flags != 0`、`plugin_id`/hash/version 与 base 不一致 → 注册被拒且不注册任何声明/暴露/补偿（list_plugins 计数不变）。
- 部署 `record.state != ACTIVE` → 拒绝。
- 声明边界非法（零 realm、空 key/role、capability count 超限/重复、PIN_PROVIDER 无 required_provider、PIN_BACKEND 无 required_backend、声明 flags 保留位）→ 整体拒绝且零注册。
- 暴露边界非法（零 realm、空 key、协议身份缺失、provider_kind 非 DIRECT/BROKER、能力重复/非法）→ 整体拒绝。
- 补偿适配器：缺 query 或 compensate、保留 caps 位、verify 非空但无 CAP_VERIFY 或 CAP_VERIFY 但 verify 为空、max_retries 超上限（>16）→ 整体拒绝注册。

## 2 声明映射与暴露桥
- 合法扩展：1 条依赖声明（realm R、key svc、role role、协议 content_hash H、required cap）→ 注册成功；若 host 配置 deps 服务，则 deps 的 candidate_index(R,svc) 含该插件 Cell 的边，flags/协议/能力/pin/constraint_ref 与声明 1:1；插件 Cell 的 get_view.declared_edges 增加。
- 重复注册同 load_id → 拒绝（非 OK），不重复映射边。
- 注册失败（第二条声明非法/映射失败）→ 原子回滚：第一条映射的边被撤回（candidate_index 无活跃边），list_plugins 不含该插件。
- `exposure_publication` 只构造发布输入：provider_gen 必须由 binding 提供（非零）；binding.provider_gen==0 → 拒绝（宿主绝不发明代）；success 输出的 provider/gen/realm/key/协议/能力与声明+binding 一致；调用后 deps 的 get_provider 仍 absent（不自行发布）。
- DIRECT 暴露的 binding 带 backend 字段 → 拒绝；BROKER + backend_visible=0 可构造。
- `unregister`：无补偿执行时成功，映射边撤回、注册消失；未知名 → 非 OK。

## 3 补偿慢路径（plugin/dependencies.h 状态/结果语义）
通过探针可控适配器（或 resolver 提供的静态描述符 + 状态机）测试宿主 `lvmps_deps_host_compensate/query_compensation`：
- 无补偿扩展（或补偿缺失）时 compensate → 非 OK、结果不可能是 COMPENSATED/ALREADY_COMPENSATED；UNKNOWN/PENDING 责任保留。
- 未声明 OUTBOUND hook 的插件即使提供补偿描述符 → 注册被拒（不注册补偿）。
- `LV_COMPENSATION_CAP_QUERYABLE` 缺失时，查询结果不被当作可靠证据（UNKNOWN/非 OK 不产生 COMPENSATED）。
- 适配器 `compensate` 返回非 OK 且结果字段声称 COMPENSATED（即使带 evidence）→ 宿主不得报 COMPENSATED；应为非 OK 或保持 PENDING/UNKNOWN。
- 适配器返回 OK + outcome=COMPENSATED/ALREADY_COMPENSATED 但 evidence 为空 → 宿主不得报 COMPENSATED（应非 OK/未验证/PENDING）。
- 适配器 OK + outcome=COMPENSATED + 非空 evidence：若声明 CAP_VERIFY，则 verify 必须返回 OK+verified=1，才可报 COMPENSATED；verify 失败/未验证 → 不得报 COMPENSATED。
- 适配器 KNOWN pending：返回非 OK 且保留 PENDING/UNKNOWN 责任；无限重试不发生：调用次数 ≤ 1 + 适配器 max_retries；仅当声明 IDEMPOTENT 或 query 确认 NOT_APPLIED/APPLIED 才重复 compensate；无幂等且 query 不可用 → 至多 1 次补偿。
- 重入：在适配器 compensate 回调内再次调用宿主 compensate 同一注册 → 第二次返回 E_NOT_READY/`deps.host.reentrant`（或头/报告登记的非 OK 失败关闭），不执行第二次适配器调用。
- 补偿进行中 unregister → 拒绝（E_DRAINING 或非 OK），不破坏进行中的调用。
- query_compensation 不可用（无 query/未声明 QUERYABLE）→ 非 OK/UNKNOWN，不报 COMPENSATED。

## 4 说明
- 探针使用本地声明的宿主符号；失败的实现差异先按公共 `plugin/dependencies.h` 语义判定，宿主专有错误 token 若公共头未定义，则要求“非 OK 且不报 COMPENSATED”并记录实际 diag（不作精确 token 断言）。
