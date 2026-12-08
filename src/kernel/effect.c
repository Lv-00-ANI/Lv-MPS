/* effect.c —— B7-a：效果声明校验（R1-R3）、2x2 决策表、四栏撤销报告
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 本文件只实现 src/kernel/recovery.h 中「效果声明 + 决策表 + 四栏报告」部分。
 * 日志 / 恢复编排 / 待定清单（lv_journal* / lv_recover / lv_unresolved*）属 B7-b，不在本文件。
 *
 * 规格判据：
 *   §9.4 六元组：kind / queryable / idempotent / impact / boundary / reversible。
 *        reversible 只能由试跑证明，不能声明；证明对象是内核登记表里的处置条目，
 *        不是插件自述 —— 未登记即视为不可逆，注册拒绝（当前接口无登记表参数，见 G45）。
 *        边界规范 R1-R4（本层可执行化见 lv_effect_validate）。
 *   §9.5 决策表：queryable x idempotent 四格必须穷尽；右下角（不可查且非幂等）
 *        是待定清单的唯一来源。
 *   §9.8 撤销只撤整栈：报告分四栏，不设总数；
 *        判据「残留为空 等价于 skipped 与 refused 皆为零」。
 *
 * 三条实现决定（audit/report-B7a.md 逐条登记）：
 *   D-1 策略函数没有「无法判定」取值：lv_effect_policy(NULL) 返回闭集外哨兵 REC__COUNT，
 *       不冒充四策略之一。这是显式出口，调用方必须自行处理（不得用它索引策略表）。
 *       不返回 REC_PENDING：那会把「判不了」压成「已确定待定」，与 §13.0 同病。
 *   D-2 结构体没有 reversible 字段，可逆性只能由 boundary + 处置槽承载：
 *       界内 -> 必须给 undo 证据（R3）；界外 -> 必须给补偿（R2 正向义务）。
 *       代价：无需撤销的界内效果（如 EFF_MEMORY）无法登记为界内 —— 这是接口能力的
 *       真实边界（G44/G48 已由协调者登记），不在本层擅自加字段。
 *   D-3 两个处置槽（has_undo_proof / has_compensation）按 boundary 分区、不得混用：
 *       合并成一个布尔会让「界外项」失去补偿载体，只能永远记 skipped —— 那是假绿方向。
 *       R1/R2 仍共享同一个 undo 谓词（结构体没有「逆描述」字段），
 *       R2 的正向义务现在由 has_compensation 承载。
 *
 * 热路径约束：无分配、无系统调用、无全局状态（规格 §1.2）；全部函数为纯函数，
 * 不写写入参（lv_effect_validate 由单测逐字节比对证明）。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

/* ---------- 闭集判据（规格 §14.7 同精神：闭集外造型是参数错，不是越界） ---------- */

static bool lv_eff_kind_in_closed_set(lv_eff_kind k)
{
    switch (k) {
    case EFF_ATOMIC_REPLACE:
    case EFF_FILE_WRITE:
    case EFF_NET:
    case EFF_PLUGIN_CALL:
    case EFF_MEMORY:
        return true;
    case EFF__COUNT:
        break; /* 计数哨兵不是效果种类：落到闭集外 */
    }
    return false;
}

static bool lv_boundary_in_closed_set(lv_boundary b)
{
    switch (b) {
    case BOUNDARY_IN:
    case BOUNDARY_OUT:
        return true;
    case BOUNDARY__COUNT:
        break; /* 计数哨兵不是边界：落到闭集外 */
    }
    return false;
}

/* ---------- 2x2 决策表（规格 §9.5） ----------
 *
 *   queryable   idempotent   策略
 *   是          是           REC_ANY        任意处理
 *   是          否           REC_QUERY_FIX  查状态后前滚 / 回滚
 *   否          是           REC_REPLAY     重放
 *   否          否           REC_PENDING    标记待定（待定清单的唯一来源）
 *
 * 四格穷尽且四策略互不相同（单测逐格 + 两两不等断言）。
 * 只依赖 queryable / idempotent 两列：kind / boundary / impact /
 * has_undo_proof / has_compensation 不参与。
 * 规格 §9.5 的表头只有这两列；让其它字段影响策略属于投射增义。
 */
lv_recovery_policy lv_effect_policy(const lv_effect *e)
{
    if (e == NULL) {
        /* 没有效果声明，就没有可判的 2x2 输入。返回闭集外哨兵（与 lv_ho_phase_of 的
         * 非法对象哨兵同口径），既不冒充某种确定策略，也不让调用方误以为可自动恢复。 */
        return REC__COUNT;
    }
    if (e->queryable) {
        return e->idempotent ? REC_ANY : REC_QUERY_FIX;
    }
    return e->idempotent ? REC_REPLAY : REC_PENDING;
}

/* ---------- 边界规范校验（规格 §9.4 R1-R4；接口只要求校验 R1-R3） ----------
 *
 * 判据（两个处置槽按 boundary 分区，见 recovery.h L39-46）：
 *   界内（BOUNDARY_IN）：处置方式是逆。
 *     R3 -> 必须 has_undo_proof（逐字节备份 + 试跑逆成功的登记证据）；
 *     且不得 has_compensation（补偿不是逆，两者不得混用）。
 *   界外（BOUNDARY_OUT）：处置方式是补偿。
 *     R1/R2 -> 不得 has_undo_proof（界外不得用「逆」描述、不得提供 undo 字段）；
 *     R2 正向义务 -> 必须 has_compensation（只能提供 compensation 字段）。
 *   R4 反向提交不是逆 —— 本层无载体可判（登记 G46）。
 *
 * 判定顺序：参数非法（NULL / 闭集外枚举）先于语义越界。
 * 于是「kind 非法 + 界外带证据」返回 E_INTERNAL 而不是 E_OUT_OF_SCOPE：
 * 码分离（§14.7）要求「参数错」与「明确越界」在账本上可分辨。
 * impact 不做值域校验：§9.4 / §9.7 未定义其编码；D-017 的「0 = 未声明」在待定清单
 * 消费点判（见 recovery.h L37），不在效果登记门判。
 */
lv_err lv_effect_validate(const lv_effect *e)
{
    if (e == NULL) {
        return E_INTERNAL; /* 参数非法：不是「有规则说不行」 */
    }
    if (!lv_eff_kind_in_closed_set(e->kind)) {
        return E_INTERNAL; /* 闭集外的种类：参数非法 */
    }
    if (!lv_boundary_in_closed_set(e->boundary)) {
        return E_INTERNAL; /* 闭集外的边界：参数非法 */
    }

    if (e->boundary == BOUNDARY_IN) {
        /* R3：界内处置是逆；逆必须由证据承载。
         * 规格 §9.4：「未登记即视为不可逆，注册拒绝」—— 注册门就是本函数
         * （登记义务本身不可验，见 G45 / recovery.h L68-70）。 */
        if (!e->has_undo_proof) {
            return E_OUT_OF_SCOPE;
        }
        /* R2 的反面：补偿不是逆；界内不得混入补偿处置。 */
        if (e->has_compensation) {
            return E_OUT_OF_SCOPE;
        }
        return LV_OK;
    }

    /* 此处 boundary 必为 BOUNDARY_OUT（闭集检查已排除其它取值）。
     * R1 + R2：界外处置是补偿；不得带 undo 证据（R1/R2），且必须提供补偿（R2 正向义务）。 */
    if (e->has_undo_proof) {
        return E_OUT_OF_SCOPE;
    }
    if (!e->has_compensation) {
        return E_OUT_OF_SCOPE;
    }
    return LV_OK;
}

/* ---------- 四栏撤销报告（规格 §9.8：撤销只撤整栈，不设总数） ---------- */

void lv_rollback_report_init(lv_rollback_report *r)
{
    if (r == NULL) {
        return; /* void 函数无错误通道：按「绝不崩溃」记为零变更 */
    }
    r->undone = 0u;
    r->skipped = 0u;
    r->refused = 0u;
    r->residual = 0u;
}

/* 饱和递增（协调者裁定 D-021）：计数到 UINT32_MAX 后保持，不回绕。
 *
 * 为什么必须饱和：回绕的后果是「非空看起来是空」——四栏判定会把已经发生的
 * 残留 / 跳过 / 拒绝投影成 LEGAL，正是本项目要防的假绿方向（§13.10 同族）。
 * 规格 §9.8 没有规定回绕，但「不得把非空报成空」是更上位的要求；
 * 四栏全零无法区分「无需撤销」与「撤销未执行」是 §9.8「不设总数」的固有代价
 * （G49 已登记），不能靠回绕补救，也不能因此放弃饱和。
 *
 * 单一实现点：四个计数函数都走这里，避免四条路径各自回绕（与「闭集检查只写一次」同纪律）。 */
static void lv_rollback_bump(uint32_t *n)
{
    if (*n < UINT32_MAX) {
        *n += 1u;
    }
}

/* 真的撤销了。不改变判定：撤销成功不是问题。 */
void lv_rollback_undone(lv_rollback_report *r)
{
    if (r == NULL) {
        return;
    }
    lv_rollback_bump(&r->undone);
}

/* 本来就不需要撤。与 refused 是两件事（规格 §9.8「为什么不分总数」），但都能掩盖残留。 */
void lv_rollback_skipped(lv_rollback_report *r)
{
    if (r == NULL) {
        return;
    }
    lv_rollback_bump(&r->skipped);
}

/* 该撤但撤不了。 */
void lv_rollback_refused(lv_rollback_report *r)
{
    if (r == NULL) {
        return;
    }
    lv_rollback_bump(&r->refused);
}

/* 撤了但有残留。 */
void lv_rollback_residual(lv_rollback_report *r)
{
    if (r == NULL) {
        return;
    }
    lv_rollback_bump(&r->residual);
}

/* 判据（规格 §9.8 逐字）：「残留为空 等价于 skipped 与 refused 皆为零」。
 *
 *   residual > 0                     -> PROBLEM：撤了但有残留，确定的问题
 *   skipped > 0（即使 residual == 0）-> PROBLEM：可能掩盖残留，只看 residual 会漏掉这一栏
 *   refused > 0（即使 residual == 0）-> PROBLEM：同上
 *   三者皆零                         -> LEGAL
 *
 * undone 不参与判定：撤销成功不是问题；四栏不设总数，本函数也不引入第五个计数。
 * NULL -> UNDECIDABLE：输入缺失不得判成 LEGAL/PROBLEM（§13.0 无法判定不降格）。
 *
 * 因此本函数把 §9.8 的等价关系落成判定式：
 *   verdict == LEGAL  <=>  residual == 0 且 skipped == 0 且 refused == 0
 */
lv_tri lv_rollback_verdict(const lv_rollback_report *r)
{
    if (r == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (r->residual != 0u) {
        return TRI_PROBLEM;
    }
    if (r->skipped != 0u || r->refused != 0u) {
        return TRI_PROBLEM;
    }
    return TRI_LEGAL;
}

/* ---------- 名称表 ---------- */

const char *lv_eff_kind_name(lv_eff_kind k)
{
    switch (k) {
    case EFF_ATOMIC_REPLACE: return "EFF_ATOMIC_REPLACE";
    case EFF_FILE_WRITE:     return "EFF_FILE_WRITE";
    case EFF_NET:            return "EFF_NET";
    case EFF_PLUGIN_CALL:    return "EFF_PLUGIN_CALL";
    case EFF_MEMORY:         return "EFF_MEMORY";
    case EFF__COUNT:         break; /* 计数哨兵不是效果种类：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名五值之一。 */
    return "INVALID_EFF_KIND";
}

const char *lv_recovery_policy_name(lv_recovery_policy p)
{
    switch (p) {
    case REC_ANY:       return "REC_ANY";
    case REC_QUERY_FIX: return "REC_QUERY_FIX";
    case REC_REPLAY:    return "REC_REPLAY";
    case REC_PENDING:   return "REC_PENDING";
    case REC__COUNT:    break; /* 计数哨兵不是策略：落到哨兵串（这也是 NULL 输入的哨兵） */
    }
    /* 闭集外造型：稳定哨兵串，非 NULL、不冒名四策略之一。 */
    return "INVALID_RECOVERY_POLICY";
}
