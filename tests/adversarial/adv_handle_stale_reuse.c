/* adv_handle_stale_reuse.c —— A5 证伪攻击用例：主张 3
 *
 * 主张原文：「句柄表 remove 后同 slot 复用，旧句柄返回 E_STALE」
 * 主张者：A2（k-handle），依据规格 §7.3（校验：存在 且 epoch 匹配 且 gen 匹配 ->
 * 有效；否则返回 E_STALE，绝不崩溃）与代际级联规则。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：同一 slot 连续 remove/insert 循环、cap=1 压到最紧、旧句柄不得误删新资源、
 *            同一 slot 复用不得泄漏槽位、伪造/越界/未插入过的句柄一律 E_STALE、
 *            gen 回绕（2^32 次）不可执行 —— 见报告中的静态分析，本文件只做可观测量断言。
 */
#include "lv_mps.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...) \
    do { if (!(cond)) { adv_fail(__FILE__, __LINE__, __VA_ARGS__); } } while (0)

/* 单个 arena 足够装下小容量句柄表（槽位 16B/个） */
#define ADV_ARENA_BYTES (1u << 16)

int main(void)
{
    uint32_t ty = 0u;

    /* ---------- 1. cap=1 的最小复用：同 slot、旧句柄 E_STALE、旧句柄不得误删新资源 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht;
        lv_handle h1;
        lv_handle h2;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ht = lv_ht_create(a, 1u);
        if (ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: ht create(cap=1)\n");
            lv_arena_destroy(a);
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_insert(ht, KIND_READ, &h1) == LV_OK, "cap=1 首次 insert 必须成功");
        ADV_CHECK(lv_ht_remove(ht, &h1) == LV_OK, "remove 已插入句柄必须成功");
        ADV_CHECK(lv_ht_insert(ht, KIND_WRITE, &h2) == LV_OK,
                  "remove 后同 slot 复用 insert 必须成功（否则槽位泄漏）");
        ADV_CHECK(h2.resource_id == h1.resource_id,
                  "remove 后必须复用同一 slot：旧 rid=%llu 新 rid=%llu",
                  (unsigned long long)h1.resource_id, (unsigned long long)h2.resource_id);
        ADV_CHECK(lv_ht_get(ht, &h1, &ty) == E_STALE_HANDLE,
                  "复用后旧句柄 get 必须返回 E_STALE_HANDLE(10)，实际 %d",
                  (int)lv_ht_get(ht, &h1, &ty));
        ADV_CHECK(lv_ht_get(ht, &h2, &ty) == LV_OK, "新句柄 get 必须成功");
        ADV_CHECK(lv_ht_remove(ht, &h1) == E_STALE_HANDLE,
                  "旧句柄 remove 必须返回 E_STALE_HANDLE，且不得删除新资源");
        ADV_CHECK(lv_ht_get(ht, &h2, &ty) == LV_OK,
                  "旧句柄的 remove 不得误删复用后的新资源（ABA 杀错对象）");
        ADV_CHECK(lv_ht_remove(ht, &h2) == LV_OK, "新句柄 remove 必须成功");
        lv_arena_destroy(a);
    }

    /* ---------- 2. 同一 slot 连续 remove/insert 循环 20 万次：无失败、旧句柄恒 stale、rid 恒定 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 1u);
        lv_handle h;
        int bad_insert = 0;
        int bad_stale = 0;
        int bad_rid = 0;
        uint32_t i;
        const uint32_t cycles = 200000u;
        uint64_t first_rid;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_insert(ht, KIND_META, &h) == LV_OK, "循环前 insert 必须成功");
        first_rid = h.resource_id;
        for (i = 0u; i < cycles; ++i) {
            lv_handle fresh;
            if (lv_ht_remove(ht, &h) != LV_OK) {
                bad_insert |= 1;
                break;
            }
            if (lv_ht_insert(ht, KIND_META, &fresh) != LV_OK) {
                bad_insert |= 2;
                break;
            }
            if (lv_ht_get(ht, &h, &ty) != E_STALE_HANDLE) {
                bad_stale++;
            }
            if (fresh.resource_id != first_rid) {
                bad_rid++;
            }
            h = fresh;
        }
        ADV_CHECK(bad_insert == 0, "20 万次 remove/insert 中出现失败（槽位泄漏或状态损坏）code=%d", bad_insert);
        ADV_CHECK(bad_stale == 0, "20 万次复用中有 %d 次旧句柄仍有效（ABA 未防住）", bad_stale);
        ADV_CHECK(bad_rid == 0, "20 万次复用中有 %d 次未复用同一 slot（rid 变化）", bad_rid);
        lv_arena_destroy(a);
    }

    /* ---------- 3. cap=4：中间槽位复用、其余句柄不受影响、旧句柄 stale ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 4u);
        lv_handle h[4];
        lv_handle reuse;
        size_t i;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        for (i = 0u; i < 4u; ++i) {
            ADV_CHECK(lv_ht_insert(ht, KIND_READ + (uint32_t)i, &h[i]) == LV_OK,
                      "cap=4 第 %zu 次 insert 必须成功", i);
        }
        ADV_CHECK(lv_ht_remove(ht, &h[1]) == LV_OK, "remove h[1] 必须成功");
        ADV_CHECK(lv_ht_insert(ht, KIND_PERM, &reuse) == LV_OK, "复用槽位 insert 必须成功");
        ADV_CHECK(reuse.resource_id == h[1].resource_id, "复用应命中被释放的同一 slot");
        ADV_CHECK(lv_ht_get(ht, &h[1], &ty) == E_STALE_HANDLE, "旧 h[1] 必须 stale");
        ADV_CHECK(lv_ht_get(ht, &reuse, &ty) == LV_OK, "复用后的新句柄必须有效");
        ADV_CHECK(lv_ht_get(ht, &h[0], &ty) == LV_OK, "h[0] 不得被误伤");
        ADV_CHECK(lv_ht_get(ht, &h[2], &ty) == LV_OK, "h[2] 不得被误伤");
        ADV_CHECK(lv_ht_get(ht, &h[3], &ty) == LV_OK, "h[3] 不得被误伤");

        /* 伪造 / 越界 / 从未插入过的句柄：一律 E_STALE，不得崩溃、不得截断命中 */
        {
            lv_handle f = reuse;

            f.pool_epoch = reuse.pool_epoch + 1u;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "epoch+1 伪造句柄必须 stale");
            f = reuse;
            f.gen = reuse.gen + 1u;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "gen+1 伪造句柄必须 stale");
            f = reuse;
            f.gen = 0u;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "gen=0 伪造句柄必须 stale");
            f = reuse;
            f.resource_id = 0u;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=0 哨兵必须 stale");
            /* 从未插入过的槽位：用独立的表（本表 cap=4 已全部占用） */
            {
                lv_arena *na = lv_arena_create(ADV_ARENA_BYTES);
                lv_handletab *nht = (na != NULL) ? lv_ht_create(na, 4u) : NULL;
                lv_handle only;

                (void)memset(&only, 0, sizeof only);
                ADV_CHECK(na != NULL && nht != NULL, "SETUP: 从未插入槽位测试表创建失败");
                if (na != NULL && nht != NULL && lv_ht_insert(nht, KIND_READ, &only) == LV_OK) {
                    lv_handle f2 = only;

                    f2.resource_id = 4u; /* cap=4：slot 3 从未插入 */
                    f2.gen = 1u;
                    ADV_CHECK(lv_ht_get(nht, &f2, &ty) == E_STALE_HANDLE,
                              "rid=cap 且从未插入过的槽位（live=0）必须 stale");
                }
                if (na != NULL) {
                    lv_arena_destroy(na);
                }
            }
            f = reuse;
            f.resource_id = 5u;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=cap+1 越界必须 stale");
            f = reuse;
            f.resource_id = 0x100000001ull; /* 2^32+1：不得截断成 1 */
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE,
                      "rid=2^32+1 必须 stale（不得静默截断成 rid=1 命中真实槽位）");
            f = reuse;
            f.resource_id = 0x100000000ull;
            ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=2^32 必须 stale");
            {
                lv_handle zero;

                (void)memset(&zero, 0, sizeof zero);
                ADV_CHECK(lv_ht_get(ht, &zero, &ty) == E_STALE_HANDLE, "全零句柄必须 stale");
                ADV_CHECK(lv_ht_remove(ht, &zero) == E_STALE_HANDLE, "全零句柄 remove 必须 stale");
            }
        }
        lv_arena_destroy(a);
    }

    /* ---------- 4. 空指针 / NULL out 入参：返回错误码，不崩溃 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 2u);

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_get(ht, NULL, &ty) != LV_OK, "get(ht,NULL) 必须返回非 LV_OK（不崩溃）");
        ADV_CHECK(lv_ht_remove(ht, NULL) != LV_OK, "remove(ht,NULL) 必须返回非 LV_OK（不崩溃）");
        ADV_CHECK(lv_ht_insert(ht, KIND_READ, NULL) != LV_OK,
                  "insert(ht,out=NULL) 必须返回非 LV_OK（不得产出半成品）");
        ADV_CHECK(lv_ht_insert(NULL, KIND_READ, NULL) != LV_OK,
                  "insert(NULL,...) 必须返回非 LV_OK（不崩溃）");
        ADV_CHECK(lv_ht_get(NULL, NULL, &ty) != LV_OK, "get(NULL,NULL) 必须返回非 LV_OK（不崩溃）");
        ADV_CHECK(lv_ht_remove(NULL, NULL) != LV_OK, "remove(NULL,NULL) 必须返回非 LV_OK（不崩溃）");
        ADV_CHECK(lv_ht_bump_epoch(NULL, 2u) != LV_OK,
                  "bump_epoch(NULL,...) 必须返回非 LV_OK（不崩溃）");
        lv_arena_destroy(a);
    }

    /* ---------- 5. 复用不得泄漏槽位：cap=2，一个槽位长期存活，另一槽位反复换手 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 2u);
        lv_handle alive;
        lv_handle churn;
        int bad = 0;
        uint32_t i;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_insert(ht, KIND_NET, &alive) == LV_OK, "长期句柄 insert 必须成功");
        ADV_CHECK(lv_ht_insert(ht, KIND_EXEC, &churn) == LV_OK, "换手句柄 insert 必须成功");
        for (i = 0u; i < 100000u; ++i) {
            lv_handle fresh;

            if (lv_ht_remove(ht, &churn) != LV_OK) { bad |= 1; break; }
            if (lv_ht_get(ht, &alive, &ty) != LV_OK) { bad |= 2; break; }
            if (lv_ht_insert(ht, KIND_EXEC, &fresh) != LV_OK) { bad |= 4; break; }
            if (lv_ht_get(ht, &fresh, &ty) != LV_OK) { bad |= 8; break; }
            churn = fresh;
        }
        ADV_CHECK(bad == 0, "10 万次换手后槽位泄漏/状态损坏（code=%d）", bad);
        ADV_CHECK(lv_ht_get(ht, &alive, &ty) == LV_OK, "长期句柄必须始终有效");
        lv_arena_destroy(a);
    }

    /* ---------- 6. gen 回绕：2^32 次复用不可在测试内完成 ----------
     * 本文件只断言「复用后代际或 epoch 必须发生可观测变化」这一必要条件
     * （若同 rid 且 epoch/gen 均不变，旧句柄不可能被判 stale）。
     * 回绕静态分析见 audit/report-A5.md：remove/bump_epoch 在 gen==UINT32_MAX 时
     * 走槽位永久退役分支，不会回绕，故 2^32 代后旧句柄不会复活。
     */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 1u);
        lv_handle h;
        lv_handle fresh;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        if (lv_ht_insert(ht, KIND_READ, &h) == LV_OK && lv_ht_remove(ht, &h) == LV_OK
            && lv_ht_insert(ht, KIND_READ, &fresh) == LV_OK) {
            ADV_CHECK(lv_ht_get(ht, &h, &ty) == E_STALE_HANDLE, "复用后旧句柄必须 stale");
            ADV_CHECK(h.gen != fresh.gen || h.pool_epoch != fresh.pool_epoch,
                      "同一 rid 复用后 gen/epoch 必须变化（否则旧句柄无法区分）");
            (void)printf("NOTE: reuse gen: old=%u new=%u epoch: old=%llu new=%llu\n",
                         h.gen, fresh.gen,
                         (unsigned long long)h.pool_epoch, (unsigned long long)fresh.pool_epoch);
        }
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 3 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 3（同 slot 复用 + 旧句柄 E_STALE）未找到反例\n");
    return EXIT_SUCCESS;
}
