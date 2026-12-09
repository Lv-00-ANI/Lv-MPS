/* errors.c —— 错误码名称表（规格 §14.7 闭集）与三态名称（§13.0）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 纪律：
 *   - 名称取规格 §14.7 / audit/domain-registry.md §2.3 的论域名，不另立拼写（规格 §15.9）。
 *   - 用 switch 显式穷举全部枚举值：头文件新增枚举值而此表未同步时，-Wswitch-enum 直接报错。
 *   - 未知码/未知三态返回稳定哨兵字符串，绝不返回 NULL、绝不崩溃。
 *   - 无分配、无系统调用（规格 §1.2）；返回的均是静态字符串。
 *
 * 已删除的两个码（值保留为空洞，不重排历史码值；依据 audit/spec-gaps.md G79）：
 *   22 E_CONSTRAINT_CHANGED -- 约束集变更事件无载体，从未发射；
 *   50 E_DEPTH_EXCEEDED     -- 递归深度检查属 CIC 前端，Owner 已移出范围，
 *                             解析器的深度上限返回 TRI_PROBLEM 而非 lv_err。
 * 这两个值因此走 default 分支返回 E_UNKNOWN_CODE（不是名称表漏项）。
 */
#include "lv_mps.h"

/* 规格 §14.7 的名称表。零点在规格里叫 E_OK；头文件里的枚举符号拼作 LV_OK，
 * 名称字符串以规格为准（映射见 audit/report-A3.md「降级说明」）。 */
const char *lv_err_name(lv_err e)
{
    switch (e) {
    /* 成功 */
    case LV_OK:              return "E_OK";

    /* 句柄 / 对象 */
    case E_STALE_HANDLE:     return "E_STALE_HANDLE";
    case E_TYPE_MISMATCH:    return "E_TYPE_MISMATCH";
    case E_OWNER_MISMATCH:   return "E_OWNER_MISMATCH";

    /* 约束 */
    case E_OUT_OF_SCOPE:     return "E_OUT_OF_SCOPE";
    case E_UNJUDGED:         return "E_UNJUDGED";
    case E_LEASE_EXPIRED:    return "E_LEASE_EXPIRED";

    /* 生命周期 */
    case E_NOT_READY:        return "E_NOT_READY";
    case E_DRAINING:         return "E_DRAINING";
    case E_DESTROYED:        return "E_DESTROYED";

    /* 资源池 */
    case E_POOL_GONE:        return "E_POOL_GONE";
    case E_POOL_EPOCH:       return "E_POOL_EPOCH";
    case E_POOL_FULL:        return "E_POOL_FULL";
    case E_NOT_POOLABLE:     return "E_NOT_POOLABLE";

    /* 判定 */
    case E_ARENA_FULL:       return "E_ARENA_FULL";
    case E_INTERNAL:         return "E_INTERNAL";
    }

    /* 不在 §14.7 闭集内（只能由非法造型到达）：哨兵字符串，不是 NULL。 */
    return "E_UNKNOWN_CODE";
}

/* 三态名称取 audit/domain-registry.md §2.3 的论域值：LEGAL / PROBLEM / UNDECIDABLE。 */
const char *lv_tri_name(lv_tri t)
{
    switch (t) {
    case TRI_LEGAL:       return "LEGAL";
    case TRI_PROBLEM:     return "PROBLEM";
    case TRI_UNDECIDABLE: return "UNDECIDABLE";
    }

    /* 不在三值闭集内（只能由非法造型到达）：哨兵字符串，且不得冒名为三态之一。 */
    return "INVALID_TRI";
}
