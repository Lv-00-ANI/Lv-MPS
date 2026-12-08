/* adv_handle_epoch.c —— A5 证伪攻击用例：主张 4
 *
 * 主张原文：「bump_epoch 后全部旧句柄失效」
 * 主张者：A2（k-handle），依据规格 §7.3（epoch 匹配 + gen 匹配才有效）与 §7.4
 * （池崩 -> 非元资源句柄全部失效 -> 池重启分配新 epoch）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
* 攻击方向：调用前已删除的句柄、未插入过的句柄、全部在表句柄、连续多次 bump、
 *            epoch 回退到旧数值、同一数值重复 bump、空表 bump、NULL 入参。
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

#define ADV_ARENA_BYTES (1u << 16)
#define ADV_EVER_MAX 32u

/* 断言 ever[0..n) 全部失效；返回仍有效的个数 */
static size_t count_still_valid(lv_handletab *ht, const lv_handle *ever, size_t n,
                                const char *phase, int check_remove)
{
    size_t i;
    size_t still = 0u;
    uint32_t ty = 0u;

    for (i = 0u; i < n; ++i) {
        if (lv_ht_get(ht, &ever[i], &ty) != E_STALE_HANDLE) {
            still++;
            (void)fprintf(stderr, "  [%s] ever[%zu] rid=%llu gen=%u 仍被 get 接受（应为 E_STALE_HANDLE）\n",
                          phase, i, (unsigned long long)ever[i].resource_id, ever[i].gen);
        }
        if (check_remove != 0 && lv_ht_remove(ht, &ever[i]) != E_STALE_HANDLE) {
            still++;
            (void)fprintf(stderr, "  [%s] ever[%zu] rid=%llu 仍可被 remove 接受\n",
                          phase, i, (unsigned long long)ever[i].resource_id);
        }
    }
    return still;
}

int main(void)
{
    /* ---------- 1. bump_epoch 使此前全部签发的句柄失效（含 bump 前已删除的） ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 8u);
        lv_handle ever[ADV_EVER_MAX];
        size_t n = 0u;
        size_t i;
        uint32_t ty = 0u;
        lv_handle nh;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        for (i = 0u; i < 8u; ++i) {
            ADV_CHECK(lv_ht_insert(ht, KIND_READ + (uint32_t)i, &ever[n]) == LV_OK,
                      "8 槽表第 %zu 次 insert 必须成功", i);
            n++;
        }
        /* cap=8 已满；制造两个「bump 前已删除」的句柄 */
        ADV_CHECK(lv_ht_remove(ht, &ever[2]) == LV_OK, "remove ever[2] 必须成功");
        ADV_CHECK(lv_ht_remove(ht, &ever[5]) == LV_OK, "remove ever[5] 必须成功");
        ADV_CHECK(lv_ht_insert(ht, KIND_NET, &ever[n]) == LV_OK, "复用槽位 insert 必须成功");
        n++;
        ADV_CHECK(lv_ht_insert(ht, KIND_PERM, &ever[n]) == LV_OK, "复用槽位 insert 必须成功");
        n++;

        ADV_CHECK(lv_ht_bump_epoch(ht, 2u) == LV_OK, "bump_epoch(2) 必须成功");
        ADV_CHECK(count_still_valid(ht, ever, n, "bump(2)", 1) == 0u,
                  "bump_epoch(2) 后仍有 %zu 个旧句柄有效（主张 4 被证伪）",
                  count_still_valid(ht, ever, n, "bump(2)", 0));

        ADV_CHECK(lv_ht_insert(ht, KIND_META, &nh) == LV_OK, "bump 后 insert 必须成功");
        ADV_CHECK(nh.pool_epoch == 2u, "bump 后新句柄 pool_epoch 应为 2，实际 %llu",
                  (unsigned long long)nh.pool_epoch);
        ADV_CHECK(lv_ht_get(ht, &nh, &ty) == LV_OK, "bump 后新签发的句柄必须有效");

        /* ---------- 2. 连续 bump：每一次都使上一代全部失效 ---------- */
        ever[n] = nh;
        n++;
        ADV_CHECK(lv_ht_bump_epoch(ht, 3u) == LV_OK, "bump_epoch(3) 必须成功");
        ADV_CHECK(count_still_valid(ht, ever, n, "bump(3)", 0) == 0u,
                  "bump_epoch(3) 后仍有 %zu 个旧句柄有效",
                  count_still_valid(ht, ever, n, "bump(3)", 0));

        /* ---------- 3. epoch 回退到旧数值：gen 级联必须补上第二道闸 ---------- */
        ADV_CHECK(lv_ht_bump_epoch(ht, 1u) == LV_OK, "bump_epoch(1)（回到旧 epoch 数值）必须成功");
        ADV_CHECK(count_still_valid(ht, ever, n, "bump(1)", 0) == 0u,
                  "epoch 数值回退后旧句柄复活（gen 级联失效）");
        {
            lv_handle back;

            ADV_CHECK(lv_ht_insert(ht, KIND_EXEC, &back) == LV_OK, "回到 epoch=1 后 insert 必须成功");
            ADV_CHECK(back.pool_epoch == 1u, "回到 epoch=1 后新句柄 epoch 应为 1");
            ADV_CHECK(lv_ht_get(ht, &back, &ty) == LV_OK, "新句柄必须有效");
        }
        lv_arena_destroy(a);
    }

    /* ---------- 4. 未插入过的句柄：伪造/越界/全零一律 E_STALE、不崩溃 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 8u);
        lv_handle good;
        lv_handle f;
        uint32_t ty = 0u;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_insert(ht, KIND_READ, &good) == LV_OK, "基准 insert 必须成功");

        f = good; f.gen = good.gen + 1u;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "gen+1 伪造必须 stale");
        f = good; f.gen = 0u;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "gen=0 伪造必须 stale");
        f = good; f.gen = UINT32_MAX;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "gen=UINT32_MAX 伪造必须 stale");
        f = good; f.pool_epoch = good.pool_epoch + 1u;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "epoch+1 伪造必须 stale");
        f = good; f.resource_id = 0u;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=0 哨兵必须 stale");
        f = good; f.resource_id = 5u; /* cap=8：slot 4 从未插入 */
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "从未插入过的 slot 必须 stale");
        f = good; f.resource_id = 9u; /* cap+1 越界 */
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=cap+1 越界必须 stale");
        f = good; f.resource_id = 0x100000001ull; /* 2^32+1：不得截断成 rid=1 */
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=2^32+1 不得截断命中真实槽位");
        f = good; f.resource_id = 0x100000000ull;
        ADV_CHECK(lv_ht_get(ht, &f, &ty) == E_STALE_HANDLE, "rid=2^32 必须 stale");
        {
            lv_handle z;

            (void)memset(&z, 0, sizeof z);
            ADV_CHECK(lv_ht_get(ht, &z, &ty) == E_STALE_HANDLE, "全零句柄必须 stale");
        }
        lv_arena_destroy(a);
    }

    /* ---------- 5. 空表 bump：新 epoch 生效，之后签发的句柄随下一次 bump 失效 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 2u);
        lv_handle h;
        uint32_t ty = 0u;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_bump_epoch(ht, 2u) == LV_OK, "空表 bump_epoch(2) 必须成功");
        ADV_CHECK(lv_ht_insert(ht, KIND_READ, &h) == LV_OK, "空表 bump 后 insert 必须成功");
        ADV_CHECK(h.pool_epoch == 2u, "空表 bump 后新句柄 epoch 应为 2，实际 %llu",
                  (unsigned long long)h.pool_epoch);
        ADV_CHECK(lv_ht_get(ht, &h, &ty) == LV_OK, "空表 bump 后新句柄必须有效");
        ADV_CHECK(lv_ht_bump_epoch(ht, 3u) == LV_OK, "再次 bump 必须成功");
        ADV_CHECK(lv_ht_get(ht, &h, &ty) == E_STALE_HANDLE, "再次 bump 后旧句柄必须 stale");
        lv_arena_destroy(a);
    }

    /* ---------- 6. 同一 epoch 数值重复 bump：成功则必须使旧句柄全部失效；拒绝则不改变状态 ---------- */
    {
        lv_arena *a = lv_arena_create(ADV_ARENA_BYTES);
        lv_handletab *ht = lv_ht_create(a, 4u);
        lv_handle keep;
        uint32_t ty = 0u;
        lv_err e_same;

        if (a == NULL || ht == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena/ht create\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_insert(ht, KIND_READ, &keep) == LV_OK, "insert 必须成功");
        e_same = lv_ht_bump_epoch(ht, keep.pool_epoch);
        if (e_same == LV_OK) {
            ADV_CHECK(lv_ht_get(ht, &keep, &ty) == E_STALE_HANDLE,
                      "同值 bump 宣称成功，但旧句柄仍有效（违反主张 4）");
            (void)printf("NOTE: bump_epoch(同值) 返回 LV_OK 且旧句柄失效（语义：成功即作废）\n");
        } else {
            ADV_CHECK(lv_ht_get(ht, &keep, &ty) == LV_OK,
                      "同值 bump 被拒绝（err=%d），但原有效句柄被失效（静默副作用）",
                      (int)e_same);
            (void)printf("NOTE: bump_epoch(同值) 返回 %d（显式拒绝，未改变状态）\n", (int)e_same);
        }
        /* bump_epoch(NULL) 不得崩溃 */
        ADV_CHECK(lv_ht_bump_epoch(NULL, 7u) != LV_OK, "bump_epoch(NULL,...) 必须返回错误码");
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 4 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 4（bump_epoch 后全部旧句柄失效）未找到反例\n");
    return EXIT_SUCCESS;
}
