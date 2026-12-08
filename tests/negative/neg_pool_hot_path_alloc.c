/* neg_pool_hot_path_alloc.c —— 必须失败的违规样例（规格 §7.7 热路径内存）
 *
 * 违规主张：acquire/release/validate/declare 等热路径操作从 arena 分配内存
 * （例如每次 acquire 为节点做带分配），使 arena_used 在操作后增长。
 * 纪律：热路径零 malloc、零 arena 增长；所有内存在 create 时一次性取得。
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
    lv_handle hs[4];
    size_t used;
    uint32_t i, cycle;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 4u, 12u);
    if (p == NULL || lv_pool_declare_type(p, 1u, true, true, true) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    used = lv_arena_used(a);

    for (cycle = 0u; cycle < 10u; ++cycle) {
        for (i = 0u; i < 4u; ++i) {
            if (lv_pool_acquire(p, 1u, &hs[i]) != LV_OK) {
                (void)fprintf(stderr, "SETUP FAILED\n");
                lv_arena_destroy(a);
                return 2;
            }
            if (lv_arena_used(a) != used) {
                BAD("acquire 在热路径从 arena 分配了内存（arena_used 增长）");
            }
        }
        /* 满池失败路径也不得分配 */
        {
            lv_handle extra;

            if (lv_pool_acquire(p, 1u, &extra) != E_POOL_FULL) {
                (void)fprintf(stderr, "SETUP FAILED\n");
                lv_arena_destroy(a);
                return 2;
            }
            if (lv_arena_used(a) != used) {
                BAD("满池失败路径从 arena 分配了内存");
            }
        }
        for (i = 0u; i < 4u; ++i) {
            if (lv_pool_validate(p, &hs[i]) != LV_OK) {
                (void)fprintf(stderr, "SETUP FAILED\n");
                lv_arena_destroy(a);
                return 2;
            }
            if (lv_arena_used(a) != used) {
                BAD("validate 在热路径从 arena 分配了内存");
            }
            if (lv_pool_release(p, &hs[i]) != LV_OK) {
                (void)fprintf(stderr, "SETUP FAILED\n");
                lv_arena_destroy(a);
                return 2;
            }
            if (lv_arena_used(a) != used) {
                BAD("release 在热路径从 arena 分配了内存");
            }
        }
    }
    /* 声明写预分配表，不得追加分配 */
    if (lv_pool_declare_type(p, 2u, true, true, true) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_arena_used(a) != used) {
        BAD("declare_type 为声明项从 arena 追加分配了内存");
    }
    /* destroy 只清状态，不释放 arena（也不得追加分配） */
    lv_pool_destroy(p);
    if (lv_arena_used(a) != used) {
        BAD("destroy 改变了 arena 用量");
    }
    lv_arena_destroy(a);
    GOOD("hot path performs zero arena allocation");
}
