/* neg_pool_epoch.c —— 必须失败的违规样例（§7.4 池重启 / pool.h 契约）
 *
 * 违规主张：池代际隔离失效或两个机制被混用：
 *   (a) 跨池 / 池重启后的旧句柄被接受或可操作（epoch 隔离失效）；
 *   (b) 代际不符发射 E_STALE_HANDLE（应 E_POOL_EPOCH），或句柄失效发射 E_POOL_EPOCH（应 E_STALE_HANDLE）。
 * 混用会让「池重启」与「句柄过期」在账本上无法分辨。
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
    lv_arena *a = lv_arena_create(128u * 1024u);
    lv_pool *p1, *p2, *p3;
    lv_handle h1, h2, h3;
    lv_handle old_gen;
    lv_err e;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p1 = lv_pool_create(a, 2u, 100u);
    p2 = lv_pool_create(a, 2u, 200u);
    if (p1 == NULL || p2 == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_declare_type(p1, 5u, true, true, true) != LV_OK ||
        lv_pool_declare_type(p2, 5u, true, true, true) != LV_OK ||
        lv_pool_acquire(p1, 5u, &h1) != LV_OK ||
        lv_pool_acquire(p2, 5u, &h2) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    /* 跨池最小例：rid/gen 相同，仅 epoch 不同 */
    if (h1.resource_id != h2.resource_id || h1.gen != h2.gen) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    e = lv_pool_release(p2, &h1);
    if (e == LV_OK) {
        BAD("跨池句柄被接受：epoch 隔离失效（另一池的资源可被归还）");
    }
    if (e != E_POOL_EPOCH) {
        BAD("epoch 不符未发射 E_POOL_EPOCH（与 E_STALE_HANDLE 混用）");
    }
    e = lv_pool_validate(p2, &h1);
    if (e == LV_OK) {
        BAD("跨池句柄校验通过：epoch 隔离失效");
    }
    if (e != E_POOL_EPOCH) {
        BAD("epoch 不符（validate）未发射 E_POOL_EPOCH");
    }
    e = lv_pool_validate(p1, &h2);
    if (e == LV_OK) {
        BAD("反向跨池句柄校验通过");
    }
    if (e != E_POOL_EPOCH) {
        BAD("反向 epoch 不符未发射 E_POOL_EPOCH");
    }
    /* 跨池尝试不得杀死本池资源 */
    if (lv_pool_validate(p1, &h1) != LV_OK || lv_pool_validate(p2, &h2) != LV_OK) {
        BAD("跨池句柄尝试误伤了本池资源");
    }

    /* 另一方向：句柄失效（gen 不符）必须 E_STALE_HANDLE，不得报成 E_POOL_EPOCH */
    if (lv_pool_acquire(p2, 5u, &h3) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    old_gen = h3;
    if (lv_pool_release(p2, &old_gen) != LV_OK || lv_pool_acquire(p2, 5u, &h3) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    e = lv_pool_validate(p2, &old_gen);
    if (e == LV_OK) {
        BAD("旧代际句柄校验通过（ABA）");
    }
    if (e == E_POOL_EPOCH) {
        BAD("句柄失效被报成 E_POOL_EPOCH：两个机制反向混用");
    }
    if (e != E_STALE_HANDLE) {
        BAD("旧代际句柄的错误码不是 E_STALE_HANDLE");
    }

    /* 池重启：旧池销毁、新池用新 epoch 重建；旧句柄对新池必须 E_POOL_EPOCH */
    lv_pool_destroy(p1);
    p3 = lv_pool_create(a, 2u, 101u);
    if (p3 == NULL || lv_pool_declare_type(p3, 5u, true, true, true) != LV_OK ||
        lv_pool_acquire(p3, 5u, &h3) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    /* 新池槽 1 已在用且 gen 相同 —— 只有 epoch 能挡住旧句柄 */
    if (h3.resource_id != h1.resource_id || h3.gen != h1.gen) {
        (void)fprintf(stderr, "SETUP FAILED: 重启池未复用同 rid/gen\n");
        lv_arena_destroy(a);
        return 2;
    }
    e = lv_pool_release(p3, &h1);
    if (e == LV_OK) {
        BAD("池重启后旧句柄复活：池代际未隔离（旧句柄指向新资源）");
    }
    if (e != E_POOL_EPOCH) {
        BAD("池重启后旧句柄未发射 E_POOL_EPOCH");
    }
    if (lv_pool_validate(p3, &h3) != LV_OK) {
        BAD("重启池的新资源被旧句柄误伤");
    }
    lv_arena_destroy(a);
    GOOD("pool epoch isolated and distinguishable from stale handles");
}
