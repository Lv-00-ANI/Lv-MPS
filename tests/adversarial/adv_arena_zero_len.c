/* adv_arena_zero_len.c —— A5 证伪攻击用例（第 2 轮）：零长度分配的对齐填充边界
 *
 * 被攻击契约（A1 第 2 轮修订后的自述，src/kernel/arena.c:16-17）：
 *   「n == 0：零长度请求不推进已用字节；但由于对齐填充的需要，零长度请求仍可能失败（返回 NULL）。」
 *   lead 第 2 轮要求：「alloc(0,16) 在剩余填充不足时必须 NULL 且 used 不变」。
 * 主张者：k-arena（A1）；论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/：本文件必须 PASS（退出码 0 = 未找到反例）。
 *   实现正确 → exit 0；发现缺陷 → exit 非 0（make adversarial 报 BUG FOUND）。
 *
 * 攻击方向（穷举边界）：对 cap ∈ [0,40]、used ∈ [0,cap] 的每个格子，请求 alloc(0,16)：
 *   - align_up(used,16) > cap  → 必须 NULL，且 used 不变
 *   - align_up(used,16) <= cap → 必须返回 16 对齐指针，且 used 不变
 *   失败/成功后 arena 必须仍可用（有剩余空间时 alloc(1,1) 必须成功）。
 *   另覆盖 align ∈ {1,2,4,8}、重复零长度请求不累积 used、cap=0 的边界。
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

static size_t align_up(size_t v, size_t a)
{
    return (v + (a - 1u)) & ~(a - 1u);
}

/* 把 fresh arena 的 used 精确推到 k 字节（逐字节 1/1 分配） */
static int fill_used(lv_arena *a, size_t k)
{
    size_t i;

    for (i = 0u; i < k; ++i) {
        if (lv_arena_alloc(a, 1u, 1u) == NULL) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    size_t cap;
    size_t used;

    /* ---------- 1. cap × used 全格子穷举（align=16 的零长度边界） ---------- */
    for (cap = 0u; cap <= 40u; ++cap) {
        for (used = 0u; used <= cap; ++used) {
            lv_arena *a = lv_arena_create(cap);
            size_t u_check;
            size_t need = align_up(used, 16u);
            void *p;

            if (a == NULL) {
                (void)fprintf(stderr, "SETUP FAILED: create(%zu)\n", cap);
                return EXIT_FAILURE;
            }
            ADV_CHECK(fill_used(a, used) != 0, "cap=%zu: 填充 used=%zu 失败", cap, used);
            u_check = lv_arena_used(a);
            ADV_CHECK(u_check == used, "cap=%zu: 填充后 used 应为 %zu，实际 %zu",
                      cap, used, u_check);

            p = lv_arena_alloc(a, 0u, 16u);
            if (need > cap) {
                /* 剩余对齐填充放不下：必须失败，且不消耗容量 */
                ADV_CHECK(p == NULL,
                          "cap=%zu used=%zu: 对齐填充不足（need=%zu）时 alloc(0,16) 必须 NULL，"
                          "实际返回非 NULL", cap, used, need);
                ADV_CHECK(lv_arena_used(a) == used,
                          "cap=%zu used=%zu: 失败的零长度请求不得推进 used（实际 %zu）",
                          cap, used, lv_arena_used(a));
            } else {
                /* 对齐填充放得下：必须成功、16 对齐、不推进 used */
                ADV_CHECK(p != NULL,
                          "cap=%zu used=%zu: 对齐填充足够（need=%zu<=cap）时 alloc(0,16) 必须非 NULL",
                          cap, used, need);
                if (p != NULL) {
                    ADV_CHECK(((uintptr_t)p % 16u) == 0u,
                              "cap=%zu used=%zu: alloc(0,16) 返回指针未 16 对齐", cap, used);
                }
                ADV_CHECK(lv_arena_used(a) == used,
                          "cap=%zu used=%zu: 成功的零长度请求不得推进 used（实际 %zu）",
                          cap, used, lv_arena_used(a));
            }
            /* 状态不得损坏：有剩余空间时普通分配仍必须成功 */
            if (cap > used) {
                void *q = lv_arena_alloc(a, 1u, 1u);

                ADV_CHECK(q != NULL, "cap=%zu used=%zu: 零长度请求后 alloc(1,1) 必须成功",
                          cap, used);
                ADV_CHECK(lv_arena_used(a) == used + 1u,
                          "cap=%zu used=%zu: 零长度请求后的普通分配 must 推进 1 字节", cap, used);
            }
            lv_arena_destroy(a);
        }
    }

    /* ---------- 2. lead 点名的具体格子：cap=100/used=97（填充不足 → NULL） ---------- */
    {
        lv_arena *a = lv_arena_create(100u);
        void *p;
        size_t u0;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: create(100)\n");
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_arena_alloc(a, 97u, 1u) != NULL, "alloc(97,1) 必须成功");
        u0 = lv_arena_used(a);
        ADV_CHECK(u0 == 97u, "used 应为 97，实际 %zu", u0);
        p = lv_arena_alloc(a, 0u, 16u);
        ADV_CHECK(p == NULL, "cap=100 used=97: alloc(0,16) 必须 NULL（112>100）");
        ADV_CHECK(lv_arena_used(a) == 97u, "cap=100 used=97: used 必须仍为 97");
        lv_arena_destroy(a);
    }

    /* ---------- 3. 恰好在边界上：cap=112/used=97（need==cap → 成功且不推进） ---------- */
    {
        lv_arena *a = lv_arena_create(112u);
        void *p;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: create(112)\n");
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_arena_alloc(a, 97u, 1u) != NULL, "alloc(97,1) 必须成功");
        p = lv_arena_alloc(a, 0u, 16u);
        ADV_CHECK(p != NULL, "cap=112 used=97: alloc(0,16) 必须成功（need==cap）");
        if (p != NULL) {
            ADV_CHECK(((uintptr_t)p % 16u) == 0u, "cap=112: alloc(0,16) 指针必须 16 对齐");
        }
        ADV_CHECK(lv_arena_used(a) == 97u, "cap=112: 零长度成功后 used 必须仍为 97");
        lv_arena_destroy(a);
    }

    /* ---------- 4. 其它对齐 {1,2,4,8}：同一条判据（need=align_up(used, align)） ---------- */
    for (cap = 0u; cap <= 24u; ++cap) {
        static const size_t aligns[4] = {1u, 2u, 4u, 8u};
        size_t ai;

        for (used = 0u; used <= cap; ++used) {
            for (ai = 0u; ai < 4u; ++ai) {
                size_t al = aligns[ai];
                lv_arena *a = lv_arena_create(cap);
                size_t need = align_up(used, al);
                void *p;

                if (a == NULL) {
                    (void)fprintf(stderr, "SETUP FAILED: create(%zu)\n", cap);
                    return EXIT_FAILURE;
                }
                ADV_CHECK(fill_used(a, used) != 0, "fill used=%zu 失败", used);
                p = lv_arena_alloc(a, 0u, al);
                if (need > cap) {
                    ADV_CHECK(p == NULL,
                              "cap=%zu used=%zu align=%zu: 填充不足必须 NULL", cap, used, al);
                } else {
                    ADV_CHECK(p != NULL,
                              "cap=%zu used=%zu align=%zu: 填充足够必须非 NULL", cap, used, al);
                    if (p != NULL) {
                        ADV_CHECK(((uintptr_t)p % al) == 0u,
                                  "cap=%zu used=%zu align=%zu: 指针未对齐", cap, used, al);
                    }
                }
                ADV_CHECK(lv_arena_used(a) == used,
                          "cap=%zu used=%zu align=%zu: 零长度请求不得改变 used",
                          cap, used, al);
                lv_arena_destroy(a);
            }
        }
    }

    /* ---------- 5. 重复零长度请求：used 不累积 ---------- */
    {
        lv_arena *a = lv_arena_create(20u);
        size_t i;
        size_t u0;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: create(20)\n");
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_arena_alloc(a, 19u, 1u) != NULL, "alloc(19,1) 必须成功");
        u0 = lv_arena_used(a);
        for (i = 0u; i < 1000u; ++i) {
            (void)lv_arena_alloc(a, 0u, 1u); /* 20 - 19 = 1 字节空间，align=1 总可满足 */
        }
        ADV_CHECK(lv_arena_used(a) == u0,
                  "1000 次 alloc(0,1) 后 used 不得增长（%zu -> %zu）", u0, lv_arena_used(a));
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 零长度边界找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 零长度分配的对齐填充边界（失败→NULL 且 used 不变）未找到反例\n");
    return EXIT_SUCCESS;
}
