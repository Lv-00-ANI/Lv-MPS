/* adv_journal_checked_expected.c -- B7v 证伪用例：checked == expected（I-R1/I-R3）与损坏路径
 *
 * 被证伪主张（src/kernel/journal.c L33-42 / L389-395）：
 *   「expected = 索引条目数；checked = 调过 probe 的条目数；每条索引恰记一次 ->
 *     checked == expected 恒成立（结构性，非约定）；只有块链与 count 不一致（内存损坏）
 *     才不成立，此时显式报错，绝不把 checked 漂移的报告以 LV_OK 放出去。」
 * 主张者：j-journal（B7-b）；规格 §13.1 / §14.5 I-R1、I-R2、I-R3。
 *
 * 攻击方向（派单「checked == expected：是否有路径让它们不等还报通过」）：
 *   1) 公开路径：0/1/5/70/150 条 -> checked==expected==count，游标报告全一致；
 *   2) 公开错误路径：probe NULL/闭集外 probe 造型 -> 报告仍可判（不 LEGAL 假绿）；
 *   3) 白盒损坏（块链与 count 不一致）：把 count 调大/调小/摘掉 head，观察
 *      (a) 返回值是否 != LV_OK（主张要求的「不把漂移以 LV_OK 放出去」）；
 *      (b) 报告投影是否 LEGAL（checked != expected 同时 LEGAL = 判定面假绿，NOTE 登记）。
 *   4) probe 有副作用（恢复中 append）：接口未约定 probe 只读/无重入 —— 观察并 NOTE。
 *
 * 独立工具：白盒 include 实现源（B5v 先例）以构造「块链与 count 不一致」的内存损坏；
 *   其余用例只用公开接口。include 使实现字段漂移直接编译失败，而不是静默 SKIP。 */

#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 白盒：本 TU 直接编译实现源，访问 struct lv_journal 的内部字段。
 * 与 liblvmps.a 不冲突：本 TU 已定义全部 lv_journal_* 符号，归档成员不会被拉入。 */
#include "../../src/kernel/journal.c"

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

static unsigned g_calls;

static lv_op_state probe_done(const char *op, void *user)
{
    (void)op;
    (void)user;
    ++g_calls;
    return OP_DONE;
}

static lv_effect eff_in(uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = EFF_ATOMIC_REPLACE;
    e.queryable        = true;
    e.idempotent       = true;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

static bool append_n(lv_journal *j, uint32_t n)
{
    uint32_t i;
    char op[32];

    for (i = 0u; i < n; ++i) {
        lv_effect e = eff_in(i + 1u);

        (void)snprintf(op, sizeof op, "op.%u", i);
        if (lv_journal_append(j, op, &e) != LV_OK) {
            return false;
        }
    }
    return true;
}

/* probe 有副作用：第一次调用时向同一日志 append 一条（重入/副作用场景，接口未约定）。 */
static lv_journal *g_reentrant_j;
static int         g_reentrant_done;

static lv_op_state probe_reentrant(const char *op, void *user)
{
    (void)op;
    (void)user;
    ++g_calls;
    if (!g_reentrant_done) {
        lv_effect e = eff_in(2u);

        g_reentrant_done = 1;
        (void)lv_journal_append(g_reentrant_j, "op.new", &e);
    }
    return OP_DONE;
}

int main(void)
{
    /* 公开路径的规模集合：0/1/5/70（跨块）/150（多块） */
    static const uint32_t sizes[5] = {0u, 1u, 5u, 70u, 150u};
    unsigned si;

    /* ---------- 1. 公开路径：checked == expected == count ---------- */
    for (si = 0u; si < 5u; ++si) {
        lv_arena *a = lv_arena_create(1u << 22);
        lv_journal *j;
        lv_report r;

        ADV_CHECK(a != NULL, "size %u: arena 创建失败", sizes[si]);
        j = lv_journal_open(a, "task.ce");
        ADV_CHECK(j != NULL, "size %u: journal 打开失败", sizes[si]);
        ADV_CHECK(append_n(j, sizes[si]), "size %u: 追加失败", sizes[si]);
        g_calls = 0u;
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, j, probe_done, NULL, &r) == LV_OK,
                  "size %u: 合法日志恢复应 LV_OK", sizes[si]);
        ADV_CHECK(r.expected == sizes[si], "size %u: expected 应=count，实际 %u",
                  sizes[si], r.expected);
        ADV_CHECK(r.checked == sizes[si], "size %u: checked 应=count，实际 %u",
                  sizes[si], r.checked);
        ADV_CHECK(r.checked == r.expected, "size %u: checked != expected（公开路径破裂）", sizes[si]);
        ADV_CHECK(r.checked == r.passes + r.failures + r.unknowns,
                  "size %u: I-R3 破裂", sizes[si]);
        ADV_CHECK(g_calls == sizes[si], "size %u: probe 调用数 %u != 条目数", sizes[si], g_calls);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL, "size %u: 全 DONE 应 LEGAL", sizes[si]);
        lv_arena_destroy(a);
    }

    /* ---------- 2. 公开错误路径：不 LEGAL、不漂移成假绿 ---------- */
    {
        lv_arena *a = lv_arena_create(1u << 16);
        lv_journal *j = lv_journal_open(a, "task.ce.err");
        lv_report r;

        ADV_CHECK(a != NULL && j != NULL, "构造失败");
        ADV_CHECK(append_n(j, 3u), "追加失败");

        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, j, NULL, NULL, &r) == E_INTERNAL, "probe NULL 应 E_INTERNAL");
        ADV_CHECK(r.expected == 3u && r.checked == 0u, "probe NULL: expected=3/checked=0");
        ADV_CHECK(r.checked != r.expected, "参数错路径 checked != expected（这是可判的）");
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "参数错路径必须 PROBLEM（不得 LEGAL）");
        lv_arena_destroy(a);
    }

    /* ---------- 3. 白盒损坏：块链与 count 不一致 ---------- */
    {
        lv_arena *a = lv_arena_create(1u << 16);
        lv_report r;
        lv_err err;
        lv_journal *j;

        /* A. count 调大（声称 3 条，实际块链 1 条） */
        j = lv_journal_open(a, "wb.countbig");
        ADV_CHECK(a != NULL && j != NULL, "构造失败");
        ADV_CHECK(append_n(j, 1u), "追加失败");
        j->count = 3u;
        g_calls = 0u;
        lv_report_init(&r, 0u);
        err = lv_recover(a, j, probe_done, NULL, &r);
        ADV_CHECK(err == E_INTERNAL,
                  "count 与块链不一致必须 E_INTERNAL（不得以 LV_OK 放行漂移报告），实际 %s",
                  lv_err_name(err));
        /* D-019：漂移路径记 failures，checked = 实际探测 1 + 漂移记录 1 = 2 */
        ADV_CHECK(r.expected == 3u && r.checked == 2u,
                  "损坏 A：expected=%u/checked=%u（期望 3/2）", r.expected, r.checked);
        ADV_CHECK(r.checked != r.expected, "损坏 A：checked != expected 应可观测");
        ADV_CHECK(g_calls == 1u, "损坏 A：实际只可探测 1 条，calls=%u", g_calls);
        ADV_CHECK(lv_journal_op_at(j, 2u) == NULL, "损坏 A：越界观测应返回 NULL，不崩溃");
        {
            lv_tri t = lv_report_project(&r);

            (void)printf("NOTE: 损坏 A（count=3/链=1）：lv_recover 返回 %s，但 lv_report_project "
                         "-> %s —— 「错误返回 + 报告 LEGAL」的判定面假绿（checked=1 != expected=3）\n",
                         lv_err_name(err), lv_tri_name(t));
        }
        /* B. count 调小为零（声称 0 条，实际块链 1 条） */
        j = lv_journal_open(a, "wb.countzero");
        ADV_CHECK(j != NULL, "构造失败");
        ADV_CHECK(append_n(j, 1u), "追加失败");
        j->count = 0u;
        g_calls = 0u;
        lv_report_init(&r, 0u);
        err = lv_recover(a, j, probe_done, NULL, &r);
        ADV_CHECK(err == E_INTERNAL, "count=0/链=1 必须 E_INTERNAL，实际 %s", lv_err_name(err));
        /* D-019：漂移路径记 failures，checked = 实际探测 1 + 漂移记录 1 = 2 */
        ADV_CHECK(r.expected == 0u && r.checked == 2u,
                  "损坏 B：expected=0/checked=2，实际 %u/%u", r.expected, r.checked);
        {
            lv_tri t = lv_report_project(&r);

            (void)printf("NOTE: 损坏 B（count=0/链=1）：lv_recover 返回 %s，报告投影 %s"
                         "（expected=0 例外使 LEGAL 合法但与非零 checked 并存）\n",
                         lv_err_name(err), lv_tri_name(t));
        }

        /* C. head 摘掉（声称 1 条，实际无可遍历条目） */
        j = lv_journal_open(a, "wb.nullhead");
        ADV_CHECK(j != NULL, "构造失败");
        ADV_CHECK(append_n(j, 1u), "追加失败");
        j->head = NULL;
        j->tail = NULL;
        g_calls = 0u;
        lv_report_init(&r, 0u);
        err = lv_recover(a, j, probe_done, NULL, &r);
        ADV_CHECK(err == E_INTERNAL, "head=NULL/count=1 必须 E_INTERNAL，实际 %s", lv_err_name(err));
        /* D-019：head=NULL 无可遍历条目，漂移记录 failure 后 checked=0+1=1 */
        ADV_CHECK(r.expected == 1u && r.checked == 1u,
                  "损坏 C：expected=1/checked=1（含漂移记录），实际 %u/%u", r.expected, r.checked);
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "损坏 C：expected>0 且 checked=0 必须 PROBLEM（不得 LEGAL）");

        /* D. 结构性主张：任何损坏路径都不得以 LV_OK 放行漂移报告 */
        ADV_CHECK(!(err == LV_OK && r.checked != r.expected),
                  "损坏路径以 LV_OK 放行了 checked 漂移的报告");
        lv_arena_destroy(a);
    }

    /* ---------- 4. probe 有副作用（恢复中 append）：接口未约定只读/无重入（NOTE） ---------- */
    {
        lv_arena *a = lv_arena_create(1u << 16);
        lv_journal *j = lv_journal_open(a, "wb.reentrant");
        lv_report r;
        lv_err err;

        ADV_CHECK(a != NULL && j != NULL, "构造失败");
        ADV_CHECK(append_n(j, 1u), "追加失败");
        g_reentrant_j = j;
        g_reentrant_done = 0;
        g_calls = 0u;
        lv_report_init(&r, 0u);
        err = lv_recover(a, j, probe_reentrant, NULL, &r);
        ADV_CHECK(err == LV_OK || err == E_INTERNAL,
                  "probe 内 append 时 recover 返回值应为 LV_OK/E_INTERNAL（不得崩溃/未定义），实际 %s",
                  lv_err_name(err));
        ADV_CHECK(lv_journal_count(j) == 2u,
                  "probe 在恢复中 append 的条目应真实落日志（count=2），实际 %u",
                  lv_journal_count(j));
        if (err == LV_OK && r.checked != r.expected) {
            (void)printf("NOTE: probe 在恢复中 append 使恢复范围扩张：err=LV_OK 但 "
                         "checked=%u != expected=%u —— checked==expected 在「probe 有副作用」下"
                         "不成立（接口未约定 probe 只读/无重入，属未判定边界；正常 probe 无此路径）\n",
                         r.checked, r.expected);
        } else {
            (void)printf("NOTE: probe 在恢复中 append：err=%s expected=%u checked=%u\n",
                         lv_err_name(err), r.expected, r.checked);
        }
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: checked==expected 攻击找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: checked==expected 在公开路径恒成立；损坏路径显式报错不 LV_OK"
                 "（%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}