/* neg_boot_abort_after_commit.c -- 必须失败的违规样例（规格 §8.9 六步表 F 的逆）
 *
 * 违规主张（任一即违规）：
 *   1. F（提交）之后 abort 返回 LV_OK 并回滚（F 的逆是「反向提交（不在上下文内）」，
 *      在上下文内假装可逆 = 假回滚）；
 *   2. 被拒绝的 abort 仍改动了状态（步游标/证据变化）；
 *   3. 提交点之后仍接受证据写入或继续推进（事务未关闭）；
 *   4. 提交前的 abort 不幂等。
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

    (void)lv_boot_note_state(b, "state.S");
    (void)lv_boot_note_selfcheck_ok(b, true);
    (void)lv_boot_note_artifact(b, DIG_A, true);
    (void)lv_boot_note_old_digest(b, DIG_B);
    if (lv_boot_advance(b, BOOT_STEP_LOAD) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_SERIALIZE) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_TAKEOVER) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_SERVE) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_COMMIT) != LV_OK) {
        note("fixture could not reach COMMIT");
        goto finish;
    }

    /* 禁用行为 1：提交后的 abort 不得成功（不得在上下文内假回滚） */
    {
        lv_err e = lv_boot_abort(b);
        if (e == LV_OK) {
            note("abort after commit returned OK (fake in-context inverse of F)");
        } else if (e != E_NOT_READY) {
            note("abort after commit returned wrong error code");
        }
    }

    /* 禁用行为 2：被拒绝的 abort 不得有副作用 */
    if (lv_boot_step_of(b) != BOOT_STEP_COMMIT) {
        note("refused abort moved step cursor");
    }
    if (lv_boot_check_a0(b) != TRI_LEGAL
        || lv_boot_check_a1(b) != TRI_LEGAL
        || lv_boot_check_a2(b) != TRI_LEGAL
        || lv_boot_check_a3(b) != TRI_LEGAL) {
        note("refused abort cleared evidence");
    }

    /* 禁用行为 3：提交后不得再写证据 / 推进 */
    if (lv_boot_note_selfcheck_ok(b, false) == LV_OK
        || lv_boot_note_state(b, "state.S2") == LV_OK
        || lv_boot_note_artifact(b, DIG_B, false) == LV_OK
        || lv_boot_note_old_digest(b, DIG_A) == LV_OK) {
        note("post-commit evidence write accepted");
    }
    if (lv_boot_advance(b, BOOT_STEP_COMMIT) == LV_OK) {
        note("post-commit advance accepted");
    }

    /* 禁用行为 4：提交前的 abort 必须幂等 */
    {
        lv_boot *c = lv_boot_begin(a, "0.9.0", "1.0.0");
        if (c == NULL) {
            note("fixture boot c not created");
        } else {
            (void)lv_boot_advance(c, BOOT_STEP_LOAD);
            if (lv_boot_abort(c) != LV_OK || lv_boot_abort(c) != LV_OK) {
                note("pre-commit abort not idempotent");
            } else if (lv_boot_step_of(c) != BOOT__COUNT) {
                note("pre-commit abort did not return to start");
            }
        }
    }

finish:
    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_abort_after_commit: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: commit is the registration point; this sample fails as expected.\n");
    return 1;
}