# O3 装配九阶段 / 四段配置来源 / 排列不变 / 逆序撤回（M3-P03）

依据：D13 §5.2、§6.2、§9.1；kernel/assembly.h 头注释与错误表；T5 MPS-04/10；M3 contract review 裁定 7。oracle 独立于实现。

## 1 状态与阶段顺序

- begin：FREEZE 请求（数组按稳定身份规范化为集合，重复拒绝），state READY，assembly_id 分配，config_version 非零；stages_completed=0。
- advance（每次执行下一个阶段）：
  1 READ_CONFIG → 2 ROUTE_SKELETON → 3 LOAD_GROUP_PROTOCOLS → 4 LOAD_PLUGIN_DECLS → 5 REGISTER_IMPLS → 6 ACTIVATE_COMPONENTS → 7 LOAD_GROUP_CONFIG → 8 INSTALL_ADMISSION → 9 ENABLE_ENTRIES。
- 越级/乱序：在任何阶段前调用导致顺序不匹配 → E_NOT_READY + NOT_READY + assembly.phase；阶段不可跳到 2 之前等。
- 阶段记录：每阶段 outcome（EXECUTED/FAILED/SKIPPED/RESIDUAL）、input_version（1 阶段为 config_version）、items_expected/executed/failed/undone、residual_items、cleanup_ref、op、last_error/reason/diag、evidence、时间；get_stage 可查任意已执行阶段；get 返回 state/stages_completed/last_error。
- 成功完成：第 9 阶段后 state=COMPLETED、stages_completed=9；之后 advance → E_NOT_READY/assembly.phase（attempt 不可续跑）；abort → E_NOT_READY（COMPLETED 后拒绝）。
- begin 校验：realm 非零、parent 为 RUNNING Cell（缺失/非 RUNNING → E_OUT_OF_SCOPE/assembly.scope 或 E_NOT_READY，按头表记录）、config_version 非零、四段齐备、空定义/组/实现/过限/重复 → 对应错误（assembly.request/scope/capacity），无半成品 attempt（失败不分配可继续的 attempt）。
- 重复 begin：允许多个独立 attempt（各自 id）；同输入不冲突。

## 2 四段配置与来源（merge_config 只读导出）

- 段顺序固定：ENTRY(1) → MODULE_GROUP(2) → RUN_GROUP(3) → PLUGIN(4)；segment_count 必须 4，顺序/段值不符 → 拒绝（assembly.config 或 assembly.args）。
- 同段内 key 重复 → 拒绝（assembly.config），不合并；不同段同 key：后段整格覆盖前段；value/key/carrier/key_location 非空有界；version 记录。
- 自报 scope 必须与所在段语义一致（entry/module_group/run_group/plugin）；不一致 → 拒绝（assembly.config，scope 冲突），在合并前拒绝。
- 合并结果每键记录 winning_segment/carrier/key_location/version/scope/value；指针由 service 拥有且在 service 生命周期内有效（不得指向已释放的临时缓冲）；缺失段视为空；段序不可交换（交换同 key 值可观测不同 → 即段序语义）。
- 合并与授权无关：配置来源不替代授权包含检查（不宣称配置给权限）。
- 排列不变：同一合法输入的 definitions/groups/implementations/components/group_bindings/admissions/entries 的数组排列任意改变，最终观测（合并来源、候选集、content_hash、发布绑定、阶段计数）一致；重复元素（同稳定身份）→ 拒绝（assembly.request）。字段变化（如定义语义/能力/实现 capability/入口 slot）→ 观测结果不同（比较有效性对照）。
- 空配置/空段合法；空 body（无定义且无入口等）按头：空请求可能合法或按 assembly.request 拒绝——oracle 以头“empty body → assembly.request”为准：无任何 body 内容应拒绝；仅空 config 段但 body 合法则允许。记录实际并对照。

## 3 阶段动作与跨服务可观察结果

- stage 3：注册定义/组（来自 request.definitions/groups）；为每个定义构造本域协议实例（父=parent；cell 由实现创建/分配）；检测依赖环/阻塞链。定义已存在（不同 attempt 同内容）幂等；同键异内容 → 拒绝（沿协议系统 duplicate）。
  - 可观察：完成 stage 3 后，protocol_system get_definition/get_group 可读；get_instance 出现 CONSTRUCTED 实例（对该 realm）；未发布。
- stage 4：校验 ownership/capabilities/entry evidence，形成合格候选集；缺失依赖保持未激活（不失败，但后续 entry 依赖它则失败）。
- stage 5：向协议系统 register_implementation（协议先于实现）；该阶段不能创建定义/类型。引用未注册定义 → 失败（E_NOT_READY/assembly.relation 或协议系统 protocol.phase；记录实际并对照头：头写 missing definition for impl → E_NOT_READY/assembly.relation）。
  - 可观察：get_implementation 可读；声明不含未注册 content_hash。
- stage 6：只激活带 INTERNAL_ONLY 的受限内部装配组件；无 INTERNAL_ONLY 的其他标志 → 拒绝（assembly.request 或 assembly.scope）；不得授予非受限业务访问。组件 cell 必须存在。
- stage 7：逐组解析参数树与来源；空组显式记录（counts 可见）；缺失组绑定 → 失败（E_NOT_READY/assembly.relation）。
- stage 8：对每个 admission：cell 存在且受限；constraint compile+install allow view；type_pin 非零时校验字段并写 gate tuple（type_version）；写门版本 tuple（view_epoch/constraint_version/service_gen/binding_gen/task_gen/type_version/auth_version/disposal_version）。
  - 可观察：成功后 lvmps_gate_get_versions(cell) 等于期望 tuple；constraint get_binding(cell) 可读到刚装视图（若跨服务接线上线）。
  - 缺 auth 绑定：头允许“gate 运行期报告；stage 8 可验证时失败关闭”；oracle 接受 (a) stage 8 失败关闭，或 (b) stage 8 完成且 auth_version 写入 tuple，但随后 gate 准入失败关闭。不接受 stage 8 假称已校验缺失绑定。
  - 重复 admission 同 cell → 拒绝（assembly.request）；缺失 view 必填字段/坏 view → 沿 constraint 错误或 assembly.binding；不得半安装（失败无 binding 残留）。
- stage 9：对每个 entry：provider 存在且 RUNNING；该 cell 在 stage 8 有 admission；实现声明覆盖 entry 的 (protocol_version, content_hash)；定义已注册；发布该 realm 协议实例（PUBLISHED）；若 slot_id != 0：槽位存在且 bind（provider、content_hash/interface、handover_class、binding_gen 递增）；PROTOCOL_ONLY（flags 含 PROTOCOL_ONLY）要求 slot_id==0；slot_id!=0 要求 service_key 非空。
  - 任一 entry 不完整 → 整阶段失败，不部分可见：不得留下部分 PUBLISHED 实例/部分新槽位绑定；已发布者需撤回/回滚到调用前状态（旧实例/旧绑定保留）。
  - 可观察：成功后 protocol_system get_instance=PUBLISHED（且 published_at 非零）；slot bind 后 slots get_binding(slot_id)=BOUND、provider/entry、binding_gen 递增；entry 的 binding_gen 反映。
  - 若 slots 服务不可得（跨服务接线未就绪）→ stage 9 失败关闭（E_NOT_READY/assembly.binding），不得假成功；该情形探针记 blocked/未覆盖。

## 4 失败逆序撤回 / 残留 / 旧服务保留

- 任一阶段失败：该阶段记录 FAILED + last_error/reason/diag；此前已完成阶段逆序撤回（items_undone 计数；completed 新发布实例撤回、新入口解绑、新准入解除、新组件清理）；attempt 终态 ABORTED（无残留）或 ISOLATED（有残留，residual_items>0、cleanup_ref 非零）；返回该阶段错误。
- 失败后：旧版本服务关系保留（已存在的 PUBLISHED 实例/旧槽位绑定/旧准入不被撤回或删除）；不得发布新半成品；已注册定义不删除（append-only）；attempt 不可续跑（继续 advance → E_NOT_READY/assembly.phase）。
- 失败不谎报：若撤回有外部残留，必须 state=ISOLATED 且 residual_items/cleanup_ref 非零，不得报 ABORTED；探针以注入失败观察实际（若实现只能产生 ABORTED 且无残留，则要求 residual=0 且全部 undone）。
- abort：对未终态 attempt 走同一逆序撤回路径，返回 rollback report（state ABORTED/ISOLATED、stages_undone、items_undone、residual、cleanup_ref、last_error/reason）；对 COMPLETED → E_NOT_READY；未知 assembly → E_STALE_HANDLE/assembly.unknown。
- 旧服务保留对照：先完整装配 attempt1 得到 PUBLISHED 实例/槽位绑定；再发起 attempt2 并在 stage 4/5/8/9 注入失败；断言 attempt1 的实例仍 PUBLISHED、槽位绑定仍为旧 binding_gen/provider；attempt2 无新增 PUBLISHED/无新绑定；attempt2 ABORTED/ISOLATED。

## 5 错误映射（按头，探针按实际等价 token 记录）

- 参数/struct_size/flags/reserved/零 id → E_INTERNAL/assembly.args。
- config 错段/重复 key/自报 scope 冲突/空 carrier/值超限 → E_OUT_OF_SCOPE/OUT_OF_SCOPE/assembly.config 或 E_INTERNAL/assembly.args；request 重复/空 body/scope 不一致/缺 parent → E_OUT_OF_SCOPE/assembly.scope 或 E_TYPE_MISMATCH/assembly.request。
- 阶段越级/终态后 → E_NOT_READY/NOT_READY/assembly.phase。
- 缺协议定义/组/准入/必需服务 → E_NOT_READY/NOT_READY/assembly.relation。
- stage 8/9 绑定核验失败 → 绑定自身 status（E_TYPE_MISMATCH/E_CONSTRAINT_CHANGED/E_OUT_OF_SCOPE/E_UNJUDGED）+ assembly.binding。
- 容量 → E_POOL_FULL/CAPACITY/assembly.capacity。

## 6 对应探针用例（M3-P03）

A1 九阶段顺序成功（所有阶段 executed、state COMPLETED、计数一致）；A2 越级/乱序拒绝 E_NOT_READY/assembly.phase；A3 四段合并（后段覆盖、逐键来源、段序不可换、重复 key/scope 冲突拒绝）；A4 排列不变（canonical attempt 与反转各数组的 second attempt 均完整 9 阶段完成；items_expected/executed 一致、发布实例集合按 content_hash 各 +1、第二个槽位绑定与首个槽位同 provider/content/interface/binding_gen=1、首个槽位不变；并比较 begin 归一化与 merge_config 顺序不变）+ 字段变化对照（可观察不同）；A5 缺定义实现/缺组/缺准入拒绝且无半发布；A6 stage 3 后定义/组/实例 CONSTRUCTED 可观察、未发布；A7 stage 5 实现声明可观察；A8 stage 8 gate 版本 tuple + constraint binding（若接线可用；不可用记 blocked）；A9 stage 9 发布+slot bind 可观察；A10 attempt2 在 stage 5/8/9 失败 → 逆序撤回、旧 attempt1 实例/绑定保留、无新 PUBLISHED/新绑定、ABORTED/ISOLATED 诚信；A11 abort 未终态 vs COMPLETED 后拒绝；A12 不可续跑；A13 参数/容量/未知错误映射。
