/* neg_pool_validate_mutates.c —— 必须失败的违规样例（pool.h「校验：只验不取」）
 *
 * 违规主张：validate 消耗/改变了资源状态（「验过 = 取过」），
 * 使「先校验后使用」的调用方在释放时拿到 E_STALE_HANDLE。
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

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 2u, 4u);
    if (p == NULL || lv_pool_declare_type(p, 1u, true, true, true) != LV_OK ||
        lv_pool_acquire(p, 1u, &h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_in_use(p) != 1u) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    if (lv_pool_validate(p, &h) != LV_OK) {
        BAD("有效句柄第一次校验就失败");
    }
    if (lv_pool_in_use(p) != 1u) {
        BAD("validate 改变了在池资源数：只验不取被破坏");
    }
    if (lv_pool_validate(p, &h) != LV_OK) {
        BAD("同一句柄第二次校验失败：校验不是只读");
    }
    if (lv_pool_in_use(p) != 1u) {
        BAD("重复 validate 累积改变在池资源数");
    }
    /* 校验后仍必须能归还（校验不是取用） */
    if (lv_pool_release(p, &h) != LV_OK) {
        BAD("validate 消耗了句柄：校验后无法归还（验过=取过）");
    }
    if (lv_pool_in_use(p) != 0u) {
        BAD("归还后在池资源数不为 0");
    }
    lv_arena_destroy(a);
    GOOD("validate is read-only (does not consume or mutate)");
}
