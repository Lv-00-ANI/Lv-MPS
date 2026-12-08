/* neg_pool_full.c —— 必须失败的违规样例（pool.h 契约 / §14.7）
 *
 * 违规主张：容量满后仍接受申请（静默截断 / 淘汰在池资源 / 用 E_ARENA_FULL 顶替）。
 * 纪律：池容量满必须发射 E_POOL_FULL(42)，且不静默截断、不淘汰。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/pool.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_handle sentinel(void)
{
    lv_handle h;

    h.pool_epoch = 0x1111111111111111ull;
    h.resource_id = 0x2222222222222222ull;
    h.gen = 0x33333333u;
    h.type = 0x44444444u;
    return h;
}

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle h1, h2;
    lv_handle out = sentinel();
    lv_err e;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 2u, 5u);
    if (p == NULL || lv_pool_declare_type(p, 9u, true, true, true) != LV_OK ||
        lv_pool_acquire(p, 9u, &h1) != LV_OK || lv_pool_acquire(p, 9u, &h2) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    e = lv_pool_acquire(p, 9u, &out);
    if (e == LV_OK) {
        BAD("容量满仍接受申请（静默截断或淘汰）");
    }
    if (e == E_ARENA_FULL) {
        BAD("池容量满发射 E_ARENA_FULL：与 arena 额度混用，账本无法分辨");
    }
    if (e != E_POOL_FULL) {
        BAD("池容量满未发射 E_POOL_FULL");
    }
    /* 满池失败不得写半成品句柄 */
    if (out.pool_epoch != 0x1111111111111111ull ||
        out.resource_id != 0x2222222222222222ull ||
        out.gen != 0x33333333u || out.type != 0x44444444u) {
        BAD("满池失败仍写入了半成品句柄");
    }
    if (lv_pool_in_use(p) != 2u) {
        BAD("满池拒绝改变了在池资源数（计数漂移）");
    }
    /* 不淘汰：已入池资源必须仍有效 */
    if (lv_pool_validate(p, &h1) != LV_OK || lv_pool_validate(p, &h2) != LV_OK) {
        BAD("满池时淘汰了已入池资源");
    }
    lv_arena_destroy(a);
    GOOD("pool full rejected with E_POOL_FULL, no truncation/eviction");
}
