/* test_report.c —— A3 单元测试：三态报告（§13.0 / §13.1 / I-R3）与名称表（§14.7）
 *
 * 论域版本：DOMAIN-1
 * 覆盖：lv_report_init / lv_report_pass / lv_report_fail / lv_report_unknown /
 *       lv_report_warn / lv_report_project / lv_err_name / lv_tri_name
 *       （每条函数至少一个用例）。
 * 三层：等价类（原始项组合、闭集/闭集外）、边界（expected=0/1、UINT32_MAX、非法造型）、
 *       性质（I-R1、I-R2、I-R3、警告中性、失败吸收未知只发生在投影时）。
 */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lv_mps.h"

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

#define CHECK_STR_EQ(actual, expected)                                         \
    do {                                                                       \
        const char *a_ = (actual);                                             \
        const char *x_ = (expected);                                           \
        ++g_checks;                                                            \
        if (a_ == NULL || strcmp(a_, x_) != 0) {                               \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  \"%s\" != \"%s\"\n",         \
                          __FILE__, __LINE__, a_ ? a_ : "(null)", x_);          \
        }                                                                      \
    } while (0)

/* I-R3：checked == passes + failures + unknowns（uint32 模 2^32，与 API 自增一致） */
#define CHECK_IR3(r)                                                           \
    CHECK_TRUE((r).checked == (uint32_t)((r).passes + (r).failures + (r).unknowns))

/* 用 API 构造报告：每个被检查项恰好调用 pass / fail / unknown 三者之一。 */
static lv_report make_report(uint32_t expected,
                             uint32_t n_pass, uint32_t n_fail,
                             uint32_t n_unk, uint32_t n_warn)
{
    lv_report r;
    uint32_t i;

    lv_report_init(&r, expected);
    for (i = 0u; i < n_pass; ++i) {
        lv_report_pass(&r);
    }
    for (i = 0u; i < n_fail; ++i) {
        lv_report_fail(&r);
    }
    for (i = 0u; i < n_unk; ++i) {
        lv_report_unknown(&r);
    }
    for (i = 0u; i < n_warn; ++i) {
        lv_report_warn(&r);
    }
    return r;
}

/* 直接写字段构造「大数一致态」：仅用于无法用循环到达的边界，
 * checked 由分量按 I-R3 导出（与 API 自增等价）。 */
static lv_report make_raw(uint32_t expected, uint32_t passes, uint32_t failures,
                          uint32_t unknowns, uint32_t warnings)
{
    lv_report r;

    lv_report_init(&r, expected);
    r.passes = passes;
    r.failures = failures;
    r.unknowns = unknowns;
    r.warnings = warnings;
    r.checked = passes + failures + unknowns;
    return r;
}

/* ---------- lv_report_init ---------- */

static void test_lv_report_init_zeroes_all_fields(void)
{
    lv_report r;
    lv_report_init(&r, 7u);
    CHECK_TRUE(r.checked == 0u);
    CHECK_TRUE(r.expected == 7u);
    CHECK_TRUE(r.passes == 0u);
    CHECK_TRUE(r.failures == 0u);
    CHECK_TRUE(r.unknowns == 0u);
    CHECK_TRUE(r.warnings == 0u);
    CHECK_IR3(r);
}

static void test_lv_report_init_boundaries(void)
{
    lv_report a;
    lv_report b;

    lv_report_init(&a, 0u);          /* 预期基数就是 0：合法空集 */
    CHECK_TRUE(a.expected == 0u);
    CHECK_TRUE(a.checked == 0u);

    lv_report_init(&b, UINT32_MAX);  /* 上界不得截断 */
    CHECK_TRUE(b.expected == UINT32_MAX);
    CHECK_TRUE(b.passes == 0u);
    CHECK_TRUE(b.failures == 0u);
}

 /* ---------- lv_report_pass / fail / unknown / warn ---------- */

static void test_lv_report_pass_counts(void)
{
    lv_report r;
    lv_report_init(&r, 3u);
    lv_report_pass(&r);
    lv_report_pass(&r);
    CHECK_TRUE(r.passes == 2u);
    CHECK_TRUE(r.checked == 2u);        /* checked 是导出量，随记录函数自增 */
    CHECK_TRUE(r.failures == 0u);
    CHECK_TRUE(r.unknowns == 0u);
    CHECK_TRUE(r.warnings == 0u);
    CHECK_IR3(r);
}

static void test_lv_report_fail_counts(void)
{
    lv_report r;
    lv_report_init(&r, 2u);
    lv_report_fail(&r);
    lv_report_fail(&r);
    CHECK_TRUE(r.failures == 2u);
    CHECK_TRUE(r.checked == 2u);
    CHECK_TRUE(r.passes == 0u);
    CHECK_TRUE(r.unknowns == 0u);
    CHECK_IR3(r);
}

static void test_lv_report_unknown_counts(void)
{
    lv_report r;
    lv_report_init(&r, 1u);
    lv_report_unknown(&r);
    CHECK_TRUE(r.unknowns == 1u);
    CHECK_TRUE(r.checked == 1u);
    CHECK_TRUE(r.passes == 0u);
    CHECK_TRUE(r.failures == 0u);
    CHECK_IR3(r);
}

static void test_lv_report_warn_counts_and_stays_out_of_checked(void)
{
    lv_report r;
    lv_report_init(&r, 2u);
    lv_report_warn(&r);
    lv_report_warn(&r);
    lv_report_warn(&r);
    CHECK_TRUE(r.warnings == 3u);
    CHECK_TRUE(r.checked == 0u);        /* 警告不计入 checked（I-R3） */
    CHECK_TRUE(r.passes == 0u);
    CHECK_TRUE(r.failures == 0u);
    CHECK_TRUE(r.unknowns == 0u);
    CHECK_IR3(r);
}

static void test_setters_keep_counters_independent(void)
{
    lv_report r;
    lv_report_init(&r, 3u);
    lv_report_pass(&r);
    lv_report_fail(&r);
    lv_report_unknown(&r);
    lv_report_warn(&r);
    CHECK_TRUE(r.passes == 1u);
    CHECK_TRUE(r.failures == 1u);
    CHECK_TRUE(r.unknowns == 1u);
    CHECK_TRUE(r.warnings == 1u);
    CHECK_TRUE(r.checked == 3u);        /* 警告不参与 */
    CHECK_IR3(r);
}

 /* ---------- 不变量 I-R3：记账一致性 ---------- */

static void test_invariant_r3_mixed_sequence(void)
{
    lv_report r;
    lv_report_init(&r, 10u);
    CHECK_IR3(r);
    lv_report_pass(&r);
    CHECK_IR3(r);
    lv_report_pass(&r);
    CHECK_IR3(r);
    lv_report_fail(&r);
    CHECK_IR3(r);
    lv_report_pass(&r);
    CHECK_IR3(r);
    lv_report_unknown(&r);
    CHECK_IR3(r);
    lv_report_warn(&r);                 /* 警告不改变任何分量与 checked */
    CHECK_IR3(r);
    lv_report_pass(&r);
    CHECK_IR3(r);

    CHECK_TRUE(r.passes == 4u);
    CHECK_TRUE(r.failures == 1u);
    CHECK_TRUE(r.unknowns == 1u);
    CHECK_TRUE(r.warnings == 1u);
    CHECK_TRUE(r.checked == 6u);
}

static void test_invariant_r3_large_and_wrap(void)
{
    lv_report big = make_raw(0u, UINT32_MAX, 0u, 0u, 0u);
    CHECK_TRUE(big.checked == UINT32_MAX);
    CHECK_IR3(big);
    CHECK_TRUE(lv_report_project(&big) == TRI_LEGAL);   /* 全过且无预期基数 */

    lv_report wrapped = make_raw(0u, UINT32_MAX, 1u, 0u, 0u);
    CHECK_IR3(wrapped);                 /* 模 2^32：UINT32_MAX + 1 == 0 */
    CHECK_TRUE(wrapped.checked == 0u);
    CHECK_TRUE(lv_report_project(&wrapped) == TRI_PROBLEM);  /* 失败吸收一切 */

    lv_report many = make_raw(UINT32_MAX, UINT32_MAX - 2u, 1u, 1u, 5u);
    CHECK_IR3(many);
    CHECK_TRUE(lv_report_project(&many) == TRI_PROBLEM);
}

static void test_invariant_r3_every_api_step_holds(void)
{
    /* 对可枚举的调用序列，逐步校验 I-R3 成立 */
    for (uint32_t expected = 0u; expected <= 5u; ++expected) {
        for (uint32_t np = 0u; np <= 3u; ++np) {
            for (uint32_t nf = 0u; nf <= 2u; ++nf) {
                for (uint32_t nu = 0u; nu <= 2u; ++nu) {
                    for (uint32_t nw = 0u; nw <= 2u; ++nw) {
                        lv_report r = make_report(expected, np, nf, nu, nw);
                        CHECK_IR3(r);
                        CHECK_TRUE(r.checked == np + nf + nu);
                    }
                }
            }
        }
    }
}

 /* ---------- lv_report_project：三类原始项（等价类） ---------- */

static void test_lv_report_project_empty_scope_legal(void)
{
    lv_report r = make_report(0u, 0u, 0u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_LEGAL);
}

static void test_lv_report_project_all_checked_legal(void)
{
    lv_report r = make_report(3u, 3u, 0u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_LEGAL);
}

static void test_lv_report_project_failure_is_problem(void)
{
    lv_report r = make_report(2u, 1u, 1u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_PROBLEM);
}

static void test_lv_report_project_unknown_is_undecidable(void)
{
    lv_report r = make_report(2u, 1u, 0u, 1u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_UNDECIDABLE);
}

static void test_lv_report_project_failure_absorbs_unknown(void)
{
    lv_report r = make_report(2u, 0u, 1u, 1u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_PROBLEM);

    /* 投影纪律 1：吸收只发生在投影时，报告对象中的明细必须保留 */
    CHECK_TRUE(r.failures == 1u);
    CHECK_TRUE(r.unknowns == 1u);
}

static void test_lv_report_project_warning_never_changes_state(void)
{
    lv_report legal = make_report(2u, 2u, 0u, 0u, 5u);
    lv_report unknown = make_report(2u, 1u, 0u, 1u, 5u);
    lv_report problem = make_report(2u, 1u, 1u, 0u, 5u);

    CHECK_TRUE(lv_report_project(&legal) == TRI_LEGAL);
    CHECK_TRUE(lv_report_project(&unknown) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_report_project(&problem) == TRI_PROBLEM);
}

static void test_lv_report_project_zero_checked_nonzero_expected(void)
{
    lv_report r5 = make_report(5u, 0u, 0u, 0u, 0u);
    lv_report r1 = make_report(1u, 0u, 0u, 0u, 0u);

    /* 规格 §13.1 表第二行：执行 0 项、预期基数非零 -> 失败 */
    CHECK_TRUE(lv_report_project(&r5) == TRI_PROBLEM);
    CHECK_TRUE(lv_report_project(&r1) == TRI_PROBLEM);

    /* 即使同时带未知，也不得变成 LEGAL */
    lv_report unk = make_report(5u, 0u, 0u, 1u, 0u);
    CHECK_TRUE(lv_report_project(&unk) == TRI_UNDECIDABLE);
}

static void test_lv_report_project_expected_zero_with_checks(void)
{
    /* 预期为零但确有检查：无失败/未知/记账矛盾 -> 投影按规则返回 LEGAL */
    lv_report r = make_report(0u, 3u, 0u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&r) == TRI_LEGAL);
}

static void test_lv_report_project_null_report(void)
{
    /* 输入缺失 -> 无法判定；绝不返回 LEGAL、绝不崩溃 */
    CHECK_TRUE(lv_report_project(NULL) == TRI_UNDECIDABLE);
}

static void test_setters_tolerate_null_report(void)
{
    /* void 接口无法回传错误码：无效指针记为零变更，绝不崩溃（规格 §14.2 I2 精神） */
    lv_report_init(NULL, 3u);
    lv_report_pass(NULL);
    lv_report_fail(NULL);
    lv_report_unknown(NULL);
    lv_report_warn(NULL);
    CHECK_TRUE(g_checks > 0u);
}

static void test_lv_report_project_is_deterministic(void)
{
    lv_report a = make_report(3u, 2u, 0u, 1u, 2u);
    lv_report b = make_report(3u, 2u, 0u, 1u, 2u);
    CHECK_TRUE(lv_report_project(&a) == lv_report_project(&b));
}

 /* ---------- 记账漂移（I-R3 被破坏）必须被检测 ---------- */

static void test_drift_checked_too_high_is_not_legal(void)
{
    lv_report r;
    lv_report_init(&r, 2u);
    lv_report_pass(&r);                 /* checked=1, passes=1 */
    r.checked = 7u;                     /* 人为破坏 I-R3 */
    CHECK_TRUE(lv_report_project(&r) != TRI_LEGAL);
    CHECK_TRUE(lv_report_project(&r) == TRI_PROBLEM);
}

static void test_drift_checked_too_low_is_not_legal(void)
{
    lv_report r;
    lv_report_init(&r, 2u);
    lv_report_pass(&r);                 /* checked=1, passes=1 */
    r.checked = 0u;                     /* 人为破坏 I-R3 */
    CHECK_TRUE(lv_report_project(&r) != TRI_LEGAL);
}

static void test_drift_with_failure_still_problem(void)
{
    lv_report r;
    lv_report_init(&r, 2u);
    lv_report_fail(&r);
    r.passes = 3u;                      /* 人为破坏 I-R3；失败吸收优先 */
    CHECK_TRUE(lv_report_project(&r) == TRI_PROBLEM);
}

 /* ---------- 不变量 I-R1 / I-R2（性质层） ---------- */

static void test_invariant_r1_zero_checked_never_legal(void)
{
    /* 规格 §14.5 I-R1：expected 非零、checked 为零，必为无法判定或失败；逐组合穷举 */
    for (uint32_t expected = 1u; expected <= 64u; ++expected) {
        for (uint32_t nf = 0u; nf <= 1u; ++nf) {
            for (uint32_t nu = 0u; nu <= 1u; ++nu) {
                for (uint32_t nw = 0u; nw <= 1u; ++nw) {
                    lv_report r = make_report(expected, 0u, nf, nu, nw);
                    CHECK_TRUE(lv_report_project(&r) != TRI_LEGAL);
                }
            }
        }
    }

    /* 唯一允许的空集合法：expected == 0 且 checked == 0 */
    lv_report empty = make_report(0u, 0u, 0u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&empty) == TRI_LEGAL);
}

static void test_invariant_r2_no_zero_criteria_pass(void)
{
    /* 不存在「零判据返回通过」的路径：
     * LEGAL 蕴含 (failures==0 且 unknowns==0 且 (expected==0 或 checked>0)) */
    for (uint32_t expected = 0u; expected <= 5u; ++expected) {
        for (uint32_t np = 0u; np <= 6u; ++np) {
            for (uint32_t nf = 0u; nf <= 1u; ++nf) {
                for (uint32_t nu = 0u; nu <= 1u; ++nu) {
                    for (uint32_t nw = 0u; nw <= 1u; ++nw) {
                        lv_report r = make_report(expected, np, nf, nu, nw);
                        lv_tri v = lv_report_project(&r);
                        CHECK_IR3(r);
                        if (v == TRI_LEGAL) {
                            CHECK_TRUE(r.failures == 0u);
                            CHECK_TRUE(r.unknowns == 0u);
                            CHECK_TRUE(r.expected == 0u || r.checked > 0u);
                        }
                    }
                }
            }
        }
    }
}

 /* ---------- lv_err_name：§14.7 闭集 ---------- */

static const struct err_name_case {
    lv_err      code;
    const char *name;
} k_err_cases[] = {
    { LV_OK,                   "E_OK" },
    { E_STALE_HANDLE,          "E_STALE_HANDLE" },
    { E_TYPE_MISMATCH,         "E_TYPE_MISMATCH" },
    { E_OWNER_MISMATCH,        "E_OWNER_MISMATCH" },
    { E_OUT_OF_SCOPE,          "E_OUT_OF_SCOPE" },
    { E_UNJUDGED,              "E_UNJUDGED" },
    { E_LEASE_EXPIRED,         "E_LEASE_EXPIRED" },
    { E_NOT_READY,             "E_NOT_READY" },
    { E_DRAINING,              "E_DRAINING" },
    { E_DESTROYED,             "E_DESTROYED" },
    { E_POOL_GONE,             "E_POOL_GONE" },
    { E_POOL_EPOCH,            "E_POOL_EPOCH" },
    { E_POOL_FULL,             "E_POOL_FULL" },
    { E_NOT_POOLABLE,          "E_NOT_POOLABLE" },
    { E_ARENA_FULL,            "E_ARENA_FULL" },
    { E_INTERNAL,              "E_INTERNAL" }
};

static void test_lv_err_name_closed_set(void)
{
    size_t n = sizeof k_err_cases / sizeof k_err_cases[0];

    for (size_t i = 0; i < n; ++i) {
        const char *name = lv_err_name(k_err_cases[i].code);
        CHECK_TRUE(name != NULL);
        CHECK_STR_EQ(name, k_err_cases[i].name);
        CHECK_TRUE(strcmp(name, "E_UNKNOWN_CODE") != 0);
    }
}

static void test_lv_err_name_is_stable(void)
{
    size_t n = sizeof k_err_cases / sizeof k_err_cases[0];

    /* 同名重复调用，内容必须一致（稳定字符串） */
    for (size_t i = 0; i < n; ++i) {
        const char *a = lv_err_name(k_err_cases[i].code);
        const char *b = lv_err_name(k_err_cases[i].code);
        CHECK_TRUE(a != NULL);
        CHECK_TRUE(b != NULL);
        CHECK_TRUE(strcmp(a, b) == 0);
    }
}

static void test_lv_err_name_names_are_distinct(void)
{
    size_t n = sizeof k_err_cases / sizeof k_err_cases[0];

    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1u; j < n; ++j) {
            CHECK_TRUE(strcmp(lv_err_name(k_err_cases[i].code),
                              lv_err_name(k_err_cases[j].code)) != 0);
        }
    }
}

static void test_lv_err_name_unknown_code(void)
{
    /* 22 / 50 = 已删除码（收尾批次任务 A，见 audit/spec-gaps.md G79）：
     * 它们不再是闭集成员，旧值必须回落到未知哨兵 —— 不得被名称表认领。 */
    static const int k_out_of_set[] = { 1, 7, 13, 22, 50, 99, 100, 200, 254, -1, INT_MAX };
    size_t n = sizeof k_err_cases / sizeof k_err_cases[0];
    size_t m = sizeof k_out_of_set / sizeof k_out_of_set[0];

    for (size_t i = 0; i < m; ++i) {
        const char *name = lv_err_name((lv_err)k_out_of_set[i]);
        CHECK_TRUE(name != NULL);
        CHECK_STR_EQ(name, "E_UNKNOWN_CODE");
        /* 未知码不得冒名为闭集内任一码 */
        for (size_t j = 0; j < n; ++j) {
            CHECK_TRUE(strcmp(name, lv_err_name(k_err_cases[j].code)) != 0);
        }
    }
}

/* ---------- 已删除码保留空洞（收尾批次任务 A；spec-gaps G79） ---------- */

static void test_lv_err_deleted_codes_keep_holes(void)
{
    /* 判据 1：删除不得重排历史码值 —— 否则日志里的旧码会被错误解释。
     * 空洞两侧的原值必须逐字保留（枚举是显式赋值的，重排只能靠人改错）。 */
    CHECK_TRUE((int)E_UNJUDGED == 21);
    CHECK_TRUE((int)E_LEASE_EXPIRED == 23);   /* 22 是空洞 */
    CHECK_TRUE((int)E_POOL_EPOCH == 41);
    CHECK_TRUE((int)E_ARENA_FULL == 51);      /* 50 是空洞 */
    CHECK_TRUE((int)E_INTERNAL == 255);

    /* 判据 2：22 / 50 已不是 §14.7 闭集成员：名称表必须回落到未知哨兵，
     * 不得冒名为被删除的旧名（旧名不是「预留」，是「不存在」）。 */
    CHECK_STR_EQ(lv_err_name((lv_err)22), "E_UNKNOWN_CODE");
    CHECK_STR_EQ(lv_err_name((lv_err)50), "E_UNKNOWN_CODE");
    CHECK_TRUE(strcmp(lv_err_name((lv_err)22), "E_CONSTRAINT_CHANGED") != 0);
    CHECK_TRUE(strcmp(lv_err_name((lv_err)50), "E_DEPTH_EXCEEDED") != 0);
}

 /* ---------- lv_tri_name：§13.0 三值闭集 ---------- */

static void test_lv_tri_name_closed_set(void)
{
    CHECK_STR_EQ(lv_tri_name(TRI_LEGAL), "LEGAL");
    CHECK_STR_EQ(lv_tri_name(TRI_PROBLEM), "PROBLEM");
    CHECK_STR_EQ(lv_tri_name(TRI_UNDECIDABLE), "UNDECIDABLE");
}

static void test_lv_tri_name_is_stable(void)
{
    lv_tri values[3];
    values[0] = TRI_LEGAL;
    values[1] = TRI_PROBLEM;
    values[2] = TRI_UNDECIDABLE;
    for (size_t i = 0; i < 3u; ++i) {
        const char *a = lv_tri_name(values[i]);
        const char *b = lv_tri_name(values[i]);
        CHECK_TRUE(a != NULL);
        CHECK_TRUE(b != NULL);
        CHECK_TRUE(strcmp(a, b) == 0);
    }
}

static void test_lv_tri_name_names_are_distinct(void)
{
    CHECK_TRUE(strcmp(lv_tri_name(TRI_LEGAL), lv_tri_name(TRI_PROBLEM)) != 0);
    CHECK_TRUE(strcmp(lv_tri_name(TRI_LEGAL), lv_tri_name(TRI_UNDECIDABLE)) != 0);
    CHECK_TRUE(strcmp(lv_tri_name(TRI_PROBLEM), lv_tri_name(TRI_UNDECIDABLE)) != 0);
}

static void test_lv_tri_name_invalid_value(void)
{
    static const int k_out_of_set[] = { 3, 4, 99, -1, INT_MAX };
    size_t m = sizeof k_out_of_set / sizeof k_out_of_set[0];

    for (size_t i = 0; i < m; ++i) {
        const char *name = lv_tri_name((lv_tri)k_out_of_set[i]);
        CHECK_TRUE(name != NULL);
        CHECK_STR_EQ(name, "INVALID_TRI");
        /* 非法三态不得冒名为任一合法三态 */
        CHECK_TRUE(strcmp(name, lv_tri_name(TRI_LEGAL)) != 0);
        CHECK_TRUE(strcmp(name, lv_tri_name(TRI_PROBLEM)) != 0);
        CHECK_TRUE(strcmp(name, lv_tri_name(TRI_UNDECIDABLE)) != 0);
    }
}

 /* ---------- 违规样例的反向自检（证明负例真的会失败） ---------- */

static void test_required_negative_expectations_are_false(void)
{
    /* neg_report_zero_checked.c 的违规断言：expected=5 / checked=0 -> LEGAL */
    lv_report zero = make_report(5u, 0u, 0u, 0u, 0u);
    CHECK_TRUE(lv_report_project(&zero) != TRI_LEGAL);

    /* neg_report_downgrade.c 的违规断言：仅 unknowns -> PROBLEM */
    lv_report unknown = make_report(3u, 2u, 0u, 1u, 0u);
    CHECK_TRUE(lv_report_project(&unknown) != TRI_PROBLEM);

    /* neg_report_checked_drift.c 的违规断言：记账漂移 -> LEGAL */
    lv_report drift = make_report(2u, 1u, 0u, 0u, 0u);
    drift.checked = 9u;
    CHECK_TRUE(lv_report_project(&drift) != TRI_LEGAL);
}

int main(void)
{
    test_lv_report_init_zeroes_all_fields();
    test_lv_report_init_boundaries();
    test_lv_report_pass_counts();
    test_lv_report_fail_counts();
    test_lv_report_unknown_counts();
    test_lv_report_warn_counts_and_stays_out_of_checked();
    test_setters_keep_counters_independent();
    test_invariant_r3_mixed_sequence();
    test_invariant_r3_large_and_wrap();
    test_invariant_r3_every_api_step_holds();
    test_lv_report_project_empty_scope_legal();
    test_lv_report_project_all_checked_legal();
    test_lv_report_project_failure_is_problem();
    test_lv_report_project_unknown_is_undecidable();
    test_lv_report_project_failure_absorbs_unknown();
    test_lv_report_project_warning_never_changes_state();
    test_lv_report_project_zero_checked_nonzero_expected();
    test_lv_report_project_expected_zero_with_checks();
    test_lv_report_project_null_report();
    test_setters_tolerate_null_report();
    test_lv_report_project_is_deterministic();
    test_drift_checked_too_high_is_not_legal();
    test_drift_checked_too_low_is_not_legal();
    test_drift_with_failure_still_problem();
    test_invariant_r1_zero_checked_never_legal();
    test_invariant_r2_no_zero_criteria_pass();
    test_lv_err_name_closed_set();
    test_lv_err_name_is_stable();
    test_lv_err_name_names_are_distinct();
    test_lv_err_name_unknown_code();
    test_lv_err_deleted_codes_keep_holes();
    test_lv_tri_name_closed_set();
    test_lv_tri_name_is_stable();
    test_lv_tri_name_names_are_distinct();
    test_lv_tri_name_invalid_value();
    test_required_negative_expectations_are_false();

    (void)printf("unit test_report: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
