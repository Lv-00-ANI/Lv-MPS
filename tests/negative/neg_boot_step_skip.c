/* neg_boot_step_skip.c -- 必须失败的违规样例（规格 §8.9 六步顺序 + F 登记点）
 *
 * 违规主张（任一即违规）：
 *   1. 六步可跳跃（A 直接到 C/D/E/F、或从 B 跳到 D）；
 *   2. 同一步可重复推进、或可回退；
 *   3. F（提交）之后仍可推进，或提交后仍接受证据写入（事务未关闭）。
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

static lv_err expect_not_ready(lv_boot *b, lv_boot_step to, const char *what)
{
    lv_err e = lv_boot_advance(b, to);
    if (e != E_NOT_READY) {
        note(what);
    }
    return e;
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

    /* 禁用行为 1：从 A 起点直接跳到后续步 */
    (void)expect_not_ready(b, BOOT_STEP_SERIALIZE, "jump A->SERIALIZE accepted");
    (void)expect_not_ready(b, BOOT_STEP_TAKEOVER, "jump A->TAKEOVER accepted");
    (void)expect_not_ready(b, BOOT_STEP_SERVE, "jump A->SERVE accepted");
    (void)expect_not_ready(b, BOOT_STEP_COMMIT, "jump A->COMMIT accepted");
    if (lv_boot_step_of(b) != BOOT__COUNT) {
        note("failed jump changed step cursor");
    }

    /* 合法推进 B */
    if (lv_boot_advance(b, BOOT_STEP_LOAD) != LV_OK) {
        note("legal B advance rejected (cannot exercise ordering)");
        goto finish;
    }

    /* 禁用行为 2：重复 / 跳步 / 回退 */
    (void)expect_not_ready(b, BOOT_STEP_LOAD, "repeat B accepted");
    (void)expect_not_ready(b, BOOT_STEP_TAKEOVER, "jump B->D accepted");
    (void)expect_not_ready(b, BOOT_STEP_SERVE, "jump B->E accepted");
    (void)expect_not_ready(b, BOOT_STEP_COMMIT, "jump B->F accepted");

    if (lv_boot_advance(b, BOOT_STEP_SERIALIZE) != LV_OK) {
        note("legal C advance rejected");
        goto finish;
    }
    (void)expect_not_ready(b, BOOT_STEP_LOAD, "backwards C->B accepted");
    (void)expect_not_ready(b, BOOT_STEP_SERIALIZE, "repeat C accepted");

    /* 走到 F（提交） */
    if (lv_boot_advance(b, BOOT_STEP_TAKEOVER) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_SERVE) != LV_OK
        || lv_boot_advance(b, BOOT_STEP_COMMIT) != LV_OK) {
        note("legal advance to F rejected");
        goto finish;
    }

    /* 禁用行为 3：F 之后仍可推进 / 仍可写证据 */
    (void)expect_not_ready(b, BOOT_STEP_COMMIT, "advance after F accepted");
    if (lv_boot_note_selfcheck_ok(b, true) != E_NOT_READY) {
        note("post-commit selfcheck write accepted");
    }
    if (lv_boot_note_state(b, "state.S") != E_NOT_READY) {
        note("post-commit state write accepted");
    }
    if (lv_boot_note_artifact(b, "d", true) != E_NOT_READY) {
        note("post-commit artifact write accepted");
    }
    if (lv_boot_note_old_digest(b, "d") != E_NOT_READY) {
        note("post-commit old_digest write accepted");
    }

    /* 回滚后重跑仍必须从 B 开始（不得利用旧进度） */
    if (lv_boot_abort(b) == LV_OK) {
        note("abort after commit accepted (F must be the registration point)");
    } else {
        /* 提交不可撤：另起对象验证回滚后重跑 */
        lv_boot *c = lv_boot_begin(a, "0.9.0", "1.0.0");
        if (c != NULL) {
            (void)lv_boot_note_state(c, "state.S");
            if (lv_boot_advance(c, BOOT_STEP_LOAD) != LV_OK
                || lv_boot_abort(c) != LV_OK) {
                note("abort/restart fixture broken");
            } else if (lv_boot_advance(c, BOOT_STEP_SERIALIZE) != E_NOT_READY) {
                note("restart after abort skipped B");
            }
        }
    }

finish:
    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_boot_step_skip: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: six-step ordering and commit freeze enforced;"
                  " this sample fails as expected.\n");
    return 1;
}