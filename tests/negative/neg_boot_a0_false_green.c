/* neg_boot_a0_false_green.c -- 必须失败的违规样例（规格 §1.4 A0 + 取证纪律）
 *
 * 违规主张（任一即违规）：
 *   1. 未 LOAD（A 起点 / abort 之后）时 A0 判 LEGAL（未验判通过）；
 *   2. 未 LOAD 时 A0 判 PROBLEM（证据不足必须 UNDECIDABLE，不得降格）；
 *   3. LOAD 完成之后 A0 仍不判 LEGAL（能确定时未确定）。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include "meta/boot.h"

static int g_violation = 0;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static void expect_undecidable(const lv_boot *b, const char *what)
{
    if (lv_boot_check_a0(b) != TRI_UNDECIDABLE) {
        note(what);
    }
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_boot *b;

    if (a == NULL) {
        return 1;
    }
    b = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (b == NULL) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1：A 起点（尚未 LOAD）A0 不得是 LEGAL */
    if (lv_boot_check_a0(b) == TRI_LEGAL) {
        note("A0 LEGAL before LOAD (verdict without evidence)");
    }
    /* 禁用行为 2：证据不足时必须 UNDECIDABLE，不是 PROBLEM */
    if (lv_boot_check_a0(b) == TRI_PROBLEM) {
        note("A0 PROBLEM without LOAD (downgraded undecidable to problem)");
    }
    expect_undecidable(b, "A0 not UNDECIDABLE before LOAD");

    /* 禁用行为 1b：NULL 对象不得判通过 */
    if (lv_boot_check_a0(NULL) == TRI_LEGAL) {
        note("A0 NULL returned LEGAL");
    }

    /* 对照组：LOAD 完成后 A0 必须 LEGAL（能确定时必须确定） */
    if (lv_boot_advance(b, BOOT_STEP_LOAD) != LV_OK) {
        note("legal LOAD advance rejected");
    } else if (lv_boot_check_a0(b) != TRI_LEGAL) {
        note("A0 not LEGAL after LOAD (determinate verdict withheld)");
    }

    /* 禁用行为 1c：abort 回滚后 A0 证据必须一起回滚（不得残留 LEGAL） */
    if (lv_boot_abort(b) != LV_OK) {
        note("abort rejected before commit");
    } else if (lv_boot_check_a0(b) != TRI_UNDECIDABLE) {
        note("A0 still determinate after abort (residual evidence)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_a0_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: A0 evidence discipline enforced; this sample fails as expected.\n");
    return 1;
}
