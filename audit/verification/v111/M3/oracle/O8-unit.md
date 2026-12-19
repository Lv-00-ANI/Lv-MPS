# O8 MPS-21 单元 / 原子 / 根编排 / 直接引用 / 层号 / 可达集 / 环 / 层号不作优先级（M3-P08）

依据：D13 §3.2（3.2.1–3.2.4）、附录 A.4；kernel/unit.h 头注释与错误表；T5 MPS-21；v111-m3-unit-report.md；M3 contract review 裁定 2–6。oracle 独立于实现（探针侧自写 canonical 编码/层号/可达集模型）。

## 1 模型与规则

- 单元 (unit_id, unit_version) 不可变、内容寻址；同键同规范内容幂等；异内容 → E_TYPE_MISMATCH/VERSION_MISMATCH/unit.duplicate，旧版本保留。
- 面孔：face_id/name 单元内唯一非零、非空有界；visibility PUBLIC/PRIVATE；kind DOMAIN/ORCHESTRATION/CONTROL；DOMAIN rule_id 非零且单元内唯一；ORCHESTRATION/CONTROL rule_id==0；无分支/候选/选择表字段（结构观察：lv_unit_face 无 selector 字段，vertically）。
- 入口绑定：ATOMIC → PUBLIC DOMAIN 面；ROOT → PUBLIC ORCHESTRATION 面且 rule_id==0；AUX → PUBLIC CONTROL 面（不决定生命周期）；入口 face 必须 PUBLIC；重复/非法 role/face → unit.entry；同一面多个入口/重复 role（ROOT 多、ATOMIC 多）→ 对应拒绝。
- 边：ORCHESTRATES（order 非零且单元内唯一，工作序）与 REFERENCES（order==0）；跨单元（target 同 (id,version) 即自引用 → unit.cycle）；目标必须已注册（未注册 → E_NOT_READY/unit.unknown_target）、同 realm（不同 → unit.edge）、目标面存在（否则 unit.face）、PUBLIC（PRIVATE → unit.private_face）、非 CONTROL（→ unit.face_kind）；target_content_hash 非 0 且不符 → E_TYPE_MISMATCH 或 E_OUT_OF_SCOPE/unit.edge；重复边（同 kind/target/face/order? 按头“duplicate edges”本地拒绝 → unit.edge）。
- 原子/流程/根：
  - ATOMIC：无 ROOT、无 ORCHESTRATES 边；恰一个 ATOMIC 入口（PUBLIC DOMAIN）；可有多个公开面、只读 REFERENCES 边、AUX 入口。atomic=1。
  - FLOW：恰一个 ROOT 入口（PUBLIC ORCHESTRATION，rule_id=0）；ORCHESTRATES 边 >=1；无 ATOMIC 入口；atomic=0；root_face_id=ROOT 面；可有 REFERENCES/AUX。
  - 违反：有 ROOT+步但无 ROOT 入口 → unit.root_missing；多个 ROOT → unit.root_duplicate；有 ROOT 无 ORCHESTRATES 步 → unit.root_empty；ROOT 绑 DOMAIN/CONTROL 面 → unit.root_domain（CONTROL 也可能 unit.entry/root_domain）；ATOMIC 入口在 flow / 原子缺 ATOMIC 入口 / 多个 ATOMIC 入口 / ATOMIC 非 DOMAIN → unit.atomic_entry；AUX 绑非 CONTROL 面 → unit.entry；ORCHESTRATION 面未绑 ROOT（隐藏第二编排）→ unit.entry 或 unit.root_duplicate（按头：orchestration face not ROOT → unit.entry）。
  - root 直接编排步骤重复 rule_id（非零 DOMAIN 面 rule_id 相同）→ E_TYPE_MISMATCH/unit.rule。
  - 根不内联领域规则：ROOT 面必须 ORCHESTRATION（rule_id=0）——结构上即拒绝 DOMAIN 作根；行为观察：flow 的 root 面仅组织步骤，不定义 DOMAIN rule（面类型/规则可观察）。
- 层号与环：
  - 跨单元图先查环（含自引用，跨单元 A→B→A 等）→ E_OUT_OF_SCOPE/unit.cycle；环报告 failed_unit_id/cycle_count>0；环检测先于层号/深度判定（环+深链时优先 cycle）。
  - leaf layer=0；layer(u)=1+max(layer(target)) over 所有直接边（ORCHESTRATES+REFERENCES）。
  - layer > LVMPS_UNIT_MAX_LAYER(64) → E_DEPTH_EXCEEDED/DEPTH_EXCEEDED/unit.depth（链长 66 触发；65 层 ≤64 允许？layer 65 >64 触发；构造 66 个单元使最深 layer=65 触发；或 65 单元最深 64 合法——按公式精确断言）。
  - 环/深度先于层号：同时存在环和深链时报 cycle（按头“环与深度先于层号判定”；环优先）。
- 可达集：ORCHESTRATES+REFERENCES 传递闭包（不含自身），按 (unit_id, unit_version) 排序；reachable_hash = FNV1a64(concat str(unit_id) || u64(unit_version) || u64(content_hash))；空集 = 0xcbf29ce484222325；expected_reachable_hash 非零且不等 → E_TYPE_MISMATCH/unit.reachable；相等则通过。
- content_hash 独立复算：
  canonical_declaration = "LVMPS-UN"(8) || u32 contract_version || u64 realm || str unit_id || u64 unit_version || u32 face_count || [faces sorted by face_id: u32 face_id, u32 flags, u32 visibility, u32 kind, u64 rule_id, str name, str signature] || u32 entry_count || [entries sorted by (role, face_id): u32 face_id, u32 role, u32 flags] || u32 edge_count || [edges sorted by (kind, target_unit_id, target_unit_version, target_face_id, order): u32 kind, u32 flags, u32 target_face_id, u32 order, str target_unit_id, u64 target_unit_version, u64 target_content_hash] || u64 expected_reachable_hash。
  注册返回的 content_hash 必须等于探针独立复算值；同内容乱序 faces/entries/edges 同 hash。
- A.4 工作示例（必须验证）：
  - H/Check/W/L/P：原子，无 ROOT/ORCHESTRATES，各 1 个 ATOMIC 入口（DOMAIN face），layer 0，atomic=1。
  - F：ROOT 入口（ORCHESTRATION face，rule 0）；ORCHESTRATES H/Check/W（order 1/2/3）；REFERENCES L（order 0）；无 ATOMIC；atomic=0；layer 1；reachable={H,Check,W,L}（不含自身；P 不可达）。
  - 新版本 H2：H 的 face 集合/入口保持原子，新增 REFERENCES P（order 0）；content_hash 变化；H2：仍然 atomic=1、root_face_id=0、layer=1（H2→P layer0）；F2（可用原 F；因 F 引用 H 的旧版本，需新 F 版本引用 H2 以观察 layer 2）：F2：ORCHESTRATES H2/Check/W + REFERENCES L；atomic=0、layer=2；步骤工作序 order 不变（1/2/3）；可达集={H2,Check,W,L,P}。
  - 移除 H→P（H3 无 P 边，新版本）：H3 atomic=1 layer=0；F3 引用 H3：layer 1；旧版本 H2/F2 保留且分析结果不变（不可变）。
  - “层号变原子角色不变”：比较 H（layer0 atomic）vs H2（layer1 atomic）：atomic/root_face_id/入口角色/面类型/ORCHESTRATES 计数保持不变；只有 layer/reachable 变化。
  - “层号不作优先级”：结构：lv_unit_analysis_row/record 无 priority/version 字段；order 仅工作序；版本/ realm 独立；行为观察：F2 的 ORCHESTRATES 步骤序仍按 order=1(H2),2(Check),3(W)，不因 H2 层号从 0→1 而改变；构建两个等价流程（直接 H 与 H2 参数化）观察可达/层号不同但步骤序/角色/结构等价；analyze 结果 max_layer 变化不改变 atomic 计数（除目标单元外）与 root_face_id。探针行为观察以公开记录/顺序字段为准（不执行单元实现，结构+公开记录行为）。
- 分析限制：analyze_units 报告 flags 始终含 INTERNAL_RECURSION_UNCHECKED | LAYER_STRUCTURAL_ONLY | FACE_BEHAVIOR_NOT_PROVEN（即 MASK 内全部置位）；FACE_FLAG_INTERNAL_RECURSION 仅信息性，不改变 atomic/layer；不得宣称内部递归终止已验。
- analyze_units：filter_count=0 分析 realm 全部；否则选中+可达图，rows 排序 (unit_id, unit_version)；rows_cap 不足 E_ARENA_FULL 且 *out_row_count=所需总数；报告 result/reason/failed_unit_id/failed_unit_version/failed_content_hash/failed_face_id/failed_edge_index/cycle_count/max_layer/max_reachable 与结果一致；成功时 failed 字段空/0、cycle_count=0。get_unit 检查单单元可达子图并填 layer/reachable；list_units 不填 layer（layer_valid=0）；register_unit 返回 local 字段（atomic/root_face_id/counts）但 layer_valid=0。
- 参数/结构错误：坏 struct_size/flags/reserved/空 id/空 name/signature/超限 → E_INTERNAL/unit.args 或 E_TYPE_MISMATCH/unit.face/entry/edge；重复 face id/name；DOMAIN rule_id=0 或重复；ORCH face rule 非 0；order 0（ORCHESTRATES）/非 0（REFERENCES）；重复 order；重复边；capacity → E_POOL_FULL/unit.capacity。

## 2 对应探针用例（M3-P08）

U1 A.4 基础五单元+F：独立复算 content_hash；layer/atomic/root/reachable 断言；U2 H→P 新版本：H2 layer1 atomic 不变、F2 layer2 non-atomic、工作序不变、可达集含 P；U3 移除 H→P（新版本 H3/F3）：恢复 layer0/layer1，旧版本仍可查且结果不变；U4 独立复算 content_hash/reachable_hash 与返回一致；乱序 faces/entries/edges 同 hash；U5 根规则负例：root_missing/root_duplicate/root_empty/root_domain/atomic_entry/entry/orchestration-not-root；U6 规则负例：DOMAIN rule0/重复 rule/root 编排重复 rule；U7 面负例：PRIVATE 引用/CONTROL 引用/缺面/缺目标/跨 realm/content pin 不符/未知目标；U8 环：自引用/2 环/3 环 → unit.cycle，环优先于深度；U9 深度：65 层链触发 unit.depth；64 层合法；U10 可达集：expected_reachable_hash 正确通过/错误拒绝；U11 不可变/幂等/冲突；U12 层号不作优先级与“层号变原子不变”行为观察（步骤序/角色/无 priority 字段/atomic 计数）；U13 analyze/list/get 约定+limitations flags 全置位+短缓冲 E_ARENA_FULL；U14 参数/容量/错误映射；U15 stats 计数。
