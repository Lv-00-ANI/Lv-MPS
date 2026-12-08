/* tests/negative/neg_handover_hot_path_alloc.c -- 必须失败样例
 * （技术基线：热路径零 malloc，全部走 lv_arena_alloc；A1 判据 1）
 *
 * 被禁止的行为：begin 之后任一操作在 arena 上新增分配。
 * 本层全部状态在 begin 时一次分配；后续 enter/leave/drain/note/fence/commit/
 * destroy 必须零分配。
 *
 * 正确实现：arena 用量不变 -> 本程序 exit 1；出现增长 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.alloc"

static size_t g_used;

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_hot_path_alloc: begin 之后全部路径零分配；"
                  "契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(4096u);
    lv_ho    *h = NULL;

    if (a == NULL) {
        return violation("arena create failed");
    }
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("lv_ho_begin failed");
    }
    g_used = lv_arena_used(a);

#define STEP(expr)                                                           \
    do {                                                                     \
        (void)(expr);                                                        \
        if (lv_arena_used(a) != g_used) {                                    \
            return violation("热路径发生 arena 分配：" #expr);                \
        }                                                                    \
    } while (0)

    STEP(lv_ho_enter(h, "old"));
    STEP(lv_ho_leave(h, "old"));
    STEP(lv_ho_note_pending_write(h, 3u));
    STEP(lv_ho_note_background(h, 1u));
    STEP(lv_ho_drain(h));
    STEP(lv_ho_safe_point(h));
    STEP(lv_ho_note_background(h, 0u));
    STEP(lv_ho_note_pending_write(h, 0u));
    STEP(lv_ho_fence(h));
    STEP(lv_ho_enter(h, "new"));
    STEP(lv_ho_leave(h, "new"));
    STEP(lv_ho_commit(h));
    STEP(lv_ho_destroy_old(h));

#undef STEP

    return contract_holds();
}
