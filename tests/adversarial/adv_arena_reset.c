/* adv_arena_reset.c —— A5 证伪攻击用例：主张 2
 *
 * 主张原文：「arena reset 后 used 归零且可重新分配」
 * 主张者：A1（k-arena），依据规格 §7.7（arena 常数时间回收、O(1) 回绕 bump 指针）。
 * 论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：reset 后 used 归零、旧容量语义不变、可重新分配至满、
 *            空 arena reset、重复 reset、失败请求后 reset、reset(NULL) 不崩溃。
 *            旧指针在 reset 后继续使用属于调用方错误，不在本用例断言范围内。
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

#define ADV_CAP 64u

int main(void)
{
    lv_arena *a = lv_arena_create(ADV_CAP);
    size_t i;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: lv_arena_create(%u) 返回 NULL\n", (unsigned)ADV_CAP);
        return EXIT_FAILURE;
    }

    /* ---------- 1. 空 arena 上 reset：used 保持 0，不改变后续行为 ---------- */
    ADV_CHECK(lv_arena_used(a) == 0u, "新建 arena 的 used 必须为 0");
    lv_arena_reset(a);
    ADV_CHECK(lv_arena_used(a) == 0u, "空 arena reset 后 used 必须仍为 0");

    /* ---------- 2. 分配后 reset：used 归零 ---------- */
    for (i = 0u; i < 10u; ++i) {
        void *p = lv_arena_alloc(a, 3u, 1u);

        ADV_CHECK(p != NULL, "reset 前第 %zu 次 alloc 必须成功", i);
        if (p != NULL) {
            (void)memset(p, 0x11u, 3u);
        }
    }
    ADV_CHECK(lv_arena_used(a) > 0u, "分配后 used 必须大于 0（否则无法验证 reset）");
    lv_arena_reset(a);
    ADV_CHECK(lv_arena_used(a) == 0u,
              "reset 后 used 必须归零，实际 %zu", lv_arena_used(a));

    /* ---------- 3. reset 后容量语义不变：可重新分配至恰好满，且旧数据不再被承诺 ---------- */
    {
        size_t granted = 0u;

        while (granted <= ADV_CAP) {
            void *p = lv_arena_alloc(a, 1u, 1u);

            if (p == NULL) {
                break;
            }
            granted++;
        }
        ADV_CHECK(granted == ADV_CAP,
                  "reset 后逐字节分配数应为 %u，实际 %zu", (unsigned)ADV_CAP, granted);
        ADV_CHECK(lv_arena_used(a) == ADV_CAP,
                  "reset 后再次用尽，used 应为 %u，实际 %zu",
                  (unsigned)ADV_CAP, lv_arena_used(a));
        ADV_CHECK(lv_arena_alloc(a, 1u, 1u) == NULL,
                  "reset 后用尽容量，再 alloc 必须 NULL");
    }

    /* ---------- 4. 失败请求之后 reset：仍能重新分配满容量 ---------- */
    {
        void *huge = lv_arena_alloc(a, SIZE_MAX, 1u);
        void *again;

        ADV_CHECK(huge == NULL, "used=%u 时 alloc(SIZE_MAX) 必须 NULL", (unsigned)ADV_CAP);
        lv_arena_reset(a);
        ADV_CHECK(lv_arena_used(a) == 0u, "失败请求后 reset 必须归零");
        again = lv_arena_alloc(a, ADV_CAP, 1u);
        ADV_CHECK(again != NULL, "失败请求后 reset，应能分配整个容量 %u 字节", (unsigned)ADV_CAP);
        if (again != NULL) {
            (void)memset(again, 0x22u, ADV_CAP); /* 必须可写满整块 */
        }
    }

    /* ---------- 5. 重复 reset 与连续周期：used 每次归零、可重复达到满容量 ---------- */
    for (i = 0u; i < 100u; ++i) {
        lv_arena_reset(a);
        ADV_CHECK(lv_arena_used(a) == 0u, "第 %zu 次 reset 后 used 必须为 0", i);
        if (i % 10u == 0u) {
            void *p = lv_arena_alloc(a, ADV_CAP, 1u);

            ADV_CHECK(p != NULL, "第 %zu 次 reset 后应能分配满容量", i);
        }
    }

    /* ---------- 6. reset(NULL) 不崩溃（A1 登记的空操作语义） ---------- */
    lv_arena_reset(NULL);
    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 2 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 2（reset 后 used 归零且可重新分配）未找到反例\n");
    return EXIT_SUCCESS;
}
