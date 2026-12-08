/* adv_handle_capacity.c —— A5 证伪攻击用例：主张 5
 *
 * 主张原文：「容量上限 0xFFFFF 处显式拒绝，不静默截断」
 * 主张者：A2（k-handle），依据 D03 §4.2（LZ2_OBJ_MAX_CAP = 0xFFFFF，20 位索引；
 * OBJ-CAP-CEILING / R264：接受更大 cap 并静默截断索引 -> 两个活对象共享句柄）与
 * 规格 §14.7（错误码闭集：E_POOL_FULL / E_ARENA_FULL）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：恰好 0xFFFFF 个插入、第 0xFFFFF+1 个插入必须显式拒绝、
 *            超过 0xFFFFF 的 create 必须显式拒绝（NULL）、rid 64 位不得截断命中、
 *            满表 remove 后同槽复用、超限失败不得写半成品句柄。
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

#define ADV_MAX_CAPACITY 0xFFFFFu
#define ADV_SMALL_ARENA  (1u << 16)
#define ADV_BIG_ARENA    (64u << 20) /* 0xFFFFF 槽位约 16 MiB，留足余量 */
#define ADV_SENTINEL_64  0xA5A5A5A5A5A5A5A5ull

/* resource_id 去重位图：0xFFFFF 个 1-based rid */
static unsigned char g_seen[(ADV_MAX_CAPACITY + 7u) / 8u];

static int bit_get(uint64_t rid)
{
    uint64_t k = rid - 1u;

    return (int)((g_seen[k / 8u] >> (k % 8u)) & 1u);
}

static void bit_set(uint64_t rid)
{
    uint64_t k = rid - 1u;

    g_seen[k / 8u] = (unsigned char)(g_seen[k / 8u] | (unsigned char)(1u << (k % 8u)));
}

int main(void)
{
    /* ---------- 1. 小容量：恰好 capacity 个成功，第 capacity+1 个必须显式拒绝 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_SMALL_ARENA);
        lv_handletab *ht = (a != NULL) ? lv_ht_create(a, 4u) : NULL;
        lv_handle h[5];
        lv_err e5;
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
        (void)memset(&h[4], 0xA5, sizeof h[4]);
        e5 = lv_ht_insert(ht, KIND_PERM, &h[4]);
        ADV_CHECK(e5 != LV_OK, "cap=4 用尽后第 5 次 insert 必须显式拒绝，实际 %d", (int)e5);
        ADV_CHECK(h[4].resource_id == ADV_SENTINEL_64 && h[4].pool_epoch == ADV_SENTINEL_64,
                  "超限 insert 不得写半成品句柄（out 必须保持原值）");
        (void)printf("NOTE: cap=4 超限 insert 返回 %d（%s）\n", (int)e5, lv_err_name(e5));
        ADV_CHECK(lv_ht_remove(ht, &h[1]) == LV_OK, "满表 remove 必须成功");
        {
            lv_handle reuse;

            ADV_CHECK(lv_ht_insert(ht, KIND_EXEC, &reuse) == LV_OK, "满表 remove 后 insert 必须成功");
            ADV_CHECK(reuse.resource_id == h[1].resource_id, "应复用被释放的同一 slot");
            ADV_CHECK(lv_ht_get(ht, &h[1], NULL) == E_STALE_HANDLE, "旧句柄必须 stale");
        }
        lv_arena_destroy(a);
    }

    /* ---------- 2. create 的容量上限：>0xFFFFF 必须显式拒绝（NULL），不得静默截断 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_SMALL_ARENA);
        lv_handletab *zero;
        lv_handletab *truncated;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        zero = lv_ht_create(a, 0u);
        (void)printf("NOTE: create(cap=0) -> %s（语义选择，主张 5 未覆盖）\n", zero ? "非 NULL" : "NULL");
        ADV_CHECK(lv_ht_create(a, ADV_MAX_CAPACITY + 1u) == NULL,
                  "create(cap=0x100000) 必须显式拒绝（NULL），不得静默截断为 0xFFFFF");
        ADV_CHECK(lv_ht_create(a, ADV_MAX_CAPACITY + 2u) == NULL,
                  "create(cap=0x100001) 必须显式拒绝（NULL）");
        ADV_CHECK(lv_ht_create(a, 0xFFFFFFFFu) == NULL,
                  "create(cap=0xFFFFFFFF) 必须显式拒绝（NULL），不得截断为 20 位");
        ADV_CHECK(lv_ht_create(a, 0x80000000u) == NULL,
                  "create(cap=0x80000000) 必须显式拒绝（NULL）");
        truncated = lv_ht_create(a, 0x100000u);
        ADV_CHECK(truncated == NULL, "create(cap=0x100000) 第二次仍必须 NULL");
        lv_arena_destroy(a);
    }

    /* ---------- 3. 容量上限处：恰好 0xFFFFF 个插入成功，第 0xFFFFF+1 个显式拒绝 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_BIG_ARENA);
        lv_handletab *ht;
        lv_handle *hs;
        int early_fail = -1;
        int range_fail = -1;
        int dup_fail = -1;
        size_t i;
        size_t still_valid = 0u;
        size_t type_bad = 0u;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: 64 MiB arena create\n");
            return EXIT_FAILURE;
        }
        /* 判别性检查：arena 足够大时，0x100000 仍必须被上限拒绝。
         * 若实现忽略上限（或静默截断），这里会返回非 NULL —— 主张 5 被证伪。 */
        ADV_CHECK(lv_ht_create(a, ADV_MAX_CAPACITY + 1u) == NULL,
                  "在 64 MiB arena 上 create(cap=0x100000) 必须显式拒绝（不得静默截断成 0xFFFFF）");
        ht = lv_ht_create(a, ADV_MAX_CAPACITY);
        ADV_CHECK(ht != NULL, "cap=0xFFFFF 在 64 MiB arena 上必须可创建（不得提前拒绝合法上限）");
        if (ht == NULL) {
            lv_arena_destroy(a);
            return EXIT_FAILURE;
        }

        hs = (lv_handle *)malloc((size_t)ADV_MAX_CAPACITY * sizeof(*hs));
        ADV_CHECK(hs != NULL, "SETUP: 0xFFFFF 个句柄的数组分配失败");
        if (hs == NULL) {
            lv_arena_destroy(a);
            return EXIT_FAILURE;
        }
        (void)memset(g_seen, 0, sizeof g_seen);

        for (i = 0u; i < (size_t)ADV_MAX_CAPACITY; ++i) {
            lv_handle h;
            lv_err e;

            (void)memset(&h, 0, sizeof h);
            e = lv_ht_insert(ht, (uint32_t)(i % 6u), &h);
            if (e != LV_OK) {
                early_fail = (int)i;
                break;
            }
            if (h.resource_id < 1u || h.resource_id > (uint64_t)ADV_MAX_CAPACITY) {
                range_fail = (int)i;
                break;
            }
            if (bit_get(h.resource_id) != 0) {
                dup_fail = (int)i; /* 静默截断的典型症状：两个活对象共享 rid */
                break;
            }
            bit_set(h.resource_id);
            hs[i] = h;
        }
        ADV_CHECK(early_fail < 0,
                  "容量 0xFFFFF 内第 %d 次 insert 提前失败（上限被静默缩小）", early_fail);
        ADV_CHECK(range_fail < 0,
                  "第 %d 次 insert 的 resource_id 越出 [1,0xFFFFF]（20 位索引被破坏）", range_fail);
        ADV_CHECK(dup_fail < 0,
                  "第 %d 次 insert 产生重复 resource_id（静默截断：两个活对象共享句柄）", dup_fail);

        if (early_fail < 0 && range_fail < 0 && dup_fail < 0) {
            /* 第 0xFFFFF+1 次插入：必须显式拒绝，且不得写半成品 */
            lv_handle over;
            lv_err e_over;

            (void)memset(&over, 0xA5, sizeof over);
            e_over = lv_ht_insert(ht, KIND_META, &over);
            ADV_CHECK(e_over != LV_OK,
                      "0xFFFFF 个槽位用尽后第 0xFFFFF+1 次 insert 必须显式拒绝，实际 %d",
                      (int)e_over);
            ADV_CHECK(over.resource_id == ADV_SENTINEL_64,
                      "超限 insert 不得写半成品句柄（out 被修改）");
            ADV_CHECK(lv_ht_insert(ht, KIND_META, &over) != LV_OK,
                      "重复超限 insert 必须持续拒绝");
            (void)printf("NOTE: 0xFFFFF+1 次 insert 返回 %d（%s）\n",
                         (int)e_over, lv_err_name(e_over));

            /* 全部 0xFFFFF 个已签发句柄必须仍有效、类型不串 */
            for (i = 0u; i < (size_t)ADV_MAX_CAPACITY; ++i) {
                uint32_t ty = 0xDEADBEEFu;
                lv_err g = lv_ht_get(ht, &hs[i], &ty);

                if (g != LV_OK) {
                    still_valid++;
                } else if (ty != (uint32_t)(i % 6u)) {
                    type_bad++;
                }
            }
            ADV_CHECK(still_valid == 0u, "容量上限内签发后有 %zu 个句柄 get 失败（表被截断）", still_valid);
            ADV_CHECK(type_bad == 0u, "有 %zu 个句柄的 type_out 与插入时不一致", type_bad);

            /* 位图计数必须恰好 0xFFFFF（resource_id 无重复无缺失） */
            {
                uint64_t bits = 0u;
                size_t k;

                for (k = 0u; k < sizeof g_seen; ++k) {
                    unsigned char b = g_seen[k];
                    while (b != 0u) {
                        bits += (uint64_t)(b & 1u);
                        b = (unsigned char)(b >> 1u);
                    }
                }
                ADV_CHECK(bits == (uint64_t)ADV_MAX_CAPACITY,
                          "有效 resource_id 位图计数为 %llu，应为 0xFFFFF（截断/碰撞）",
                          (unsigned long long)bits);
            }

            /* 满表 remove 后同槽复用 */
            {
                lv_handle reuse;

                ADV_CHECK(lv_ht_remove(ht, &hs[ADV_MAX_CAPACITY - 1u]) == LV_OK,
                          "满表 remove 最后一个句柄必须成功");
                ADV_CHECK(lv_ht_insert(ht, KIND_READ, &reuse) == LV_OK,
                          "满表 remove 后 insert 必须成功（不得槽位泄漏）");
                ADV_CHECK(reuse.resource_id == hs[ADV_MAX_CAPACITY - 1u].resource_id,
                          "0xFFFFF 边界处 remove 后应复用同一 slot：旧 rid=%llu 新 rid=%llu",
                          (unsigned long long)hs[ADV_MAX_CAPACITY - 1u].resource_id,
                          (unsigned long long)reuse.resource_id);
                ADV_CHECK(lv_ht_get(ht, &hs[ADV_MAX_CAPACITY - 1u], NULL) == E_STALE_HANDLE,
                          "边界复用后旧句柄必须 stale");
            }

            /* rid 截断攻击：64 位值不得被截成 32 位/20 位而命中真实槽位 */
            {
                lv_handle f = hs[0];

                f.resource_id = (uint64_t)ADV_MAX_CAPACITY + 1u;
                ADV_CHECK(lv_ht_get(ht, &f, NULL) == E_STALE_HANDLE, "rid=0x100000 必须 stale");
                f.resource_id = 0x100000000ull + 1ull; /* 2^32+1 */
                ADV_CHECK(lv_ht_get(ht, &f, NULL) == E_STALE_HANDLE,
                          "rid=2^32+1 必须 stale（不得截断成 rid=1 命中真实槽位）");
                f.resource_id = 0x100000000ull;
                ADV_CHECK(lv_ht_get(ht, &f, NULL) == E_STALE_HANDLE, "rid=2^32 必须 stale");
                f.resource_id = 0u;
                ADV_CHECK(lv_ht_get(ht, &f, NULL) == E_STALE_HANDLE, "rid=0 哨兵必须 stale");
            }
        }
        free(hs);
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 5 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 5（0xFFFFF 上限显式拒绝、不静默截断）未找到反例\n");
    return EXIT_SUCCESS;
}
