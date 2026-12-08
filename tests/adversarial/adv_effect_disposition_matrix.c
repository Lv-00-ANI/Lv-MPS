/* adv_effect_disposition_matrix.c -- B7v 证伪用例：效果声明边界规范 R1/R2/R3（§9.4）
 *
 * 被证伪主张（src/kernel/recovery.h L61-68「边界规范校验 R1-R4」+ src/kernel/effect.c L93-145）：
 *   「界内（BOUNDARY_IN）必须给 undo 证据、且不得给 compensation；
 *     界外（BOUNDARY_OUT）必须给 compensation、且不得给 undo 证据；
 *     违反 -> E_OUT_OF_SCOPE（明确越界）；参数非法（NULL/闭集外枚举）-> E_INTERNAL；
 *     validate 不改写入参。」
 * 主张者：j-effect（B7-a）；规格 §9.4 R1-R4（R4 无载体，G46 已登记，不在本层判）。
 *
 * 攻击方向（按派单逐条）：
 *   1) 界内给 compensation；2) 界外给 undo 证据；3) 界内无 undo 证据；
 *   4) 界外无 compensation（R2 正向义务）；5) 参数非法与语义越界的码分离；
 *   6) 五 kind x 两 boundary x 两处置槽 x 边界 impact 全矩阵穷举；
 *   7) validate 逐字节不改入参（每格 memcmp）。
 * 独立工具：期望结果由本文件按 R1-R3 逐字重写（oracle_validate），不复用实现顺序。 */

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

static void mk_effect(lv_effect *e, int kind, lv_boundary boundary,
                      uint32_t impact, bool undo, bool comp)
{
    (void)memset(e, 0, sizeof *e);
    e->kind             = (lv_eff_kind)kind;
    e->queryable        = true;
    e->idempotent       = true;
    e->boundary         = boundary;
    e->impact           = impact;
    e->has_undo_proof   = undo;
    e->has_compensation = comp;
}

static bool kind_in_closed_set(int kind)
{
    return kind == (int)EFF_ATOMIC_REPLACE || kind == (int)EFF_FILE_WRITE
        || kind == (int)EFF_NET || kind == (int)EFF_PLUGIN_CALL
        || kind == (int)EFF_MEMORY;
}

/* 独立 oracle：参数错（NULL / 闭集外枚举）优先；随后 R1-R3 的处置槽判据。 */
static lv_err oracle_validate(const lv_effect *e)
{
    if (e == NULL) {
        return E_INTERNAL;
    }
    if (!kind_in_closed_set((int)e->kind)) {
        return E_INTERNAL;
    }
    if ((int)e->boundary != (int)BOUNDARY_IN && (int)e->boundary != (int)BOUNDARY_OUT) {
        return E_INTERNAL;
    }
    if (e->boundary == BOUNDARY_IN) {
        /* 界内：逆是唯一合法处置；必须有证据、且不得混入补偿 */
        return (e->has_undo_proof && !e->has_compensation) ? LV_OK : E_OUT_OF_SCOPE;
    }
    /* 界外：补偿是唯一合法处置；必须有补偿、且不得用逆描述 */
    return (!e->has_undo_proof && e->has_compensation) ? LV_OK : E_OUT_OF_SCOPE;
}

static const char *err_short(lv_err e)
{
    return lv_err_name(e);
}

int main(void)
{
    static const int kinds[8]  = {0, 1, 2, 3, 4, (int)EFF__COUNT, -1, 99};
    static const int bounds[5] = {0, 1, (int)BOUNDARY__COUNT, -1, 99};
    static const uint32_t impacts[3] = {0u, 1u, UINT32_MAX};
    unsigned ki;
    unsigned bi;
    unsigned ui;
    unsigned ci;
    unsigned mi;

    /* ---------- 1. 全矩阵穷举 + 非变更（参数错优先于语义越界） ---------- */
    for (ki = 0u; ki < 8u; ++ki) {
        for (bi = 0u; bi < 5u; ++bi) {
            for (ui = 0u; ui < 2u; ++ui) {
                for (ci = 0u; ci < 2u; ++ci) {
                    for (mi = 0u; mi < 3u; ++mi) {
                        lv_effect e;
                        lv_effect snap;
                        lv_err got;
                        lv_err want;

                        mk_effect(&e, kinds[ki], (lv_boundary)bounds[bi], impacts[mi],
                                  ui != 0u, ci != 0u);
                        snap = e;
                        got = lv_effect_validate(&e);
                        want = oracle_validate(&snap);
                        ADV_CHECK(got == want,
                                  "validate(kind=%d,boundary=%d,undo=%u,comp=%u,impact=%u)"
                                  " -> %s，期望 %s",
                                  kinds[ki], bounds[bi], ui, ci, impacts[mi],
                                  err_short(got), err_short(want));
                        ADV_CHECK(memcmp(&e, &snap, sizeof e) == 0,
                                  "validate 改写了入参（kind=%d,boundary=%d,undo=%u,comp=%u）",
                                  kinds[ki], bounds[bi], ui, ci);
                    }
                }
            }
        }
    }

    /* ---------- 2. 四条规则逐条隔离（每条只违反一条；其余槽合法） ---------- */
    {
        lv_effect in_with_comp;      /* R2 反面：界内混入补偿 */
        lv_effect out_with_undo;     /* R1/R2：界外带 undo 证据 */
        lv_effect in_without_proof;  /* R3：界内无 undo 证据 */
        lv_effect out_without_comp;  /* R2 正向义务：界外无补偿 */
        lv_effect in_ok;
        lv_effect out_ok;

        mk_effect(&in_with_comp, (int)EFF_ATOMIC_REPLACE, BOUNDARY_IN, 1u, true, true);
        ADV_CHECK(lv_effect_validate(&in_with_comp) == E_OUT_OF_SCOPE,
                  "界内给 compensation 必须 E_OUT_OF_SCOPE（实际 %s）",
                  err_short(lv_effect_validate(&in_with_comp)));

        mk_effect(&out_with_undo, (int)EFF_NET, BOUNDARY_OUT, 1u, true, true);
        ADV_CHECK(lv_effect_validate(&out_with_undo) == E_OUT_OF_SCOPE,
                  "界外给 undo 证据必须 E_OUT_OF_SCOPE（R1/R2；实际 %s）",
                  err_short(lv_effect_validate(&out_with_undo)));

        mk_effect(&in_without_proof, (int)EFF_FILE_WRITE, BOUNDARY_IN, 1u, false, false);
        ADV_CHECK(lv_effect_validate(&in_without_proof) == E_OUT_OF_SCOPE,
                  "界内无 undo 证据必须 E_OUT_OF_SCOPE（R3；实际 %s）",
                  err_short(lv_effect_validate(&in_without_proof)));

        mk_effect(&out_without_comp, (int)EFF_PLUGIN_CALL, BOUNDARY_OUT, 1u, false, false);
        ADV_CHECK(lv_effect_validate(&out_without_comp) == E_OUT_OF_SCOPE,
                  "界外无 compensation 必须 E_OUT_OF_SCOPE（R2 正向义务；实际 %s）",
                  err_short(lv_effect_validate(&out_without_comp)));

        /* 对照组：合法形态必须接受（否则上面四条可能是恒拒绝） */
        mk_effect(&in_ok, (int)EFF_ATOMIC_REPLACE, BOUNDARY_IN, 1u, true, false);
        mk_effect(&out_ok, (int)EFF_NET, BOUNDARY_OUT, 1u, false, true);
        ADV_CHECK(lv_effect_validate(&in_ok) == LV_OK, "界内(undo,无comp)必须合法");
        ADV_CHECK(lv_effect_validate(&out_ok) == LV_OK, "界外(无undo,comp)必须合法");
    }

    /* ---------- 3. 参数错 vs 语义越界：码分离 + 参数优先 ---------- */
    {
        lv_effect bad_kind;   /* 闭集外 kind，但处置也越界 */
        lv_effect bad_bound;  /* 闭集外 boundary，但处置也越界 */
        lv_effect neg_kind;
        lv_effect neg_bound;

        ADV_CHECK(E_INTERNAL != E_OUT_OF_SCOPE,
                  "参数错码 E_INTERNAL 与越界码 E_OUT_OF_SCOPE 必须不同（§14.7 码分离）");

        mk_effect(&bad_kind, 99, BOUNDARY_IN, 1u, false, true); /* 两条违规 */
        ADV_CHECK(lv_effect_validate(&bad_kind) == E_INTERNAL,
                  "闭集外 kind + 越界处置必须是参数错 E_INTERNAL，实际 %s",
                  err_short(lv_effect_validate(&bad_kind)));

        mk_effect(&bad_bound, 0, (lv_boundary)99, 1u, true, true); /* 两条违规 */
        ADV_CHECK(lv_effect_validate(&bad_bound) == E_INTERNAL,
                  "闭集外 boundary + 越界处置必须是参数错 E_INTERNAL，实际 %s",
                  err_short(lv_effect_validate(&bad_bound)));

        /* 计数哨兵不是合法值（闭集外造型） */
        mk_effect(&neg_kind, (int)EFF__COUNT, BOUNDARY_IN, 1u, true, false);
        ADV_CHECK(lv_effect_validate(&neg_kind) == E_INTERNAL,
                  "kind=EFF__COUNT 是闭集外造型，必须 E_INTERNAL");
        mk_effect(&neg_bound, 0, (lv_boundary)BOUNDARY__COUNT, 1u, false, true);
        ADV_CHECK(lv_effect_validate(&neg_bound) == E_INTERNAL,
                  "boundary=BOUNDARY__COUNT 是闭集外造型，必须 E_INTERNAL");

        ADV_CHECK(lv_effect_validate(NULL) == E_INTERNAL,
                  "validate(NULL) 必须 E_INTERNAL，实际 %s", err_short(lv_effect_validate(NULL)));
    }

    /* ---------- 4. 空串/边界 impact 不影响校验（impact 不在效果登记门判，D-017） ---------- */
    {
        lv_effect e0;
        lv_effect emax;

        mk_effect(&e0, 0, BOUNDARY_IN, 0u, true, false);
        mk_effect(&emax, 0, BOUNDARY_IN, UINT32_MAX, true, false);
        ADV_CHECK(lv_effect_validate(&e0) == LV_OK,
                  "界内合法形态 + impact=0 在登记门应合法（impact 在消费点判，D-017）");
        ADV_CHECK(lv_effect_validate(&emax) == LV_OK,
                  "界内合法形态 + impact=UINT32_MAX 应合法");
        (void)printf("NOTE: R4（反向提交不是逆）无载体可判（G46 已登记）；"
                     "G45（登记表/动作可执行性）不在本层可验范围，本用例只判结构自洽\n");
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: R1/R2/R3 边界规范找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: R1/R2/R3 双处置槽按 boundary 分区、码分离、入参不变（%lu checks）\n",
                 g_checks);
    return EXIT_SUCCESS;
}
