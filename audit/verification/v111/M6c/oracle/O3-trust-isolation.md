# O3 信任/隔离两轴 oracle

依据：D13 §11.2–11.3、§6.7、§18；P-013 D4；T5 MPS-29/49/51；冻结 `trust.h`（含 L88–L127 错误映射、L491–L554 决策字段）。

## 1 两轴独立

- `mode_axis` ∈ {RESTRICTED, UNRESTRICTED} 是约束模式轴；`trust_class`（TRUSTED_HOST/UNTRUSTED）与 `isolation_form`（SAME_PROCESS/MANAGED_PROCESS/INDEPENDENT_PROCESS/ISOLATED_PROCESS）是信任/隔离轴。mode_axis 不得用于推导 trust_class 或 isolation_form。
- 决策字段 `trust_inferred_from_mode/signature/language/origin` 恒 0；`lower_layer_signature_verified` 恒 0。
- "UNRESTRICTED 顶替隔离"：UNTRUSTED 且同进程/托管进程且 mode_axis=UNRESTRICTED → 必须 REFUSE，refusal_mask 同时含 ISOLATION_REQUIRED（或 REFUSE_ISOLATION_FORM）与 MODE_TRUST_CONFLATION；不得因非受限而 ADMIT。（头 L583–584）
- TRUSTED_HOST + RESTRICTED 同进程：允许（该轴 allowed）；TRUSTED_HOST + UNRESTRICTED 不因此要求隔离，也不产生 inferred 标记；trust 不因此升级或降级。
- 语言不改变信任：C/Python/OTHER 同样需部署声明；Python/OTHER 需 bridge_ref（validate 缺→deploy.bridge）。

## 2 需求推导与准入

- requirements：TRUSTED_HOST → min_isolation_form = SAME_PROCESS，require_actual_enforcement=0；UNTRUSTED → min = INDEPENDENT_PROCESS，require_actual_enforcement=1，required_resource_entries≥1，required_os_flags 至少含 NO_NEW_PRIVS/DROP_CAPS（按实现头/记录推导；oracle 以"实际强制且满足时 ADMIT，缺失时 REFUSE 且给出 OS/资源拒绝位"为准）。
- check 返回 LV_OK 即"已产生 ADMIT/REFUSE 决策"；调用方必须按 decision 拒绝装载。非法参数→LV_E_INTERNAL（deploy.args）。
- 负例（必须 REFUSE 且非 LV_OK 状态/明确拒绝位，状态映射按头）：
  - UNTRUSTED + SAME_PROCESS：detail `deploy.isolation_required`（连同非受限轴时附 MODE_TRUST_CONFLATION）；
  - UNTRUSTED + MANAGED_PROCESS：同样拒绝（托管进程不足）；
  - UNTRUSTED + INDEPENDENT_PROCESS，actual.form=SAME_PROCESS/MANAGED：拒绝（隔离形式不足）；
  - actual.observed_only=1 或 LV_ISOLATION_APPLIED 缺 VERIFIED：拒绝（`deploy.observation_not_enforcement` / `deploy.resource_not_enforced`）；
  - actual.applied_resource_entries=0：拒绝 `deploy.resource_not_enforced`；
  - actual applied_os_flags 缺必需位：拒绝 `deploy.os_permissions`；
  - anchor 不匹配（deployment.trust_anchor_ref≠anchor.anchor_id 或 fingerprint 不一致）：`deploy.trust_anchor_mismatch`；
  - anchor 过期（expires_at 非 0 且早于当前 wall time）：`deploy.anchor_expired`；
  - 声明不可满足（要求 OS 机制但不可用/相冲突）：`deploy.unsatisfiable`。
- 正例（必须 ADMIT，decision=ADMIT、refusal_mask=0、status=LV_OK、reason NONE）：
  - TRUSTED_HOST + SAME_PROCESS（无论 mode_axis 取值）；
  - UNTRUSTED + INDEPENDENT_PROCESS（或 ISOLATED）且 actual：同 form/flags 含 VERIFIED、applied_os_flags 覆盖要求、applied_resource_entries≥1、observed_only=0、no_new_privs_enforced=1、seccomp_enforced 当声明 SECCOMP 时=1、applied_namespace_mask 覆盖声明；
  - 同上但 actual 未覆盖声明（observed_only=0，资源条数不足）：必须 REFUSE，不得 ADMIT。
- 签名策略：
  - policy NONE（dev，LV_DEPLOY_FLAG_DEV_UNSIGNED）：不要求验签证据；admit 后 lower_layer_signature_verified 仍 0；dev 不得带 RELEASE_SIGNED（validate 拒）。
  - policy DEPLOYMENT_VERIFY/OPERATOR_VERIFY/USER_POLICY：verification_responsibility 必须显式非空；声明 CLAIMED 但 verification_evidence 为空（或不足）→ REFUSE `deploy.signature_not_verified`；带证据只表示 policy owner 声称已验，决策字段仍恒 0（"签名引用存在≠已验"）。
  - RELEASE_SIGNED 声明必须有 signature_ref 与 image_manifest_root（validate 缺→deploy.signature_ref / deploy.image）；仅有 signature_ref 无 verification responsibility → 拒。
- validate/requirements 不产生准入决策、不解析密钥、不验签；结构不完整→LV_E_TYPE_MISMATCH/MISSING_COVERAGE + deploy.<field>。

## 3 实际隔离

- lv_isolation_applied 是主机上报的实际强制状态，不是声明副本；flags 无 VERIFIED 或 observed_only=1 的"已观测"一律不等于已强制。
- seccomp 声明 → seccomp_enforced=1 且 profile 一致才可 ADMIT；namespace 声明 → applied_namespace_mask 覆盖；capability_mask 不得保留未声明能力（oracle 按"实际保留能力 ⊆ 声明允许"检查，若实现无此检查则记为残余风险而非硬失败——以头注释为准）。
- "观测不能替代阻断"：trust 决策不得把 evidence/observed 字段当作已强制。
