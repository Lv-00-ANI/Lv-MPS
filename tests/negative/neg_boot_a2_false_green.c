/* neg_boot_a2_false_green.c -- 必须失败的违规样例（规格 §1.4 A2 / §8.10 循环论证）
 *
 * 违规主张（任一即违规）：
 *   1. 未记录产物时 A2 判 LEGAL；
 *   2. 外部输入 conforms_old_spec=false（产物违反旧版规格）时 A2 判 LEGAL 或
 *      UNDECIDABLE（确定的假被藏起来）；
 *   3. A2 用 digest 比对代替「符合旧版规格」——即 A2 与 A3 合流：
 *      a) 摘要相同但 conforms=true 时 A2 判 PROBLEM（拿 A3 的判据冒充 A2）；
 *      b) 摘要不同但 conforms=false 时 A2 判 LEGAL（漏掉真实违规）。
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
    lv_boot *c;
    lv_boot *d;

    if (a == NULL) {
        return 1;
    }
    b = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (b == NULL) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1：无产物证据 -> 不得 LEGAL */
    if (lv_boot_check_a2(b) == TRI_LEGAL) {
        note("A2 LEGAL without artifact evidence");
    }
    if (lv_boot_check_a2(b) != TRI_UNDECIDABLE) {
        note("A2 not UNDECIDABLE without evidence");
    }
    if (lv_boot_check_a2(NULL) == TRI_LEGAL) {
        note("A2 NULL returned LEGAL");
    }

    /* 禁用行为 2：外部输入明确说「不符合旧版规格」-> PROBLEM */
    if (lv_boot_note_artifact(b, DIG_A, false) != LV_OK) {
        note("note_artifact(conforms=false) rejected");
    } else if (lv_boot_check_a2(b) == TRI_LEGAL) {
        note("A2 LEGAL despite conforms_old_spec=false (false green)");
    } else if (lv_boot_check_a2(b) != TRI_PROBLEM) {
        note("A2 did not report determinate violation as PROBLEM");
    }

    /* 对照组：conforms=true -> LEGAL（A2 只看外部输入） */
    if (lv_boot_note_artifact(b, DIG_A, true) != LV_OK
        || lv_boot_check_a2(b) != TRI_LEGAL) {
        note("A2 not LEGAL despite conforms_old_spec=true");
    }

    /* 禁用行为 3a：摘要逐字相同（A3 = PROBLEM）但 conforms=true -> A2 必须 LEGAL */
    c = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (c == NULL) {
        note("fixture boot c not created");
    } else {
        (void)lv_boot_note_artifact(c, DIG_A, true);
        (void)lv_boot_note_old_digest(c, DIG_A);
        (void)lv_boot_note_state(c, "state.S");
        if (lv_boot_check_a2(c) != TRI_LEGAL) {
            note("A2 conflated with A3 (digest equality decided A2)");
        }
        if (lv_boot_check_a3(c) != TRI_PROBLEM) {
            note("A3 failed to flag verbatim copy (diagnostic pairing broken)");
        }
    }

    /* 禁用行为 3b：摘要不同（A3 = LEGAL）但 conforms=false -> A2 必须 PROBLEM */
    d = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (d == NULL) {
        note("fixture boot d not created");
    } else {
        (void)lv_boot_note_artifact(d, DIG_A, false);
        (void)lv_boot_note_old_digest(d, DIG_B);
        (void)lv_boot_note_state(d, "state.S");
        if (lv_boot_check_a2(d) != TRI_PROBLEM) {
            note("A2 missed old-spec violation because digests differed");
        }
        if (lv_boot_check_a3(d) != TRI_LEGAL) {
            note("A3 wrong on distinct digests");
        }
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_a2_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: A2 external-input rule and A2/A3 separation enforced;"
                  " this sample fails as expected.\n");
    return 1;
}
