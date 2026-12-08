/* A2 违规样例（第三轮更新）：跨池 epoch 碰撞必须被拒。
 *
 * 缺陷背景（A5 证伪包发现、协调者两轮裁决）：
 *   旧实现 lv_ht_create 硬编码 pool_epoch = 1 且无入参，
 *   => 两张表的 (resource_id, gen) 相同的句柄【互相接受】；
 *   => t1 bump_epoch 后，其旧句柄在 t2 仍然 LV_OK。
 *   pool_epoch 的全部意义是区分池的启动代际；硬编码使该字段失效，
 *   而它是 I2（句柄失效必须 E_STALE）的载体之一。
 *   第二轮已让 create_epoch 显式生效；第三轮裁定 ②：lv_ht_create 自动分配
 *   进程内唯一 epoch（单调计数器，绝不回绕），把「调用方保证 epoch 互异」
 *   从约定上升为机制。
 *
 * 本负例的行为定义（两段都检查，缺陷数累计后统一判定）：
 *   场景 A：create_epoch 显式 epoch 1 / 2，两张表 rid/gen 相同的句柄——
 *           “断言”对方接受、且 A 表 bump 后旧句柄仍在 B 表被接受（违规）。
 *   场景 B：两张 legacy lv_ht_create 表——epoch 必须互异（裁定 ②），
 *           且互不接受/互不误删对方句柄（违规断言同上）。
 *   正确实现：两类碰撞均被 E_STALE 拒绝 -> violations==0 -> 程序非零退出
 *   -> make negative 判定“如期失败”（合格）。
 *   错误实现（epoch 硬编码/自动分配不唯一/校验缺失/盖戳错误）：
 *   任一违规断言成立 -> violations>0 -> 程序退出 0
 *   -> make negative 报 “应当失败但通过了”，缺陷因此暴露。
 *
 * 刻意不用 assert（NDEBUG 下会失效），用显式分支保证任何编译模式都如实失败。
 */
#include "lv_mps.h"

#include <stdint.h>
#include <stdio.h>

static int g_violations;

static void note_violation(const char *what, int line)
{
    g_violations += 1;
    printf("VIOLATION line %d: %s\n", line, what);
}

int main(void)
{
    lv_arena *a;
    uint32_t type = 0u;

    a = lv_arena_create(1u << 16);
    if (a == NULL) {
        fprintf(stderr, "negative: arena 创建失败\n");
        return 1;
    }

    /* ================= 场景 A：create_epoch 显式 epoch 1 / 2 ================= */
    {
        lv_handletab *t1 = lv_ht_create_epoch(a, 4u, 1u);
        lv_handletab *t2 = lv_ht_create_epoch(a, 4u, 2u);
        lv_handle h1;
        lv_handle h2;

        if (t1 == NULL || t2 == NULL) {
            fprintf(stderr, "negative: 显式 epoch 表创建失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (lv_ht_insert(t1, KIND_READ, &h1) != LV_OK
            || lv_ht_insert(t2, KIND_WRITE, &h2) != LV_OK) {
            fprintf(stderr, "negative: 显式 epoch 表 insert 失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        /* 契约检查（失败即为缺陷，计入违规而不是提前退出） */
        if (lv_ht_epoch(t1) != 1u || lv_ht_epoch(t2) != 2u) {
            note_violation("create_epoch 未按入参设置 epoch（显式指定失效）", __LINE__);
        }
        if (h1.pool_epoch != lv_ht_epoch(t1) || h2.pool_epoch != lv_ht_epoch(t2)) {
            note_violation("insert 未用本表 epoch 盖戳句柄", __LINE__);
        }
        if (h1.resource_id != h2.resource_id || h1.gen != h2.gen) {
            fprintf(stderr, "negative: 两表未形成同 rid/gen 的碰撞布局\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (lv_ht_get(t2, &h1, &type) == LV_OK) {
            note_violation("表 t2 接受了 epoch 不同的 t1 句柄（跨池碰撞）", __LINE__);
        }
        if (lv_ht_get(t1, &h2, &type) == LV_OK) {
            note_violation("表 t1 接受了 epoch 不同的 t2 句柄（跨池碰撞）", __LINE__);
        }
        if (lv_ht_remove(t2, &h1) == LV_OK) {
            note_violation("异 epoch 表的 remove 接受了 t1 句柄（可误删对方资源）", __LINE__);
        }
        if (lv_ht_get(t2, &h2, &type) != LV_OK) {
            note_violation("t2 自己的资源被异表句柄的 remove 误删", __LINE__);
        }
        if (lv_ht_bump_epoch(t1, 99u) != LV_OK) {
            fprintf(stderr, "negative: bump_epoch 失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (lv_ht_get(t2, &h1, &type) == LV_OK) {
            note_violation("t1 池重启后其旧句柄仍在 t2 被接受", __LINE__);
        }
    }

    /* ============ 场景 B：两张 legacy 表（第三轮裁定 ② 的核心） ============ */
    {
        lv_handletab *la = lv_ht_create(a, 4u);
        lv_handletab *lb = lv_ht_create(a, 4u);
        lv_handle ha;
        lv_handle hb;
        uint64_t ea;
        uint64_t eb;

        if (la == NULL || lb == NULL) {
            fprintf(stderr, "negative: legacy 表创建失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        ea = lv_ht_epoch(la);
        eb = lv_ht_epoch(lb);
        if (ea == eb) {
            note_violation("两张 legacy 表 epoch 相同（自动唯一 epoch 未生效）", __LINE__);
        }
        if (lv_ht_insert(la, KIND_READ, &ha) != LV_OK
            || lv_ht_insert(lb, KIND_WRITE, &hb) != LV_OK) {
            fprintf(stderr, "negative: legacy 表 insert 失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (ha.pool_epoch != ea || hb.pool_epoch != eb) {
            note_violation("legacy insert 未用本表 epoch 盖戳句柄", __LINE__);
        }
        if (ha.resource_id != hb.resource_id || ha.gen != hb.gen) {
            fprintf(stderr, "negative: 两 legacy 表未形成同 rid/gen 的碰撞布局\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (lv_ht_get(lb, &ha, &type) == LV_OK) {
            note_violation("legacy 表 B 接受了 legacy 表 A 的句柄（跨表碰撞）", __LINE__);
        }
        if (lv_ht_get(la, &hb, &type) == LV_OK) {
            note_violation("legacy 表 A 接受了 legacy 表 B 的句柄（跨表碰撞）", __LINE__);
        }
        if (lv_ht_remove(lb, &ha) == LV_OK) {
            note_violation("legacy 表 B 的 remove 接受了 A 的句柄（可误删 B 资源）", __LINE__);
        }
        if (lv_ht_get(lb, &hb, &type) != LV_OK) {
            note_violation("legacy 表 B 自己的资源被 A 的句柄误删", __LINE__);
        }
    }

    /* ========== 场景 C：显式 epoch 后自动分配不得撞值（第四轮裁定 ④） ========== */
    {
        lv_handletab *explicit_tab = lv_ht_create_epoch(a, 2u, 104u);
        lv_handle hx;
        int i;

        if (explicit_tab == NULL) {
            fprintf(stderr, "negative: 显式 epoch 表创建失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        if (lv_ht_epoch(explicit_tab) != 104u) {
            note_violation("create_epoch(104) 未按入参设置 epoch", __LINE__);
        }
        if (lv_ht_insert(explicit_tab, KIND_META, &hx) != LV_OK) {
            fprintf(stderr, "negative: 显式 epoch 表 insert 失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        /* 若计数器未推进，自动分配会依次经过 104；任一撞上即违规（别名化）。
         * 修复后计数器跳到 105，第一张自动表就 > 104，循环立即结束。 */
        for (i = 0; i < 200; ++i) {
            lv_handletab *t = lv_ht_create(a, 2u);

            if (t == NULL) {
                fprintf(stderr, "negative: 自动分配失败\n");
                lv_arena_destroy(a);
                return 1;
            }
            if (lv_ht_epoch(t) == 104u) {
                note_violation("自动分配撞上先前的显式 epoch(104)（计数器未推进）", __LINE__);
                if (lv_ht_get(t, &hx, &type) == LV_OK) {
                    note_violation("撞值表接受了显式表句柄（跨池别名化）", __LINE__);
                }
                break;
            }
            if (lv_ht_epoch(t) > 104u) {
                break; /* 自动分配已越过 104：后续不会撞值 */
            }
        }
    }

    /* ===== 场景 D：bump 到未来 epoch 后自动分配不得撞值（同源补齐） ===== */
    {
        lv_handletab *t = lv_ht_create(a, 2u);
        uint64_t tb;
        uint64_t future;
        int i;

        if (t == NULL) {
            fprintf(stderr, "negative: bump 场景表创建失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        tb = lv_ht_epoch(t);
        future = tb + 10u;
        if (lv_ht_bump_epoch(t, future) != LV_OK) {
            fprintf(stderr, "negative: bump_epoch(未来值) 失败\n");
            lv_arena_destroy(a);
            return 1;
        }
        /* 若 bump 未推进计数器，自动分配会依次经过 future；任一撞上即违规。 */
        for (i = 0; i < 200; ++i) {
            lv_handletab *auto_t = lv_ht_create(a, 2u);

            if (auto_t == NULL) {
                fprintf(stderr, "negative: 自动分配失败\n");
                lv_arena_destroy(a);
                return 1;
            }
            if (lv_ht_epoch(auto_t) == future) {
                note_violation("自动分配撞上 bump 设置的未来 epoch（bump 未推进计数器）", __LINE__);
                break;
            }
            if (lv_ht_epoch(auto_t) > future) {
                break; /* 自动分配已越过 future：后续不会撞值 */
            }
        }
    }

    lv_arena_destroy(a);

    if (g_violations != 0) {
        printf("VIOLATION ACCEPTED: 共 %d 处跨池 epoch 碰撞缺陷被接受；"
               "本负例“通过” = 实现未做到跨表隔离\n",
               g_violations);
        return 0; /* 缺陷存在：make negative 会判 FAIL */
    }

    fprintf(stderr,
            "负例成立：显式 epoch(1/2) 与两张 legacy 表的跨池碰撞均返回 E_STALE，"
            "“接受跨池句柄”断言失败 -> 程序非零退出\n");
    return 1;
}
