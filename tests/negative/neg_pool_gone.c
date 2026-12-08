/* neg_pool_gone.c —— 必须失败的违规样例（pool.h 契约「destroy 后所有操作 E_POOL_GONE」）
 *
 * 违规主张：池销毁后仍有操作成功（未返回 E_POOL_GONE），或错误码被 E_INTERNAL/E_STALE 顶替。
 * 纪律：destroy 后所有带错误的操作返回 E_POOL_GONE，不崩溃。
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
    p = lv_pool_create(a, 2u, 8u);
    if (p == NULL || lv_pool_declare_type(p, 3u, true, true, true) != LV_OK ||
        lv_pool_acquire(p, 3u, &h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    lv_pool_destroy(p);

    e = lv_pool_acquire(p, 3u, &h);
    if (e == LV_OK) {
        BAD("池销毁后仍接受申请（E_POOL_GONE 未发射）");
    }
    if (e != E_POOL_GONE) {
        BAD("销毁后 acquire 的错误码不是 E_POOL_GONE");
    }
    e = lv_pool_release(p, &h);
    if (e == LV_OK) {
        BAD("池销毁后仍可归还句柄");
    }
    if (e != E_POOL_GONE) {
        BAD("销毁后 release 的错误码不是 E_POOL_GONE（用 E_STALE/E_INTERNAL 顶替）");
    }
    e = lv_pool_validate(p, &h);
    if (e == LV_OK) {
        BAD("池销毁后校验仍通过");
    }
    if (e != E_POOL_GONE) {
        BAD("销毁后 validate 的错误码不是 E_POOL_GONE");
    }
    e = lv_pool_declare_type(p, 4u, true, true, true);
    if (e == LV_OK) {
        BAD("池销毁后仍可声明类型");
    }
    if (e != E_POOL_GONE) {
        BAD("销毁后 declare 的错误码不是 E_POOL_GONE");
    }
    if (lv_pool_in_use(p) != 0u) {
        BAD("池销毁后在池资源数不为 0");
    }
    lv_arena_destroy(a);
    GOOD("destroyed pool returns E_POOL_GONE for all error-returning operations");
}
