/* neg_pool_redeclare.c —— 必须失败的违规样例（类型身份 / 不静默改判）
 *
 * 违规主张：同一类型标签的冲突重声明被接受（后者赢），
 * 使已入池对象的准入状态被事后改写 —— 类型身份不再是「只绑定一次」。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/pool.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_err e;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 2u, 1u);
    if (p == NULL || lv_pool_declare_type(p, 5u, true, true, true) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_is_poolable(p, 5u) != TRI_LEGAL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    e = lv_pool_declare_type(p, 5u, true, true, false);
    if (e == LV_OK) {
        BAD("冲突重声明被接受：同一类型标签可被静默改判（后者赢）");
    }
    if (e != E_TYPE_MISMATCH) {
        BAD("冲突重声明的错误码不是 E_TYPE_MISMATCH");
    }
    /* 原声明不得被事后改写：仍 LEGAL、仍可入池 */
    if (lv_pool_is_poolable(p, 5u) != TRI_LEGAL) {
        BAD("冲突重声明改写了原声明（策略漂移）");
    }
    if (lv_pool_acquire(p, 5u, &h) != LV_OK) {
        BAD("冲突重声明后原类型不可入池");
    }
    if (lv_pool_release(p, &h) != LV_OK) {
        BAD("SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    lv_arena_destroy(a);
    GOOD("conflicting redeclaration rejected with E_TYPE_MISMATCH");
}
