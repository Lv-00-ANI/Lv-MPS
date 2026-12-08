/* lv-MPS 约束集层 -- Cp 交 Ct、逐键合并与来源追踪、子集判定、租约
 *
 * 纪律：类型只在此声明一次（S15.9 定义权）。论域版本 DOMAIN-1。
 *
 * 关键语义（规格 S5.2 / S6.7）：
 *   逐键整格替换，不深合并（深合并会让『删掉一个键』无法表达）
 *   M1 后者赢 / M2 互换喂入次序结果不变 / M3 再合并一次结果不变
 *   子集判定：Ct 属于 Cp  <=>  每个键都在 Cp 中且值按位与等于自身
 *   键不在 Cp 中 => 未覆盖 => E_UNJUDGED（不是 E_OUT_OF_SCOPE）
 */
#ifndef LV_MPS_CONSTRAINT_H
#define LV_MPS_CONSTRAINT_H

#include "lv_mps.h"

/* 约束集是不可变的：任何修改都产生新对象（保证合并可复算、来源可溯） */
typedef struct lv_cs lv_cs;

lv_cs *lv_cs_create(lv_arena *a, uint32_t capacity);

/* 设置一个键。同一对象内重复设置同一键返回 E_TYPE_MISMATCH。
 * layer 是本键的提供段名，用于来源追踪。 */
lv_err lv_cs_set(lv_cs *cs, const char *key, uint64_t mask, const char *layer);

/* 合并：逐键整格替换，后者赢。layers[i] 中 i 越大优先级越高。
 * 输出新对象，输入不被修改。 */
lv_err lv_cs_merge(lv_arena *a, const lv_cs *const *layers, uint32_t n_layers, lv_cs **out);

/* 子集判定 A 属于 B（规格 S6.3 字面）：
 *   TRI_LEGAL        A 的每个键都在 B 中，且 A[k] & ~B[k] == 0
 *   TRI_PROBLEM      某键在 B 中存在但值不满足（明确违反）
 *   TRI_UNDECIDABLE  **某键在 B 中不存在**（未覆盖 -> 待定，不是拒绝）
 *   TRI_UNDECIDABLE  A 与 B 皆空（空集不做判定）
 *
 * 注意区分两个函数，它们对『缺键』的处置不同：
 *   lv_cs_subset 是注册期的授权包含检查 -> 缺键 = 待定（还不知道是不是违规）
 *   lv_cs_judge  是运行时的单次判定     -> 缺键 = E_UNJUDGED（拒绝执行，但码名仍叫未判定）
 */
lv_tri lv_cs_subset(const lv_cs *a, const lv_cs *b);

/* 来源追踪：返回该键的最终提供段名；键不存在返回 NULL */
const char *lv_cs_provenance(const lv_cs *cs, const char *key);

uint32_t lv_cs_count(const lv_cs *cs);
const char *lv_cs_key_at(const lv_cs *cs, uint32_t i);
uint64_t lv_cs_mask(const lv_cs *cs, const char *key, bool *exists);

/* 判定一个操作是否在授权范围内：
 *   键不存在                     -> E_UNJUDGED（没有规则覆盖）
 *   键存在且 (mask & req) == req  -> LV_OK
 *   否则                         -> E_OUT_OF_SCOPE
 */
lv_err lv_cs_judge(const lv_cs *cs, const char *key, uint64_t req);

/* ---------- 租约（规格 S6.7，时间边界不变量） ---------- */
typedef enum {
    LEASE_RECLAIM  = 0,   /* 到期回到未授权 */
    LEASE_ESCALATE = 1,   /* 到期移交外部 */
    LEASE__COUNT   = 2
} lv_on_expiry;

typedef struct {
    uint64_t     expires_ns;   /* 绝对单调时钟时刻（不是相对时长） */
    lv_on_expiry on_expiry;
    bool         issued;
} lv_lease;

/* 签发：expires_ns 必须 > now_ns，否则 E_LEASE_EXPIRED（不允许签发已过期的租约） */
lv_err lv_lease_issue(lv_lease *l, uint64_t now_ns, uint64_t expires_ns, lv_on_expiry oe);

/* 活跃判定：now < expires -> TRI_LEGAL；now >= expires -> TRI_PROBLEM（到期即不变量失效）；
 * 未签发 -> TRI_UNDECIDABLE（没有租约可判） */
lv_tri lv_lease_active(const lv_lease *l, uint64_t now_ns);

/* 续约：推进 expires，不重新协商约束集内容。只能前进不能后退。 */
lv_err lv_lease_renew(lv_lease *l, uint64_t now_ns, uint64_t new_expires_ns);

const char *lv_on_expiry_name(lv_on_expiry e);

#endif /* LV_MPS_CONSTRAINT_H */