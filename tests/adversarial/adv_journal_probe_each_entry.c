/* adv_journal_probe_each_entry.c -- B7v 证伪用例：逐条探测（§9.1 / §9.2 / I-R1）
 *
 * 被证伪主张（src/kernel/recovery.h L112-130 + src/kernel/journal.c L17-19）：
 *   「对每条索引条目都调用一次 probe：不跳过、不缓存、不假设；
 *     probe 调用数 == 条目数 == expected == checked。」
 * 主张者：j-journal（B7-b）；规格 §9.1 / §9.2 / §14.5 I-R1。
 *
 * 攻击方向（派单「逐条探测：probe 调用数是否 == 条目数；是否有跳过路径」）：
 *   1) 150 条条目（跨 64 条一块的块链边界）-> 必须恰好 150 次 probe、每条 op_id 恰一次；
 *   2) 连续两次恢复 -> 每次都重新探测（不缓存），读数相同；
 *   3) 全 HALF -> failures=150（任何跳过都会让 failures < 150）；
 *   4) 空日志 / END 日志 -> 0 次探测（§13.1 expected=0 / D-016）；
 *   5) 混合事实按 op_id 映射 -> 计数与独立期望一致。
 * 独立工具：probe 记录每次 op_id 并按 op_id 查事实表，事后用「multiset 恰一次」判据
 *   （不依赖实现遍历顺序），不复用单测辅助。 */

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

#define MAX_ENTRIES 160u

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

static bool add(lv_journal *j, const char *op, const lv_effect *e)
{
    return lv_journal_append(j, op, e) == LV_OK;
}

static lv_effect eff_in(lv_eff_kind k, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = true;
    e.idempotent       = true;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

/* 每条日志条目必须恰被探测一次（multiset 判据，不依赖顺序）。 */
static void check_each_once(const fact_ctx *c, const lv_journal *j, uint32_t n, const char *tag)
{
    uint32_t i;
    unsigned k;

    ADV_CHECK(c->calls == n, "%s: probe 调用数 %u != 条目数 %u", tag, c->calls, n);
    ADV_CHECK(!c->unknown_op, "%s: probe 收到不存在的 op_id（探测集合越界）", tag);
    ADV_CHECK(!c->user_bad, "%s: user 指针未原样传递", tag);
    for (i = 0u; i < n; ++i) {
        const char *op = lv_journal_op_at(j, i);
        unsigned hits = 0u;

        for (k = 0u; k < c->calls && k < MAX_ENTRIES; ++k) {
            if (c->seen[k] != NULL && strcmp(c->seen[k], op) == 0) {
                ++hits;
            }
        }
        ADV_CHECK(hits == 1u, "%s: 条目 %s 被探测 %u 次（应恰 1 次）", tag, op, hits);
    }
}

int main(void)
{
    enum { N = 150 };
    lv_arena *a = lv_arena_create(1u << 22);
    lv_journal *j;
    lv_report r;
    fact_ctx ctx;
    lv_effect e = eff_in(EFF_ATOMIC_REPLACE, 1u);
    char ids[N][16];
    unsigned i;
    uint32_t expected_done = 0u;
    uint32_t expected_half = 0u;
    uint32_t expected_unknown = 0u;

    ADV_CHECK(a != NULL, "arena 创建失败");
    j = lv_journal_open(a, "task.each");
    ADV_CHECK(j != NULL, "journal 打开失败");

    /* ---------- 1. 150 条跨块条目：逐条恰好探测一次 ---------- */
    for (i = 0u; i < (unsigned)N; ++i) {
        (void)snprintf(ids[i], sizeof ids[i], "op.%03u", i);
        ADV_CHECK(add(j, ids[i], &e), "追加 op.%03u 失败", i);
    }
    ADV_CHECK(lv_journal_count(j) == (uint32_t)N, "条目数应为 150，实际 %u", lv_journal_count(j));

    fact_plan(&ctx, &ctx);
    for (i = 0u; i < (unsigned)N; ++i) {
        ctx.ids[i] = ids[i];
        ctx.states[i] = OP_HALF; /* 全部 HALF：任何跳过都会让 failures < 150 */
        ++ctx.n;
    }
    lv_report_init(&r, 0u);
    ADV_CHECK(lv_recover(a, j, probe_fact, &ctx, &r) == LV_OK, "150 条日志恢复应 LV_OK");
    check_each_once(&ctx, j, (uint32_t)N, "150-HALF");
    ADV_CHECK(r.expected == (uint32_t)N && r.checked == (uint32_t)N,
              "expected/checked 应=150，实际 %u/%u", r.expected, r.checked);
    ADV_CHECK(r.failures == (uint32_t)N, "150 条 HALF 必须 failures=150，实际 %u", r.failures);
    ADV_CHECK(r.passes == 0u && r.unknowns == 0u, "150 条 HALF 不得记 passes/unknowns");
    ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM, "150 HALF 必须 PROBLEM");

    /* ---------- 2. 第二次恢复：不缓存（重新逐条探测），读数相同 ---------- */
    {
        lv_report r2;

        fact_plan(&ctx, &ctx);
        for (i = 0u; i < (unsigned)N; ++i) {
            ctx.ids[i] = ids[i];
            ctx.states[i] = OP_HALF;
            ++ctx.n;
        }
        lv_report_init(&r2, 0u);
        ADV_CHECK(lv_recover(a, j, probe_fact, &ctx, &r2) == LV_OK, "第二次恢复应 LV_OK");
        check_each_once(&ctx, j, (uint32_t)N, "150-HALF-2nd");
        ADV_CHECK(r2.expected == r.expected && r2.checked == r.checked
                  && r2.passes == r.passes && r2.failures == r.failures
                  && r2.unknowns == r.unknowns,
                  "同一日志两次恢复读数必须相同（只读 + 不缓存）");
    }

    /* ---------- 3. 混合事实：计数与独立期望一致 ---------- */
    {
        lv_journal *jm = lv_journal_open(a, "task.each.mixed");

        ADV_CHECK(jm != NULL, "混合日志打开失败");
        for (i = 0u; i < (unsigned)N; ++i) {
            lv_op_state st = (i % 3u == 0u) ? OP_DONE
                           : (i % 5u == 0u) ? OP_UNKNOWN
                                            : OP_HALF;

            ADV_CHECK(add(jm, ids[i], &e), "追加失败");
            if (st == OP_DONE) {
                ++expected_done;
            } else if (st == OP_UNKNOWN) {
                ++expected_unknown;
            } else {
                ++expected_half;
            }
        }
        (void)printf("NOTE: 混合计划 done=%u half=%u unknown=%u（按 i%%3 / i%%5 优先级）\n",
                     expected_done, expected_half, expected_unknown);
        fact_plan(&ctx, &ctx);
        for (i = 0u; i < (unsigned)N; ++i) {
            lv_op_state st = (i % 3u == 0u) ? OP_DONE
                           : (i % 5u == 0u) ? OP_UNKNOWN
                                            : OP_HALF;

            ctx.ids[i] = ids[i];
            ctx.states[i] = st;
            ++ctx.n;
        }
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, jm, probe_fact, &ctx, &r) == LV_OK, "混合恢复应 LV_OK");
        check_each_once(&ctx, jm, (uint32_t)N, "150-mixed");
        ADV_CHECK(r.passes == expected_done, "passes 期望 %u，实际 %u", expected_done, r.passes);
        ADV_CHECK(r.failures == expected_half, "failures 期望 %u，实际 %u", expected_half, r.failures);
        ADV_CHECK(r.unknowns == expected_unknown, "unknowns 期望 %u，实际 %u",
                  expected_unknown, r.unknowns);
        ADV_CHECK(r.checked == r.passes + r.failures + r.unknowns,
                  "I-R3 破裂（checked != 三栏和）");
    }

    /* ---------- 4. 空日志 / END 日志：0 次探测（§13.1 / D-016） ---------- */
    {
        lv_journal *empty = lv_journal_open(a, "task.each.empty");
        lv_journal *ended = lv_journal_open(a, "task.each.ended");

        ADV_CHECK(empty != NULL && ended != NULL, "日志打开失败");
        ADV_CHECK(add(ended, "op.0", &e), "追加失败");
        ADV_CHECK(lv_journal_end(ended) == LV_OK, "END 失败");

        fact_plan(&ctx, &ctx);
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, empty, probe_fact, &ctx, &r) == LV_OK, "空日志恢复应 LV_OK");
        ADV_CHECK(ctx.calls == 0u, "空日志不得调用 probe，实际 %u", ctx.calls);
        ADV_CHECK(r.expected == 0u && r.checked == 0u && r.passes == 0u
                  && r.failures == 0u && r.unknowns == 0u,
                  "空日志报告应全零（expected=0 时 LEGAL 合法）");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL, "空日志投影 LEGAL");

        fact_plan(&ctx, &ctx);
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, ended, probe_fact, &ctx, &r) == LV_OK, "END 日志恢复应 LV_OK");
        ADV_CHECK(ctx.calls == 0u, "D-016：END 日志不得调用 probe，实际 %u", ctx.calls);
        ADV_CHECK(r.expected == 0u && r.checked == 0u, "D-016：END 日志 expected=checked=0");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL, "D-016：END 日志投影 LEGAL");
    }

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 逐条探测找到 %d 处反例（%lu checks）\n", g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 逐条探测（150 条跨块、恰一次、不缓存、空/END 短路；%lu checks）\n",
                 g_checks);
    return EXIT_SUCCESS;
}
