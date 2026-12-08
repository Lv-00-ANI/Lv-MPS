/* adv_journal_log_vs_fact.c -- B7v 证伪用例：日志是索引不是事实（§9.1）
 *
 * 被证伪主张（src/kernel/recovery.h L112-130 + src/kernel/journal.c L362-385）：
 *   「对每条索引条目调用一次 probe，按 probe 返回的实际状态分派：
 *     DONE/NOT_STARTED -> passes；HALF -> failures（裁定 D-018）；UNKNOWN -> unknowns；
 *     闭集外 -> unknowns + E_INTERNAL。不存在「日志里有记录就直接当已完成」的路径。」
 * 主张者：j-journal（B7-b）；规格 §9.1 / §9.2 / §13.0 / §13.10 / 裁定 D-018。
 *
 * 攻击方向（派单「日志不能判事实」）：
 *   1) 日志有 5 条记录、实际 5 条 HALF -> 必须 failures=5、passes=0、PROBLEM
 *      （把日志当事实的实现会报 passes=5 -> LEGAL，本用例即反例探测器）；
 *   2) 每条记录的事实各不相同 -> 计数必须按事实分派，且 probe 调用数 == 条目数；
 *   3) 日志有记录但实际未开始（NOT_STARTED）-> 必须真的探测（调用数证据），不允许假设 DONE；
 *   4) UNKNOWN 不降格为 failure；
 *   5) 闭集外 probe 返回 -> unknown + E_INTERNAL，不冒名确定状态；
 *   6) END 与事实不一致（日志有 END、事实会有 HALF）-> 记录 D-016 已裁定的短路边界（NOTE）。
 * 独立工具：probe 按 op_id 查表返回事实（不依赖调用顺序），期望计数由本文件独立计算。 */

#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
static unsigned long g_checks;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...)                                                   \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            adv_fail(__FILE__, __LINE__, __VA_ARGS__);                         \
        }                                                                      \
    } while (0)

#define MAX_ENTRIES 16u

/* 事实表：op_id -> 实际状态（由测试安排，不依赖调用顺序）。 */
typedef struct {
    const char *ids[MAX_ENTRIES];
    lv_op_state states[MAX_ENTRIES];
    unsigned     n;
    unsigned     calls;
    const char  *seen[MAX_ENTRIES];
    int          unknown_op;
    int          user_bad;
    void        *expected_user;
} fact_ctx;

static fact_ctx *g_ctx;

static void fact_plan(fact_ctx *c, void *expected_user)
{
    (void)memset(c, 0, sizeof *c);
    c->expected_user = expected_user;
    g_ctx = c;
}

static void fact_set(fact_ctx *c, const char *id, lv_op_state st)
{
    ADV_CHECK(c->n < MAX_ENTRIES, "事实表满（测试构造错误）");
    c->ids[c->n] = id;
    c->states[c->n] = st;
    ++c->n;
}

static lv_op_state probe_fact(const char *op_id, void *user)
{
    unsigned i;

    if (g_ctx == NULL) {
        return OP_UNKNOWN;
    }
    if (user != g_ctx->expected_user) {
        g_ctx->user_bad = 1;
    }
    if (g_ctx->calls < MAX_ENTRIES) {
        g_ctx->seen[g_ctx->calls] = op_id;
    }
    ++g_ctx->calls;
    for (i = 0u; i < g_ctx->n; ++i) {
        if (g_ctx->ids[i] != NULL && strcmp(g_ctx->ids[i], op_id) == 0) {
            return g_ctx->states[i];
        }
    }
    g_ctx->unknown_op = 1;
    return OP_UNKNOWN;
}

static lv_effect eff_in(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_OUT;
    e.impact           = impact;
    e.has_undo_proof   = false;
    e.has_compensation = true;
    return e;
}

static bool add(lv_journal *j, const char *op, lv_effect e)
{
    return lv_journal_append(j, op, &e) == LV_OK;
}

/* 断言 probe 对每条日志条目恰调用一次（按 op_id 匹配，不看顺序）。 */
static void check_each_probed_once(const fact_ctx *c, const lv_journal *j, const char *tag)
{
    uint32_t i;
    unsigned k;

    ADV_CHECK(c->calls == lv_journal_count(j),
              "%s: probe 调用数 %u != 条目数 %u（有跳过/重复探测）",
              tag, c->calls, lv_journal_count(j));
    for (i = 0u; i < lv_journal_count(j); ++i) {
        const char *op = lv_journal_op_at(j, i);
        unsigned hits = 0u;

        for (k = 0u; k < c->calls && k < MAX_ENTRIES; ++k) {
            if (c->seen[k] != NULL && strcmp(c->seen[k], op) == 0) {
                ++hits;
            }
        }
        ADV_CHECK(hits == 1u, "%s: 条目 %s 被探测 %u 次（应恰 1 次）", tag, op, hits);
    }
    ADV_CHECK(!c->unknown_op, "%s: probe 收到日志里不存在的 op_id", tag);
    ADV_CHECK(!c->user_bad, "%s: lv_recover 未把 user 原样传给 probe", tag);
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_report r;
    fact_ctx ctx;
    lv_effect eany = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    char ids[8][16];
    unsigned i;

    ADV_CHECK(a != NULL, "arena 创建失败");

    /* ---------- 1. 5 条记录 / 5 条 HALF：日志不能判事实（D-018 回归钉） ---------- */
    j = lv_journal_open(a, "task.half5");
    ADV_CHECK(j != NULL, "journal 打开失败");
    for (i = 0u; i < 5u; ++i) {
        (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
        ADV_CHECK(add(j, ids[i], eany), "追加 op.%u 失败", i);
    }
    fact_plan(&ctx, &ctx);
    for (i = 0u; i < 5u; ++i) {
        fact_set(&ctx, ids[i], OP_HALF);
    }
    lv_report_init(&r, 0u);
    ADV_CHECK(lv_recover(a, j, probe_fact, &ctx, &r) == LV_OK, "五条 HALF 的恢复应返回 LV_OK");
    check_each_probed_once(&ctx, j, "5-HALF");
    ADV_CHECK(r.expected == 5u && r.checked == 5u,
              "5 条记录应 expected=checked=5，实际 %u/%u", r.expected, r.checked);
    ADV_CHECK(r.passes == 0u, "5 条 HALF 不得记 passes（把日志当事实/状态已查明当通过=假绿），实际 passes=%u",
              r.passes);
    ADV_CHECK(r.failures == 5u, "5 条 HALF 必须记 failures=5（D-018），实际 %u", r.failures);
    ADV_CHECK(r.unknowns == 0u, "HALF 不得记 unknowns，实际 %u", r.unknowns);
    ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
              "5 HALF + 0 unknown 必须投影 PROBLEM（不得 LEGAL），实际 %s",
              lv_tri_name(lv_report_project(&r)));

    /* ---------- 2. 8 条记录 / 事实混合：按事实分派，计数逐项正确 ---------- */
    {
        static const lv_op_state mixed[8] = {
            OP_DONE, OP_NOT_STARTED, OP_HALF, OP_UNKNOWN,
            OP_NOT_STARTED, OP_DONE, OP_UNKNOWN, OP_HALF
        };
        /* 期望：passes = DONE2 + NOT_STARTED2 = 4；failures = HALF2；unknowns = UNKNOWN2 */
        lv_journal *jm = lv_journal_open(a, "task.mixed8");

        ADV_CHECK(jm != NULL, "混合日志打开失败");
        for (i = 0u; i < 8u; ++i) {
            (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
            ADV_CHECK(add(jm, ids[i], eany), "追加 op.%u 失败", i);
        }
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 8u; ++i) {
            fact_set(&ctx, ids[i], mixed[i]);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jm, probe_fact, &ctx, &r) == LV_OK, "混合事实恢复应 LV_OK");
        check_each_probed_once(&ctx, jm, "mixed8");
        ADV_CHECK(r.expected == 8u && r.checked == 8u, "mixed8: expected/checked 应为 8");
        ADV_CHECK(r.passes == 4u, "mixed8: DONE/NOT_STARTED 应共 4 条 passes，实际 %u", r.passes);
        ADV_CHECK(r.failures == 2u, "mixed8: 2 条 HALF 应记 failures=2，实际 %u", r.failures);
        ADV_CHECK(r.unknowns == 2u, "mixed8: 2 条 UNKNOWN 应记 unknowns=2，实际 %u", r.unknowns);
        ADV_CHECK(r.checked == r.passes + r.failures + r.unknowns,
                  "mixed8: I-R3 破裂（checked != passes+failures+unknowns）");
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "mixed8: 存在确定失败 -> PROJECT（失败吸收未知只在投影层）");
    }

    /* ---------- 3. 全 DONE -> LEGAL；全 UNKNOWN -> UNDECIDABLE 且不降格 ---------- */
    {
        lv_journal *jd = lv_journal_open(a, "task.done");
        lv_journal *ju = lv_journal_open(a, "task.unknown");

        ADV_CHECK(jd != NULL && ju != NULL, "日志打开失败");
        for (i = 0u; i < 3u; ++i) {
            (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
            ADV_CHECK(add(jd, ids[i], eany) && add(ju, ids[i], eany), "追加失败");
        }
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 3u; ++i) {
            fact_set(&ctx, ids[i], OP_DONE);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jd, probe_fact, &ctx, &r) == LV_OK, "全 DONE 恢复应 LV_OK");
        ADV_CHECK(r.failures == 0u && r.unknowns == 0u && r.passes == 3u,
                  "全 DONE：3 条 passes、零失败/未知");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "全 DONE 必须 LEGAL（能确定时必须确定），实际 %s",
                  lv_tri_name(lv_report_project(&r)));

        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 3u; ++i) {
            fact_set(&ctx, ids[i], OP_UNKNOWN);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, ju, probe_fact, &ctx, &r) == LV_OK, "全 UNKNOWN 恢复应 LV_OK");
        ADV_CHECK(r.unknowns == 3u && r.failures == 0u && r.passes == 0u,
                  "全 UNKNOWN：unknowns=3、failures=0（不降格为失败），实际 unknowns=%u failures=%u",
                  r.unknowns, r.failures);
        ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
                  "全 UNKNOWN 必须 UNDECIDABLE（不得降格 PROBLEM/LEGAL），实际 %s",
                  lv_tri_name(lv_report_project(&r)));
    }

    /* ---------- 4. 日志有记录但实际未开始：必须真的探测（不得假设 DONE） ---------- */
    {
        lv_journal *jn = lv_journal_open(a, "task.notstarted");

        ADV_CHECK(jn != NULL, "日志打开失败");
        for (i = 0u; i < 4u; ++i) {
            (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
            ADV_CHECK(add(jn, ids[i], eany), "追加失败");
        }
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 4u; ++i) {
            fact_set(&ctx, ids[i], OP_NOT_STARTED);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jn, probe_fact, &ctx, &r) == LV_OK, "全 NOT_STARTED 恢复应 LV_OK");
        check_each_probed_once(&ctx, jn, "not-started");
        ADV_CHECK(r.passes == 4u && r.failures == 0u && r.unknowns == 0u,
                  "NOT_STARTED 按 D-018 映射记 passes（4 条），zero fails/unknown");
        (void)printf("NOTE: NOT_STARTED 与 DONE 在三栏计数上不可区分（都记 passes，"
                     "「无动作」语义相同）；per-item 身份缺失是已知接口限制。"
                     "本用例用「probe 被逐条调用」+「HALF/UNKNOWN 不被记成 passes」证明"
                     "实现没有把日志当事实\n");
    }

    /* ---------- 5. END 与事实不一致：D-016 已裁定的短路边界（NOTE，不计反例） ---------- */
    {
        lv_journal *je = lv_journal_open(a, "task.end.mismatch");

        ADV_CHECK(je != NULL, "END 日志打开失败");
        for (i = 0u; i < 3u; ++i) {
            (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
            ADV_CHECK(add(je, ids[i], eany), "追加失败");
        }
        ADV_CHECK(lv_journal_end(je) == LV_OK, "END 失败");
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 3u; ++i) {
            fact_set(&ctx, ids[i], OP_HALF);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, je, probe_fact, &ctx, &r) == LV_OK,
                  "D-016：有 END 的日志恢复应 LV_OK");
        ADV_CHECK(ctx.calls == 0u, "D-016：有 END 的日志不得调用 probe，实际 %u", ctx.calls);
        ADV_CHECK(r.expected == 0u && r.checked == 0u,
                  "D-016：有 END 时 expected=checked=0");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "D-016：有 END 时投影 LEGAL");
        (void)printf("NOTE: 日志有 END、而事实会有 3 条 HALF：恢复不探测、投影 LEGAL。"
                     "这是 D-016 已裁定边界（END 决定工作集为空，不判每条状态）；"
                     "若 END 被提前写入，日志当事实的假绿即从该入口发生（已登记边界，不计反例）\n");
    }

    /* ---------- 6. 闭集外 probe 返回：unknown + E_INTERNAL，不冒名确定状态 ---------- */
    {
        static const lv_op_state bad[3] = {OP_STATE__COUNT, (lv_op_state)7, (lv_op_state)-3};
        lv_journal *jb = lv_journal_open(a, "task.illegalstate");

        ADV_CHECK(jb != NULL, "日志打开失败");
        for (i = 0u; i < 3u; ++i) {
            (void)snprintf(ids[i], sizeof ids[i], "op.%u", i);
            ADV_CHECK(add(jb, ids[i], eany), "追加失败");
        }
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < 3u; ++i) {
            fact_set(&ctx, ids[i], bad[i]);
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jb, probe_fact, &ctx, &r) == E_INTERNAL,
                  "probe 返回闭集外造型必须 E_INTERNAL");
        ADV_CHECK(ctx.calls == 3u && r.checked == 3u,
                  "闭集外造型仍应逐条记账（calls/checked 应为 3），实际 calls=%u checked=%u",
                  ctx.calls, r.checked);
        ADV_CHECK(r.unknowns == 3u && r.failures == 0u,
                  "闭集外造型应记 unknowns=3（不降格为 failures），实际 unknowns=%u failures=%u",
                  r.unknowns, r.failures);
        ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
                  "全闭集外造型投影 UNDECIDABLE，实际 %s", lv_tri_name(lv_report_project(&r)));
    }

    /* ---------- 7. REC_PENDING 条目照常探测（warning 不改变三态、不跳过） ---------- */
    {
        lv_effect pending = eff_out(EFF_NET, false, false, 9u); /* 2x2 右下角 */
        lv_journal *jp = lv_journal_open(a, "task.pendingwarn");

        ADV_CHECK(jp != NULL, "日志打开失败");
        ADV_CHECK(add(jp, "op.pending", pending) && add(jp, "op.any", eany), "追加失败");
        fact_plan(&ctx, &ctx);
        fact_set(&ctx, "op.pending", OP_DONE);
        fact_set(&ctx, "op.any", OP_UNKNOWN);
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jp, probe_fact, &ctx, &r) == LV_OK, "pending 日志恢复应 LV_OK");
        ADV_CHECK(ctx.calls == 2u, "REC_PENDING 条目也必须探测（不得因待定而跳过），calls=%u",
                  ctx.calls);
        ADV_CHECK(r.warnings == 1u, "REC_PENDING 应留 1 条 warning，实际 %u", r.warnings);
        ADV_CHECK(r.passes == 1u && r.unknowns == 1u,
                  "warning 不改变三态：passes=1 unknowns=1");
        ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
                  "warning 不改变投影：UNKNOWN 支配 -> UNDECIDABLE，实际 %s",
                  lv_tri_name(lv_report_project(&r)));
    }

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 日志/事实不一致攻击找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 日志是索引不是事实（逐条探测、HALF 记 failures、UNKNOWN 不降格；"
                 "%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}