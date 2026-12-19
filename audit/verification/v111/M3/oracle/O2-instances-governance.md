# O2 协议实例 / 协议系统 / 域表 / 元协议治理（M3-P02）

依据：D13 §5.1.5–5.3.3；protocol.h、kernel/protocol.h 头注释与错误表；T5 MPS-25/26/27；M3 contract review 裁定。oracle 独立于实现。

## 1 域表与治理（register_domain / get_domain / get_system_info）

- 首次域注册必须带 LV_PROTOCOL_DOMAIN_INITIAL_ROOT（可信初始域根），设置 controller/control_gen（非零，如 1）与 system_cell；重复注册同 realm → 拒绝（E_TYPE_MISMATCH/OUT_OF_SCOPE；期望非 OK，detail 记实际并对照头）；后续 controller 变更只能走 install_meta。
- 非 INITIAL_ROOT 的首次注册（域不存在）→ 拒绝（E_NOT_READY protocol.phase 或 E_OUT_OF_SCOPE protocol.scope）。
- get_domain 只按 realm；未知 realm → E_OUT_OF_SCOPE + MISSING_COVERAGE + protocol.unknown；API 无裸名称查询（静态面检查：无按 name 查找的符号）。
- 跨域隔离：realm A 的实例/域/控制代在 realm B 不可见；定义/组/实现声明为内容寻址全局注册表，可被多 realm 引用（同一 content_hash 在两域创建实例互不影响）。
- 域控制匹配：对 A 域执行 mutating op 时 gov.realm=A 且 control_gen/controller 必须等于 A 域当前值；用 B 域 controller/control_gen 或过期代 → E_OUT_OF_SCOPE + OUT_OF_SCOPE + protocol.control_stale；无副作用（counts/状态不变）。

## 2 协议实例状态机

CONSTRUCTED → PUBLISHED → WITHDRAWN → RETIRED；RETIRED 吸收。

| 操作 | 前置 | 成功结果 | 违反期望 |
|---|---|---|---|
| create_instance | 定义已注册；cell 存在且非 DESTROYED/FAILED 且 role 含 PROTOCOL_INSTANCE（以头为准）；realm 匹配 | 分配 instance_id；state=CONSTRUCTED；无服务权（不可解析） | 缺定义 → E_NOT_READY/NOT_READY/protocol.phase；未知 cell → E_STALE_HANDLE/protocol.candidate；缺 role/跨域 → E_OUT_OF_SCOPE/protocol.scope 或 protocol.phase（记录实际并对照头） |
| publish_instance | CONSTRUCTED | state=PUBLISHED；published_at 非零；本域可解析 | 非 CONSTRUCTED → E_NOT_READY/protocol.state 或 protocol.phase |
| withdraw_instance | PUBLISHED；attestation 非空且 flags 至少一项有效 | state=WITHDRAWN；停止新解析；历史保留 | 缺 attestation/无效 flags → E_NOT_READY/NOT_READY/protocol.relation；非 PUBLISHED → E_NOT_READY/protocol.state；重复 withdraw 幂等或拒绝（接受 LV_OK+WITHDRAWN 或 E_NOT_READY protocol.state，记录实际） |
| retire_instance | WITHDRAWN；attestation 有效 | state=RETIRED；retired_at 非零；吸收 | 未 withdraw 即 retire → E_NOT_READY/protocol.phase 或 protocol.state；缺 attestation → protocol.relation |

- 构造时组成核验：member 必须同 realm、实例存在、定义存在；暴露方法名若在成员间同名不同签名冲突 → 拒绝（protocol.conflict 或 protocol.definition）；不得按加载顺序覆盖。member_count=0 为非复合实例。
- 实例记录不可变身份：instance_id/realm/cell/protocol_id/version/content_hash/interface_hash 稳定；generation 来自 cell；handover_class 等于定义值，否则拒绝。
- 未发布不可解析：create 后 CONSTRUCTED 无服务权（state/记录观察；协议系统不得广告 PUBLISHED 计数）；publish 后 published_instances 计数增加。
- 列表：list_instances(realm) 只返回该 realm；*out_count 总数；短缓冲 E_ARENA_FULL；不泄跨域。
- 操作失败不改变状态/计数（零副作用）。

## 3 元协议治理 install_meta / get_meta_install（block F）

- INITIAL_ROOT：仅当 realm 尚无控制器时允许；旧 controller 为 0/未设；成功后 control_gen=spec 给定值（或 1，记录实际）且 controller=candidate_cell；写审计记录。对已有控制器的域再 INITIAL_ROOT → 拒绝（E_NOT_READY protocol.phase 或 E_OUT_OF_SCOPE protocol.control_stale）。无初始根的域直接 REPLACE → 拒绝。
- REPLACE 必须同时满足：
  1. gov 匹配当前 controller 与 control_gen（否则 protocol.control_stale）；
  2. old_control_gen == 当前 control_gen（否则 protocol.control_stale 或 protocol.phase）；
  3. rules_control_gen == 当前 control_gen（旧/当前规则，不是候选新规则；否则 protocol.control_stale/protocol.validate）；
  4. gov.actor != candidate_cell（候选不得自证/自批；否则 E_OUT_OF_SCOPE + OUT_OF_SCOPE + protocol.self_publish）；
  5. checks_failed == 0（否则 E_OUT_OF_SCOPE + OUT_OF_SCOPE + protocol.validate）；
  6. 至少记录 checks_passed 位（A0–A3 的 LV_BOOT_CHECK_* 位；M3 只记录，不宣称运行）。
- 成功：control_gen 单调递增（new > old）；controller 切换为 candidate_cell；审计记录 install_id、old/new control_gen、old/new controller、rules_control_gen、kernel_auth_ref、checks_passed/failed、op/actor/evidence、installed_at；get_meta_install 可查；meta_install_count 递增。
- 切换后：旧 controller 凭旧 control_gen 执行 mutating op → 拒绝 protocol.control_stale，无副作用；新 controller + 新 control_gen 成功；候选自身（作为 actor）不能完成自己的 REPLACE。
- 重复 install：每次成功提交 control_gen 递增（记录实际）；失败不推进 control_gen、不切换 controller、不写成功审计。
- 元声明无隐式权限：用 candidate cell 作为 actor 的 REPLACE 必须被拒；元操作只能作用协议对象；不定义业务资源权限。
- selfcheck 检查 governance/definitions/instances/groups/impls/domains 一致性；失败项置 failed 位并给 detail；不修改状态。合法系统 selfcheck 全通过且计数与查询一致。

## 4 stats 与观察

- stats 计数非空且与操作相符：definitions/instances/published/withdrawn/retired/groups/implementations/domains/meta_installs；stale_control_rejects、self_publish_rejects、rejected_operations、capacity_rejects 在对应负例后递增（递增量 >=1）；不得用全零统计蒙混。
- get_system_info(realm)：control_gen/controller/system_cell 与域记录一致；未知 realm → E_OUT_OF_SCOPE protocol.unknown。

## 5 对应探针用例（M3-P02）

G1 域注册 INITIAL_ROOT/重复/无根拒绝/get_domain 按 realm；G2 跨域隔离（A/B 各建实例、A 变更不影响 B、B 不可见 A）；G3 实例四态与非法转换、未发布计数、attestation 缺失拒绝；G4 复合成员核验/冲突；G5 实现声明与模块组不持有生命周期；G6 install_meta INITIAL_ROOT→REPLACE 成功/旧命令拒绝/新命令接受/自证拒绝/rules_control_gen 旧值拒绝/checks_failed 拒绝/审计记录/control_gen 递增；G7 旧控制代全部 mutating 路径拒绝且零副作用；G8 selfcheck/stats 一致性与非零计数。
