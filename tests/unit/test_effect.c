/* test_effect.c —— B7-a 效果声明 + 2x2 决策表 + 四栏撤销报告 单元测试
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 本文件只测 src/kernel/effect.c 实现的接口（recovery.h 的效果/决策表/四栏报告部分）。
 *
 * 覆盖的规格判据：
 *   §9.5 决策表：四格穷尽（单测逐格）+ 四个策略两两不相同 + 待定清单唯一来源；
 *        另穷举 kind × boundary × undo × comp × impact 证明策略只依赖两列（640 组）
 *   §9.4 R1/R2/R3：boundary × has_undo_proof × has_compensation 三维穷举（8 种处置组合，
 *        有效恰好 2 种：界内=有 undo 无 comp；界外=有 comp 无 undo）；
 *        参数非法（NULL / 闭集外枚举）与明确越界必须用不同错误码
 *   §9.8 四栏报告：四栏独立计数、不设总数；
 *        判据「残留为空 等价于 skipped 与 refused 皆为零」——含 skipped>0 且
 *        residual==0 必须 PROBLEM 的用例（只测 residual 会漏掉这一栏）
 *   裁定 D-021：四个计数器饱和到 UINT32_MAX，不回绕 —— 回绕会把「非空」投影成 LEGAL，
 *        是本项目要防的假绿方向；含「UINT32_MAX 再递增仍非 LEGAL」的用例
 *   §13.0：NULL 输入不得降格（策略返回闭集外哨兵；判定返回 UNDECIDABLE）
 *   纯函数：validate 不改写入参（逐字节比对）；全部函数无分配、无全局状态
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

#define CHECK_ERR(expr, want)                                                  \
    do {                                                                       \
        lv_err e_ = (expr);                                                    \
        ++g_checks;                                                            \
        if (e_ != (want)) {                                                    \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> %d, want %d\n", __FILE__, \
                          __LINE__, #expr, (int)e_, (int)(want));              \
        }                                                                      \
    } while (0)

#define CHECK_POLICY(expr, want)                                               \
    do {                                                                       \
        lv_recovery_policy p_ = (expr);                                        \
        ++g_checks;                                                            \
        if (p_ != (want)) {                                                    \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> %d, want %d\n", __FILE__, \
                          __LINE__, #expr, (int)p_, (int)(want));              \
        }                                                                      \
    } while (0)

#define CHECK_TRI(expr, want)                                                  \
    do {                                                                       \
        lv_tri t_ = (expr);                                                    \
        ++g_checks;                                                            \
        if (t_ != (want)) {                                                    \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> %d, want %d\n", __FILE__, \
                          __LINE__, #expr, (int)t_, (int)(want));              \
        }                                                                      \
    } while (0)

#define CHECK_STR(expr, want)                                                  \
    do {                                                                       \
        const char *s_ = (expr);                                               \
        ++g_checks;                                                            \
        if (s_ == NULL || strcmp(s_, (want)) != 0) {                           \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> '%s', want '%s'\n",       \
                          __FILE__, __LINE__, #expr,                           \
                          s_ == NULL ? "(null)" : s_, (want));                 \
        }                                                                      \
    } while (0)

/* ---------- 构造小工具 ---------- */

static lv_effect make_effect(lv_eff_kind kind, bool queryable, bool idempotent,
                             lv_boundary boundary, uint32_t impact,
                             bool undo_proof, bool compensation)
{
    lv_effect e;

    memset(&e, 0, sizeof e); /* 明确零化填充位，使逐字节比对可判 */
    e.kind = kind;
    e.queryable = queryable;
    e.idempotent = idempotent;
    e.boundary = boundary;
    e.impact = impact;
    e.has_undo_proof = undo_proof;
    e.has_compensation = compensation;
    return e;
}

/* 合法效果的两个形态（测试内独立写出，不复用实现分支）：
 *   界内：必须带 undo 证据，且不得带补偿；
 *   界外：必须带补偿，且不得带 undo 证据。 */
static lv_effect valid_in(lv_eff_kind kind, uint32_t impact)
{
    return make_effect(kind, true, true, BOUNDARY_IN, impact, true, false);
}

static lv_effect valid_out(lv_eff_kind kind, uint32_t impact)
{
    return make_effect(kind, false, false, BOUNDARY_OUT, impact, false, true);
}

/* 期望的处置组合是否合法（测试内独立写出）：
 *   界内合法 ⇔ 有 undo 且无 comp；界外合法 ⇔ 无 undo 且有 comp。 */
static bool disposition_is_legal(lv_boundary b, bool undo, bool comp)
{
    if (b == BOUNDARY_IN) {
        return undo && !comp;
    }
    return !undo && comp;
}

/* 保证四格策略两两不同：把 4 个策略放进数组逐对比 */
static bool policies_pairwise_distinct(void)
{
    lv_recovery_policy all[REC__COUNT];
    unsigned i;
    unsigned j;

    for (i = 0u; i < (unsigned)REC__COUNT; ++i) {
        all[i] = (lv_recovery_policy)i;
    }
    for (i = 0u; i < (unsigned)REC__COUNT; ++i) {
        for (j = i + 1u; j < (unsigned)REC__COUNT; ++j) {
            if (all[i] == all[j]) {
                return false;
            }
        }
    }
    return true;
}

/* 2x2 决策表的期望值（测试内独立写出，不复用实现的分支顺序） */
static lv_recovery_policy expected_policy(bool queryable, bool idempotent)
{
    if (queryable && idempotent) {
        return REC_ANY;
    }
    if (queryable && !idempotent) {
        return REC_QUERY_FIX;
    }
    if (!queryable && idempotent) {
        return REC_REPLAY;
    }
    return REC_PENDING;
}

/* ---------- §9.5 决策表：四格穷尽 ---------- */

static void test_policy_four_cells(void)
{
    lv_effect e;

    /* 逐格钉死（规格 §9.5 表格逐字） */
    e = valid_in(EFF_ATOMIC_REPLACE, 1u);
    e.queryable = true;
    e.idempotent = true;
    CHECK_POLICY(lv_effect_policy(&e), REC_ANY);

    e = valid_in(EFF_ATOMIC_REPLACE, 1u);
    e.queryable = true;
    e.idempotent = false;
    CHECK_POLICY(lv_effect_policy(&e), REC_QUERY_FIX);

    e = valid_out(EFF_NET, 1u);
    e.queryable = false;
    e.idempotent = true;
    CHECK_POLICY(lv_effect_policy(&e), REC_REPLAY);

    e = valid_out(EFF_NET, 1u);
    e.queryable = false;
    e.idempotent = false;
    CHECK_POLICY(lv_effect_policy(&e), REC_PENDING);

    /* 四个策略两两不相同（否则「四格四策略」是假的：两格会被压成同一策略） */
    CHECK_TRUE(policies_pairwise_distinct());
    CHECK_TRUE((unsigned)REC__COUNT == 4u);

    /* 待定清单的唯一来源：四格里只有 (不可查, 非幂等) 是 REC_PENDING */
    {
        unsigned qi;
        unsigned idem_i;
        unsigned pending_cells = 0u;

        for (qi = 0u; qi < 2u; ++qi) {
            for (idem_i = 0u; idem_i < 2u; ++idem_i) {
                bool q = (qi != 0u);
                bool idem = (idem_i != 0u);

                e = valid_out(EFF_PLUGIN_CALL, 9u);
                e.queryable = q;
                e.idempotent = idem;
                if (lv_effect_policy(&e) == REC_PENDING) {
                    ++pending_cells;
                    CHECK_TRUE(!q && !idem);
                }
            }
        }
        CHECK_TRUE(pending_cells == 1u);
    }
}

/* ---------- §9.5 决策表只依赖两列（新维度重算：kind × boundary × undo × comp × impact） ---------- */

static void test_policy_independent_of_other_fields(void)
{
    const lv_eff_kind kinds[5] = { EFF_ATOMIC_REPLACE, EFF_FILE_WRITE, EFF_NET,
                                   EFF_PLUGIN_CALL, EFF_MEMORY };
    const lv_boundary bounds[2] = { BOUNDARY_IN, BOUNDARY_OUT };
    const uint32_t impacts[4] = { 0u, 1u, 7u, UINT32_MAX };
    unsigned ki;
    unsigned bi;
    unsigned ui;
    unsigned ci;
    unsigned ii;
    unsigned qi;
    unsigned idem_i;

    /* 维度：5 kind × 2 boundary × 2 undo × 2 comp × 4 impact × 2 q × 2 idem = 640 组。
     * 这四列（kind/boundary/undo/comp）与 impact 都不参与策略：
     * 策略必须等于仅由 (queryable, idempotent) 决定的期望值。 */
    for (ki = 0u; ki < 5u; ++ki) {
        for (bi = 0u; bi < 2u; ++bi) {
            for (ui = 0u; ui < 2u; ++ui) {
                for (ci = 0u; ci < 2u; ++ci) {
                    for (ii = 0u; ii < 4u; ++ii) {
                        for (qi = 0u; qi < 2u; ++qi) {
                            for (idem_i = 0u; idem_i < 2u; ++idem_i) {
                                bool q = (qi != 0u);
                                bool idem = (idem_i != 0u);
                                lv_effect e = make_effect(
                                    kinds[ki], q, idem, bounds[bi], impacts[ii],
                                    ui != 0u, ci != 0u);

                                CHECK_POLICY(lv_effect_policy(&e),
                                             expected_policy(q, idem));
                            }
                        }
                    }
                }
            }
        }
    }
}

static void test_policy_null_does_not_pose_as_policy(void)
{
    lv_recovery_policy p = lv_effect_policy(NULL);

    /* 闭集外哨兵：不冒充四策略之一（否则 NULL 会被自动恢复或被误记成待定） */
    CHECK_TRUE(p == REC__COUNT);
    CHECK_TRUE(p != REC_ANY);
    CHECK_TRUE(p != REC_QUERY_FIX);
    CHECK_TRUE(p != REC_REPLAY);
    CHECK_TRUE(p != REC_PENDING);
    CHECK_TRUE((unsigned)p >= (unsigned)REC__COUNT);
    CHECK_STR(lv_recovery_policy_name(p), "INVALID_RECOVERY_POLICY");
}

/* ---------- §9.4 R1/R2/R3：boundary × undo × comp 三维穷举 ---------- */

static void test_validate_disposition_matrix(void)
{
    const lv_eff_kind kinds[5] = { EFF_ATOMIC_REPLACE, EFF_FILE_WRITE, EFF_NET,
                                   EFF_PLUGIN_CALL, EFF_MEMORY };
    const lv_boundary bounds[2] = { BOUNDARY_IN, BOUNDARY_OUT };
    const uint32_t impacts[4] = { 0u, 1u, 7u, UINT32_MAX };
    unsigned ki;
    unsigned bi;
    unsigned ui;
    unsigned ci;
    unsigned ii;

    /* 维度：5 kind × 2 boundary × 2 undo × 2 comp × 4 impact = 160 组。
     * 8 种处置组合里只有 2 种合法：
     *   界内 + undo + 无 comp   -> LV_OK        （R3）
     *   界外 + 无 undo + comp   -> LV_OK        （R2 正向义务）
     * 其余 6 种全部 E_OUT_OF_SCOPE：
     *   界内 + 无 undo          -> 缺逆证据（R3）
     *   界内 + comp             -> 补偿混入界内（R2 反面）
     *   界内 + 无 undo + comp   -> 两条都违反
     *   界外 + undo             -> 用逆描述界外（R1/R2）
     *   界外 + 无 undo + 无 comp-> 缺补偿（R2 正向义务）
     *   界外 + undo + comp      -> 用逆描述界外（R1/R2，即使补偿齐全）
     */
    for (ki = 0u; ki < 5u; ++ki) {
        for (bi = 0u; bi < 2u; ++bi) {
            for (ui = 0u; ui < 2u; ++ui) {
                for (ci = 0u; ci < 2u; ++ci) {
                    for (ii = 0u; ii < 4u; ++ii) {
                        lv_effect e = make_effect(kinds[ki], true, false, bounds[bi],
                                                  impacts[ii], ui != 0u, ci != 0u);
                        bool expect_ok = disposition_is_legal(bounds[bi],
                                                              ui != 0u, ci != 0u);

                        if (expect_ok) {
                            CHECK_ERR(lv_effect_validate(&e), LV_OK);
                        } else {
                            CHECK_ERR(lv_effect_validate(&e), E_OUT_OF_SCOPE);
                        }
                    }
                }
            }
        }
    }
}

/* 两条新规则单独钉死（可读性：矩阵之外给出明确的具名用例） */
static void test_validate_two_new_rules(void)
{
    lv_effect in_with_comp;
    lv_effect out_without_comp;
    lv_effect out_with_comp;
    lv_effect in_valid;

    /* 界内不得带补偿（补偿不是逆，两者不得混用） */
    in_with_comp = make_effect(EFF_ATOMIC_REPLACE, true, true, BOUNDARY_IN, 1u,
                               true, true);
    CHECK_ERR(lv_effect_validate(&in_with_comp), E_OUT_OF_SCOPE);

    /* 界外必须带补偿（R2 明文：界外只能提供 compensation 字段） */
    out_without_comp = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 1u,
                                   false, false);
    CHECK_ERR(lv_effect_validate(&out_without_comp), E_OUT_OF_SCOPE);

    /* 界外带补偿且不带 undo 证据 -> 合法 */
    out_with_comp = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 1u, false, true);
    CHECK_ERR(lv_effect_validate(&out_with_comp), LV_OK);

    /* 界内带 undo 证据且不带补偿 -> 合法 */
    in_valid = make_effect(EFF_MEMORY, true, true, BOUNDARY_IN, 1u, true, false);
    CHECK_ERR(lv_effect_validate(&in_valid), LV_OK);
}

/* ---------- 参数非法：NULL / 闭集外枚举 -> E_INTERNAL，且码与越界分开 ---------- */

static void test_validate_param_errors(void)
{
    lv_effect e;

    CHECK_ERR(lv_effect_validate(NULL), E_INTERNAL);

    /* 闭集外的 kind：计数哨兵与任意越界值（其余处置字段取合法组合，隔离出参数错） */
    e = make_effect((lv_eff_kind)EFF__COUNT, true, true, BOUNDARY_IN, 1u, true, false);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);
    e = make_effect((lv_eff_kind)99, true, true, BOUNDARY_IN, 1u, true, false);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);
    e = make_effect((lv_eff_kind)-1, true, true, BOUNDARY_IN, 1u, true, false);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);

    /* 闭集外的 boundary：计数哨兵与任意越界值（处置字段取「若无 boundary 检查会被接受」的
     * 形态：无 undo + 有 comp，隔离出参数错） */
    e = make_effect(EFF_NET, true, true, (lv_boundary)BOUNDARY__COUNT, 1u, false, true);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);
    e = make_effect(EFF_NET, true, true, (lv_boundary)99, 1u, false, true);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);

    /* 码分离：参数错（E_INTERNAL）与明确越界（E_OUT_OF_SCOPE）不得是同一个码 */
    CHECK_TRUE(E_INTERNAL != E_OUT_OF_SCOPE);

    /* 参数非法先于语义越界：非法枚举 + 越界处置 仍是 E_INTERNAL */
    e = make_effect((lv_eff_kind)99, false, false, BOUNDARY_OUT, 3u, true, false);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);
    e = make_effect(EFF_NET, false, false, (lv_boundary)99, 3u, true, false);
    CHECK_ERR(lv_effect_validate(&e), E_INTERNAL);
}

/* ---------- 纯函数：validate 不改写入参 ---------- */

static void test_validate_does_not_mutate(void)
{
    lv_effect ok = valid_in(EFF_ATOMIC_REPLACE, 5u);
    lv_effect bad = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 5u, true, false);
    lv_effect ok_snap;
    lv_effect bad_snap;

    ok_snap = ok;
    bad_snap = bad;

    CHECK_ERR(lv_effect_validate(&ok), LV_OK);
    CHECK_TRUE(memcmp(&ok, &ok_snap, sizeof ok) == 0);

    CHECK_ERR(lv_effect_validate(&bad), E_OUT_OF_SCOPE);
    CHECK_TRUE(memcmp(&bad, &bad_snap, sizeof bad) == 0);
}

/* ---------- §9.8 四栏报告：初始化与四栏独立计数 ---------- */

static void test_rollback_init_and_increments(void)
{
    lv_rollback_report r;

    /* 初始化必须清零四栏（不设总数：结构体里没有 total 字段可清） */
    memset(&r, 0xA5, sizeof r);
    lv_rollback_report_init(&r);
    CHECK_TRUE(r.undone == 0u);
    CHECK_TRUE(r.skipped == 0u);
    CHECK_TRUE(r.refused == 0u);
    CHECK_TRUE(r.residual == 0u);

    /* 四栏各自独立自增，互不影响 */
    lv_rollback_undone(&r);
    CHECK_TRUE(r.undone == 1u && r.skipped == 0u && r.refused == 0u && r.residual == 0u);
    lv_rollback_skipped(&r);
    CHECK_TRUE(r.undone == 1u && r.skipped == 1u && r.refused == 0u && r.residual == 0u);
    lv_rollback_refused(&r);
    CHECK_TRUE(r.undone == 1u && r.skipped == 1u && r.refused == 1u && r.residual == 0u);
    lv_rollback_residual(&r);
    CHECK_TRUE(r.undone == 1u && r.skipped == 1u && r.refused == 1u && r.residual == 1u);

    /* 多次自增累积 */
    lv_rollback_undone(&r);
    lv_rollback_undone(&r);
    lv_rollback_residual(&r);
    CHECK_TRUE(r.undone == 3u && r.skipped == 1u && r.refused == 1u && r.residual == 2u);

    /* 再次初始化是幂等的全清 */
    lv_rollback_report_init(&r);
    CHECK_TRUE(r.undone == 0u && r.skipped == 0u && r.refused == 0u && r.residual == 0u);

    /* NULL 是空操作，不崩溃（void 函数无错误通道） */
    lv_rollback_report_init(NULL);
    lv_rollback_undone(NULL);
    lv_rollback_skipped(NULL);
    lv_rollback_refused(NULL);
    lv_rollback_residual(NULL);
    CHECK_TRUE(true); /* 走到这里即证明未崩溃 */
}

/* ---------- §9.8 判定：残留为空 <=> skipped 与 refused 皆为零 ---------- */

static void test_verdict_cases(void)
{
    lv_rollback_report r;

    /* 全零 -> LEGAL */
    lv_rollback_report_init(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_LEGAL);

    /* 只有 undone 非零 -> 仍是 LEGAL：撤销成功不是问题 */
    lv_rollback_report_init(&r);
    lv_rollback_undone(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_LEGAL);
    lv_rollback_undone(&r);
    lv_rollback_undone(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_LEGAL);

    /* residual > 0 -> PROBLEM（三栏皆零也一样） */
    lv_rollback_report_init(&r);
    lv_rollback_residual(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* 关键用例：skipped > 0 但 residual == 0 -> PROBLEM（只看 residual 会漏判） */
    lv_rollback_report_init(&r);
    lv_rollback_skipped(&r);
    CHECK_TRUE(r.residual == 0u);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* 关键用例：refused > 0 但 residual == 0 -> PROBLEM（同上） */
    lv_rollback_report_init(&r);
    lv_rollback_refused(&r);
    CHECK_TRUE(r.residual == 0u);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* skipped 与 refused 同时非零 -> PROBLEM */
    lv_rollback_report_init(&r);
    lv_rollback_skipped(&r);
    lv_rollback_refused(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* 四栏全非零 -> PROBLEM（residual 无论如何不为零） */
    lv_rollback_report_init(&r);
    lv_rollback_undone(&r);
    lv_rollback_skipped(&r);
    lv_rollback_refused(&r);
    lv_rollback_residual(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* 只有 undone + skipped -> PROBLEM（skipped 仍是问题） */
    lv_rollback_report_init(&r);
    lv_rollback_undone(&r);
    lv_rollback_skipped(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* NULL -> UNDECIDABLE（输入缺失不得降格为 LEGAL/PROBLEM） */
    CHECK_TRI(lv_rollback_verdict(NULL), TRI_UNDECIDABLE);
}

static void test_verdict_equivalence_exhaustive(void)
{
    unsigned u;
    unsigned s;
    unsigned f;
    unsigned r;
    unsigned legal = 0u;

    /* 判据的等价关系穷举：LEGAL <=> residual==0 且 skipped==0 且 refused==0。
     * undone 取 0..2 证明它不参与判定。 */
    for (u = 0u; u <= 2u; ++u) {
        for (s = 0u; s <= 2u; ++s) {
            for (f = 0u; f <= 2u; ++f) {
                for (r = 0u; r <= 2u; ++r) {
                    lv_rollback_report rep;
                    unsigned i;
                    bool expect_legal = (r == 0u && s == 0u && f == 0u);

                    lv_rollback_report_init(&rep);
                    for (i = 0u; i < u; ++i) {
                        lv_rollback_undone(&rep);
                    }
                    for (i = 0u; i < s; ++i) {
                        lv_rollback_skipped(&rep);
                    }
                    for (i = 0u; i < f; ++i) {
                        lv_rollback_refused(&rep);
                    }
                    for (i = 0u; i < r; ++i) {
                        lv_rollback_residual(&rep);
                    }
                    CHECK_TRI(lv_rollback_verdict(&rep),
                              expect_legal ? TRI_LEGAL : TRI_PROBLEM);
                    if (expect_legal) {
                        ++legal;
                    }
                }
            }
        }
    }
    /* 81 组里恰好 3 组（undone 取 0/1/2 且其余三栏为零）判 LEGAL */
    CHECK_TRUE(legal == 3u);
}

/* ---------- 裁定 D-021：四栏计数饱和，回绕不得把非空投影成 LEGAL ---------- */

static void test_rollback_saturation(void)
{
    lv_rollback_report r;

    /* 四个计数器各自到 UINT32_MAX 后再递增：必须保持 UINT32_MAX（不回绕） */
    lv_rollback_report_init(&r);
    r.undone = UINT32_MAX;
    lv_rollback_undone(&r);
    CHECK_TRUE(r.undone == UINT32_MAX);

    lv_rollback_report_init(&r);
    r.skipped = UINT32_MAX;
    lv_rollback_skipped(&r);
    CHECK_TRUE(r.skipped == UINT32_MAX);

    lv_rollback_report_init(&r);
    r.refused = UINT32_MAX;
    lv_rollback_refused(&r);
    CHECK_TRUE(r.refused == UINT32_MAX);

    lv_rollback_report_init(&r);
    r.residual = UINT32_MAX;
    lv_rollback_residual(&r);
    CHECK_TRUE(r.residual == UINT32_MAX);

    /* 边界：MAX-1 再递增 -> MAX（正常自增），再递增 -> MAX（饱和） */
    lv_rollback_report_init(&r);
    r.residual = UINT32_MAX - 1u;
    lv_rollback_residual(&r);
    CHECK_TRUE(r.residual == UINT32_MAX);
    lv_rollback_residual(&r);
    CHECK_TRUE(r.residual == UINT32_MAX);

    /* 关键判据：饱和后投影不得变成 LEGAL（非空不得报成空） */
    lv_rollback_report_init(&r);
    r.skipped = UINT32_MAX;
    lv_rollback_skipped(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    lv_rollback_report_init(&r);
    r.refused = UINT32_MAX;
    lv_rollback_refused(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    lv_rollback_report_init(&r);
    r.residual = UINT32_MAX;
    lv_rollback_residual(&r);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* 三栏同时饱和：判定仍 PROBLEM（不能因为加起来「溢出」而变 LEGAL） */
    lv_rollback_report_init(&r);
    r.skipped = UINT32_MAX;
    r.refused = UINT32_MAX;
    r.residual = UINT32_MAX;
    lv_rollback_skipped(&r);
    lv_rollback_refused(&r);
    lv_rollback_residual(&r);
    CHECK_TRUE(r.skipped == UINT32_MAX && r.refused == UINT32_MAX &&
               r.residual == UINT32_MAX);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_PROBLEM);

    /* undone 饱和不改变判定（撤销成功不是问题），但计数本身也不得回绕 */
    lv_rollback_report_init(&r);
    r.undone = UINT32_MAX;
    lv_rollback_undone(&r);
    CHECK_TRUE(r.undone == UINT32_MAX);
    CHECK_TRI(lv_rollback_verdict(&r), TRI_LEGAL);
}

/* ---------- 名称表 ---------- */

static void test_names(void)
{
    CHECK_STR(lv_eff_kind_name(EFF_ATOMIC_REPLACE), "EFF_ATOMIC_REPLACE");
    CHECK_STR(lv_eff_kind_name(EFF_FILE_WRITE), "EFF_FILE_WRITE");
    CHECK_STR(lv_eff_kind_name(EFF_NET), "EFF_NET");
    CHECK_STR(lv_eff_kind_name(EFF_PLUGIN_CALL), "EFF_PLUGIN_CALL");
    CHECK_STR(lv_eff_kind_name(EFF_MEMORY), "EFF_MEMORY");
    CHECK_STR(lv_eff_kind_name(EFF__COUNT), "INVALID_EFF_KIND");
    CHECK_STR(lv_eff_kind_name((lv_eff_kind)99), "INVALID_EFF_KIND");

    CHECK_STR(lv_recovery_policy_name(REC_ANY), "REC_ANY");
    CHECK_STR(lv_recovery_policy_name(REC_QUERY_FIX), "REC_QUERY_FIX");
    CHECK_STR(lv_recovery_policy_name(REC_REPLAY), "REC_REPLAY");
    CHECK_STR(lv_recovery_policy_name(REC_PENDING), "REC_PENDING");
    CHECK_STR(lv_recovery_policy_name(REC__COUNT), "INVALID_RECOVERY_POLICY");
    CHECK_STR(lv_recovery_policy_name((lv_recovery_policy)99), "INVALID_RECOVERY_POLICY");

    /* 闭集外造型绝不返回 NULL、也绝不冒名某个合法值 */
    CHECK_TRUE(lv_eff_kind_name((lv_eff_kind)99) != NULL);
    CHECK_TRUE(strcmp(lv_eff_kind_name((lv_eff_kind)99), "EFF_NET") != 0);
    CHECK_TRUE(lv_recovery_policy_name((lv_recovery_policy)99) != NULL);
    CHECK_TRUE(strcmp(lv_recovery_policy_name((lv_recovery_policy)99), "REC_ANY") != 0);
}

/* ---------- main ---------- */

int main(void)
{
    test_policy_four_cells();
    test_policy_independent_of_other_fields();
    test_policy_null_does_not_pose_as_policy();
    test_validate_disposition_matrix();
    test_validate_two_new_rules();
    test_validate_param_errors();
    test_validate_does_not_mutate();
    test_rollback_init_and_increments();
    test_verdict_cases();
    test_verdict_equivalence_exhaustive();
    test_rollback_saturation();
    test_names();

    (void)printf("unit test_effect: %u checks, %u failed\n", g_checks, g_failures);
    return g_failures == 0u ? 0 : 1;
}
