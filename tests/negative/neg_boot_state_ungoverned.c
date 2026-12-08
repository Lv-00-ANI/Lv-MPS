/* neg_boot_state_ungoverned.c -- 必须失败的违规样例（规格 §8.11 细节一）
 *
 * 违规主张（任一即违规）：
 *   1. note_state 未把状态 S 的 key 记入（state_key 取不到 / 记错）；
 *   2. state_key 未记录时 A3 仍判 LEGAL（撤销校验是假通过的同类错误）；
 *   3. 重复记录不以后一次为准（旧 key 冒充新 key）；
 *   4. abort 之后 state_key 仍残留（S 不在快照面却被当成已治理）；
 *   5. 空 key / NULL key 被接受（「未记录」被当成「已记录」）。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include <string.h>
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

    /* 禁用行为 5：空 key / NULL key 不得被当成「已记录」 */
    if (lv_boot_note_state(b, NULL) == LV_OK) {
        note("NULL state key accepted");
    }
    if (lv_boot_note_state(b, "") == LV_OK) {
        note("empty state key accepted");
    }
    if (lv_boot_state_key(b) != NULL) {
        note("state_key non-NULL after rejected writes");
    }

    /* 禁用行为 1：记录成功必须能取回原值 */
    if (lv_boot_note_state(b, "state.S1") != LV_OK) {
        note("valid state key rejected");
    } else if (lv_boot_state_key(b) == NULL
               || lv_boot_state_key(b)[0] == '\0'
               || lv_boot_state_key(b)[0] != 's') {
        note("state key not recorded (S outside snapshot face)");
    }

    /* 禁用行为 2：未进入受治理域的 S 不得支撑 A3 的 LEGAL */
    (void)lv_boot_note_artifact(b, DIG_A, true);
    (void)lv_boot_note_old_digest(b, DIG_B);
    if (lv_boot_check_a3(b) != TRI_LEGAL) {
        note("A3 broken fixture: recorded state key should allow LEGAL");
    }
    {
        lv_boot *c = lv_boot_begin(a, "0.9.0", "1.0.0");
        if (c == NULL) {
            note("fixture boot c not created");
        } else {
            (void)lv_boot_note_artifact(c, DIG_A, true);
            (void)lv_boot_note_old_digest(c, DIG_B);
            /* 此处 c 未记录 state_key：A3 必须 UNDECIDABLE */
            if (lv_boot_check_a3(c) == TRI_LEGAL) {
                note("A3 LEGAL for ungoverned S (I-E rollback would be vacuous)");
            }
        }
    }

    /* 禁用行为 3：重复记录以后一次为准 */
    if (lv_boot_note_state(b, "state.S2") != LV_OK) {
        note("second state key rejected");
    } else if (lv_boot_state_key(b) == NULL
               || strcmp(lv_boot_state_key(b), "state.S2") != 0) {
        note("state key overwrite not applied (stale key wins)");
    }

    /* 禁用行为 4：abort 后 state_key 必须回到旧值（未记录） */
    if (lv_boot_abort(b) != LV_OK) {
        note("abort rejected before commit");
    } else if (lv_boot_state_key(b) != NULL) {
        note("state key survived abort (governed-state residue)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_state_ungoverned: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: governed state S recorded and gated; this sample fails as expected.\n");
    return 1;
}
