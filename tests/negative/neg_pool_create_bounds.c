/* neg_pool_create_bounds.c —— 必须失败的违规样例（构造期显式拒绝，不静默截断）
 *
 * 违规主张：非法/放不下的 create 入参仍产出「池」：
 *   容量 0、超 20 位对象索引上限（arena 有余量也拒绝）、arena 不足（不给出按更小容量
 *   工作的半成品池）—— 即静默截断容量或产出半成品池。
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
    /* 大 arena 保证「超上限」检查不会被 arena 不足掩盖（24 MiB 足以放 0x100000 槽位） */
    lv_arena *big = lv_arena_create((size_t)24u * 1024u * 1024u);
    lv_arena *small = lv_arena_create(64u * 1024u);
    lv_pool *p;

    if (big == NULL || small == NULL) {
        lv_arena_destroy(big);
        lv_arena_destroy(small);
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }

    p = lv_pool_create(NULL, 4u, 1u);
    if (p != NULL) {
        BAD("无 arena 仍创建出池");
    }
    p = lv_pool_create(big, 0u, 1u);
    if (p != NULL) {
        BAD("容量 0 被接受（无意义的池被创建）");
    }
    /* 20 位索引上限 + 1：大 arena 有余量，仍必须 NULL（不静默截断容量） */
    p = lv_pool_create(big, 0x100000u, 1u);
    if (p != NULL) {
        BAD("超过 20 位对象索引上限仍创建成功（静默截断容量）");
    }
    /* 64 KiB arena 放不下 0xFFFFF 个槽位：必须 NULL，而不是产出半成品池 */
    p = lv_pool_create(small, 0xFFFFFu, 1u);
    if (p != NULL) {
        BAD("arena 不足仍创建成功（容量被静默截断）");
    }
    /* 失败构造不得污染 arena：随后合法构造必须成功 */
    p = lv_pool_create(small, 4u, 1u);
    if (p == NULL) {
        BAD("失败构造污染了 arena，后续合法构造失败");
    }
    lv_arena_destroy(big);
    lv_arena_destroy(small);
    GOOD("invalid create arguments rejected with NULL");
}
