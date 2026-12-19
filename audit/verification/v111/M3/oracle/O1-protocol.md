# O1 协议定义 / 内容身份 / 兼容性 / 实现声明 / 模块组谓词（M3-P01）

依据：D13 v1.11 §5.1–5.1.5、§5.2–5.3、附录 A.4；include/lvmps/protocol.h 头注释（canonical hash 规则与 worked example 为契约钉住）；kernel/protocol.h 错误表；v111-m3-contract-review.md 裁定 1/8/9。oracle 不取自实现或实现测试预期。

## 1 规范哈希（探针侧独立复算）

str = u32 LE len || bytes；整数 LE；FNV-1a 64 = lvmps_fnv1a64（offset basis 0xcbf29ce484222325，prime 0x100000001b3）。

- name_hash(name) = FNV1a64(name bytes)；能力声明必须满足 cap.name_hash == name_hash(cap.name)，否则注册拒绝（malformed definition）。
- interface_hash = FNV1a64(concat over methods sorted ascending by signature bytes, ties by name bytes, of [u32 len(signature) || signature])。只有 required methods 的完整签名字符串（含方法名）进入；flags/effect_kind/capability/semantics 不进入。
- content_hash = FNV1a64(canonical_definition)：
  "LVMPS-PD"(8) || u32 def_format || u32 encoding_version || u32 contract_version || str protocol_id || u64 protocol_version || u32 major || u32 minor || u32 handover_class || u32 0 || u32 method_count || [per method sorted by (name, signature): str name || str signature || u32 flags || u32 effect_kind] || u32 capability_count || [per capability sorted by name: str name || u64 name_hash || u32 flags] || 7 semantic strings in order applicable_scope, io, pre_post, timing, effects, ownership, observation || u64 interface_hash。
- group content_hash = FNV1a64(canonical_group)： "LVMPS-MG"(8) || u32 group_format || u32 contract_version || str group_id || u64 group_version || u32 match_mode || u32 flags || u32 protocol_count || [per req sorted by (protocol_id, content_hash, protocol_version): str protocol_id || u64 protocol_version || u64 content_hash || u32 flags || u32 required_capability_count || required caps sorted ascending (each str)] || u32 required_type_count || [type pins sorted by (type_id, type_version): u64 type_id, u64 type_version, u64 content_hash, u64 0] || u32 conflict_count || [protocol ids sorted ascending (each str)]。

契约向量（探针必须复算并与服务返回一致）：
- name_hash("notify") = 0xa8c0303dbbba6c3c
- worked example demo.echo/v1：interface_hash = 0xf8981fd328e72666，content_hash = 0xcb94d434eaa05c25。
- 独立自造向量（探针侧用自己实现的 canonical 编码器计算，不取实现值）：两方法多能力定义、不同排序输入（乱序 methods/capabilities）→ 相同 hash；方法名/签名/flag/effect/语义/能力任一字节变化 → 不同 content_hash；能力 flags/name_hash 变化 → 不同 content_hash。

## 2 定义注册规则

| 场景 | 期望 |
|---|---|
| 合法定义首次注册 | LV_OK；记录含计算出的 content_hash/interface_hash；protocol_id/version 可查；get_definition/get_definition_by_hash 一致 |
| 同 (id,version) 同规范内容重复注册 | LV_OK 幂等；count 不增；hash 相同（方法/能力到达顺序不同视为同内容） |
| 同 (id,version) 内容不同 | 拒绝：E_TYPE_MISMATCH + reason VERSION_MISMATCH + detail protocol.duplicate；旧定义保留不变，count 不增 |
| 同内容不同 protocol_version | 新定义（新键），旧定义保留（旧版本不删） |
| 缺 method（method_count=0）/方法超限/重名/重签名 | E_TYPE_MISMATCH + reason TYPE_MISMATCH + detail protocol.definition |
| 七项语义任一 NULL/空/超长 | E_TYPE_MISMATCH + TYPE_MISMATCH + protocol.definition |
| capability name_hash 不符 / 能力重名 / capability_count 超限 | E_TYPE_MISMATCH + TYPE_MISMATCH + protocol.definition |
| handover_class 越界（>3） | 拒绝（E_TYPE_MISMATCH + protocol.definition）；UNKNOWN(0) 是合法枚举但不可普通交接；若实现拒绝注册 UNKNOWN，oracle 记为可接受两择并记录 |
| definition_format/encoding_version 不支持 | E_TYPE_MISMATCH + VERSION_MISMATCH + protocol.version |
| 参数/struct_size/flags/reserved/空 id/零 version | E_INTERNAL + detail protocol.args |
| 容量耗尽 | E_POOL_FULL + CAPACITY + protocol.capacity |

## 3 兼容性 compare_definitions（LV_OK + verdict，非 LV_OK 仅参数/未知）

truth table（consumer=消费方/旧者，provider=提供方/候选），purpose=REQUIREMENT 或 HANDOVER：

| 输入差异 | REQUIREMENT | HANDOVER |
|---|---|---|
| 内容完全相同 | LEGAL / SAME，reclassify=0 | LEGAL / SAME |
| 仅新增可选能力（interface 相同、七项语义相同） | LEGAL / CAPABILITY_ADDED | LEGAL / CAPABILITY_ADDED |
| provider 多出 required method（消费方方法全含） | LEGAL / PROVIDER_SUPERSET，reclassify_required=1 | PROBLEM / INCOMPATIBLE_SURFACE（须重新分类） |
| provider 缺/改消费方方法 | PROBLEM / INCOMPATIBLE_SURFACE | PROBLEM / INCOMPATIBLE_SURFACE |
| provider 缺消费方能力 | PROBLEM / INCOMPATIBLE_CAPABILITY | PROBLEM / INCOMPATIBLE_CAPABILITY |
| 七项语义任一文本不同 | UNDECIDABLE / SEMANTICS_CHANGED（不虚构等价） | UNDECIDABLE / SEMANTICS_CHANGED |
| handover class：任一方 UNKNOWN | UNDECIDABLE / UNDECIDABLE | UNDECIDABLE / UNDECIDABLE |
| SERIALIZABLE→REINIT_ONLY（降级） | PROBLEM / INCOMPATIBLE_HANDOVER | PROBLEM / INCOMPATIBLE_HANDOVER |
| REINIT_ONLY→STATELESS/SERIALIZABLE（增强） | LEGAL（不弱化） | LEGAL |
| 参数未知 hash | 非 LV_OK：E_OUT_OF_SCOPE + protocol.unknown | 同 |

注意：版本号大小、名称相同、自报兼容均不构成 LEGAL 证据；verdict 为权威，status=LV_OK 时不可把 PROBLEM/UNDECIDABLE 当通过。

## 4 实现声明（register_implementation / revoke / get）

- 协议先于实现：impl 引用的 content_hash 未注册 → E_NOT_READY + NOT_READY + protocol.phase；不得创建定义/类型；无实现记录残留。
- 合法声明：cell 存在（未知 cell → E_STALE_HANDLE protocol.candidate）；load_id/plugin 身份记录；implements 的各项与定义匹配；同声明重复幂等（count 不增）；不同声明冲突 → E_TYPE_MISMATCH + TYPE_MISMATCH + protocol.conflict。
- interface_hash 声明为 0 时由系统从定义派生；非 0 且 != 定义 interface_hash → 拒绝（protocol.definition 或 protocol.conflict，oracle 允许两者之一并注明）。
- capability 声明未在定义中声明 → 拒绝（malformed/conflict）；handover_class 与定义不一致 → 拒绝。
- 声明不创建定义、不选提供者、不授予权限（仅记录）；revoke 移除候选索引（未知 → E_OUT_OF_SCOPE protocol.unknown 或 E_STALE_HANDLE，按实现登记）；不删除 cell/实例。
- 所有 mutating op 的 governance：control_gen/controller 不匹配 → E_OUT_OF_SCOPE + OUT_OF_SCOPE + protocol.control_stale；零 op/actor/auth_version 等 → E_INTERNAL + protocol.args。

## 5 模块组（register_group / evaluate_member / classify / remove_group）

- 组定义不可变：同 (group_id,group_version) 同规范内容幂等；异内容 → E_TYPE_MISMATCH + VERSION_MISMATCH + protocol.duplicate（或 protocol.group；oracle 以实际头表为准并注明）。
- 成员评估状态：MEMBER / NOT_MEMBER / UNDECIDABLE / CONFLICT；确定违反优先于未知。
- 候选输入：候选 Cell 的实现声明（implements/content_hash/capabilities）+ 类型 pin（精确 lv_type_pin）+ 必需证据。
  - ALL：所有 protocol req 满足且 required_type 满足且无 conflict_protocol_ids → MEMBER。
  - ANY：任一 protocol req 满足且 required_type 满足且无冲突 → MEMBER。
  - 缺定义/缺声明/材料不足 → UNDECIDABLE（不得列已证候选）。
  - 声明实现与 group conflict_protocol_ids 相交，或声明能力未在定义中声明，或自相矛盾 → CONFLICT（确定违反优先于 UNDECIDABLE）。
  - 缺少必需类型 pin 或 pin 不精确相等 → NOT_MEMBER（确定违反）或 UNDECIDABLE（若 pin 材料不可得）。
  - 能力缺失（定义存在但实现未声明必需能力）→ NOT_MEMBER。
- 成员资格不是所有权：remove_group 只移除分类/候选索引，不销毁实例、不改变 PUBLISHED 实例、不删定义/实现声明；有活跃绑定且 attestation 不足 → E_NOT_READY + protocol.relation；成功移除后 get_group → unknown。
- 组定义退出不影响其他组与实例（同一实例可同时为两组 MEMBER；只移除一组后另一组仍 MEMBER、实例仍 PUBLISHED）。
- classify 列表约定：*out_count 给总数；cap 不足填 cap 项并返回 E_ARENA_FULL。
- 错误：未知组/候选 → E_OUT_OF_SCOPE protocol.unknown / E_STALE_HANDLE protocol.candidate；空 id、坏 count、重复 req、重名能力、无效 match_mode → E_TYPE_MISMATCH + protocol.group/protocol.definition；超限 → E_POOL_FULL protocol.capacity。

## 6 对应探针用例（M3-P01）

D1 worked example 独立复算与注册返回一致；D2 乱序 methods/capabilities 同 hash 幂等；D3 内容变化 hash 变化/新版本保留；D4 同键异内容冲突且旧记录不变；D5 缺方法/空语义/坏 name_hash/坏格式拒绝；D6 compare 全 truth table；D7 协议先于实现拒绝且无残留；D8 实现声明幂等/冲突/interface 字段/能力未声明；D9 组 MEMBER/NOT_MEMBER/UNDECIDABLE/CONFLICT/ALL/ANY/类型 pin/冲突协议；D10 remove_group 不销毁实例、attestation 缺失拒绝、双组独立；D11 参数/容量/未知对象错误映射；D12 stats/selfcheck 计数非空且一致。
