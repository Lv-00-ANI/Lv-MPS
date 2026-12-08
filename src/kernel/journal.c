/* src/kernel/journal.c -- B7-b 日志 + 恢复编排 + 待定清单
 * （规格 §9.1 / §9.2 / §9.5 / §9.7 / §10.4 / §10.7 / §13.0 / §13.1 / §14.6 I-S2）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 本文件只实现 src/kernel/recovery.h 中「日志 + 恢复 + 待定清单」部分；
 * 效果声明六元组 / 2x2 决策表 / 四栏撤销报告属 B7-a（effect.c），不在此文件。
 *
 * ---------------------------------------------------------------------------
 * 核心：日志是索引，不是事实（规格 §9.1）
 * ---------------------------------------------------------------------------
 * 三条要求都落成结构，不是注释：
 *   1. 日志不能判事实 —— lv_recover 把 probe 列为必填：probe == NULL 一律
 *      E_INTERNAL，且本文件的每条恢复路径都要么逐条调用 probe、要么显式报错；
 *      不存在「不调 probe 也返回 LV_OK」的分支（END 豁免见下）。
 *   2. 日志只缩小范围 —— lv_recover 对每条索引条目都调用一次 probe，
 *      不跳过、不缓存、不假设；probe 的返回值是唯一分派依据。
 *   3. 恢复是只读 —— lv_recover 全程 const 读日志：不移动/不删除/不追加条目、
 *      不写日志任何字节、不分配（arena 用量不变）；返回后 lv_journal_count 不变。
 *      裁定 D-020 把这条从「承诺」升级为「校验」：恢复结束后重新读 lv_journal_count，
 *      与开始时的工作集基数 expected 不一致 -> E_INTERNAL（probe 回调改日志必被检出）。
 *
 * 错误返回纪律（裁定 D-019）：错误码与报告是两条信息通路，调用方可能只看其中一条。
 * 因此**任何 return E_* 的分支都不得留下投影为 LEGAL 的报告**：
 *   参数错（日志非空）-> expected=索引数、checked=0 -> PROBLEM（§13.1）；
 *   参数错（日志为空或不可用）-> 记一条 unknown（输入缺失=无法判定）-> UNDECIDABLE；
 *   记账漂移/日志被改 -> 记 failures 后返回 E_INTERNAL -> PROBLEM。
 * 不存在「E_INTERNAL + LEGAL」的组合。
 *
 * 四态分派（§9.2 第 3 步；probe 返回值 -> 报告记账；裁定 D-018）：
 *   OP_DONE        -> passes  （已完成；不动作）
 *   OP_NOT_STARTED -> passes  （未开始；可以执行，执行属调用方）
 *   OP_HALF        -> failures（执行一半 = 还有收尾工作没做，不是通过）
 *   OP_UNKNOWN     -> unknowns（不降格为失败：§13.0「无法判定不得降格」）
 *   闭集外造型      -> unknowns + E_INTERNAL（既不当确定状态，也不降格成失败）
 * 报告判据是「恢复是否完成」：DONE/NOT_STARTED 通过；HALF 是「还有工作没做」，
 * 记 failures —— 否则「5 条 HALF、零 unknown」会投影 LEGAL（宣布恢复完成而实际
 * 有 5 个半成品），正是 §13.10 第 2 类假绿（把非空当空）。收尾策略仍属收尾层
 * （§9.12 finalize），本层只记账、不执行收尾。
 *
 * 记账不变量（§13.1 / I-R1 / I-R3）：
 *   expected = 索引条目数（END 日志见下）；checked = 调过 probe 的条目数；
 *   每条索引恰记一次 -> checked == expected 恒成立（结构性，非约定）；
 *   checked == 0 且 expected > 0 只能由「参数错」路径产生，且此时返回值非 LV_OK，
 *   报告投影为 PROBLEM（lv_report_project 的 §13.1 分支），不会出现假绿。
 *
 * END 豁免（§10.4「恢复定位精准 = 找没有 END 标记的任务」+ 接口头
 * 「有 END 的任务不需要恢复」）：has_end 的日志，工作集为空 -> expected = 0，
 * 不调用 probe，返回 LV_OK（投影 LEGAL）。这不是「拿日志当事实」：
 * END 决定的是「是否需要恢复」这个工作集边界，不是每条操作的实际状态。
 *
 * 待定清单（§9.5 / §9.6 / §9.7）：
 *   唯一来源是 REC_PENDING（不可查且非幂等，2x2 决策表右下角）；
 *   每条必须有 impact（外部处理时要知道影响了什么）；
 *   resolution 只允许三值（RES_UNKNOWN / RES_ROLLED_BACK / RES_COMMITTED）；
 *   回填未知 op_id -> E_STALE_HANDLE；查询未知 op_id -> RES__COUNT 哨兵
 *   （「未找到」不得冒充 RES_UNKNOWN —— 那是外部明确填写的值）。
 *   lv_unresolved_add(u, op_id, impact) 收不到 effect/journal，因此「来源 =
 *   REC_PENDING」无法在 add 时校验；批量重建路径 lv_unresolved_seed(u, j)
 *   补上了这个结构缺口（只注入 policy==REC_PENDING 的条目，按 effect.impact 记），
 *   配套的 lv_journal_effect_at 让「从日志重建」成为可机械执行的操作
 *   （协调者裁决，见 recovery.h 注释与 audit/report-B7b.md）。
 *   END 日志（裁定 D-022）：lv_unresolved_seed 与 lv_recover 必须给出**同一事实** ——
 *   §10.4「有 END 的任务不需要恢复」意味着待定清单也不应重建，故 seed 对 has_end
 *   日志直接返回 LV_OK 且不注入。两个函数对同一份输入给出相反结论（一个说无事可做、
 *   一个注入待定条目）等于制造「同一系统两个真相」。
 *
 * impact 的「缺失」表示：规格未定义取值域。协调者裁定把 0 定为「未声明」哨兵，
 * lv_unresolved_add 与 lv_unresolved_seed 一律拒绝（E_OUT_OF_SCOPE）——
 * 否则「待定条目缺 impact」在 uint32_t 上无法表达、也无法被负例攻击。
 *
 * 日志条目携带效果声明（append 时拷贝，整体快照，含 has_undo_proof /
 * has_compensation 两个处置槽）：append 是效果发生前的登记点
 * （§9.4「未登记即视为不可逆，注册拒绝」/ I0「发生前其处置方式必已登记」），
 * 故 append 调用 lv_effect_validate 作为注册门：处置槽与 boundary 不匹配
 * （界内必须带 undo 证据且不得带 compensation；界外必须带 compensation 且不得带
 * undo 证据，R2 明文的两个字段）返回 E_OUT_OF_SCOPE，参数非法返回
 * E_INTERNAL，条目一律不落。语义唯一：判定只在 B7-a 的 lv_effect_validate，
 * 本文件只做快照保存，不重写判据。
 *
 * 零 malloc：唯一分配来源是调用方 arena（标高路径约束 §7.7）；
 * count/op_at/recover/resolve/result 全路径零分配。
 *
 * 错误码发射点：
 *   E_INTERNAL     非法入参（NULL/空串）、闭集外枚举、probe 返回闭集外造型、
 *                  重复的待定 op_id、日志内部块链与 count 不一致（内存损坏）
 *   E_ARENA_FULL   arena 分配失败（append 条目、unresolved 条目）
 *   E_NOT_READY    END 之后追加索引条目（任务已封存，追加会静默逃过恢复）
 *   E_OUT_OF_SCOPE append 的效果声明违反 R1/R2/R3（处置槽与 boundary 不匹配）；
 *                  待定条目 impact == 0（未声明影响范围）
 *   E_STALE_HANDLE 回填不存在的待定 op_id（回填到不存在的条目）
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 常量 */

#define LV_JOURNAL_MAGIC   0x4E524A4Cu /* "LJRN" */
#define LV_JOURNAL_CHUNK   64u         /* 每个块容纳的索引条目数（append 摊销 O(1)） */
#define LV_UNRESOLVED_MAGIC 0x4E52554Cu /* "LURN" */

/* 待定清单容量上限：沿用本仓 arena 表族的 0xFFFFF 口径
 * （句柄表 / 约束集 / 池 / G27 登记）。 */
#define LV_UNRESOLVED_MAX_CAPACITY 0xFFFFFu
#define LV_UNRESOLVED_NIL 0xFFFFFFFFu

/* ------------------------------------------------------------------ 形态 */

/* 一条索引条目：op_id（arena 副本）+ 效果声明快照（append 时的拷贝）。
 * 效果声明必须随条目保存：待定清单要按 2x2 决策表判断来源，日志不能只留 op_id。 */
typedef struct {
    const char *op_id;
    lv_effect   eff;
} lv_jentry;

typedef struct lv_jblock lv_jblock;
struct lv_jblock {
    lv_jblock *next;
    uint32_t   used;                 /* 本块已用条目数（0..LV_JOURNAL_CHUNK） */
    lv_jentry  e[LV_JOURNAL_CHUNK];  /* 只有 [0, used) 被写、被读 */
};

struct lv_journal {
    uint32_t    magic;      /* 最后写：magic 出现即对象完整 */
    lv_arena   *arena;      /* 分配源（非拥有；生命周期由调用方保证） */
    const char *task_id;    /* arena 副本 */
    lv_jblock  *head;
    lv_jblock  *tail;
    uint32_t    count;      /* 索引条目数（END 不计入） */
    uint32_t    ended;      /* 0/1：END 标记（日志只追加机制的进程内形态） */
};

typedef struct {
    const char   *op_id;      /* arena 副本 */
    uint32_t      impact;     /* 影响范围 id（来自 effect 声明；0 = 未声明，拒绝） */
    lv_resolution resolution; /* 外部回填；初始 RES_UNKNOWN */
} lv_unres_ent;

struct lv_unresolved {
    uint32_t      magic;
    lv_arena     *arena;
    uint32_t      capacity;
    uint32_t      count;
    lv_unres_ent *entries;
};

/* ------------------------------------------------------------------ 自检 */

static bool journal_valid(const lv_journal *j)
{
    return j != NULL && j->magic == LV_JOURNAL_MAGIC;
}

static bool unresolved_valid(const lv_unresolved *u)
{
    return u != NULL && u->magic == LV_UNRESOLVED_MAGIC;
}

/* 取第 i 条索引条目（按块链顺序）。越界或块链损坏返回 NULL。
 * 复杂度 O(块数)，只服务外部观测；lv_recover 自己顺链遍历（O(n)）。 */
static const lv_jentry *journal_entry_at(const lv_journal *j, uint32_t i)
{
    const lv_jblock *b = j->head;
    uint32_t chunk;

    if (i >= j->count) {
        return NULL;
    }
    chunk = i / LV_JOURNAL_CHUNK;
    while (b != NULL && chunk > 0u) {
        b = b->next;
        --chunk;
    }
    if (b == NULL) {
        return NULL; /* 块链长度与 count 不一致：内部损坏 */
    }
    if ((i % LV_JOURNAL_CHUNK) >= b->used) {
        return NULL; /* 同上 */
    }
    return &b->e[i % LV_JOURNAL_CHUNK];
}

/* ------------------------------------------------------------------ 日志 */

lv_journal *lv_journal_open(lv_arena *a, const char *task_id)
{
    lv_journal *j;
    size_t      n;
    char       *copy;

    if (a == NULL || task_id == NULL || task_id[0] == '\0') {
        return NULL; /* 无 task_id 的日志无法按任务定位（§10.4） */
    }
    n = strlen(task_id);
    j = (lv_journal *)lv_arena_alloc(a, sizeof *j, _Alignof(lv_journal));
    if (j == NULL) {
        return NULL;
    }
    copy = (char *)lv_arena_alloc(a, n + 1u, 1u);
    if (copy == NULL) {
        return NULL; /* arena 不可回收：调用方整块 reset/destroy（与 constraint.c 同口径） */
    }
    (void)memcpy(copy, task_id, n + 1u);

    j->magic   = LV_JOURNAL_MAGIC; /* 最后写：magic 出现即对象完整（半成品不可观测） */
    j->arena   = a;
    j->task_id = copy;
    j->head    = NULL;
    j->tail    = NULL;
    j->count   = 0u;
    j->ended   = 0u;
    return j;
}

lv_err lv_journal_append(lv_journal *j, const char *op_id, const lv_effect *e)
{
    lv_jblock *blk;
    char      *copy;
    size_t     n;
    lv_err     verr;

    if (!journal_valid(j) || op_id == NULL || e == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留半条目 */
    }
    if (op_id[0] == '\0') {
        return E_INTERNAL; /* 空 op_id 无法被 probe 定位（probe 以 op_id 为键） */
    }
    if (j->ended != 0u) {
        /* 任务已封存：END 之后的追加会静默逃过恢复（恢复定位不看有 END 的任务）。 */
        return E_NOT_READY;
    }

    /* 注册门（§9.4 R1-R3 / I0）：非法效果声明一律不落日志。
     * 参数错（闭集外）-> E_INTERNAL；语义越界（处置槽与 boundary 不匹配：
     * 界内必须带 undo 证据且不得带 compensation，界外必须带 compensation 且不得带
     * undo 证据）-> E_OUT_OF_SCOPE。语义唯一：判定在 B7-a 的 lv_effect_validate，
     * 不在此重写（13130ee 新增的 has_compensation 槽只做快照保存）。 */
    verr = lv_effect_validate(e);
    if (verr != LV_OK) {
        return verr;
    }

    /* 先备块再串：块可复用（失败时留作下一条），串一旦分配失败即 E_ARENA_FULL。
     * 两者都失败也不会留下「可见条目」—— count 未推进，日志前缀不变。 */
    blk = j->tail;
    if (blk == NULL || blk->used >= LV_JOURNAL_CHUNK) {
        blk = (lv_jblock *)lv_arena_alloc(j->arena, sizeof *blk, _Alignof(lv_jblock));
        if (blk == NULL) {
            return E_ARENA_FULL;
        }
        blk->next = NULL;
        blk->used = 0u;
        if (j->tail != NULL) {
            j->tail->next = blk;
        } else {
            j->head = blk;
        }
        j->tail = blk;
    }

    n = strlen(op_id);
    copy = (char *)lv_arena_alloc(j->arena, n + 1u, 1u);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(copy, op_id, n + 1u);

    blk->e[blk->used].op_id = copy;
    blk->e[blk->used].eff   = *e; /* 快照：调用方之后改自己的 effect 不影响日志 */
    ++blk->used;
    ++j->count;
    return LV_OK;
}

lv_err lv_journal_end(lv_journal *j)
{
    if (!journal_valid(j)) {
        return E_INTERNAL;
    }
    /* END 是标记不是条目：不推进 count（§10.4 END 标记与索引条目是两种记录）。
     * 幂等：已 END 再 END 无状态变化（S9.8「清理句柄是 armed 的」同精神），
     * 不返回错误 —— 重复收尾不应制造一次假故障。 */
    j->ended = 1u;
    return LV_OK;
}

bool lv_journal_has_end(const lv_journal *j)
{
    return journal_valid(j) && j->ended != 0u;
}

uint32_t lv_journal_count(const lv_journal *j)
{
    return journal_valid(j) ? j->count : 0u;
}

const char *lv_journal_op_at(const lv_journal *j, uint32_t i)
{
    const lv_jentry *en;

    if (!journal_valid(j) || i >= j->count) {
        return NULL;
    }
    en = journal_entry_at(j, i);
    return en != NULL ? en->op_id : NULL;
}

const lv_effect *lv_journal_effect_at(const lv_journal *j, uint32_t i)
{
    const lv_jentry *en;

    if (!journal_valid(j) || i >= j->count) {
        return NULL;
    }
    en = journal_entry_at(j, i);
    return en != NULL ? &en->eff : NULL;
}

/* ------------------------------------------------------------------ 恢复 */

lv_err lv_recover(lv_arena *a, const lv_journal *j, lv_probe_fn probe,
                  void *user, lv_report *rpt)
{
    const lv_jblock *b;
    lv_err            err = LV_OK;
    uint32_t          processed = 0u;

    /* 参数校验。日志不能判事实：没有 probe 就无法完成恢复，一律拒绝。
     * 裁定 D-019：错误返回不得让报告投影为 LEGAL（两条信息通路不得互相矛盾）；
     *   日志可用且非空 -> expected = 索引数、checked = 0 -> 投影 PROBLEM（§13.1）；
     *   日志可用但为空 / 日志不可用 -> 记一条 unknown（输入缺失 = 无法判定，
     *     §13.0 第一条判据）-> 投影 UNDECIDABLE。空日志 + probe==NULL 不再留下
     *     expected=0/checked=0 的 LEGAL 读数（U-2）。 */
    if (a == NULL || !journal_valid(j) || probe == NULL || rpt == NULL) {
        if (rpt != NULL) {
            if (journal_valid(j) && j->count != 0u) {
                lv_report_init(rpt, j->count);
            } else {
                lv_report_init(rpt, 0u);
                lv_report_unknown(rpt);
            }
        }
        return E_INTERNAL;
    }

    /* END 豁免（§10.4）：有 END 的任务不需要恢复 -> 工作集为空。 */
    if (j->ended != 0u) {
        lv_report_init(rpt, 0u);
        return LV_OK;
    }

    lv_report_init(rpt, j->count);
    /* 本层零分配：arena 是接口为收尾层保留的分配源，恢复编排本身不取内存。 */

    for (b = j->head; b != NULL; b = b->next) {
        uint32_t k;

        for (k = 0u; k < b->used; ++k) {
            const lv_jentry *en = &b->e[k];
            lv_op_state      st;

            /* 待定类别留痕（§9.5 右下角）：只记警告 —— 警告永不改变三态
             * （§13.0 投影纪律 3），也绝不代替 probe 的事实（仍然照常探测）。 */
            if (lv_effect_policy(&en->eff) == REC_PENDING) {
                lv_report_warn(rpt);
            }

            /* 每条索引都探一次：不跳过、不假设（日志只缩小范围）。 */
            st = probe(en->op_id, user);
            ++processed;

            switch (st) {
            case OP_DONE:
            case OP_NOT_STARTED:
                /* 已完成 / 未开始：都是「不需要收尾」的确定状态 -> 通过。 */
                lv_report_pass(rpt);
                break;
            case OP_HALF:
                /* 执行一半：还有收尾工作没做 —— 「还有工作没做」不是通过（D-018）。
                 * 记 failures 而非 passes，否则全 HALF 的日志会投影 LEGAL
                 * （§13.10 第 2 类假绿：把非空当空）。收尾动作本身不在本层。 */
                lv_report_fail(rpt);
                break;
            case OP_UNKNOWN:
                /* 状态不明 -> 上报。不得降格为失败（§13.0）。 */
                lv_report_unknown(rpt);
                break;
            case OP_STATE__COUNT:
            default:
                /* 闭集外造型（只能由非法造型到达）：既不当确定状态，也不当失败，
                 * 记 unknown 保留明细；返回码显式报参数错（不静默）。 */
                lv_report_unknown(rpt);
                err = E_INTERNAL;
                break;
            }
        }
    }

    /* 结构不变量：每条索引恰记一次 -> checked == expected（I-R1/I-R3 的载体）。
     * 正常路径恒成立；块链与 count 不一致（内存损坏，U-3）或 probe 回调改了日志
     * （D-020/U-4）时不成立，此时显式报错，绝不把漂移的报告以 LV_OK 放出去。
     * 判据用**开始时的工作集基数 expected**，不是恢复结束时的 j->count —— 否则
     * 「probe 里 append 一条」会让 checked 与当前 count 同时变大而互相抵消。 */
    if (rpt->checked != rpt->expected || processed != rpt->expected
        || lv_journal_count(j) != rpt->expected) {
        /* D-019：错误返回前把漂移记成 failures，保证报告投影为 PROBLEM 而不是
         * LEGAL（否则「恢复出错」与「恢复通过」在报告上不可分辨）。 */
        lv_report_fail(rpt);
        err = E_INTERNAL;
    }
    return err;
}

/* ------------------------------------------------------------------ 待定清单 */

static uint32_t unresolved_find(const lv_unresolved *u, const char *op_id)
{
    uint32_t i;

    for (i = 0u; i < u->count; ++i) {
        if (strcmp(u->entries[i].op_id, op_id) == 0) {
            return i;
        }
    }
    return LV_UNRESOLVED_NIL;
}

lv_unresolved *lv_unresolved_create(lv_arena *a, uint32_t capacity)
{
    lv_unresolved *u;
    lv_unres_ent  *entries;

    if (a == NULL) {
        return NULL;
    }
    /* 容量 0 的待定清单无法记录任何条目（空清单用 create(a,1) 不添加得到）；
     * 上限沿用本仓 arena 表族的 0xFFFFF 口径（G27）。 */
    if (capacity == 0u || capacity > LV_UNRESOLVED_MAX_CAPACITY) {
        return NULL;
    }

    u = (lv_unresolved *)lv_arena_alloc(a, sizeof *u, _Alignof(lv_unresolved));
    if (u == NULL) {
        return NULL;
    }
    entries = (lv_unres_ent *)lv_arena_alloc(
        a, (size_t)capacity * sizeof *entries, _Alignof(lv_unres_ent));
    if (entries == NULL) {
        return NULL; /* arena 不可回收；调用方整块 reset/destroy */
    }

    u->magic    = LV_UNRESOLVED_MAGIC; /* 最后写 */
    u->arena    = a;
    u->capacity = capacity;
    u->count    = 0u;
    u->entries  = entries;
    return u;
}

lv_err lv_unresolved_add(lv_unresolved *u, const char *op_id, uint32_t impact)
{
    char   *copy;
    size_t  n;

    if (!unresolved_valid(u) || op_id == NULL || op_id[0] == '\0') {
        return E_INTERNAL;
    }
    /* §9.7：影响范围是待定条目的必填字段（外部处理时要知道影响了什么）。
     * uint32_t 没有其它「缺失」表示，故 0 = 未声明，一律拒绝（协调者裁定
     * 用 E_OUT_OF_SCOPE：这是「声明不完整」的明确越界，不是参数造型错）。 */
    if (impact == 0u) {
        return E_OUT_OF_SCOPE;
    }
    /* op_id 是清单的键：重复添加会重复计数、也会让回填语义分叉。 */
    if (unresolved_find(u, op_id) != LV_UNRESOLVED_NIL) {
        return E_INTERNAL;
    }
    if (u->count >= u->capacity) {
        return E_ARENA_FULL; /* 清单取自 arena：容量耗尽即 arena 额度耗尽（A1/A2 同口径） */
    }

    n = strlen(op_id);
    copy = (char *)lv_arena_alloc(u->arena, n + 1u, 1u);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(copy, op_id, n + 1u);

    u->entries[u->count].op_id      = copy;
    u->entries[u->count].impact     = impact;
    u->entries[u->count].resolution = RES_UNKNOWN; /* 初始：外部尚未处理 */
    ++u->count;
    return LV_OK;
}

uint32_t lv_unresolved_count(const lv_unresolved *u)
{
    return unresolved_valid(u) ? u->count : 0u;
}

const char *lv_unresolved_op_at(const lv_unresolved *u, uint32_t i)
{
    if (!unresolved_valid(u) || i >= u->count) {
        return NULL;
    }
    return u->entries[i].op_id;
}

uint32_t lv_unresolved_impact_at(const lv_unresolved *u, uint32_t i)
{
    if (!unresolved_valid(u) || i >= u->count) {
        return 0u; /* 无错误通道：0 与「未声明 impact」同哨兵（该哨兵不入清单） */
    }
    return u->entries[i].impact;
}

lv_err lv_unresolved_resolve(lv_unresolved *u, const char *op_id, lv_resolution r)
{
    uint32_t idx;

    if (!unresolved_valid(u) || op_id == NULL || op_id[0] == '\0') {
        return E_INTERNAL;
    }
    /* resolution 只允许三值（§9.7）：闭集外造型（含 RES__COUNT 哨兵）是参数错。 */
    switch (r) {
    case RES_UNKNOWN:
    case RES_ROLLED_BACK:
    case RES_COMMITTED:
        break;
    case RES__COUNT:
    default:
        return E_INTERNAL;
    }

    idx = unresolved_find(u, op_id);
    if (idx == LV_UNRESOLVED_NIL) {
        /* 回填到不存在的条目：句柄失效语义（I2 同族），不创建、不静默忽略。 */
        return E_STALE_HANDLE;
    }
    /* 允许重填（外部处理结果可能先 unknown 后确定）；最后一次写入为准。 */
    u->entries[idx].resolution = r;
    return LV_OK;
}

lv_resolution lv_unresolved_result(const lv_unresolved *u, const char *op_id)
{
    uint32_t idx;

    if (!unresolved_valid(u) || op_id == NULL) {
        return RES__COUNT; /* 无错误通道：返回闭集外哨兵，不冒充三值之一 */
    }
    idx = unresolved_find(u, op_id);
    if (idx == LV_UNRESOLVED_NIL) {
        return RES__COUNT; /* 「未找到」不得冒充 RES_UNKNOWN（那是外部明确填写的值） */
    }
    return u->entries[idx].resolution;
}

/* ------------------------------------------------------------------ 从日志重建待定清单 */

/* 唯一来源 = REC_PENDING（§9.5 决策表右下角；§9.1「待定清单是日志的一部分」）。
 * 只注入 policy == REC_PENDING 的条目，按其 effect.impact 记录；其余三格跳过
 * （跳过是「不属于待定」的确定判定，不是「拿不准所以略过」）。
 * 遇 impact == 0（未声明）返回 E_OUT_OF_SCOPE，且**不静默跳过**——add 失败即返回，
 * 已注入的条目保留（arena 不可回滚；调用方整块 reset/destroy）。
 * 失败码透传：缺 impact -> E_OUT_OF_SCOPE；重复/容量/arena -> 各自码。 */
lv_err lv_unresolved_seed(lv_unresolved *u, const lv_journal *j)
{
    const lv_jblock *b;

    if (!unresolved_valid(u) || !journal_valid(j)) {
        return E_INTERNAL;
    }
    /* 裁定 D-022：END 日志不需要恢复（§10.4），因此也不应重建待定清单。
     * 必须与 lv_recover 的 END 短路给出**同一事实**：同一份 END 日志，recover 说
     * 「工作集为空」，seed 却注入待定条目，会让外部处理者看到两种互相矛盾的结论。 */
    if (j->ended != 0u) {
        return LV_OK;
    }
    for (b = j->head; b != NULL; b = b->next) {
        uint32_t k;

        for (k = 0u; k < b->used; ++k) {
            const lv_jentry   *en = &b->e[k];
            lv_recovery_policy p = lv_effect_policy(&en->eff);
            lv_err             aerr;

            if (p == REC__COUNT) {
                return E_INTERNAL; /* 效果声明不可解释（只可能来自内存损坏） */
            }
            if (p != REC_PENDING) {
                continue; /* 唯一来源：只有右下角（不可查且非幂等）进待定清单 */
            }
            aerr = lv_unresolved_add(u, en->op_id, en->eff.impact);
            if (aerr != LV_OK) {
                return aerr; /* 含「缺 impact」(0) 的 E_OUT_OF_SCOPE：不静默跳过 */
            }
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ 名称表 */

const char *lv_op_state_name(lv_op_state s)
{
    switch (s) {
    case OP_DONE:        return "OP_DONE";
    case OP_NOT_STARTED: return "OP_NOT_STARTED";
    case OP_HALF:        return "OP_HALF";
    case OP_UNKNOWN:     return "OP_UNKNOWN";
    case OP_STATE__COUNT: break; /* 计数哨兵不是状态：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名四态之一。 */
    return "INVALID_OP_STATE";
}

/* ------------------------------------------------------------------ 内部符号
 *
 * lv_journal_task_id 不进 recovery.h（接口冻结；B1 先例：非 static 内部符号，
 * 测试以 extern 声明使用，不是 ABI 面，可随时重命名/删除）。
 * 读点用途：把日志身份变成可观测面，用于证明 task_id 是 arena 拷贝而不是别名。
 * （效果声明访问器 lv_journal_effect_at 与批量重建入口 lv_unresolved_seed
 *   已由协调者晋升为接口，见 recovery.h。）
 */

const char *lv_journal_task_id(const lv_journal *j)
{
    return journal_valid(j) ? j->task_id : NULL;
}
