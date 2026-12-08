/* neg_boot_abort_residue.c -- 必须失败的违规样例（规格 §8.11 细节二 / §8.9 逆）
 *
 * 违规主张（任一即违规）：
 *   1. abort 后步游标停在推进过的位置（例：停在 SERVE）而不是回到 A 起点；
 *   2. abort 后证据（state_key / selfcheck / artifact / old_digest）有残留，
 *      或四判据仍给出确定结论（回到旧值不是「只清一部分」）；
 *   3. abort 不幂等（第二次失败）或 abort 分配内存（热路径）；
 *   4. abort 后无法重新开始（旧进度/旧证据污染新一轮）。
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
    size_t used;

    if (a == NULL) {
        return 1;
    }
    b = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (b == NULL) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 推进到 SERVE 并写满证据（部分推进的现场） */
    (void)lv_boot_note_state(b, "state.S");
    (void)lv_boot_note_selfcheck_ok(b, true);
    (void)lv_boot_note_artifact(b, DIG_A, true);
    (void)lv_boot_note_old_digest(b, DIG_B);
    if (lv_boot_advance(b, BOOT_STEP_LOAD) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_SERIALIZE) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_TAKEOVER) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_SERVE) != LV_OK) {
        note("fixture could not reach SERVE");
        goto finish;
    }

    used = lv_arena_used(a);
    if (lv_boot_abort(b) != LV_OK) {
        note("abort failed on a valid uncommitted run");
    }

    /* 禁用行为 1：step 必须回到 A 起点（不是停在 SERVE） */
    if (lv_boot_step_of(b) != BOOT__COUNT) {
        note("step cursor stuck after abort (partial progress trace)");
    }
    /* 禁用行为 2：证据必须一起回到旧值（未记录） */
    if (lv_boot_state_key(b) != NULL) {
        note("state key residue after abort");
    }
    if (lv_boot_check_a0(b) != TRI_UNDECIDABLE
        || lv_boot_check_a1(b) != TRI_UNDECIDABLE
        || lv_boot_check_a2(b) != TRI_UNDECIDABLE
        || lv_boot_check_a3(b) != TRI_UNDECIDABLE) {
        note("judgement residue after abort (abort is not a full inverse)");
    }
    /* 禁用行为 3：逆不分配（热路径零 malloc）且幂等 */
    if (lv_arena_used(a) != used) {
        note("abort allocated arena memory");
    }
    if (lv_boot_abort(b) != LV_OK) {
        note("second abort not idempotent");
    }
    if (lv_boot_step_of(b) != BOOT__COUNT || lv_boot_state_key(b) != NULL) {
        note("second abort changed state (not idempotent)");
    }

    /* 禁用行为 4：回滚后重跑必须从干净状态开始 */
    if (lv_boot_advance(b, BOOT_STEP_LOAD) != LV_OK) {
        note("restart after abort rejected");
    } else {
        if (lv_boot_check_a0(b) != TRI_LEGAL) {
            note("A0 not LEGAL after clean restart");
        }
        if (lv_boot_check_a1(b) != TRI_UNDECIDABLE
            || lv_boot_check_a2(b) != TRI_UNDECIDABLE
            || lv_boot_check_a3(b) != TRI_UNDECIDABLE) {
            note("old evidence polluted the restarted run");
        }
        if (lv_boot_advance(b, BOOT_STEP_SERIALIZE) != LV_OK) {
            note("restarted run cannot advance sequentially");
        }
    }

finish:
    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_abort_residue: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: abort is a full inverse to start values; this sample fails as expected.\n");
    return 1;
}