/* adv_journal_fuzz.c -- B7v 证伪用例：日志/恢复/待定清单随机差分（独立 oracle）
 *
 * 被证伪主张（B7-b 全包，src/kernel/journal.c）：恢复编排 = 「读索引 -> 逐条 probe ->
 *   按四态分派记账」的纯编排；待定清单重建 = 「只注入 REC_PENDING、按 effect.impact 记、
 *   缺 impact/重复键/容量满各自失败码」的纯过滤。二者都不得有隐藏分支。
 * 主张者：j-journal（B7-b）；规格 §9.1 / §9.2 / §9.5 / §9.7 / §13.0 / §13.1 / D-016 / D-018。
 *
 * 攻击方向：确定性 PRNG 生成随机日志（0..11 条、四种策略格、随机 END、随机 impact），
 *   配随机 probe 事实（含闭集外造型）与独立 oracle 逐字段比对；
 *   再对 seed / resolve / result 做随机差分（随机容量、缺 impact、重复查询、非法 resolution）。
 *   这是「换一套工具找反例」：oracle 按规格与接口约定独立实现，不复用实现分支或单测辅助。
 * 独立工具：自建 xorshift64 PRNG + 独立 recover/seed/resolve oracle。 */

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

#define FZ_MAX 12u

/* ---------------- 确定性 PRNG ---------------- */
static uint64_t g_rng;

static void rng_seed(uint64_t s)
{
    g_rng = (s == 0u) ? 0xD1B54A32D192ED03u : s;
}

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return x * 0x2545F4914F6CDD1Du;
}

static unsigned rng_below(unsigned n)
{
    return (unsigned)(rng_next() % (uint64_t)n);
}

/* ---------------- 独立 oracle：2x2 决策表 ---------------- */
static lv_recovery_policy oracle_policy(bool q, bool idem)
{
    if (q) {
        return idem ? REC_ANY : REC_QUERY_FIX;
    }
    return idem ? REC_REPLAY : REC_PENDING;
}

/* ---------------- 效果构造（四格各一种合法处置形态） ---------------- */
static lv_effect make_eff(unsigned cell, uint32_t impact)
{
    static const lv_eff_kind kinds[5] = {EFF_ATOMIC_REPLACE, EFF_FILE_WRITE, EFF_NET,
                                         EFF_PLUGIN_CALL, EFF_MEMORY};
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind   = kinds[rng_below(5u)];
    e.impact = impact;
    switch (cell % 4u) {
    case 0u: /* REC_ANY */
        e.queryable = true;  e.idempotent = true;
        e.boundary = BOUNDARY_IN;  e.has_undo_proof = true;  e.has_compensation = false;
        break;
    case 1u: /* REC_QUERY_FIX */
        e.queryable = true;  e.idempotent = false;
        e.boundary = BOUNDARY_IN;  e.has_undo_proof = true;  e.has_compensation = false;
        break;
    case 2u: /* REC_REPLAY */
        e.queryable = false; e.idempotent = true;
        e.boundary = BOUNDARY_OUT; e.has_undo_proof = false; e.has_compensation = true;
        break;
    default: /* REC_PENDING */
        e.queryable = false; e.idempotent = false;
        e.boundary = BOUNDARY_OUT; e.has_undo_proof = false; e.has_compensation = true;
        break;
    }
    return e;
}

/* ---------------- probe：按 op.N 下标返回预置事实 ---------------- */
typedef struct {
    lv_op_state st[FZ_MAX];
    unsigned    n;
    unsigned    calls;
    unsigned    seen[FZ_MAX];
    int         bad_op;
    int         bad_user;
} fz_ctx;

static fz_ctx *g_fz;

static lv_op_state probe_fz(const char *op, void *user)
{
    fz_ctx *c = g_fz;
    const char *p;
    unsigned v = 0u;

    if (c == NULL) {
        return OP_UNKNOWN;
    }
    if (user != (void *)c) {
        c->bad_user = 1;
    }
    ++c->calls;
    if (op == NULL || strncmp(op, "op.", 3u) != 0) {
        c->bad_op = 1;
        return OP_UNKNOWN;
    }
    for (p = op + 3; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            c->bad_op = 1;
            return OP_UNKNOWN;
        }
        v = v * 10u + (unsigned)(*p - '0');
    }
    if (v >= c->n) {
        c->bad_op = 1;
        return OP_UNKNOWN;
    }
    ++c->seen[v];
    return c->st[v];
}

/* ---------------- recover 的独立模型 ---------------- */
typedef struct {
    uint32_t expected;
    uint32_t checked;
    uint32_t passes;
    uint32_t failures;
    uint32_t unknowns;
    uint32_t warnings;
    lv_tri   project;
    lv_err   err;
} rec_model;

static void model_recover(rec_model *m, const lv_journal *j, const lv_effect eff[FZ_MAX],
                          uint32_t n, const fz_ctx *plan, int ended, int probe_null)
{
    uint32_t i;

    (void)memset(m, 0, sizeof *m);
    if (probe_null) {
        /* 参数错路径：probe 必填先于 END 豁免。
         * D-019（裁定后同步 Expected 值）：错误返回不得让报告投影 LEGAL。
         *   日志可用且非空 -> expected=count / checked=0 -> PROBLEM；
         *   日志为空       -> 记 1 条 unknown（输入缺失）-> expected=0/checked=1/unknowns=1
         *                     -> UNDECIDABLE。（本分支只同步期望值，攻击构造不变） */
        if (n > 0u) {
            m->expected = n;
            m->checked  = 0u;
            m->project  = TRI_PROBLEM;
        } else {
            m->expected = 0u;
            m->checked  = 1u;
            m->unknowns = 1u;
            m->project  = TRI_UNDECIDABLE;
        }
        m->err = E_INTERNAL;
        (void)j;
        (void)eff;
        (void)plan;
        return;
    }
    if (ended) {
        m->err = LV_OK;
        m->project = TRI_LEGAL;
        return;
    }
    m->expected = n;
    m->checked = n;
    m->err = LV_OK;
    for (i = 0u; i < n; ++i) {
        unsigned raw = (unsigned)plan->st[i];

        if (oracle_policy(eff[i].queryable, eff[i].idempotent) == REC_PENDING) {
            ++m->warnings;
        }
        switch (raw) {
        case 0u: /* OP_DONE */
        case 1u: /* OP_NOT_STARTED */
            ++m->passes;
            break;
        case 2u: /* OP_HALF */
            ++m->failures;
            break;
        case 3u: /* OP_UNKNOWN */
            ++m->unknowns;
            break;
        default: /* 闭集外造型 */
            ++m->unknowns;
            m->err = E_INTERNAL;
            break;
        }
    }
    if (m->failures != 0u) {
        m->project = TRI_PROBLEM;
    } else if (m->unknowns != 0u) {
        m->project = TRI_UNDECIDABLE;
    } else {
        m->project = TRI_LEGAL;
    }
}

/* ---------------- seed / resolve 的独立模型 ---------------- */
#define FZ_CAP 8u

typedef struct {
    char     op[FZ_MAX][16];
    uint32_t impact[FZ_MAX];
    unsigned n;
} seed_model;

static lv_err model_seed(seed_model *m, const char *ops[FZ_MAX],
                         const lv_effect eff[FZ_MAX], uint32_t jn, unsigned capacity)
{
    uint32_t i;
    unsigned k;

    (void)memset(m, 0, sizeof *m);
    for (i = 0u; i < jn; ++i) {
        int dup = 0;

        if (oracle_policy(eff[i].queryable, eff[i].idempotent) != REC_PENDING) {
            continue;
        }
        if (eff[i].impact == 0u) {
            return E_OUT_OF_SCOPE;
        }
        for (k = 0u; k < m->n; ++k) {
            if (strcmp(m->op[k], ops[i]) == 0) {
                dup = 1;
            }
        }
        if (dup) {
            return E_INTERNAL;
        }
        if (m->n >= capacity) {
            return E_ARENA_FULL;
        }
        (void)snprintf(m->op[m->n], sizeof m->op[m->n], "%s", ops[i]);
        m->impact[m->n] = eff[i].impact;
        ++m->n;
    }
    return LV_OK;
}

int main(void)
{
    unsigned iter;

    /* ================= 1. recover 随机差分 ================= */
    rng_seed(0xB7B0FEEDu);
    for (iter = 0u; iter < 1500u; ++iter) {
        lv_arena *a = lv_arena_create(1u << 16);
        lv_journal *j;
        lv_effect eff[FZ_MAX];
        const char *ops[FZ_MAX];
        char opbuf[FZ_MAX][16];
        fz_ctx plan;
        lv_report r;
        rec_model m;
        lv_err err;
        uint32_t n = rng_below(FZ_MAX); /* 0..11 */
        int ended = (rng_below(4u) == 0u);
        int probe_null = (rng_below(5u) == 0u);
        bool append_ok = true;
        uint32_t i;

        ADV_CHECK(a != NULL, "iter %u: arena 创建失败", iter);
        j = lv_journal_open(a, "fz.task");
        ADV_CHECK(j != NULL, "iter %u: journal 创建失败", iter);
        for (i = 0u; i < n; ++i) {
            (void)snprintf(opbuf[i], sizeof opbuf[i], "op.%u", i);
            ops[i] = opbuf[i];
            eff[i] = make_eff(rng_below(4u), (uint32_t)rng_below(9u));
            if (lv_journal_append(j, ops[i], &eff[i]) != LV_OK) {
                append_ok = false;
            }
        }
        ADV_CHECK(append_ok, "iter %u: 合法效果声明追加失败", iter);
        if (ended) {
            ADV_CHECK(lv_journal_end(j) == LV_OK, "iter %u: END 失败", iter);
        }

        (void)memset(&plan, 0, sizeof plan);
        plan.n = n;
        for (i = 0u; i < n; ++i) {
            unsigned raw = rng_below(6u); /* 0..3 合法四态 + 4/5 闭集外 */

            plan.st[i] = (raw <= 3u) ? (lv_op_state)raw
                                     : (lv_op_state)(raw == 4u ? 7 : 9);
        }
        g_fz = &plan;
        lv_report_init(&r, 0u);
        err = lv_recover(a, j, probe_null ? NULL : probe_fz, probe_null ? NULL : &plan, &r);
        model_recover(&m, j, eff, n, &plan, ended, probe_null);

        ADV_CHECK(err == m.err, "iter %u: recover 返回 %s，模型 %s（ended=%d null=%d n=%u）",
                  iter, lv_err_name(err), lv_err_name(m.err), ended, probe_null, n);
        ADV_CHECK(r.expected == m.expected, "iter %u: expected %u，模型 %u",
                  iter, r.expected, m.expected);
        ADV_CHECK(r.checked == m.checked, "iter %u: checked %u，模型 %u",
                  iter, r.checked, m.checked);
        ADV_CHECK(r.passes == m.passes, "iter %u: passes %u，模型 %u",
                  iter, r.passes, m.passes);
        ADV_CHECK(r.failures == m.failures, "iter %u: failures %u，模型 %u",
                  iter, r.failures, m.failures);
        ADV_CHECK(r.unknowns == m.unknowns, "iter %u: unknowns %u，模型 %u",
                  iter, r.unknowns, m.unknowns);
        ADV_CHECK(r.warnings == m.warnings, "iter %u: warnings %u，模型 %u",
                  iter, r.warnings, m.warnings);
        ADV_CHECK(r.checked == r.passes + r.failures + r.unknowns,
                  "iter %u: I-R3 破裂", iter);
        ADV_CHECK(lv_report_project(&r) == m.project, "iter %u: 投影 %s，模型 %s",
                  iter, lv_tri_name(lv_report_project(&r)), lv_tri_name(m.project));

        if (!probe_null) {
            ADV_CHECK(plan.calls == (ended ? 0u : n),
                      "iter %u: probe 调用数 %u，期望 %u（ended=%d）",
                      iter, plan.calls, ended ? 0u : n);
            ADV_CHECK(!plan.bad_op, "iter %u: probe 收到越界 op_id", iter);
            ADV_CHECK(!plan.bad_user, "iter %u: user 指针未原样传递", iter);
            for (i = 0u; i < n; ++i) {
                ADV_CHECK(plan.seen[i] == (ended ? 0u : 1u),
                          "iter %u: 条目 op.%u 被探测 %u 次（ended=%d）",
                          iter, i, plan.seen[i], ended);
            }
        }
        /* 恢复只读：日志读数不因恢复而变 */
        ADV_CHECK(lv_journal_count(j) == n, "iter %u: 恢复后日志 count 漂移", iter);
        ADV_CHECK(lv_journal_has_end(j) == (ended != 0), "iter %u: 恢复后 END 漂移", iter);
        lv_arena_destroy(a);
    }

    /* ================= 2. seed / resolve / result 随机差分 ================= */
    rng_seed(0xB7C0DEADu);
    for (iter = 0u; iter < 1200u; ++iter) {
        lv_arena *a = lv_arena_create(1u << 16);
        lv_journal *j;
        lv_unresolved *u;
        lv_effect eff[FZ_MAX];
        const char *ops[FZ_MAX];
        char opbuf[FZ_MAX][16];
        seed_model m;
        lv_err err;
        uint32_t n = rng_below(FZ_MAX); /* 0..11 */
        unsigned capacity = 1u + rng_below(FZ_CAP);
        bool append_ok = true;
        uint32_t i;
        unsigned k;

        ADV_CHECK(a != NULL, "seed iter %u: arena 创建失败", iter);
        j = lv_journal_open(a, "fz.seed");
        u = lv_unresolved_create(a, capacity);
        ADV_CHECK(j != NULL && u != NULL, "seed iter %u: 构造失败", iter);
        for (i = 0u; i < n; ++i) {
            (void)snprintf(opbuf[i], sizeof opbuf[i], "op.%u", i);
            ops[i] = opbuf[i];
            eff[i] = make_eff(rng_below(4u),
                              (rng_below(6u) == 0u) ? 0u : (uint32_t)(1u + rng_below(7u)));
            if (lv_journal_append(j, ops[i], &eff[i]) != LV_OK) {
                append_ok = false;
            }
        }
        ADV_CHECK(append_ok, "seed iter %u: 追加失败", iter);

        err = lv_unresolved_seed(u, j);
        ADV_CHECK(err == model_seed(&m, ops, eff, n, capacity),
                  "seed iter %u: seed 返回 %s，模型 %s（n=%u cap=%u）",
                  iter, lv_err_name(err), lv_err_name(model_seed(&m, ops, eff, n, capacity)),
                  n, capacity);
        ADV_CHECK(lv_unresolved_count(u) == m.n,
                  "seed iter %u: 清单条数 %u，模型 %u", iter, lv_unresolved_count(u), m.n);
        for (k = 0u; k < m.n; ++k) {
            const char *got = lv_unresolved_op_at(u, k);

            ADV_CHECK(got != NULL && strcmp(got, m.op[k]) == 0,
                      "seed iter %u: 第 %u 条 op 不符（got=%s want=%s）",
                      iter, k, got == NULL ? "(null)" : got, m.op[k]);
            ADV_CHECK(lv_unresolved_impact_at(u, k) == m.impact[k],
                      "seed iter %u: 第 %u 条 impact=%u，模型 %u",
                      iter, k, lv_unresolved_impact_at(u, k), m.impact[k]);
            ADV_CHECK(lv_unresolved_result(u, m.op[k]) == RES_UNKNOWN,
                      "seed iter %u: 注入条目初始 resolution 应为 RES_UNKNOWN", iter);
        }

        /* 重复 seed：从当前清单内容出发，按 add 语义重放（重复键/缺 impact/容量满） */
        {
            seed_model m2 = m;
            lv_err want2 = LV_OK;
            lv_err got2;
            uint32_t jj;
            unsigned kk;

            for (jj = 0u; jj < n && want2 == LV_OK; ++jj) {
                int dup = 0;

                if (oracle_policy(eff[jj].queryable, eff[jj].idempotent) != REC_PENDING) {
                    continue;
                }
                if (eff[jj].impact == 0u) {
                    want2 = E_OUT_OF_SCOPE;
                    break;
                }
                for (kk = 0u; kk < m2.n; ++kk) {
                    if (strcmp(m2.op[kk], ops[jj]) == 0) {
                        dup = 1;
                    }
                }
                if (dup) {
                    want2 = E_INTERNAL;
                    break;
                }
                if (m2.n >= capacity) {
                    want2 = E_ARENA_FULL;
                    break;
                }
                (void)snprintf(m2.op[m2.n], sizeof m2.op[m2.n], "%s", ops[jj]);
                m2.impact[m2.n] = eff[jj].impact;
                ++m2.n;
            }
            got2 = lv_unresolved_seed(u, j);
            ADV_CHECK(got2 == want2,
                      "seed iter %u: 重复 seed 返回 %s，模型 %s（首轮 %s，首轮条数 %u，容量 %u）",
                      iter, lv_err_name(got2), lv_err_name(want2),
                      lv_err_name(err), m.n, capacity);
            ADV_CHECK(lv_unresolved_count(u) == m.n,
                      "seed iter %u: 重复 seed 后清单条数 %u，期望保持 %u",
                      iter, lv_unresolved_count(u), m.n);
        }

        /* 随机 resolve / result：三值闭集、未知 op、非法造型 */
        for (k = 0u; k < 5u; ++k) {
            const char *target;
            lv_resolution want = (lv_resolution)rng_below(5u); /* 0..4，含闭集外 3/4 */
            lv_err expected;
            lv_err got;

            if (m.n > 0u && rng_below(2u) == 0u) {
                target = m.op[rng_below(m.n)];
            } else {
                target = "op.missing";
            }
            if (want != RES_UNKNOWN && want != RES_ROLLED_BACK && want != RES_COMMITTED) {
                expected = E_INTERNAL;
            } else if (strcmp(target, "op.missing") == 0) {
                expected = E_STALE_HANDLE;
            } else {
                expected = LV_OK;
            }
            got = lv_unresolved_resolve(u, target, want);
            ADV_CHECK(got == expected,
                      "seed iter %u: resolve(%s,%d) -> %s，期望 %s",
                      iter, target, (int)want, lv_err_name(got), lv_err_name(expected));
            if (got == LV_OK) {
                ADV_CHECK(lv_unresolved_result(u, target) == want,
                          "seed iter %u: resolve 后 result 未生效", iter);
            }
            if (strcmp(target, "op.missing") == 0) {
                ADV_CHECK(lv_unresolved_result(u, target) == RES__COUNT,
                          "seed iter %u: 未知 op 查询必须 RES__COUNT 哨兵", iter);
            }
        }
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: journal 随机差分找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 日志/恢复/待定清单随机差分与独立 oracle 一致"
                 "（1500 x recover + 1200 x seed/resolve；%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}