/* neg_pool_truncation.c —— 必须失败的违规样例（§7.3 / D03 §4.2 OBJ-CAP-CEILING 同类）
 *
 * 违规主张：64 位 resource_id 被静默截断成 32 位后再判界，
 * 使伪造句柄（rid = 2^32 + 1 等）截断成 1 而误中真实槽位 —— 位宽压缩必须显式拒绝。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/pool.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int reject_forged(lv_pool *p, const lv_handle *real, uint64_t rid)
{
    lv_handle forge = *real;
    lv_err e;

    forge.resource_id = rid;
    e = lv_pool_validate(p, &forge);
    if (e == LV_OK) {
        (void)printf("VIOLATION: 64 位 resource_id 0x%llX 被接受（截断后误中真实槽位）\n",
                     (unsigned long long)rid);
        return 0;
    }
    if (e != E_STALE_HANDLE) {
        (void)printf("VIOLATION: 越界/伪造 rid 0x%llX 的错误码不是 E_STALE_HANDLE (%d)\n",
                     (unsigned long long)rid, (int)e);
        return 0;
    }
    e = lv_pool_release(p, &forge);
    if (e == LV_OK) {
        (void)printf("VIOLATION: 64 位 resource_id 0x%llX 可归还（截断后误中真实槽位）\n",
                     (unsigned long long)rid);
        return 0;
    }
    if (e != E_STALE_HANDLE) {
        (void)printf("VIOLATION: release 越界 rid 0x%llX 的错误码不是 E_STALE_HANDLE (%d)\n",
                     (unsigned long long)rid, (int)e);
        return 0;
    }
    return 1;
}

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle real;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 2u, 77u);
    if (p == NULL || lv_pool_declare_type(p, 1u, true, true, true) != LV_OK ||
        lv_pool_acquire(p, 1u, &real) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (real.resource_id != 1u) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    /* 关键：2^32 + 1 截断成 1 正好指向真实槽位（gen 也相同）—— 只有 64 位判界能挡住 */
    if (!reject_forged(p, &real, 0x100000001ull)) {
        lv_arena_destroy(a);
        return 0;
    }
    if (!reject_forged(p, &real, 0xFFFFFFFF00000001ull)) {
        lv_arena_destroy(a);
        return 0;
    }
    if (!reject_forged(p, &real, 0x100000000ull)) { /* 截断成 0 哨兵 */
        lv_arena_destroy(a);
        return 0;
    }
    if (!reject_forged(p, &real, 0ull)) { /* 0 是哨兵 */
        lv_arena_destroy(a);
        return 0;
    }
    if (!reject_forged(p, &real, 0x123456789ABCDEFull)) { /* 任意越界 */
        lv_arena_destroy(a);
        return 0;
    }

    /* 防伪造不得误伤真实句柄 */
    if (lv_pool_validate(p, &real) != LV_OK) {
        BAD("真实句柄被越界防护误伤");
    }
    if (lv_pool_release(p, &real) != LV_OK) {
        BAD("真实句柄无法归还");
    }
    lv_arena_destroy(a);
    GOOD("64-bit resource_id bounds checked without truncation");
}
