/* neg_boot_a1_false_green.c -- 必须失败的违规样例（规格 §1.4 A1）
 *
 * 违规主张（任一即违规）：
 *   1. 未记录自检结果时 A1 判 LEGAL（未验判通过）；
 *   2. 自检失败项非空（ok=false）时 A1 判 LEGAL 或 UNDECIDABLE（确定的假被藏起来）；
 *   3. abort 之后 A1 仍保留旧证据。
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

    /* 禁用行为 1：无自检证据 -> 不得 LEGAL */
    if (lv_boot_check_a1(b) == TRI_LEGAL) {
        note("A1 LEGAL without selfcheck evidence");
    }
    if (lv_boot_check_a1(b) != TRI_UNDECIDABLE) {
        note("A1 not UNDECIDABLE without evidence");
    }
    if (lv_boot_check_a1(NULL) == TRI_LEGAL) {
        note("A1 NULL returned LEGAL");
    }

    /* 禁用行为 2：自检失败必须 PROBLEM，不得 LEGAL / UNDECIDABLE */
    if (lv_boot_note_selfcheck_ok(b, false) != LV_OK) {
        note("note_selfcheck_ok(false) rejected");
    } else if (lv_boot_check_a1(b) == TRI_LEGAL) {
        note("A1 LEGAL with failed selfcheck (false green)");
    } else if (lv_boot_check_a1(b) != TRI_PROBLEM) {
        note("A1 did not report determinate failure as PROBLEM");
    }

    /* 对照组：自检通过 -> LEGAL */
    if (lv_boot_note_selfcheck_ok(b, true) != LV_OK) {
        note("note_selfcheck_ok(true) rejected");
    } else if (lv_boot_check_a1(b) != TRI_LEGAL) {
        note("A1 not LEGAL after passed selfcheck");
    }

    /* 禁用行为 3：abort 之后证据不得残留 */
    if (lv_boot_abort(b) != LV_OK) {
        note("abort rejected before commit");
    } else if (lv_boot_check_a1(b) != TRI_UNDECIDABLE) {
        note("A1 evidence survived abort");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_a1_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: A1 evidence discipline enforced; this sample fails as expected.\n");
    return 1;
}
