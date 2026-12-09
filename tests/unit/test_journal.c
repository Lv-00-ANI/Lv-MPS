/* tests/unit/test_journal.c -- B7-b 日志 + 恢复编排 + 待定清单单元测试
 * （规格 §9.1 / §9.2 / §9.5 / §9.6 / §9.7 / §10.4 / §13.0 / §13.1 / §14.6 I-S2）
 *
 * 覆盖（src/kernel/recovery.h 中本包负责的全部函数）：
 *   lv_journal_open / append / end / has_end / count / op_at / effect_at
 *   lv_recover
 *   lv_unresolved_create / add / seed / count / op_at / impact_at / resolve / result
 *   lv_op_state_name
 *   （效果声明/决策表/四栏报告 9 个函数属 B7-a，在 test_effect.c 覆盖）
 *
 * 三条「日志是索引，不是事实」判据（§9.1）：
 *   A. 无 probe 回调 -> 必失败（E_INTERNAL），报告不得是「通过」；
 *   B. 每条索引都调一次 probe：调用数 == 条目数 == expected == checked，
 *      顺序与 op_id 一一对应，user 指针原样传递；
 *   C. 恢复只读：恢复前后条数 / END 标记 / op_id 指针 / 效果快照 / arena 用量
 *      全部不变；连续两次恢复读数完全相同。裁定 D-020 把「只读」从承诺升级为
 *      校验：恢复结束重读 lv_journal_count，与 expected 不一致 -> E_INTERNAL。
 *
 * 裁定 D-019：错误码与报告是两条信息通路，任何 return E_* 的分支都不得让报告
 *   投影为 LEGAL（空日志 + probe==NULL 记一条 unknown -> UNDECIDABLE；漂移记
 *   failures -> PROBLEM）。
 *
 * 四态分派与三态投影（§9.2 / §13.0 / §13.1 / I-R1 / I-R3 / 裁定 D-018）：
 *   DONE / NOT_STARTED -> passes；HALF -> failures（还有收尾工作没做，
 *   不是通过）；UNKNOWN -> unknowns；闭集外 -> unknowns + E_INTERNAL。
 *   checked == expected 恒成立；expected=0 时 LEGAL 合法；UNKNOWN 不得降格
 *   为失败（project == UNDECIDABLE 而不是 PROBLEM）；全 HALF 必须投影
 *   PROBLEM（否则是 §13.10 第 2 类假绿：把非空当空）。
 *
 * 待定清单（§9.5 / §9.6 / §9.7）：
 *   唯一来源 = REC_PENDING：用 2x2 四格驱动验证只有右下角进清单；
 *   缺 impact（0）必拒绝 E_OUT_OF_SCOPE 且不静默跳过；resolution 三值闭集；
 *   回填未知 op_id -> E_STALE_HANDLE；查询未知 op_id -> RES__COUNT 哨兵。
 *
 * 内部诊断面（见 src/kernel/journal.c 末尾；B1 先例：测试以 extern 声明使用，
 * 不是 ABI 面）：lv_journal_task_id。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern const char *lv_journal_task_id(const lv_journal *j);

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                          #cond);                                            \
        }                                                                    \
    } while (0)

#define CHECK_ERR(expr, want)                                                \
    do {                                                                     \
        lv_err got_ = (expr);                                                \
        g_checks++;                                                          \
        if (got_ != (want)) {                                                \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s -> %s, want %s\n",          \
                          __FILE__, __LINE__, #expr, lv_err_name(got_),       \
                          lv_err_name(want));                                \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------------ 工具 */

#define PROBE_MAX 16u

typedef struct {
    lv_op_state states[PROBE_MAX];
    uint32_t    n; /* 前 n 条按 states[i] 返回，其余 OP_UNKNOWN */
    uint32_t    calls;
    const char *seen[PROBE_MAX];
    void       *want_user;
    bool        user_mismatch;
} probe_ctx;

static void probe_init(probe_ctx *c, void *want_user)
{
    (void)memset(c, 0, sizeof *c);
    c->want_user = want_user;
}

static void probe_plan(probe_ctx *c, const lv_op_state *states, uint32_t n)
{
    uint32_t i;

    (void)memset(c, 0, sizeof *c);
    for (i = 0u; i < n && i < PROBE_MAX; ++i) {
        c->states[i] = states[i];
    }
    c->n = n;
}

/* probe 回调：只返回测试脚本安排的读数；把收到的 op_id 与 user 留给断言。 */
static lv_op_state probe_run(const char *op_id, void *user)
{
    probe_ctx *c = (probe_ctx *)user;
    lv_op_state st;

    if (c == NULL) {
        return OP_UNKNOWN;
    }
    if (c->want_user != NULL && user != c->want_user) {
        c->user_mismatch = true;
    }
    if (c->calls < PROBE_MAX) {
        c->seen[c->calls] = op_id;
    }
    st = (c->calls < c->n) ? c->states[c->calls] : OP_UNKNOWN;
    ++c->calls;
    return st;
}

static lv_arena *mk_arena(void)
{
    lv_arena *a = lv_arena_create(1u << 20);

    CHECK(a != NULL);
    return a;
}

/* 合法效果声明（经 lv_effect_validate 的注册门；13130ee 后两个处置槽）：
 *   界内 -> has_undo_proof = true 且 has_compensation = false；
 *   界外 -> has_compensation = true 且 has_undo_proof = false（R2 的两个字段）。 */
static lv_effect eff_in(lv_eff_kind k, bool queryable, bool idempotent, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind           = k;
    e.queryable      = queryable;
    e.idempotent     = idempotent;
    e.boundary       = BOUNDARY_IN;
    e.impact         = impact;
    e.has_undo_proof = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(lv_eff_kind k, bool queryable, bool idempotent, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind           = k;
    e.queryable      = queryable;
    e.idempotent     = idempotent;
    e.boundary       = BOUNDARY_OUT;
    e.impact         = impact;
    e.has_undo_proof = false;
    e.has_compensation = true;
    return e;
}

static bool eff_eq(const lv_effect *a, const lv_effect *b)
{
    return a != NULL && b != NULL
        && a->kind == b->kind
        && a->queryable == b->queryable
        && a->idempotent == b->idempotent
        && a->boundary == b->boundary
        && a->impact == b->impact
        && a->has_undo_proof == b->has_undo_proof
        && a->has_compensation == b->has_compensation;
}

static lv_journal *mk_journal(lv_arena *a, const char *task)
{
    lv_journal *j = lv_journal_open(a, task);

    CHECK(j != NULL);
    return j;
}

static void add_eff(lv_journal *j, const char *op, lv_effect e)
{
    CHECK_ERR(lv_journal_append(j, op, &e), LV_OK);
}

/* 报告读数：I-R3（checked == passes + failures + unknowns）。 */
static bool report_consistent(const lv_report *r)
{
    return r->checked == r->passes + r->failures + r->unknowns;
}

/* 先写成一个已知读数，防「未初始化」干扰断言。 */
static void report_reset(lv_report *r)
{
    lv_report_init(r, 0u);
}

/* ------------------------------------------------------------------ 日志：创建/追加 */

static void test_journal_open_validation(void)
{
    lv_arena   *a = mk_arena();
    lv_arena   *tiny;
    lv_journal *j;
    char        buf[32];

    CHECK(lv_journal_open(NULL, "task") == NULL);
    CHECK(lv_journal_open(a, NULL) == NULL);
    CHECK(lv_journal_open(a, "") == NULL);

    /* arena 不足 -> NULL（不是「半成品对象」） */
    tiny = lv_arena_create(0u);
    CHECK(tiny != NULL);
    CHECK(lv_journal_open(tiny, "task") == NULL);
    lv_arena_destroy(tiny);

    j = lv_journal_open(a, "task.open");
    CHECK(j != NULL);
    CHECK(lv_journal_count(j) == 0u);
    CHECK(!lv_journal_has_end(j));
    CHECK(lv_journal_op_at(j, 0u) == NULL);
    CHECK(lv_journal_op_at(j, 1u) == NULL);
    CHECK(lv_journal_effect_at(j, 0u) == NULL);
    CHECK(strcmp(lv_journal_task_id(j), "task.open") == 0);

    /* task_id 是 arena 拷贝：调用方缓冲后续改动不影响日志身份 */
    (void)strncpy(buf, "task.dup", sizeof buf - 1u);
    buf[sizeof buf - 1u] = '\0';
    {
        lv_journal *j2 = lv_journal_open(a, buf);

        CHECK(j2 != NULL);
        buf[0] = 'X';
        CHECK(strcmp(lv_journal_task_id(j2), "task.dup") == 0);
    }
    lv_arena_destroy(a);
}

static void test_append_and_observers(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.append");
    lv_effect   e0 = eff_in(EFF_ATOMIC_REPLACE, true, true, 11u);
    lv_effect   e1 = eff_out(EFF_NET, false, false, 12u);
    lv_effect   e2 = eff_in(EFF_FILE_WRITE, true, false, 13u);
    lv_effect   e2_orig = e2;
    char        name[32];

    CHECK_ERR(lv_journal_append(j, "op.0", &e0), LV_OK);
    CHECK(lv_journal_count(j) == 1u);
    CHECK(strcmp(lv_journal_op_at(j, 0u), "op.0") == 0);
    CHECK(eff_eq(lv_journal_effect_at(j, 0u), &e0));

    /* op_id 是 arena 拷贝：调用方缓冲改动不影响索引 */
    (void)strncpy(name, "op.keep", sizeof name - 1u);
    name[sizeof name - 1u] = '\0';
    CHECK_ERR(lv_journal_append(j, name, &e1), LV_OK);
    name[0] = 'Z';
    CHECK(strcmp(lv_journal_op_at(j, 1u), "op.keep") == 0);

    /* 效果声明是 append 时的快照：调用方之后改自己的 effect 不影响日志 */
    CHECK_ERR(lv_journal_append(j, "op.2", &e2), LV_OK);
    e2.impact = 999u;
    e2.queryable = false;
    CHECK(eff_eq(lv_journal_effect_at(j, 2u), &e2_orig));

    CHECK(lv_journal_count(j) == 3u);
    CHECK(lv_journal_effect_at(j, 3u) == NULL);

    /* 非法入参：不崩溃、不落条目 */
    CHECK_ERR(lv_journal_append(NULL, "op.x", &e0), E_INTERNAL);
    CHECK_ERR(lv_journal_append(j, NULL, &e0), E_INTERNAL);
    CHECK_ERR(lv_journal_append(j, "op.x", NULL), E_INTERNAL);
    CHECK_ERR(lv_journal_append(j, "", &e0), E_INTERNAL);
    CHECK(lv_journal_count(j) == 3u);
    lv_arena_destroy(a);
}

/* append 是效果发生前的登记点（§9.4 / I0）：非法效果声明一律不落日志。 */
static void test_append_registration_gate(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.gate");
    lv_effect   good = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    lv_effect   bad_kind = eff_in(EFF_NET, true, true, 1u);
    lv_effect   bad_boundary = eff_in(EFF_NET, true, true, 1u);
    lv_effect   out_with_proof = eff_out(EFF_NET, false, false, 1u);
    lv_effect   out_without_comp = eff_out(EFF_NET, false, false, 1u);
    lv_effect   in_without_proof = eff_in(EFF_MEMORY, true, true, 1u);
    lv_effect   in_with_comp = eff_in(EFF_MEMORY, true, true, 1u);

    bad_kind.kind = (lv_eff_kind)99;
    bad_boundary.boundary = (lv_boundary)7;
    /* 每个越界样例会「只违反一条规则」（其余槽合法），避免一个字段同时触发两条判据 */
    out_with_proof.has_undo_proof = true;       /* OUT + undo 证据（comp 合法）-> R2 */
    out_without_comp.has_compensation = false;  /* OUT + 无 compensation -> R2 反向 */
    in_without_proof.has_undo_proof = false;    /* IN + 无 undo 证据（comp 合法）-> R3 */
    in_with_comp.has_compensation = true;       /* IN + 带 compensation -> 补偿混入界内 */

    CHECK_ERR(lv_journal_append(j, "op.badkind", &bad_kind), E_INTERNAL);
    CHECK_ERR(lv_journal_append(j, "op.badboundary", &bad_boundary), E_INTERNAL);
    CHECK_ERR(lv_journal_append(j, "op.outproof", &out_with_proof), E_OUT_OF_SCOPE);
    CHECK_ERR(lv_journal_append(j, "op.outnocomp", &out_without_comp), E_OUT_OF_SCOPE);
    CHECK_ERR(lv_journal_append(j, "op.inproof", &in_without_proof), E_OUT_OF_SCOPE);
    CHECK_ERR(lv_journal_append(j, "op.incomp", &in_with_comp), E_OUT_OF_SCOPE);
    CHECK(lv_journal_count(j) == 0u);

    /* 对照组：合法声明必须能登记（否则上四条是「恒拒绝」） */
    CHECK_ERR(lv_journal_append(j, "op.good", &good), LV_OK);
    CHECK(lv_journal_count(j) == 1u);
    lv_arena_destroy(a);
}

static void test_end_semantics(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.end");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 5u);

    add_eff(j, "op.0", e);
    add_eff(j, "op.1", e);
    CHECK(!lv_journal_has_end(j));

    CHECK_ERR(lv_journal_end(j), LV_OK);
    CHECK(lv_journal_has_end(j));
    CHECK(lv_journal_count(j) == 2u); /* END 是标记不是条目 */

    /* 幂等：重复收尾不制造假故障、不改变任何读数 */
    CHECK_ERR(lv_journal_end(j), LV_OK);
    CHECK(lv_journal_has_end(j));
    CHECK(lv_journal_count(j) == 2u);
    CHECK(lv_journal_op_at(j, 2u) == NULL);

    /* END 之后追加：任务已封存，追加会静默逃过恢复（恢复定位不看有 END 的任务） */
    CHECK_ERR(lv_journal_append(j, "op.late", &e), E_NOT_READY);
    CHECK(lv_journal_count(j) == 2u);

    /* NULL 观测面：无错误通道的接口不崩溃、不冒名 */
    CHECK_ERR(lv_journal_end(NULL), E_INTERNAL);
    CHECK(!lv_journal_has_end(NULL));
    CHECK(lv_journal_count(NULL) == 0u);
    CHECK(lv_journal_op_at(NULL, 0u) == NULL);
    CHECK(lv_journal_effect_at(NULL, 0u) == NULL);
    CHECK(lv_journal_task_id(NULL) == NULL);
    lv_arena_destroy(a);
}

static void test_append_many_chunks(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.chunks");
    char        op[32];
    char        want[32];
    uint32_t    i;

    /* 跨 LV_JOURNAL_CHUNK（64）块的顺序性：150 > 2*64 */
    for (i = 0u; i < 150u; ++i) {
        lv_effect e = eff_in(EFF_ATOMIC_REPLACE, true, true, i + 1u);

        (void)snprintf(op, sizeof op, "op.%03u", (unsigned)i);
        CHECK_ERR(lv_journal_append(j, op, &e), LV_OK);
    }
    CHECK(lv_journal_count(j) == 150u);
    for (i = 0u; i < 150u; ++i) {
        (void)snprintf(want, sizeof want, "op.%03u", (unsigned)i);
        CHECK(lv_journal_op_at(j, i) != NULL);
        CHECK(strcmp(lv_journal_op_at(j, i), want) == 0);
    }
    CHECK(lv_journal_op_at(j, 150u) == NULL);
    CHECK(lv_journal_effect_at(j, 149u) != NULL);
    lv_arena_destroy(a);
}

static void test_arena_exhaustion_atomic(void)
{
    lv_arena   *m = mk_arena();
    lv_journal *jm = mk_journal(m, "task.full");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 5u);
    size_t      open_bytes;
    size_t      one_entry_bytes;
    lv_arena   *b;
    lv_journal *j2;

    /* 1) 恰好够 open：append 的第一笔分配失败 -> E_ARENA_FULL，条目不可见 */
    open_bytes = lv_arena_used(m);
    b = lv_arena_create(open_bytes);
    CHECK(b != NULL);
    j2 = lv_journal_open(b, "task.full");
    CHECK(j2 != NULL);
    CHECK_ERR(lv_journal_append(j2, "op.x", &e), E_ARENA_FULL);
    CHECK(lv_journal_count(j2) == 0u);
    CHECK(lv_journal_op_at(j2, 0u) == NULL);
    lv_arena_destroy(b);

    /* 2) 恰好够 open + 一条短条目：第二条串放不下 -> E_ARENA_FULL，前缀不变 */
    add_eff(jm, "a", e);
    one_entry_bytes = lv_arena_used(m);
    b = lv_arena_create(one_entry_bytes);
    CHECK(b != NULL);
    j2 = lv_journal_open(b, "task.full");
    CHECK(j2 != NULL);
    CHECK_ERR(lv_journal_append(j2, "a", &e), LV_OK);
    CHECK_ERR(lv_journal_append(j2, "bb", &e), E_ARENA_FULL);
    CHECK(lv_journal_count(j2) == 1u);
    CHECK(strcmp(lv_journal_op_at(j2, 0u), "a") == 0);

    /* arena 不可回收：容量耗尽后同一对象也无法再追加（显式失败，不静默截断） */
    CHECK_ERR(lv_journal_append(j2, "c", &e), E_ARENA_FULL);
    CHECK(lv_journal_count(j2) == 1u);
    lv_arena_destroy(b);
    lv_arena_destroy(m);
}

/* ------------------------------------------------------------------ 恢复 */

static void test_recover_requires_probe(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.noprobe");
    lv_effect   e0 = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    lv_effect   e1 = eff_out(EFF_NET, false, false, 2u);
    probe_ctx   ctx;
    lv_report   r;

    add_eff(j, "op.0", e0);
    add_eff(j, "op.1", e1);
    probe_init(&ctx, NULL);

    /* 1) probe == NULL：日志不能判事实 -> 无法完成恢复；报告不得落在「通过」上 */
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, NULL, NULL, &r), E_INTERNAL);
    CHECK(r.expected == 2u);
    CHECK(r.checked == 0u);
    CHECK(report_consistent(&r));
    CHECK(lv_report_project(&r) == TRI_PROBLEM); /* expected 非零 + checked 零 -> 失败 */

    /* 2) journal == NULL：输入缺失 -> 无法判定，不静默通过 */
    report_reset(&r);
    CHECK_ERR(lv_recover(a, NULL, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(lv_report_project(&r) == TRI_UNDECIDABLE);

    /* 3) rpt == NULL：显式报错，不崩溃；参数校验先于探测 */
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, NULL), E_INTERNAL);
    CHECK(ctx.calls == 0u);

    /* 4) arena == NULL：非法入参 */
    report_reset(&r);
    CHECK_ERR(lv_recover(NULL, j, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(lv_report_project(&r) == TRI_PROBLEM);

    lv_arena_destroy(a);
}

static void test_recover_zero_entry_and_end(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *empty = mk_journal(a, "task.empty");
    lv_journal *ended = mk_journal(a, "task.ended");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 3u);
    probe_ctx   ctx;
    lv_report   r;

    /* 无 END 的空日志：expected=0 -> LEGAL（§13.1 例外） */
    probe_init(&ctx, NULL);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, empty, probe_run, &ctx, &r), LV_OK);
    CHECK(r.expected == 0u);
    CHECK(r.checked == 0u);
    CHECK(ctx.calls == 0u);
    CHECK(lv_report_project(&r) == TRI_LEGAL);

    /* 有 END 的日志：工作集为空（D-016）-> 不调 probe，expected=0，LEGAL */
    add_eff(ended, "op.0", e);
    add_eff(ended, "op.1", e);
    CHECK_ERR(lv_journal_end(ended), LV_OK);
    probe_init(&ctx, NULL);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, ended, probe_run, &ctx, &r), LV_OK);
    CHECK(ctx.calls == 0u);
    CHECK(r.expected == 0u);
    CHECK(r.checked == 0u);
    CHECK(lv_report_project(&r) == TRI_LEGAL);

    /* 但「必须接收 probe 回调」是结构要求：连 END 日志也不接受 NULL probe */
    report_reset(&r);
    CHECK_ERR(lv_recover(a, ended, NULL, NULL, &r), E_INTERNAL);
    CHECK(lv_report_project(&r) != TRI_LEGAL);

    lv_arena_destroy(a);
}

static void test_recover_four_state_dispatch(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.four");
    lv_effect   e0 = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);  /* REC_ANY */
    lv_effect   e1 = eff_in(EFF_FILE_WRITE, true, false, 2u);     /* REC_QUERY_FIX */
    lv_effect   e2 = eff_out(EFF_NET, false, true, 3u);           /* REC_REPLAY */
    lv_effect   e3 = eff_in(EFF_ATOMIC_REPLACE, true, true, 4u);  /* REC_ANY */
    const lv_op_state mixed[4] = {OP_DONE, OP_NOT_STARTED, OP_HALF, OP_UNKNOWN};
    const lv_op_state unknowns[4] = {OP_UNKNOWN, OP_UNKNOWN, OP_UNKNOWN, OP_UNKNOWN};
    const lv_op_state dones[4] = {OP_DONE, OP_DONE, OP_DONE, OP_DONE};
    probe_ctx   ctx;
    lv_report   r;
    uint32_t    i;

    add_eff(j, "op.0", e0);
    add_eff(j, "op.1", e1);
    add_eff(j, "op.2", e2);
    add_eff(j, "op.3", e3);

    /* DONE / NOT_STARTED -> passes；HALF -> failures（D-018）；UNKNOWN -> unknowns */
    probe_plan(&ctx, mixed, 4u);
    ctx.want_user = &ctx;
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(ctx.calls == 4u);
    CHECK(!ctx.user_mismatch);
    for (i = 0u; i < 4u; ++i) {
        CHECK(ctx.seen[i] != NULL);
        CHECK(ctx.seen[i] == lv_journal_op_at(j, i)); /* 逐条、按序 */
    }
    CHECK(r.expected == 4u);
    CHECK(r.checked == 4u);
    CHECK(r.passes == 2u);
    CHECK(r.failures == 1u);   /* HALF -> failures（D-018） */
    CHECK(r.unknowns == 1u);
    CHECK(r.warnings == 0u);
    CHECK(report_consistent(&r));
    CHECK(lv_report_project(&r) == TRI_PROBLEM); /* 确定的问题（HALF）支配不确定 */

    /* 全 DONE：能确定时必须确定 -> LEGAL */
    probe_plan(&ctx, dones, 4u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(r.checked == 4u);
    CHECK(r.unknowns == 0u);
    CHECK(r.failures == 0u);
    CHECK(lv_report_project(&r) == TRI_LEGAL);

    /* 全 UNKNOWN：unknowns 4、failures 0（不降格） */
    probe_plan(&ctx, unknowns, 4u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(r.unknowns == 4u);
    CHECK(r.failures == 0u);
    CHECK(r.checked == 4u);
    CHECK(lv_report_project(&r) == TRI_UNDECIDABLE);

    lv_arena_destroy(a);
}

/* 裁定 D-018：HALF 是「还有收尾工作没做」，不是通过。
 * 反例（§13.10 第 2 类假绿：把非空当空）：5 条 HALF、零 unknown 若投影 LEGAL，
 * 等于宣布「恢复完成」而实际有 5 个半成品没收尾。 */
static void test_recover_half_is_failure(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.half");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    const lv_op_state half[5] = {OP_HALF, OP_HALF, OP_HALF, OP_HALF, OP_HALF};
    const lv_op_state dones[5] = {OP_DONE, OP_DONE, OP_DONE, OP_DONE, OP_DONE};
    probe_ctx   ctx;
    lv_report   r;
    uint32_t    i;

    for (i = 0u; i < 5u; ++i) {
        char op[16];

        (void)snprintf(op, sizeof op, "op.%u", (unsigned)i);
        add_eff(j, op, e);
    }

    probe_plan(&ctx, half, 5u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(r.expected == 5u);
    CHECK(r.checked == 5u);
    CHECK(r.passes == 0u);
    CHECK(r.failures == 5u);   /* D-018：HALF -> failures */
    CHECK(r.unknowns == 0u);
    CHECK(report_consistent(&r));
    CHECK(lv_report_project(&r) == TRI_PROBLEM); /* 不得 LEGAL（假绿） */

    /* 对照组：全 DONE 必须 LEGAL（能确定时必须确定，不是无脑 PROBLEM） */
    probe_plan(&ctx, dones, 5u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(r.failures == 0u);
    CHECK(lv_report_project(&r) == TRI_LEGAL);

    lv_arena_destroy(a);
}

static void test_recover_illegal_probe_state(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.illegal");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 6u);
    lv_journal *one = mk_journal(a, "task.illegal2");
    lv_op_state bad[3];
    lv_op_state count_state[1];
    probe_ctx   ctx;
    lv_report   r;

    add_eff(j, "op.0", e);
    add_eff(j, "op.1", e);
    add_eff(j, "op.2", e);

    /* probe 返回闭集外造型（7）：不当确定状态、不降格为失败 -> unknowns + E_INTERNAL */
    bad[0] = OP_DONE;
    bad[1] = (lv_op_state)7;
    bad[2] = OP_DONE;
    probe_plan(&ctx, bad, 3u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(r.checked == 3u);
    CHECK(r.unknowns == 1u);
    CHECK(r.failures == 0u);
    CHECK(lv_report_project(&r) == TRI_UNDECIDABLE);

    /* OP_STATE__COUNT 同样是闭集外造型 */
    add_eff(one, "op.x", e);
    count_state[0] = OP_STATE__COUNT;
    probe_plan(&ctx, count_state, 1u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, one, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(r.unknowns == 1u);
    CHECK(r.failures == 0u);

    lv_arena_destroy(a);
}

static void test_recover_pending_warning(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.pending-warn");
    lv_effect   pending = eff_out(EFF_NET, false, false, 9u); /* REC_PENDING */
    lv_effect   any = eff_in(EFF_ATOMIC_REPLACE, true, true, 10u);
    const lv_op_state states[2] = {OP_UNKNOWN, OP_DONE};
    probe_ctx   ctx;
    lv_report   r;

    add_eff(j, "op.pending", pending);
    add_eff(j, "op.any", any);

    probe_plan(&ctx, states, 2u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(r.checked == 2u);
    CHECK(r.unknowns == 1u);
    CHECK(r.passes == 1u);
    CHECK(r.failures == 0u);
    CHECK(r.warnings == 1u); /* REC_PENDING 留痕：警告不改变三态 */
    CHECK(lv_report_project(&r) == TRI_UNDECIDABLE);
    lv_arena_destroy(a);
}

static void test_recover_readonly(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *j = mk_journal(a, "task.ro");
    lv_effect   e0 = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    lv_effect   e1 = eff_out(EFF_NET, false, false, 2u);
    lv_effect   e2 = eff_in(EFF_FILE_WRITE, true, false, 3u);
    const char *before_id[3];
    lv_effect   before_eff[3];
    size_t      before_used;
    uint32_t    i;
    const lv_op_state states[3] = {OP_DONE, OP_UNKNOWN, OP_HALF};
    probe_ctx   ctx;
    lv_report   r1;
    lv_report   r2;

    add_eff(j, "op.0", e0);
    add_eff(j, "op.1", e1);
    add_eff(j, "op.2", e2);
    for (i = 0u; i < 3u; ++i) {
        before_id[i] = lv_journal_op_at(j, i);
        (void)memcpy(&before_eff[i], lv_journal_effect_at(j, i), sizeof(lv_effect));
    }
    before_used = lv_arena_used(a);

    probe_plan(&ctx, states, 3u);
    report_reset(&r1);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r1), LV_OK);

    /* 不移动 / 不删除 / 不追加条目 */
    CHECK(lv_journal_count(j) == 3u);
    CHECK(!lv_journal_has_end(j));
    CHECK(strcmp(lv_journal_task_id(j), "task.ro") == 0);
    for (i = 0u; i < 3u; ++i) {
        CHECK(lv_journal_op_at(j, i) == before_id[i]);
        CHECK(eff_eq(lv_journal_effect_at(j, i), &before_eff[i]));
    }
    /* 恢复零分配：arena 用量不变 */
    CHECK(lv_arena_used(a) == before_used);

    /* 再恢复一次：读数完全相同（只读 + 可重复） */
    probe_plan(&ctx, states, 3u);
    report_reset(&r2);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r2), LV_OK);
    CHECK(r2.expected == r1.expected);
    CHECK(r2.checked == r1.checked);
    CHECK(r2.passes == r1.passes);
    CHECK(r2.failures == r1.failures);
    CHECK(r2.unknowns == r1.unknowns);
    CHECK(r2.warnings == r1.warnings);
    CHECK(lv_arena_used(a) == before_used);
    lv_arena_destroy(a);
}

/* 裁定 D-019：错误返回不得留下投影为 LEGAL 的报告（U-2 / U-3）。
 * 错误码与报告是两条信息通路；任何 return E_* 的分支都必须让报告投影非 LEGAL。 */
static void test_recover_error_never_legal(void)
{
    lv_arena   *a = mk_arena();
    lv_journal *empty = mk_journal(a, "task.err-empty");
    lv_journal *two = mk_journal(a, "task.err-two");
    lv_journal *bad = mk_journal(a, "task.err-bad");
    lv_effect   e = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    lv_op_state illegal[1];
    probe_ctx   ctx;
    lv_report   r;
    lv_tri      v;

    add_eff(two, "op.0", e);
    add_eff(two, "op.1", e);
    add_eff(bad, "op.x", e);

    /* U-2：空日志 + probe==NULL：E_INTERNAL 且报告不得是 LEGAL（输入缺失 -> UNDECIDABLE） */
    report_reset(&r);
    CHECK_ERR(lv_recover(a, empty, NULL, NULL, &r), E_INTERNAL);
    v = lv_report_project(&r);
    CHECK(v != TRI_LEGAL);
    CHECK(v == TRI_UNDECIDABLE);
    CHECK(r.expected == 0u);
    CHECK(r.unknowns == 1u); /* 输入缺失记一条 unknown */
    CHECK(report_consistent(&r));

    /* 非空日志 + probe==NULL：expected=索引数、checked=0 -> PROBLEM（仍非 LEGAL） */
    report_reset(&r);
    CHECK_ERR(lv_recover(a, two, NULL, NULL, &r), E_INTERNAL);
    v = lv_report_project(&r);
    CHECK(v != TRI_LEGAL);
    CHECK(v == TRI_PROBLEM);
    CHECK(r.expected == 2u);
    CHECK(r.checked == 0u);

    /* 日志不可用 + 合法 probe：输入缺失 -> UNDECIDABLE（不得 LEGAL） */
    probe_init(&ctx, NULL);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, NULL, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(lv_report_project(&r) == TRI_UNDECIDABLE);

    /* probe 返回闭集外造型：E_INTERNAL 且 unknown 非空 -> 不得 LEGAL */
    illegal[0] = (lv_op_state)7;
    probe_plan(&ctx, illegal, 1u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, bad, probe_run, &ctx, &r), E_INTERNAL);
    CHECK(lv_report_project(&r) != TRI_LEGAL);
    CHECK(r.unknowns == 1u);

    /* 对照组：空日志 + 合法 probe 是成功路径，expected=0 -> LEGAL 合法
     * （不得为了满足 D-019 而把「无事可做」也判成非 LEGAL） */
    probe_init(&ctx, NULL);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, empty, probe_run, &ctx, &r), LV_OK);
    CHECK(lv_report_project(&r) == TRI_LEGAL);
    CHECK(r.expected == 0u);
    CHECK(r.checked == 0u);

    lv_arena_destroy(a);
}

/* -------- 裁定 D-020：恢复结束校验日志条目数（probe 期间改日志必须被检出） -------- */

typedef struct {
    lv_journal *j;
    lv_effect   e;
    uint32_t    calls;
    bool        mutate;
} mut_probe_ctx;

static lv_op_state probe_mutating(const char *op_id, void *user)
{
    mut_probe_ctx *c = (mut_probe_ctx *)user;

    (void)op_id;
    if (c->mutate && c->calls == 0u) {
        (void)lv_journal_append(c->j, "op.late", &c->e); /* 恢复期间改日志（U-4） */
    }
    ++c->calls;
    return OP_DONE;
}

static void test_recover_detects_probe_mutation(void)
{
    lv_arena     *a = mk_arena();
    lv_journal   *j = mk_journal(a, "task.mut");
    lv_journal   *k = mk_journal(a, "task.mut-control");
    lv_effect     e = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    mut_probe_ctx mc;
    lv_report     r;

    add_eff(j, "op.0", e);
    add_eff(k, "op.0", e);

    /* U-4：probe 回调里 append 一条 -> 恢复后 count != expected -> E_INTERNAL，
     * 且报告不得投影 LEGAL（D-019 与 D-020 合起来堵住「被污染的恢复报成功」）。 */
    mc.j = j;
    mc.e = e;
    mc.calls = 0u;
    mc.mutate = true;
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_mutating, &mc, &r), E_INTERNAL);
    CHECK(lv_journal_count(j) == 2u); /* 改动确实发生（构造有效，不是空转） */
    CHECK(r.expected == 1u);
    CHECK(r.failures >= 1u);
    CHECK(lv_report_project(&r) != TRI_LEGAL);
    CHECK(lv_report_project(&r) == TRI_PROBLEM);

    /* 对照组：不改日志的 probe -> LV_OK，报告 LEGAL */
    mc.j = k;
    mc.e = e;
    mc.calls = 0u;
    mc.mutate = false;
    report_reset(&r);
    CHECK_ERR(lv_recover(a, k, probe_mutating, &mc, &r), LV_OK);
    CHECK(r.expected == 1u);
    CHECK(r.checked == 1u);
    CHECK(lv_report_project(&r) == TRI_LEGAL);
    CHECK(lv_journal_count(k) == 1u);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 待定清单 */

static void test_unresolved_create_validation(void)
{
    lv_arena      *a = mk_arena();
    lv_arena      *tiny;
    lv_unresolved *u;

    CHECK(lv_unresolved_create(NULL, 4u) == NULL);
    CHECK(lv_unresolved_create(a, 0u) == NULL);
    CHECK(lv_unresolved_create(a, 0xFFFFFu + 1u) == NULL); /* 容量上限口径（G27） */

    tiny = lv_arena_create(0u);
    CHECK(tiny != NULL);
    CHECK(lv_unresolved_create(tiny, 4u) == NULL);
    lv_arena_destroy(tiny);

    u = lv_unresolved_create(a, 3u);
    CHECK(u != NULL);
    CHECK(lv_unresolved_count(u) == 0u);
    CHECK(lv_unresolved_op_at(u, 0u) == NULL);
    CHECK(lv_unresolved_impact_at(u, 0u) == 0u);

    /* NULL 观测面：无错误通道的接口不崩溃、不冒名 */
    CHECK(lv_unresolved_count(NULL) == 0u);
    CHECK(lv_unresolved_op_at(NULL, 0u) == NULL);
    CHECK(lv_unresolved_impact_at(NULL, 0u) == 0u);
    lv_arena_destroy(a);
}

static void test_unresolved_add_and_observers(void)
{
    lv_arena      *a = mk_arena();
    lv_unresolved *u = lv_unresolved_create(a, 4u);
    char           name[16];

    CHECK(u != NULL);
    CHECK_ERR(lv_unresolved_add(NULL, "op.a", 1u), E_INTERNAL);
    CHECK_ERR(lv_unresolved_add(u, NULL, 1u), E_INTERNAL);
    CHECK_ERR(lv_unresolved_add(u, "", 1u), E_INTERNAL);

    /* 缺 impact（0 = 未声明）：E_OUT_OF_SCOPE，且不入清单 */
    CHECK_ERR(lv_unresolved_add(u, "op.zero", 0u), E_OUT_OF_SCOPE);
    CHECK(lv_unresolved_count(u) == 0u);

    CHECK_ERR(lv_unresolved_add(u, "op.a", 7u), LV_OK);
    CHECK_ERR(lv_unresolved_add(u, "op.b", 8u), LV_OK);
    CHECK(lv_unresolved_count(u) == 2u);
    CHECK(strcmp(lv_unresolved_op_at(u, 0u), "op.a") == 0);
    CHECK(strcmp(lv_unresolved_op_at(u, 1u), "op.b") == 0);
    CHECK(lv_unresolved_impact_at(u, 0u) == 7u);
    CHECK(lv_unresolved_impact_at(u, 1u) == 8u);
    CHECK(lv_unresolved_result(u, "op.a") == RES_UNKNOWN); /* 初始：外部尚未处理 */

    /* op_id 是 arena 拷贝 */
    (void)strncpy(name, "op.c", sizeof name - 1u);
    name[sizeof name - 1u] = '\0';
    CHECK_ERR(lv_unresolved_add(u, name, 9u), LV_OK);
    name[0] = 'Z';
    CHECK(strcmp(lv_unresolved_op_at(u, 2u), "op.c") == 0);

    /* op_id 是键：重复添加拒绝，清单不变 */
    CHECK_ERR(lv_unresolved_add(u, "op.a", 9u), E_INTERNAL);
    CHECK(lv_unresolved_count(u) == 3u);

    /* 容量满 -> E_ARENA_FULL（清单取自 arena）；已入清单条目不被淘汰 */
    CHECK_ERR(lv_unresolved_add(u, "op.d", 10u), LV_OK);
    CHECK_ERR(lv_unresolved_add(u, "op.e", 11u), E_ARENA_FULL);
    CHECK(lv_unresolved_count(u) == 4u);
    CHECK(strcmp(lv_unresolved_op_at(u, 3u), "op.d") == 0);
    CHECK(lv_unresolved_op_at(u, 4u) == NULL);
    lv_arena_destroy(a);
}

static void test_unresolved_resolve_semantics(void)
{
    lv_arena      *a = mk_arena();
    lv_unresolved *u = lv_unresolved_create(a, 4u);

    CHECK(u != NULL);
    CHECK_ERR(lv_unresolved_add(u, "op.a", 7u), LV_OK);
    CHECK_ERR(lv_unresolved_add(u, "op.b", 8u), LV_OK);

    /* 回填到不存在的条目：E_STALE_HANDLE，不创建 */
    CHECK_ERR(lv_unresolved_resolve(u, "op.nope", RES_COMMITTED), E_STALE_HANDLE);
    CHECK(lv_unresolved_count(u) == 2u);
    /* 查询不存在的条目：闭集外哨兵，不冒充 RES_UNKNOWN */
    CHECK(lv_unresolved_result(u, "op.nope") == RES__COUNT);

    CHECK_ERR(lv_unresolved_resolve(NULL, "op.a", RES_COMMITTED), E_INTERNAL);
    CHECK_ERR(lv_unresolved_resolve(u, NULL, RES_COMMITTED), E_INTERNAL);
    CHECK_ERR(lv_unresolved_resolve(u, "", RES_COMMITTED), E_INTERNAL);
    CHECK_ERR(lv_unresolved_resolve(u, "op.a", (lv_resolution)9), E_INTERNAL);
    CHECK_ERR(lv_unresolved_resolve(u, "op.a", RES__COUNT), E_INTERNAL);
    CHECK(lv_unresolved_result(u, "op.a") == RES_UNKNOWN);

    /* 三值闭集：逐个可回填；后写为准（外部可能先 unknown 后确定） */
    CHECK_ERR(lv_unresolved_resolve(u, "op.a", RES_ROLLED_BACK), LV_OK);
    CHECK(lv_unresolved_result(u, "op.a") == RES_ROLLED_BACK);
    CHECK_ERR(lv_unresolved_resolve(u, "op.a", RES_COMMITTED), LV_OK);
    CHECK(lv_unresolved_result(u, "op.a") == RES_COMMITTED);
    CHECK_ERR(lv_unresolved_resolve(u, "op.a", RES_UNKNOWN), LV_OK);
    CHECK(lv_unresolved_result(u, "op.a") == RES_UNKNOWN);
    /* 各条目独立 */
    CHECK(lv_unresolved_result(u, "op.b") == RES_UNKNOWN);

    CHECK(lv_unresolved_result(NULL, "op.a") == RES__COUNT);
    CHECK(lv_unresolved_result(u, NULL) == RES__COUNT);
    lv_arena_destroy(a);
}

/* 唯一来源 = REC_PENDING（§9.5 右下角）：用 2x2 四格各一条驱动验证。 */
static void test_pending_only_from_recovery_pending(void)
{
    lv_arena      *a = mk_arena();
    lv_journal    *j = mk_journal(a, "task.seed");
    lv_unresolved *u = lv_unresolved_create(a, 8u);

    /* 2x2 四格各一条 */
    add_eff(j, "op.any", eff_in(EFF_ATOMIC_REPLACE, true, true, 21u));   /* REC_ANY */
    add_eff(j, "op.query", eff_in(EFF_FILE_WRITE, true, false, 22u));    /* REC_QUERY_FIX */
    add_eff(j, "op.replay", eff_out(EFF_NET, false, true, 23u));         /* REC_REPLAY */
    add_eff(j, "op.pending", eff_out(EFF_NET, false, false, 24u));       /* REC_PENDING */

    CHECK(u != NULL);
    CHECK_ERR(lv_unresolved_seed(u, j), LV_OK);
    CHECK(lv_unresolved_count(u) == 1u);
    CHECK(strcmp(lv_unresolved_op_at(u, 0u), "op.pending") == 0);
    CHECK(lv_unresolved_impact_at(u, 0u) == 24u);
    CHECK(lv_unresolved_result(u, "op.pending") == RES_UNKNOWN);
    /* 其余三格不得进清单 */
    CHECK(lv_unresolved_result(u, "op.any") == RES__COUNT);
    CHECK(lv_unresolved_result(u, "op.query") == RES__COUNT);
    CHECK(lv_unresolved_result(u, "op.replay") == RES__COUNT);

    /* 重复播种：op_id 是键 -> E_INTERNAL，清单不重复计数 */
    CHECK_ERR(lv_unresolved_seed(u, j), E_INTERNAL);
    CHECK(lv_unresolved_count(u) == 1u);

    /* 参数非法 */
    CHECK_ERR(lv_unresolved_seed(NULL, j), E_INTERNAL);
    CHECK_ERR(lv_unresolved_seed(u, NULL), E_INTERNAL);
    lv_arena_destroy(a);
}

/* 裁定 D-022：END 日志与 recover 给出同一事实 —— seed 不注入任何条目。
 * 反例：同一份 END 日志 recover 说「工作集为空」而 seed 注入待定条目，
 * 外部处理者会看到「无待定」与「有待定」两种互相矛盾的结论。 */
static void test_seed_end_short_circuit(void)
{
    lv_arena      *a = mk_arena();
    lv_journal    *ended = mk_journal(a, "task.seed.end");
    lv_journal    *live = mk_journal(a, "task.seed.live");
    lv_unresolved *u = lv_unresolved_create(a, 4u);
    lv_unresolved *u2 = lv_unresolved_create(a, 4u);
    lv_effect      pending = eff_out(EFF_NET, false, false, 41u);

    add_eff(ended, "op.pending", pending);
    CHECK_ERR(lv_journal_end(ended), LV_OK);
    add_eff(live, "op.pending", pending);

    CHECK(u != NULL);
    CHECK(u2 != NULL);

    /* END 日志：LV_OK 且不注入（与 recover 的「工作集为空」同一事实） */
    CHECK_ERR(lv_unresolved_seed(u, ended), LV_OK);
    CHECK(lv_unresolved_count(u) == 0u);
    CHECK(lv_unresolved_result(u, "op.pending") == RES__COUNT);

    /* 对照组：同样的条目在非 END 日志上必须被注入（不得把一切 seed 都判空） */
    CHECK_ERR(lv_unresolved_seed(u2, live), LV_OK);
    CHECK(lv_unresolved_count(u2) == 1u);
    CHECK(strcmp(lv_unresolved_op_at(u2, 0u), "op.pending") == 0);
    CHECK(lv_unresolved_impact_at(u2, 0u) == 41u);
    lv_arena_destroy(a);
}

/* 缺 impact（0）：E_OUT_OF_SCOPE，且 seed 遇错立即返回、不静默跳过继续注入。 */
static void test_pending_rejects_missing_impact(void)
{
    lv_arena      *a = mk_arena();
    lv_journal    *bad_first = mk_journal(a, "task.badfirst");
    lv_journal    *good_first = mk_journal(a, "task.goodfirst");
    lv_unresolved *u = lv_unresolved_create(a, 4u);
    lv_unresolved *u2 = lv_unresolved_create(a, 4u);

    /* 坏条目在前：遇到它立即返回，后面的好条目也不得被注入 */
    add_eff(bad_first, "op.bad", eff_out(EFF_NET, false, false, 0u));
    add_eff(bad_first, "op.good", eff_out(EFF_NET, false, false, 31u));
    CHECK_ERR(lv_unresolved_seed(u, bad_first), E_OUT_OF_SCOPE);
    CHECK(lv_unresolved_count(u) == 0u);

    /* 好条目在前：先注入的保留（arena 不可回滚），坏条目处立即返回 */
    add_eff(good_first, "op.good1", eff_out(EFF_NET, false, false, 32u));
    add_eff(good_first, "op.bad", eff_out(EFF_NET, false, false, 0u));
    add_eff(good_first, "op.good2", eff_out(EFF_NET, false, false, 33u));
    CHECK_ERR(lv_unresolved_seed(u2, good_first), E_OUT_OF_SCOPE);
    CHECK(lv_unresolved_count(u2) == 1u);
    CHECK(strcmp(lv_unresolved_op_at(u2, 0u), "op.good1") == 0);
    CHECK(lv_unresolved_result(u2, "op.good2") == RES__COUNT);

    /* add 与 seed 同一码：缺 impact 是「声明不完整」的明确越界 */
    CHECK_ERR(lv_unresolved_add(u, "op.direct", 0u), E_OUT_OF_SCOPE);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 名称/分配 */

static void test_op_state_names(void)
{
    CHECK(strcmp(lv_op_state_name(OP_DONE), "OP_DONE") == 0);
    CHECK(strcmp(lv_op_state_name(OP_NOT_STARTED), "OP_NOT_STARTED") == 0);
    CHECK(strcmp(lv_op_state_name(OP_HALF), "OP_HALF") == 0);
    CHECK(strcmp(lv_op_state_name(OP_UNKNOWN), "OP_UNKNOWN") == 0);
    CHECK(lv_op_state_name(OP_DONE) != lv_op_state_name(OP_UNKNOWN));

    /* 闭集外造型：稳定哨兵串，非 NULL、不冒名四态之一 */
    CHECK(lv_op_state_name((lv_op_state)99) != NULL);
    CHECK(strcmp(lv_op_state_name((lv_op_state)99), "INVALID_OP_STATE") == 0);
    CHECK(strcmp(lv_op_state_name(OP_STATE__COUNT), "INVALID_OP_STATE") == 0);
}

/* 观测/恢复/回填路径零分配（热路径约束 §7.7）。 */
static void test_zero_alloc_observers(void)
{
    lv_arena      *a = mk_arena();
    lv_journal    *j = mk_journal(a, "task.alloc");
    lv_unresolved *u;
    lv_effect      e = eff_in(EFF_ATOMIC_REPLACE, true, true, 7u);
    const lv_op_state states[2] = {OP_DONE, OP_UNKNOWN};
    probe_ctx      ctx;
    lv_report      r;
    size_t         used;

    add_eff(j, "op.0", e);
    add_eff(j, "op.1", e);
    u = lv_unresolved_create(a, 4u);
    CHECK(u != NULL);
    CHECK_ERR(lv_unresolved_add(u, "op.p", 7u), LV_OK);

    used = lv_arena_used(a);
    CHECK(lv_journal_count(j) == 2u);
    CHECK(!lv_journal_has_end(j));
    CHECK(lv_journal_op_at(j, 0u) != NULL);
    CHECK(lv_journal_effect_at(j, 1u) != NULL);
    CHECK(strcmp(lv_journal_task_id(j), "task.alloc") == 0);
    CHECK(lv_unresolved_count(u) == 1u);
    CHECK(lv_unresolved_op_at(u, 0u) != NULL);
    CHECK(lv_unresolved_impact_at(u, 0u) == 7u);
    CHECK(lv_unresolved_result(u, "op.p") == RES_UNKNOWN);
    CHECK_ERR(lv_unresolved_resolve(u, "op.p", RES_ROLLED_BACK), LV_OK);
    CHECK(lv_arena_used(a) == used);

    /* 恢复本身零分配 */
    probe_plan(&ctx, states, 2u);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_run, &ctx, &r), LV_OK);
    CHECK(lv_arena_used(a) == used);
    lv_arena_destroy(a);
}

/* ======================================================================
 * T3 并发测试：每写入者子账（规格 §10.5 / D-025 分片所有权）
 *
 * 判据（派单「必须有的并发测试」第 1 条）：
 *   1. 8 个写入者各写 100 条 -> 总数**恰 800**（不是「接近」）；
 *   2. **无撕裂条目**：每条 op_id 串完整、效果声明快照逐字段与写入时一致；
 *   3. **归并读看到全部写入者**：lv_recover 的 expected == 800，且每条恰探一次；
 *   4. **结构**：归并顺序 = 每写入者一段连续（子账之间零共享写）。
 *
 * 反脆弱纪律（沿用 test_sync / test_registry）：等待有迭代上限，实现坏掉时报 FAIL
 * 不挂死；测试主线程建/拆日志，工作线程只调 API，跨线程计数走 lv_atomic_u32。
 * ====================================================================== */

#define JCONC_THREADS     8u
#define JCONC_PER_THREAD  100u
#define JCONC_TOTAL       (JCONC_THREADS * JCONC_PER_THREAD)
#define JCONC_SPIN_BUDGET 200000000u

static lv_atomic_u32 g_jconc_go;

static void jconc_gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < JCONC_SPIN_BUDGET; ++i) {
        if (lv_a32_load(&g_jconc_go) != 0u) {
            return;
        }
    }
}

static void jconc_op(char *buf, size_t cap, uint32_t tid, uint32_t i)
{
    (void)snprintf(buf, cap, "w%u-%u", (unsigned)tid, (unsigned)i);
}

/* 每条的内容都可独立验证：impact 编码 (tid, i)，queryable/idempotent 由 i 的两位导出。
 * 任何撕裂（半写）、错位、串改都会在下面的逐条复核里被抓到。 */
static lv_effect jconc_eff(uint32_t tid, uint32_t i)
{
    return eff_in(EFF_ATOMIC_REPLACE, (i & 1u) != 0u, (i & 2u) != 0u,
                  tid * JCONC_PER_THREAD + i + 1u);
}

typedef struct {
    lv_journal    *j;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *bad;
    uint32_t       tid;
} jconc_arg;

static void *jconc_worker(void *v)
{
    jconc_arg *a = (jconc_arg *)v;
    char       op[32];
    uint32_t   i;

    jconc_gate_wait();
    for (i = 0u; i < JCONC_PER_THREAD; ++i) {
        lv_effect e = jconc_eff(a->tid, i);

        jconc_op(op, sizeof op, a->tid, i);
        if (lv_journal_append(a->j, op, &e) == LV_OK) {
            (void)lv_a32_add(a->ok, 1u);
        } else {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    return NULL;
}

/* 解析 "w<tid>-<i>"；失败返回 false。 */
static bool jconc_parse(const char *op, uint32_t *tid_out, uint32_t *i_out)
{
    uint32_t v = 0u;
    size_t   k = 1u;

    if (op == NULL || op[0] != 'w') {
        return false;
    }
    if (op[k] < '0' || op[k] > '9') {
        return false;
    }
    while (op[k] >= '0' && op[k] <= '9') {
        v = v * 10u + (uint32_t)(op[k] - '0');
        ++k;
    }
    if (op[k] != '-') {
        return false;
    }
    ++k;
    if (op[k] < '0' || op[k] > '9') {
        return false;
    }
    *tid_out = v;
    v = 0u;
    while (op[k] >= '0' && op[k] <= '9') {
        v = v * 10u + (uint32_t)(op[k] - '0');
        ++k;
    }
    if (op[k] != '\0') {
        return false;
    }
    *i_out = v;
    return true;
}

/* 恢复用 probe：对每条都返回 OP_DONE，只累计调用数（证明「每条恰探一次」）。 */
static lv_op_state probe_all_done(const char *op_id, void *user)
{
    probe_ctx *c = (probe_ctx *)user;

    if (c != NULL) {
        if (c->calls < PROBE_MAX) {
            c->seen[c->calls] = op_id;
        }
        ++c->calls;
    }
    return OP_DONE;
}

static void test_journal_concurrent_writers(void)
{
    lv_arena     *a = mk_arena();
    lv_journal   *j = mk_journal(a, "task.conc");
    pthread_t     t[JCONC_THREADS];
    jconc_arg     args[JCONC_THREADS];
    lv_atomic_u32 ok;
    lv_atomic_u32 bad;
    uint8_t       seen[JCONC_THREADS][JCONC_PER_THREAD];
    probe_ctx     ctx;
    lv_report     r;
    uint32_t      made = 0u;
    uint32_t      ok_total = 0u;
    uint32_t      i;
    uint32_t      k;
    uint32_t      run_len = 0u;
    uint32_t      run_count = 0u;
    uint32_t      last_tid = UINT32_MAX;
    uint32_t      last_i = 0u;
    bool          bad_run = false;

    lv_a32_init(&g_jconc_go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(seen, 0, sizeof seen);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < JCONC_THREADS; ++i) {
        args[i].j = j;
        args[i].go = &g_jconc_go;
        args[i].ok = &ok;
        args[i].bad = &bad;
        args[i].tid = i;
    }
    for (i = 0u; i < JCONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, jconc_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK(made == JCONC_THREADS);
    lv_a32_store(&g_jconc_go, 1u); /* 同时起跑：把并发窗口拉到最大 */
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    /* 1) 总数**恰** 800：不是「接近」，也没有任何一条被丢/被覆盖 */
    CHECK(lv_a32_load(&bad) == 0u);
    ok_total = lv_a32_load(&ok);
    CHECK(ok_total == JCONC_TOTAL);
    CHECK(lv_journal_count(j) == JCONC_TOTAL);
    CHECK(!lv_journal_has_end(j));

    /* 2) 无撕裂：逐条复核串与效果快照；每条 (tid, i) 恰好出现一次。
     *    3) 结构：归并顺序 = 每写入者一段连续（子进程内子账的归并顺序）。 */
    for (k = 0u; k < JCONC_TOTAL; ++k) {
        const char      *op = lv_journal_op_at(j, k);
        const lv_effect *eff = lv_journal_effect_at(j, k);
        char             want[32];
        lv_effect        want_eff;
        uint32_t         tid = 0u;
        uint32_t         idx = 0u;

        CHECK(op != NULL);
        CHECK(eff != NULL);
        if (op == NULL || eff == NULL) {
            continue;
        }
        CHECK(jconc_parse(op, &tid, &idx));
        if (tid >= JCONC_THREADS || idx >= JCONC_PER_THREAD) {
            CHECK(false);
            continue;
        }
        jconc_op(want, sizeof want, tid, idx);
        CHECK(strcmp(op, want) == 0); /* 串完整（没有半写/串位） */
        want_eff = jconc_eff(tid, idx);
        CHECK(eff_eq(eff, &want_eff)); /* 效果快照逐字段一致 */
        CHECK(seen[tid][idx] == 0u);  /* 同一条不得出现两次 */
        seen[tid][idx] += 1u;

        if (tid != last_tid) {
            if (last_tid != UINT32_MAX) {
                CHECK(run_len == JCONC_PER_THREAD); /* 上一个写入者必须整段 100 条 */
                run_len = 0u;
            }
            run_count += 1u;
            last_tid = tid;
            if (idx != 0u) {
                bad_run = true; /* 每段必须从序号 0 开始 */
            }
        } else if (idx != last_i + 1u) {
            bad_run = true; /* 段内序号必须连续递增 */
        }
        last_i = idx;
        run_len += 1u;
    }
    CHECK(bad_run == false);
    CHECK(run_len == JCONC_PER_THREAD);
    CHECK(run_count == JCONC_THREADS);
    CHECK(lv_journal_op_at(j, JCONC_TOTAL) == NULL);
    CHECK(lv_journal_effect_at(j, JCONC_TOTAL) == NULL);
    for (i = 0u; i < JCONC_THREADS; ++i) {
        for (k = 0u; k < JCONC_PER_THREAD; ++k) {
            CHECK(seen[i][k] == 1u);
        }
    }

    /* 4) 恢复看到全部写入者：expected == 800、每条恰探一次、投影 LEGAL */
    probe_init(&ctx, NULL);
    report_reset(&r);
    CHECK_ERR(lv_recover(a, j, probe_all_done, &ctx, &r), LV_OK);
    CHECK(r.expected == JCONC_TOTAL);
    CHECK(r.checked == JCONC_TOTAL);
    CHECK(r.passes == JCONC_TOTAL);
    CHECK(r.failures == 0u);
    CHECK(r.unknowns == 0u);
    CHECK(ctx.calls == JCONC_TOTAL);
    CHECK(lv_report_project(&r) == TRI_LEGAL);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    test_journal_open_validation();
    test_journal_open_validation();
    test_append_and_observers();
    test_append_registration_gate();
    test_end_semantics();
    test_append_many_chunks();
    test_arena_exhaustion_atomic();
    test_recover_requires_probe();
    test_recover_error_never_legal();
    test_recover_zero_entry_and_end();
    test_recover_four_state_dispatch();
    test_recover_half_is_failure();
    test_recover_illegal_probe_state();
    test_recover_pending_warning();
    test_recover_readonly();
    test_recover_detects_probe_mutation();
    test_unresolved_create_validation();
    test_unresolved_add_and_observers();
    test_unresolved_resolve_semantics();
    test_pending_only_from_recovery_pending();
    test_pending_rejects_missing_impact();
    test_seed_end_short_circuit();
    test_op_state_names();
    test_zero_alloc_observers();
    test_journal_concurrent_writers();

    (void)printf("test_journal: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
