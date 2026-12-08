/* neg_journal_seed_end.c -- 必须失败的违规样例（裁定 D-022；规格 §10.4）
 *
 * 被禁止的行为：**END 日志经 seed 后待定清单非空**。
 * §10.4「有 END 的任务不需要恢复」；D-016 让 recover 对 END 短路（工作集为空）。
 * 若 seed 仍注入待定条目，同一份输入在两条通路上给出相反事实：
 * recover 说「无事可做」，seed 说「有待定要外部处理」—— 同一系统两个真相。
 *
 * 违规主张（任一即违规）：
 *   1. lv_unresolved_seed(END 日志) 返回非 LV_OK；
 *   2. END 日志经 seed 后清单非空（注入了条目）；
 *   3. 被注入的条目可被查询到（result != RES__COUNT）。
 * 对照组：同样的 REC_PENDING 条目在**非 END** 日志上必须被注入（不得把一切 seed 判空）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

/* REC_PENDING：不可查 + 非幂等（待定清单唯一来源）。 */
static lv_effect eff_pending(uint32_t impact)
{
    lv_effect e;

    e.kind             = EFF_NET;
    e.queryable        = false;
    e.idempotent       = false;
    e.boundary         = BOUNDARY_OUT;
    e.impact           = impact;
    e.has_undo_proof   = false;
    e.has_compensation = true;
    return e;
}

int main(void)
{
    lv_arena      *a = lv_arena_create(1u << 20);
    lv_journal    *ended;
    lv_journal    *live;
    lv_unresolved *u;
    lv_unresolved *u2;
    lv_effect      pending = eff_pending(41u);
    lv_err         err;

    if (a == NULL) {
        return 1;
    }
    ended = lv_journal_open(a, "task.neg.seed-end");
    live = lv_journal_open(a, "task.neg.seed-live");
    u = lv_unresolved_create(a, 4u);
    u2 = lv_unresolved_create(a, 4u);
    if (ended == NULL || live == NULL || u == NULL || u2 == NULL) {
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_journal_append(ended, "op.pending", &pending) != LV_OK
        || lv_journal_end(ended) != LV_OK
        || lv_journal_append(live, "op.pending", &pending) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1/2/3：END 日志 seed 后不得注入任何条目 */
    err = lv_unresolved_seed(u, ended);
    if (err != LV_OK) {
        note("seed on END journal returned an error (should be a no-op LV_OK)");
    }
    if (lv_unresolved_count(u) != 0u) {
        note("seed on END journal injected pending entries (recover says work set is empty)");
        (void)printf("  detail: count=%u\n", (unsigned)lv_unresolved_count(u));
    }
    if (lv_unresolved_result(u, "op.pending") != RES__COUNT) {
        note("entry from END journal is visible in the pending list");
    }

    /* 对照组：非 END 日志上同样的条目必须被正常注入（防「一律 seed 判空」） */
    err = lv_unresolved_seed(u2, live);
    if (err != LV_OK) {
        note("control: seed on live journal returned an error");
    }
    if (lv_unresolved_count(u2) != 1u) {
        note("control: live journal's REC_PENDING entry was not injected");
    }
    if (lv_unresolved_result(u2, "op.pending") != RES_UNKNOWN) {
        note("control: injected entry not observable / not RES_UNKNOWN");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_seed_end: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: END journal seeds nothing (D-022); this sample fails as expected.\n");
    return 1;
}
