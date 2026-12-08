/* A2 违规样例（第二轮）：跨池 epoch 碰撞必须被拒。
 *
 * 缺陷背景（A5 证伪包发现、协调者裁决为真缺陷）：
 *   旧实现 lv_ht_create 硬编码 pool_epoch = 1 且无入参，
 *   => 两张表的 (resource_id, gen) 相同的句柄【互相接受】；
 *   => t1 bump_epoch 后，其旧句柄在 t2 仍然 LV_OK。
 *   pool_epoch 的全部意义是区分池的启动代际；硬编码使该字段失效，
 *   而它是 I2（句柄失效必须 E_STALE）的载体之一。
 *
 * 本负例的行为定义：
 *   两张表显式给不同 epoch（1 与 2），各自插入一个 rid/gen 完全相同的句柄
 *   （跨池碰撞最小例），然后“断言”：
 *     1) 表 t2 接受表 t1 的句柄（违规）；
 *     2) t1 bump_epoch 后，t1 的旧句柄在 t2 仍被接受（违规）。
 *   正确实现：epoch 不匹配 -> E_STALE_HANDLE -> 违规断言失败 -> 程序非零退出
 *   -> make negative 判定“如期失败”（合格）。
 *   错误实现（epoch 硬编码/被忽略/insert 不用本表 epoch）：断言成立 -> 程序退出 0
 *   -> make negative 报 “应当失败但通过了”，缺陷因此暴露。
 *
 * 刻意不用 assert（NDEBUG 下会失效），用显式分支保证任何编译模式都如实失败。
 */
#include "lv_mps.h"

#include <stdint.h>
#include <stdio.h>

int main(void)
{
    lv_arena *a;
    lv_handletab *t1;
    lv_handletab *t2;
    lv_handle h1;
    lv_handle h2;
    uint32_t type = 0u;

    a = lv_arena_create(1u << 16);
    if (a == NULL) {
        fprintf(stderr, "negative: arena 创建失败\n");
        return 1;
    }

    /* 两张表：不同 epoch，槽位布局完全相同 -> 跨池碰撞最小例 */
    t1 = lv_ht_create_epoch(a, 4u, 1u);
    t2 = lv_ht_create_epoch(a, 4u, 2u);
    if (t1 == NULL || t2 == NULL) {
        fprintf(stderr, "negative: 句柄表创建失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_epoch(t1) != 1u || lv_ht_epoch(t2) != 2u) {
        fprintf(stderr, "negative: lv_ht_epoch 与 create_epoch 入参不一致\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_insert(t1, KIND_READ, &h1) != LV_OK
        || lv_ht_insert(t2, KIND_WRITE, &h2) != LV_OK) {
        fprintf(stderr, "negative: insert 失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    /* 前置：insert 必须用本表 epoch 盖戳，且两表 rid/gen 相同 */
    if (h1.pool_epoch != lv_ht_epoch(t1) || h2.pool_epoch != lv_ht_epoch(t2)) {
        fprintf(stderr, "negative: 句柄 epoch 未由本表盖戳\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (h1.resource_id != h2.resource_id || h1.gen != h2.gen) {
        fprintf(stderr, "negative: 两表未形成同 rid/gen 的碰撞布局\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_get(t1, &h1, &type) != LV_OK || lv_ht_get(t2, &h2, &type) != LV_OK) {
        fprintf(stderr, "negative: 前置自表 get 失败\n");
        lv_arena_destroy(a);
        return 1;
    }

    /* ---- 违规断言 1：表 t2 必须接受表 t1 的句柄（跨池碰撞） ---- */
    if (lv_ht_get(t2, &h1, &type) != LV_OK) {
        fprintf(stderr,
                "负例成立：跨池 get 返回 %d（E_STALE_HANDLE=10），\"接受跨池句柄\" "
                "断言失败 -> 程序非零退出\n",
                (int)lv_ht_get(t2, &h1, &type));
        lv_arena_destroy(a);
        return 1;
    }

    /* ---- 违规断言 2：t1 池重启后，其旧句柄在 t2 仍必须被接受 ---- */
    if (lv_ht_bump_epoch(t1, 99u) != LV_OK) {
        fprintf(stderr, "negative: bump_epoch 失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_get(t2, &h1, &type) != LV_OK) {
        fprintf(stderr,
                "部分缺陷：跨池 get 被接受，但 bump 后不再被接受（仍说明 epoch 校验存在缺陷）\n");
        lv_arena_destroy(a);
        return 0; /* 缺陷存在：本负例“通过”，make negative 会判 FAIL */
    }

    fprintf(stdout,
            "VIOLATION ACCEPTED: 跨池 epoch 碰撞被接受（t1 rid=%llu gen=%u epoch=%llu "
            "在 t2 返回 LV_OK），且 bump 后仍被接受；本负例通过 = epoch 校验失效\n",
            (unsigned long long)h1.resource_id, h1.gen,
            (unsigned long long)h1.pool_epoch);
    lv_arena_destroy(a);
    return 0;
}
