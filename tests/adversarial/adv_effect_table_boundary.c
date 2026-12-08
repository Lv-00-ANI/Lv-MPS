/* adv_effect_table_boundary.c -- B7v 证伪用例
 *
 * 被证伪主张（src/kernel/recovery.h L50-59「2x2 决策表」+ src/kernel/effect.c L67-91）：
 *   「queryable x idempotent 四格穷尽且四策略互不相同；策略只依赖这两列；
 *     (不可查, 非幂等) 是待定清单唯一来源；NULL 返回闭集外哨兵、不冒充四策略。」
 * 规格依据：§9.5 决策表（四行逐字）。
 *
 * 攻击方向：
 *   1) 四格是否真的四射：4 个 (q,idem) 组合的输出必须两两不同（否则「四格四策略」是假的）；
 *   2) 「非法组合」：把 kind/boundary 取闭集外造型、处置槽取任意组合、impact 取边界值，
 *      策略仍须只由 (q,idem) 决定（策略函数不做校验；调用方先 validate —— 这是分工，
 *      本用例钉住「不因其它字段而改判」）；
 *   3) 枚举闭集：REC__COUNT 哨兵必须在四策略之外，四个名字两两不同、哨兵名不冒名；
 *   4) NULL：不得冒充任一确定策略（§13.0 无法判定不降格）。
 * 独立工具：期望值由本文件按 §9.5 表逐字重写（oracle_policy），不复用实现分支。
 * 主张者：j-effect（B7-a）/ j-journal（B7-b）。
 * 依据：LV-MPS-ENG-SPEC-001@v1.2；论域版本 DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 约定：断言全部成立 -> 退出码 0；找到反例 -> 退出码非 0。
 * 本文件不写业务代码、不改实现；只用公开接口 + 独立 oracle。
 */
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

/* 构造效果声明：所有字段显式给值（含闭集外造型），零化填充位以便逐字节断言。 */
static void mk_effect(lv_effect *e, int kind, bool q, bool idem, int boundary,
                      uint32_t impact, bool undo, bool comp)
{
    (void)memset(e, 0, sizeof *e);
    e->kind             = (lv_eff_kind)kind;
    e->queryable        = q;
    e->idempotent       = idem;
    e->boundary         = (lv_boundary)boundary;
    e->impact           = impact;
    e->has_undo_proof   = undo;
    e->has_compensation = comp;
}

/* 独立 oracle：§9.5 表格逐字（不看任何其它字段）。 */
static lv_recovery_policy oracle_policy(bool q, bool idem)
{
    if (q && idem) {
        return REC_ANY;
    }
    if (q && !idem) {
        return REC_QUERY_FIX;
    }
    if (!q && idem) {
        return REC_REPLAY;
    }
    return REC_PENDING;
}

int main(void)
{
    /* 闭集内 + 闭集外造型：策略与这些字段无关（策略函数不是校验器） */
    static const int kinds[8]  = {0, 1, 2, 3, 4, (int)EFF__COUNT, -1, 77};
    static const int bounds[5] = {0, 1, (int)BOUNDARY__COUNT, -1, 55};
    static const uint32_t impacts[3] = {0u, 1u, UINT32_MAX};
    unsigned ki;
    unsigned bi;
    unsigned ui;
    unsigned ci;
    unsigned mi;
    unsigned qi;
    unsigned ii;
    unsigned cell;

    /* ---------- 1. 四格穷尽 + 只依赖两列（kind/boundary/处置/impact 全组合扫） ---------- */
    for (ki = 0u; ki < 8u; ++ki) {
        for (bi = 0u; bi < 5u; ++bi) {
            for (ui = 0u; ui < 2u; ++ui) {
                for (ci = 0u; ci < 2u; ++ci) {
                    for (mi = 0u; mi < 3u; ++mi) {
                        for (qi = 0u; qi < 2u; ++qi) {
                            for (ii = 0u; ii < 2u; ++ii) {
                                lv_effect e;
                                bool q = (qi != 0u);
                                bool idem = (ii != 0u);
                                lv_recovery_policy got;
                                lv_recovery_policy want;

                                mk_effect(&e, kinds[ki], q, idem, bounds[bi],
                                          impacts[mi], ui != 0u, ci != 0u);
                                got = lv_effect_policy(&e);
                                want = oracle_policy(q, idem);
                                ADV_CHECK(got == want,
                                          "策略只应依赖 (queryable,idem)=(%d,%d)，实际 %d 期望 %d"
                                          "（kind=%d boundary=%d undo=%u comp=%u impact=%u）",
                                          (int)q, (int)idem, (int)got, (int)want,
                                          kinds[ki], bounds[bi], ui, ci, impacts[mi]);
                            }
                        }
                    }
                }
            }
        }
    }

    /* ---------- 2. 四格输出两两不同：四格必须真的四射 ---------- */
    {
        lv_recovery_policy got4[4];
        int qv;
        int iv;

        for (qv = 0; qv < 2; ++qv) {
            for (iv = 0; iv < 2; ++iv) {
                lv_effect e;

                /* 故意用「越界处置」造型：策略与处置无关，仍须给出该格策略 */
                mk_effect(&e, (int)EFF__COUNT, qv != 0, iv != 0,
                          (int)BOUNDARY__COUNT, 0u, true, true);
                cell = (unsigned)(qv * 2 + iv);
                got4[cell] = lv_effect_policy(&e);
            }
        }
        for (qi = 0u; qi < 4u; ++qi) {
            for (ii = qi + 1u; ii < 4u; ++ii) {
                ADV_CHECK(got4[qi] != got4[ii],
                          "四格中第 %u 格与第 %u 格压成同一策略 %d（四格不互异）",
                          qi, ii, (int)got4[qi]);
            }
        }
        for (qi = 0u; qi < 4u; ++qi) {
            ADV_CHECK(got4[qi] != REC__COUNT,
                      "四格输出不得是计数哨兵 REC__COUNT（第 %u 格）", qi);
        }
    }

    /* ---------- 3. 待定清单唯一来源：四格中恰有一格是 REC_PENDING ---------- */
    {
        unsigned pending = 0u;

        for (qi = 0u; qi < 2u; ++qi) {
            for (ii = 0u; ii < 2u; ++ii) {
                lv_effect e;
                bool q = (qi != 0u);
                bool idem = (ii != 0u);

                mk_effect(&e, 0, q, idem, 0, 1u, true, false);
                if (lv_effect_policy(&e) == REC_PENDING) {
                    ++pending;
                    ADV_CHECK(!q && !idem,
                              "REC_PENDING 出现在 (q,idem)=(%d,%d)，不是右下角", (int)q, (int)idem);
                }
            }
        }
        ADV_CHECK(pending == 1u, "四格中 REC_PENDING 应恰有 1 格，实际 %u", pending);
    }

    /* ---------- 4. 枚举闭集与名称：哨兵不冒名、名字两两不同 ---------- */
    {
        static const lv_recovery_policy four[4] = {REC_ANY, REC_QUERY_FIX, REC_REPLAY, REC_PENDING};
        unsigned i;
        unsigned j;

        ADV_CHECK((int)REC__COUNT == 4, "REC__COUNT 应为 4（四策略的计数哨兵），实际 %d", (int)REC__COUNT);
        for (i = 0u; i < 4u; ++i) {
            ADV_CHECK(four[i] != REC__COUNT, "第 %u 个策略等于计数哨兵", i);
            ADV_CHECK((int)four[i] >= 0 && (int)four[i] < 4,
                      "第 %u 个策略取值 %d 落在 [0,4) 之外", i, (int)four[i]);
            for (j = i + 1u; j < 4u; ++j) {
                ADV_CHECK(strcmp(lv_recovery_policy_name(four[i]),
                                 lv_recovery_policy_name(four[j])) != 0,
                          "策略 %u 与 %u 的名字相同（名称表冒名/别名）", i, j);
            }
        }
        ADV_CHECK(strcmp(lv_recovery_policy_name(REC__COUNT), "INVALID_RECOVERY_POLICY") == 0,
                  "REC__COUNT 的名称应为哨兵串 INVALID_RECOVERY_POLICY，实际 %s",
                  lv_recovery_policy_name(REC__COUNT));
        for (i = 0u; i < 4u; ++i) {
            ADV_CHECK(strcmp(lv_recovery_policy_name(REC__COUNT),
                             lv_recovery_policy_name(four[i])) != 0,
                      "计数哨兵的名称冒名了第 %u 个策略", i);
        }
    }

    /* ---------- 5. NULL：无法判定不降格（不得冒充四策略之一） ---------- */
    {
        lv_recovery_policy p = lv_effect_policy(NULL);
        static const lv_recovery_policy four[4] = {REC_ANY, REC_QUERY_FIX, REC_REPLAY, REC_PENDING};
        unsigned i;

        ADV_CHECK(p == REC__COUNT, "policy(NULL) 应为闭集外哨兵 REC__COUNT，实际 %d", (int)p);
        for (i = 0u; i < 4u; ++i) {
            ADV_CHECK(p != four[i], "policy(NULL) 冒充了第 %u 个确定策略", i);
        }
        ADV_CHECK(lv_recovery_policy_name(p) != NULL, "哨兵名称不得为 NULL");
        ADV_CHECK(strcmp(lv_recovery_policy_name(p), "INVALID_RECOVERY_POLICY") == 0,
                  "policy(NULL) 的名称应为 INVALID_RECOVERY_POLICY");
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 2x2 决策表 / 边界输入找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 2x2 决策表四格四射、只依赖两列、NULL 不降格（%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}
