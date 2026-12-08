/* adv_arena_alloc_fail.c —— A5 证伪攻击用例：主张 1
 *
 * 主张原文：「arena 的 alloc 失败时返回 NULL，不崩溃」
 * 主张者：A1（k-arena），依据规格 §7.7 判据 2（alloc 无法满足时返回 NULL ——
 * 不崩溃、不静默截断、不消耗容量）。论域版本：DOMAIN-1。
 *
 * 【注意：本文件与 tests/negative/ 的常规约定相反】
 *   tests/negative/ 的约定是「程序必须失败才算通过」（见 Makefile 的 negative 目标）。
 *   本文件是**正面断言攻击用例**：
 *     - 实现正确 → 全部断言成立 → 退出码 0（本程序视为 PASS：未找到反例）
 *     - 实现有 bug → 断言失败 → 退出码非 0（本程序视为 PASS：检测到反例）
 *   Makefile 目前用 tests/negative 目录的通配 *.c，会把本文件误判为「应当失败但通过了」；
 *   报告 audit/report-A5.md 提议 negative 目标改为只匹配 neg_*.c，并为 adv_*.c 另设 attack 目标。
 *
 * 攻击方向：极端对齐（3/5/7/SIZE_MAX）、容量恰好用尽、n=0、巨型 n、
 *            失败不消耗容量、失败不破坏既有块、成功块互不重叠、随机序列不崩溃。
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

int main(void)
{
    /* ---------- 1. 退化输入：NULL arena / capacity==0 / NULL 生命周期调用的空操作 ---------- */
    ADV_CHECK(lv_arena_alloc(NULL, 8u, 1u) == NULL,
              "alloc(NULL arena, n=8, align=1) 必须返回 NULL");
    ADV_CHECK(lv_arena_alloc(NULL, 0u, 1u) == NULL,
              "alloc(NULL arena, n=0) 必须返回 NULL（不得因零长度而假装成功）");
    lv_arena_destroy(NULL); /* 不得崩溃：A1 登记 destroy(NULL) 为空操作 */
    lv_arena_reset(NULL);   /* 不得崩溃 */
    ADV_CHECK(lv_arena_used(NULL) == 0u, "used(NULL) 必须返回 0");

    lv_arena *zero = lv_arena_create(0u);
    if (zero != NULL) {
        ADV_CHECK(lv_arena_alloc(zero, 1u, 1u) == NULL,
                  "capacity=0 的 arena 不得发放 1 字节");
        ADV_CHECK(lv_arena_used(zero) == 0u,
                  "capacity=0 下失败的 alloc 不得消耗容量");
        lv_arena_destroy(zero);
    }

    /* ---------- 2. 极端/非法对齐：NULL 或可用指针（不得静默给错对齐） ---------- */
    lv_arena *a = lv_arena_create(64u);
    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: lv_arena_create(64) 返回 NULL\n");
        return EXIT_FAILURE;
    }

    {
        const size_t bad_aligns[] = {0u, 3u, 5u, 6u, 7u, 9u, 15u, 17u, 31u, 32u, 64u, SIZE_MAX};
        size_t i;

        for (i = 0u; i < sizeof(bad_aligns) / sizeof(bad_aligns[0]); ++i) {
            size_t u0 = lv_arena_used(a);
            void *p = lv_arena_alloc(a, 8u, bad_aligns[i]);

            if (bad_aligns[i] == 0u) {
                ADV_CHECK(p == NULL, "alloc(8, align=0) 必须返回 NULL（align=0 非法）");
            } else {
                /* 契约只要求「失败 => NULL」或「成功 => 请求的对齐真的成立」。
                 * 返回 NULL（显式拒绝）与返回正确对齐的块都合法；错对齐不合法。 */
                ADV_CHECK(p == NULL || ((uintptr_t)p % bad_aligns[i]) == 0u,
                          "alloc(8, align=%zu) 返回非 NULL 但地址未满足请求对齐", bad_aligns[i]);
            }
            if (p == NULL) {
                ADV_CHECK(lv_arena_used(a) == u0,
                          "失败的 alloc(align=%zu) 不得消耗容量", bad_aligns[i]);
            } else {
                (void)memset(p, 0x5Au, 8u);
            }
        }
    }

    /* 合法对齐闭集：容量足够时必须成功，且地址真的对齐 */
    {
        const size_t good_aligns[] = {1u, 2u, 4u, 8u, 16u};
        size_t i;

        lv_arena_reset(a);
        for (i = 0u; i < sizeof(good_aligns) / sizeof(good_aligns[0]); ++i) {
            void *p = lv_arena_alloc(a, 8u, good_aligns[i]);

            ADV_CHECK(p != NULL, "alloc(8, align=%zu) 在 64 字节 arena 上必须成功", good_aligns[i]);
            if (p != NULL) {
                ADV_CHECK(((uintptr_t)p % good_aligns[i]) == 0u,
                          "alloc(8, align=%zu) 返回地址未对齐", good_aligns[i]);
                (void)memset(p, 0x5Bu, 8u);
            }
        }
    }

    /* ---------- 3. 巨型 n / 溢出组合：必须 NULL，且不消耗容量 ---------- */
    {
        const size_t huge_n[] = {SIZE_MAX, SIZE_MAX - 7u, (SIZE_MAX / 2u) + 1u, 65u, 64u + 1u};
        size_t i;

        lv_arena_reset(a);
        for (i = 0u; i < sizeof(huge_n) / sizeof(huge_n[0]); ++i) {
            size_t u0 = lv_arena_used(a);
            void *p = lv_arena_alloc(a, huge_n[i], 16u);

            ADV_CHECK(p == NULL, "alloc(n=%zu, align=16) 超出 64 字节容量必须返回 NULL", huge_n[i]);
            ADV_CHECK(lv_arena_used(a) == u0,
                      "超大请求 n=%zu 失败后不得消耗容量", huge_n[i]);
        }
        ADV_CHECK(lv_arena_alloc(a, SIZE_MAX, SIZE_MAX) == NULL,
                  "alloc(SIZE_MAX, SIZE_MAX) 必须返回 NULL（对齐非法且 n 溢出）");
        ADV_CHECK(lv_arena_used(a) == 0u,
                  "溢出组合失败后 used 必须仍是 0");
    }

    /* ---------- 4. 容量恰好用尽：逐字节填满后必须 NULL；n=0 不得消耗 ---------- */
    {
        lv_arena *b = lv_arena_create(37u);
        size_t granted = 0u;
        size_t u_full;

        if (b == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: lv_arena_create(37) 返回 NULL\n");
            lv_arena_destroy(a);
            return EXIT_FAILURE;
        }
        while (granted <= 64u) {
            if (lv_arena_alloc(b, 1u, 1u) == NULL) {
                break;
            }
            granted++;
        }
        ADV_CHECK(granted == 37u,
                  "容量 37 的 arena 逐字节发放数应为 37，实际 %zu（静默截断或多发）", granted);
        ADV_CHECK(lv_arena_used(b) == 37u, "恰好用尽后 used 应为 37，实际 %zu", lv_arena_used(b));
        ADV_CHECK(lv_arena_alloc(b, 1u, 1u) == NULL,
                  "容量用尽后 alloc(1,1) 必须返回 NULL");
        u_full = lv_arena_used(b);
        ADV_CHECK(lv_arena_used(b) == u_full, "容量用尽后失败请求不得改变 used");
        {
            void *z1 = lv_arena_alloc(b, 0u, 1u);
            size_t u_after_z1 = lv_arena_used(b);

            ADV_CHECK(z1 == NULL || u_after_z1 == u_full,
                      "n=0 alloc 不得推进 used（%zu -> %zu）", u_full, u_after_z1);
            if (z1 != NULL) {
                ADV_CHECK(((uintptr_t)z1 % 1u) == 0u, "n=0 align=1 指针必须 1 字节对齐");
            }
        }
        {
            void *z16 = lv_arena_alloc(b, 0u, 16u);

            ADV_CHECK(z16 == NULL || ((uintptr_t)z16 % 16u) == 0u,
                      "n=0 align=16 返回非 NULL 时必须 16 对齐");
            ADV_CHECK(lv_arena_used(b) == u_full,
                      "n=0 align=16 不得推进 used");
        }
        lv_arena_destroy(b);
    }
    lv_arena_destroy(a);

    /* ---------- 5. 失败不破坏既有块；成功块互不重叠，内容不被后续请求覆盖 ---------- */
    {
        lv_arena *c = lv_arena_create(512u);
        struct blk {
            unsigned char *p;
            size_t n;
            unsigned char tag;
        } blocks[8];
        const size_t sizes[8] = {16u, 32u, 8u, 64u, 1u, 24u, 4u, 48u};
        const size_t aligns[8] = {1u, 8u, 16u, 4u, 2u, 16u, 1u, 8u};
        size_t nb = 0u;
        size_t i;
        size_t j;

        if (c == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: lv_arena_create(512) 返回 NULL\n");
            return EXIT_FAILURE;
        }
        for (i = 0u; i < 8u; ++i) {
            void *p = lv_arena_alloc(c, sizes[i], aligns[i]);

            ADV_CHECK(p != NULL, "混合分配 #%zu (n=%zu, align=%zu) 必须成功",
                      i, sizes[i], aligns[i]);
            if (p == NULL) {
                continue;
            }
            blocks[nb].p = (unsigned char *)p;
            blocks[nb].n = sizes[i];
            blocks[nb].tag = (unsigned char)(0xA0u + (unsigned)i);
            nb++;
            (void)memset(p, blocks[nb - 1u].tag, sizes[i]);
        }
        for (i = 0u; i + 1u < nb; ++i) {
            for (j = i + 1u; j < nb; ++j) {
                uintptr_t a0 = (uintptr_t)blocks[i].p;
                uintptr_t a1 = a0 + blocks[i].n;
                uintptr_t b0 = (uintptr_t)blocks[j].p;
                uintptr_t b1 = b0 + blocks[j].n;

                ADV_CHECK(a1 <= b0 || b1 <= a0,
                          "活块 #%zu 与 #%zu 区间重叠（bump 分配器不得重复发放）", i, j);
            }
        }
        /* 三类必然失败的请求 */
        ADV_CHECK(lv_arena_alloc(c, SIZE_MAX, 1u) == NULL, "alloc(SIZE_MAX,1) 必须 NULL");
        ADV_CHECK(lv_arena_alloc(c, 100000u, 1u) == NULL, "alloc(100000) 超出容量必须 NULL");
        {
            void *p3 = lv_arena_alloc(c, 8u, 3u);

            ADV_CHECK(p3 == NULL || ((uintptr_t)p3 % 3u) == 0u,
                      "alloc(8, align=3) 返回非 NULL 时必须满足 3 字节对齐");
        }
        /* 既有内容不得被失败请求或后续请求破坏 */
        for (i = 0u; i < nb; ++i) {
            size_t k;
            const unsigned char *q = blocks[i].p;

            for (k = 0u; k < blocks[i].n; ++k) {
                if (q[k] != blocks[i].tag) {
                    ADV_CHECK(0, "活块 #%zu 内容被覆盖（偏移 %zu: 期望 0x%02X 实际 0x%02X）",
                              i, k, (unsigned)blocks[i].tag, (unsigned)q[k]);
                    break;
                }
            }
        }
        lv_arena_destroy(c);
    }

    /* ---------- 6. create 的溢出拒绝：不得静默截断 size_t ---------- */
    ADV_CHECK(lv_arena_create(SIZE_MAX) == NULL,
              "create(SIZE_MAX) 必须返回 NULL（显式拒绝溢出，不得静默截断）");
    ADV_CHECK(lv_arena_create(SIZE_MAX - 46u) == NULL,
              "create(SIZE_MAX-46) 必须返回 NULL（头部+对齐余量溢出）");
    ADV_CHECK(lv_arena_create(SIZE_MAX - 47u) == NULL,
              "create(SIZE_MAX-47) 的 total 为 SIZE_MAX，malloc 必失败，必须返回 NULL");
    ADV_CHECK(lv_arena_create(SIZE_MAX - 100u) == NULL,
              "create(SIZE_MAX-100) 不得因容量巨大而假装成功");

    /* ---------- 7. 随机操作序列：不崩溃、used 不超过容量、reset 后可继续工作 ---------- */
    {
        lv_arena *r = lv_arena_create(96u);
        uint64_t seed = 0x9E3779B97F4A7C15ull;
        int step;
        int overflowed = 0;

        if (r == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: lv_arena_create(96) 返回 NULL\n");
            return EXIT_FAILURE;
        }
        for (step = 0; step < 20000; ++step) {
            unsigned op;
            size_t n;
            size_t al;

            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            op = (unsigned)((seed >> 33) % 4u);
            n = (size_t)((seed >> 17) % 7u);
            al = (size_t)((seed >> 5) % 6u); /* 0..5：含 0/3/5 等非法对齐 */

            if (op == 0u) {
                lv_arena_reset(r);
            } else {
                void *p = lv_arena_alloc(r, n, al);

                if (p != NULL && n > 0u) {
                    (void)memset(p, 0x3C, n);
                }
            }
            if (lv_arena_used(r) > 96u) {
                overflowed = 1;
                break;
            }
        }
        ADV_CHECK(overflowed == 0, "随机序列中 used 超过容量 96（bump 指针越界）");
        lv_arena_reset(r);
        ADV_CHECK(lv_arena_used(r) == 0u, "随机序列后 reset 必须把 used 归零");
        ADV_CHECK(lv_arena_alloc(r, 96u, 1u) != NULL,
                  "随机序列后 reset 应能重新分配满容量 96 字节");
        lv_arena_destroy(r);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 1 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 1（alloc 失败返回 NULL、不崩溃）未找到反例\n");
    return EXIT_SUCCESS;
}
