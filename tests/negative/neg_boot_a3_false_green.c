/* neg_boot_a3_false_green.c -- 必须失败的违规样例（规格 §1.4 A3 / §8.11 细节一）
 *
 * 违规主张（任一即违规）：
 *   1. 状态 S 未进受治理域（未记录 state_key）时 A3 判 LEGAL；
 *   2. 产物与旧版摘要逐字相同（复制）时 A3 判 LEGAL 或 UNDECIDABLE（确定的假被藏起来）；
 *   3. 证据不足（缺 artifact / 缺 old_digest）时 A3 判 LEGAL；
 *   4. A3 用 conforms_old_spec 代替 digest 比对（A3 与 A2 合流）；
 *   5. abort 之后 A3 仍保留旧证据（残留判通过）。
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
    static const char DIG_A[] = "digest-artifact-aaaa";
    static const char DIG_B[] = "digest-old-bbbb";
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

    /* 禁用行为 1：无任何证据 -> 不得 LEGAL */
    if (lv_boot_check_a3(b) == TRI_LEGAL) {
        note("A3 LEGAL without evidence");
    }
    if (lv_boot_check_a3(NULL) == TRI_LEGAL) {
        note("A3 NULL returned LEGAL");
    }

    /* 禁用行为 3：缺 artifact（只有 old_digest + state_key）-> 不得 LEGAL */
    (void)lv_boot_note_state(b, "state.S");
    (void)lv_boot_note_old_digest(b, DIG_B);
    if (lv_boot_check_a3(b) == TRI_LEGAL) {
        note("A3 LEGAL without artifact evidence");
    }
    if (lv_boot_check_a3(b) != TRI_UNDECIDABLE) {
        note("A3 not UNDECIDABLE with artifact missing");
    }

    /* 禁用行为 1b：摘要不同但 state_key 未记录 -> 必须 UNDECIDABLE（细节一） */
    {
        lv_boot *c = lv_boot_begin(a, "0.9.0", "1.0.0");
        if (c == NULL) {
            note("fixture boot c not created");
        } else {
            (void)lv_boot_note_artifact(c, DIG_A, true);
            (void)lv_boot_note_old_digest(c, DIG_B);
            if (lv_boot_check_a3(c) == TRI_LEGAL) {
                note("A3 LEGAL while state S not in governed domain (detail 1)");
            }
            if (lv_boot_check_a3(c) != TRI_UNDECIDABLE) {
                note("A3 not UNDECIDABLE without state_key");
            }
            /* 对照组：记录 state_key 后同证据必须 LEGAL */
            (void)lv_boot_note_state(c, "state.S");
            if (lv_boot_check_a3(c) != TRI_LEGAL) {
                note("A3 not LEGAL with complete evidence");
            }
        }
    }

    /* 禁用行为 2：逐字复制必须 PROBLEM（不得 LEGAL / UNDECIDABLE） */
    (void)lv_boot_note_artifact(b, DIG_B, true); /* == old_digest */
    if (lv_boot_check_a3(b) == TRI_LEGAL) {
        note("A3 LEGAL on verbatim copy (A3 is the self-iteration boundary)");
    }
    if (lv_boot_check_a3(b) != TRI_PROBLEM) {
        note("A3 did not report verbatim copy as PROBLEM");
    }

    /* 禁用行为 4：A3 不得用 conforms 代替 digest 比对 */
    {
        lv_boot *d = lv_boot_begin(a, "0.9.0", "1.0.0");
        if (d == NULL) {
            note("fixture boot d not created");
        } else {
            (void)lv_boot_note_state(d, "state.S");
            (void)lv_boot_note_artifact(d, DIG_A, false); /* conforms=false */
            (void)lv_boot_note_old_digest(d, DIG_B);      /* digests differ */
            if (lv_boot_check_a3(d) != TRI_LEGAL) {
                note("A3 conflated with A2 (conforms flag decided A3)");
            }
            /* 反向：conforms=true 但摘要相同 -> A3 PROBLEM */
            (void)lv_boot_note_artifact(d, DIG_B, true);
            if (lv_boot_check_a3(d) != TRI_PROBLEM) {
                note("A3 conflated with A2 (conforms=true hid verbatim copy)");
            }
        }
    }

    /* 禁用行为 5：abort 之后证据不得残留 */
    if (lv_boot_abort(b) != LV_OK) {
        note("abort rejected before commit");
    } else if (lv_boot_check_a3(b) != TRI_UNDECIDABLE) {
        note("A3 evidence survived abort");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_a3_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: A3 digest comparison + governed-state gate enforced;"
                  " this sample fails as expected.\n");
    return 1;
}
