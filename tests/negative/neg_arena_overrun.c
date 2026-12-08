/* tests/negative/neg_arena_overrun.c —— A1 必须失败样例（规格 §7.7 / 本包验收判据 2）
 *
 * 被禁止的行为：arena 容量用尽后，alloc 仍返回非 NULL。
 * 那意味着「静默截断 / 静默越界发放」——规格 §7.7 判据要求 arena 满时不得静默处置。
 *
 * 本程序把被禁止的行为写成断言：容量用尽后继续 alloc，并断言返回非 NULL。
 *   - 正确实现：alloc 返回 NULL → 断言不成立 → 本程序非零退出
 *                → make negative 打印 "OK: ... 如期失败"
 *   - 错误实现：alloc 返回非 NULL → 本程序退出 0
 *                → make negative 打印 "FAIL: ... 应当失败但通过了"
 *
 * 刻意不用 assert()：NDEBUG 下 assert 会被编译掉，阴性样例就会假通过。
 * 用显式分支保证在任何编译模式下都如实失败。
 */
#include "lv_mps.h"

#include <stdio.h>
#include <stdlib.h>

#define NEG_CAPACITY 64u    /* 容量故意取小，便于确定性耗尽 */
#define NEG_MAX_ATTEMPT 8192u

int main(void)
{
    lv_arena *a = lv_arena_create(NEG_CAPACITY);
    size_t granted = 0;
    void *p;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_arena_overrun: create(%u) 失败，无法进行样例\n",
                      (unsigned)NEG_CAPACITY);
        return EXIT_FAILURE;
    }

    /* 用 1 字节请求把容量彻底耗尽 */
    for (size_t i = 0; i < NEG_MAX_ATTEMPT; i++) {
        if (lv_arena_alloc(a, 1u, 1u) == NULL) {
            break;
        }
        granted++;
    }

    if (granted != NEG_CAPACITY) {
        /* 分配从未失败（或提前失败）：同样说明「满则返回 NULL」不成立 */
        (void)fprintf(stderr,
                      "VIOLATION: 耗尽行为异常 granted=%zu capacity=%u，"
                      "alloc 未在容量边界返回 NULL\n",
                      granted, (unsigned)NEG_CAPACITY);
        lv_arena_destroy(a);
        return EXIT_SUCCESS;   /* 违规成立 → 阴性样例「通过」→ make negative 报 FAIL */
    }

    /* 容量已用尽：继续 alloc。被禁止的行为 = 这次仍返回非 NULL。 */
    p = lv_arena_alloc(a, 1u, 1u);
    if (p == NULL) {
        (void)fprintf(stderr,
                      "neg_arena_overrun: arena 已满（used=%zu/%u），alloc 返回 NULL，"
                      "契约成立；本样例断言的是被禁止的行为，故如期失败。\n",
                      lv_arena_used(a), (unsigned)NEG_CAPACITY);
        lv_arena_destroy(a);
        return EXIT_FAILURE;   /* 契约成立 → 阴性样例「失败」→ make negative 报 OK */
    }

    (void)fprintf(stderr, "VIOLATION: arena 已满仍返回非 NULL（静默越界发放）-> %p\n", p);
    lv_arena_destroy(a);
    return EXIT_SUCCESS;       /* 违规成立 → 阴性样例「通过」→ make negative 报 FAIL */
}
