/* lv-MPS 恢复层 -- 效果声明六元组、2x2 决策表、日志即索引、待定清单
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 *
 * 三条不可动摇的前提（规格 S9.1 / S9.4 / S9.8）：
 *   1. 日志是索引，不是事实。日志只能缩小检查范围，不能作为判定依据。
 *   2. 界内处置叫逆，界外处置叫补偿，两者不得混用（R1-R4）。
 *   3. 撤销只撤整栈，报告分四栏，不设总数。
 */
#ifndef LV_MPS_RECOVERY_H
#define LV_MPS_RECOVERY_H

#include "lv_mps.h"

/* ---------- 效果种类（闭集，对齐 S9.3 的操作类型表；与 S3.7.1 的 6 值资源种类不是同一套） ---------- */
typedef enum {
    EFF_ATOMIC_REPLACE = 0,  /* 原子文件替换：要么旧要么新 */
    EFF_FILE_WRITE     = 1,  /* 非原子文件写入：可能写一半 */
    EFF_NET            = 2,  /* 网络请求：可能到达也可能没到 */
    EFF_PLUGIN_CALL    = 3,  /* 插件调用（有副作用） */
    EFF_MEMORY         = 4,  /* 内存状态修改：内存没了无所谓 */
    EFF__COUNT         = 5
} lv_eff_kind;

typedef enum {
    BOUNDARY_IN  = 0,   /* 界内：可逆性来源是逆 */
    BOUNDARY_OUT = 1,   /* 界外：可逆性来源是补偿 */
    BOUNDARY__COUNT = 2
} lv_boundary;

/* 六元组（规格 S9.4）+ R2 补偿槽 = 7 个载体。
 * reversible **不能声明**，只能由试跑证据承载；补偿是界外的正向义务，故另有槽。 */
typedef struct {
    lv_eff_kind  kind;
    bool         queryable;   /* 崩溃后能否查实际状态 */
    bool         idempotent;  /* 重放是否安全 */
    lv_boundary  boundary;
    uint32_t     impact;      /* 影响范围 id（外部处理时需要；0 = 未声明，消费点拒绝） */

    /* 处置载体的两个槽，由 boundary 决定哪个合法（规格 S9.4 R2）：
     *   界内 -> 必须给 undo 证据，且**不得**给 compensation
     *   界外 -> 必须给 compensation，且**不得**给 undo 证据（R2 明文：只能提供 compensation 字段）
     * 为什么要两个槽而不是一个布尔：规格把两者写成**不同字段**，
     * 合并后「界外项」就没有载体可承载处置方式，只能永远记 skipped —— 那是假绿方向。
     */
    bool         has_undo_proof;      /* 界内：逐字节备份 + 试跑逆成功（两条件都已满足） */
    bool         has_compensation;    /* 界外：已提供补偿动作 */
} lv_effect;

/* ---------- 2x2 决策表（规格 S9.5） ---------- */
typedef enum {
    REC_ANY         = 0,  /* queryable 且 idempotent：任意处理 */
    REC_QUERY_FIX   = 1,  /* queryable 且非幂等：查状态后前滚/回滚 */
    REC_REPLAY      = 2,  /* 不可查但幂等：重放 */
    REC_PENDING     = 3,  /* 不可查且非幂等：标记待定 */
    REC__COUNT      = 4
} lv_recovery_policy;

lv_recovery_policy lv_effect_policy(const lv_effect *e);

/* 边界规范校验（R1-R4）：
 *   R1 界外不得标 reversible（不得用「逆」描述）
 *   R2 界外不得有 undo 证据
 *   R3 界内标可逆必须有 has_undo_proof
 *   R4 反向提交不算逆 —— 这是语义提醒，本层无载体可校验（登记 G46）
 * 违反返回 E_OUT_OF_SCOPE（明确越界），参数非法返回 E_INTERNAL。
 */
lv_err lv_effect_validate(const lv_effect *e);
/* 已知局限（G45）：规格 S9.4 要求「未在内核登记表登记即视为不可逆，注册拒绝」，
 * 但本函数没有登记表参数，因此**无法校验登记义务**，只能校验结构自洽。
 * 要做到，需要把内核处置登记表作为第二个参数传入（接口变更，待裁定）。 */

/* ---------- 日志（索引，不是事实） ---------- */
typedef struct lv_journal lv_journal;

lv_journal *lv_journal_open(lv_arena *a, const char *task_id);

/* 追加一条「操作可能未完成」记录。不是状态，是索引条目。 */
lv_err lv_journal_append(lv_journal *j, const char *op_id, const lv_effect *e);

/* 追加 END 标记：有 END 的任务不需要恢复。
 *
 * 已裁定（D-016）：有 END 的日志调 lv_recover 返回 **LV_OK**，expected=0，不调 probe。
 * 理由：END 决定的是「工作集为空」，不是「拿日志判每条操作的状态」——
 * 未完成操作的集合为空，恢复无事可做，这是 LEGAL 而不是错误。
 * 与 I-R1 的例外一致：expected==0 时 checked==0 允许投影为 LEGAL。 */
lv_err lv_journal_end(lv_journal *j);

bool lv_journal_has_end(const lv_journal *j);
uint32_t lv_journal_count(const lv_journal *j);
const char *lv_journal_op_at(const lv_journal *j, uint32_t i);

/* 取第 i 条索引对应的效果声明。为什么需要它：
 * 待定清单的**唯一来源**是 REC_PENDING（不可查且非幂等），
 * 而没有 effect 就无从判定某条目属不属于这一类 —— 待定清单就只能退化为调用方义务。
 * 有了本访问器，「从日志重建待定清单」才是可机械执行的操作。
 * 越界返回 NULL。 */
const lv_effect *lv_journal_effect_at(const lv_journal *j, uint32_t i);

/* ---------- 恢复：必须调用方提供探测函数 ----------
 * 为什么必须是回调：日志不能判事实，「实际状态」只有业务知道。
 * 本层只做编排（读索引 -> 调探测 -> 按状态分派），不猜状态。
 */
typedef enum {
    OP_DONE        = 0,  /* 已完成 */
    OP_NOT_STARTED = 1,  /* 未开始，可以执行 */
    OP_HALF        = 2,  /* 执行一半，需要收尾 */
    OP_UNKNOWN     = 3,  /* 状态不明，上报 */
    OP_STATE__COUNT = 4
} lv_op_state;

typedef lv_op_state (*lv_probe_fn)(const char *op_id, void *user);

/* 恢复一次：对每条索引条目调 probe，按结果分派并汇总进 report（三态）。
 *
 * 四态 -> 报告三栏的映射（已裁定 D-018）：
 *   OP_DONE        -> 计入 checked（完成，不动作）
 *   OP_NOT_STARTED -> 计入 checked（可执行，不动作）
 *   OP_HALF        -> **计入 failures**，不是 passes。
 *     理由：HALF 意味着「还有收尾工作没做」。若记 passes，则一份有 5 条 HALF、
 *     零 unknowns 的日志会投影成 LEGAL —— 那等于宣布「恢复完成」，而实际有 5 个半成品。
 *     这是 S13.10 第 2 类假绿（把非空当空）。
 *   OP_UNKNOWN     -> 计入 unknowns（不降格）
 *   闭集外         -> 计入 unknowns 且返回 E_INTERNAL
 *
 * 恢复只编排，不执行收尾；收尾策略由调用方按四态分派。
 * 不移动、不删除日志条目；恢复是只读 + 记账。
 */
lv_err lv_recover(lv_arena *a, const lv_journal *j, lv_probe_fn probe,
                  void *user, lv_report *rpt);

/* ---------- 待定清单（唯一来源：不可查且非幂等） ---------- */
typedef struct lv_unresolved lv_unresolved;

lv_unresolved *lv_unresolved_create(lv_arena *a, uint32_t capacity);

/* impact 的约定：**0 表示「未声明」**，一律拒绝（E_OUT_OF_SCOPE）。
 * 为什么要哨兵：规格 S9.7 要求「每条必须有 impact」（外部处理时要知道影响了什么），
 * 而 uint32_t 没有自然的「缺失」表示；若不设哨兵，「缺 impact」这条判据就无法构造。 */
lv_err lv_unresolved_add(lv_unresolved *u, const char *op_id, uint32_t impact);

/* 从日志机械重建待定清单：只注入 policy==REC_PENDING 的条目，按其 effect.impact 记。
 * 这条接口的存在是为了让「待定清单是日志的一部分、从日志重建」成为**结构事实**，
 * 而不是调用方需要自己记得做的一件事。
 * 遇 impact==0（未声明）的条目返回 E_OUT_OF_SCOPE，不静默跳过。 */
lv_err lv_unresolved_seed(lv_unresolved *u, const lv_journal *j);
uint32_t lv_unresolved_count(const lv_unresolved *u);
const char *lv_unresolved_op_at(const lv_unresolved *u, uint32_t i);
uint32_t lv_unresolved_impact_at(const lv_unresolved *u, uint32_t i);

/* 外部处理结果回填。只允许三种取值（规格 S9.7 的 resolution）。 */
typedef enum {
    RES_UNKNOWN      = 0,
    RES_ROLLED_BACK  = 1,
    RES_COMMITTED    = 2,
    RES__COUNT       = 3
} lv_resolution;

lv_err lv_unresolved_resolve(lv_unresolved *u, const char *op_id, lv_resolution r);
lv_resolution lv_unresolved_result(const lv_unresolved *u, const char *op_id);

/* 撤销整栈的四栏报告（规格 S9.8）。不设总数 —— 四栏统计口径不同。 */
typedef struct {
    uint32_t undone;    /* 真的撤销了 */
    uint32_t skipped;   /* 本来就不需要撤 */
    uint32_t refused;   /* 该撤但撤不了 */
    uint32_t residual;  /* 撤了但有残留 */
} lv_rollback_report;

void lv_rollback_report_init(lv_rollback_report *r);
void lv_rollback_undone(lv_rollback_report *r);
void lv_rollback_skipped(lv_rollback_report *r);
void lv_rollback_refused(lv_rollback_report *r);
void lv_rollback_residual(lv_rollback_report *r);

/* 判据：残留为空 等价于 skipped 与 refused 皆为零。 */
lv_tri lv_rollback_verdict(const lv_rollback_report *r);

const char *lv_eff_kind_name(lv_eff_kind k);
const char *lv_recovery_policy_name(lv_recovery_policy p);
const char *lv_op_state_name(lv_op_state s);

#endif /* LV_MPS_RECOVERY_H */