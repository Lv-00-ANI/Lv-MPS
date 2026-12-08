/* neg_pool_aba.c —— 必须失败的违规样例（规格 §7.3 代际级联 / 防 ABA）
 *
 * 违规主张：release 后同槽位复用而 gens 不递增，或已归还/旧代际句柄仍可操作：
 *   旧句柄能归还掉复用同一槽位的新资源（ABA 杀错对象）。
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
    lv_handle old_h, fresh_h;
    lv_err e;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 1u, 6u);
    if (p == NULL || lv_pool_declare_type(p, 4u, true, true, true) != LV_OK ||
        lv_pool_acquire(p, 4u, &old_h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_release(p, &old_h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_acquire(p, 4u, &fresh_h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    /* 前提：复用同一槽位 */
    if (fresh_h.resource_id != old_h.resource_id) {
        (void)fprintf(stderr, "SETUP FAILED: 未复用同一槽位\n");
        lv_arena_destroy(a);
        return 2;
    }
    /* 代际必须递增（防 ABA 的机械载体） */
    if (fresh_h.gen != old_h.gen + 1u) {
        BAD("复用槽位的 gen 未递增：ABA 防护失效");
    }

    e = lv_pool_release(p, &old_h);
    if (e == LV_OK) {
        BAD("ABA 旧句柄归还成功：旧句柄杀死了复用槽位的新资源");
    }
    if (e != E_STALE_HANDLE) {
        BAD("ABA 旧句柄的错误码不是 E_STALE_HANDLE");
    }
    e = lv_pool_validate(p, &old_h);
    if (e == LV_OK) {
        BAD("ABA 旧句柄校验通过（代际校验缺失）");
    }
    if (e != E_STALE_HANDLE) {
        BAD("ABA 旧句柄校验错误码不是 E_STALE_HANDLE");
    }
    /* 新资源不得被旧句柄误伤 */
    if (lv_pool_validate(p, &fresh_h) != LV_OK) {
        BAD("新资源被旧句柄误伤而失效");
    }
    if (lv_pool_in_use(p) != 1u) {
        BAD("ABA 尝试改变了在池资源数");
    }

    /* 二次归还：同一资源不得被重复入空闲链 */
    if (lv_pool_release(p, &fresh_h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    e = lv_pool_release(p, &fresh_h);
    if (e == LV_OK) {
        BAD("已归还句柄二次归还成功（同一槽位被重复入空闲链）");
    }
    if (e != E_STALE_HANDLE) {
        BAD("二次归还的错误码不是 E_STALE_HANDLE");
    }
    lv_arena_destroy(a);
    GOOD("ABA / double-release rejected with E_STALE_HANDLE");
}
