/* A2 句柄表单元测试 —— 规格 §7.3 / §14.2 I2 / 代际级联
 *
 * 覆盖包 A2 的每条接口：create / insert / get / remove / bump_epoch。
 * 每条规格判据都有对应用例：
 *   - 三重校验（存在 / epoch / gen）逐项破坏 -> E_STALE_HANDLE；
 *   - remove 后代际递增，同一槽位复用时旧句柄失效（防 ABA）；
 *   - 旧句柄不得 remove 掉复用同一槽位的新资源（ABA 杀错对象反例）；
 *   - bump_epoch 使全部已有句柄失效（池重启语义），且容量可重新申请；
 *   - 代际级联：派生句柄（与父共享 resource_id/gen、收窄 type）随父失效而失效；
 *   - 容量上限 0xFFFFF：满则 E_ARENA_FULL；超限 create 显式拒绝（不静默截断）；
 *   - I2：空指针 / 伪造句柄 / 64 位超大 resource_id 只返回错误码，绝不崩溃。
 *
 * T1-b 并发（D-025 分片所有权模型）：
 *   - 8 线程 × 100 张表：每轮 800 个自动 epoch **两两不同**（排序后严格递增，
 *     精确断言而非"大概率"）；3 轮共 2400 个同样两两不同；
 *   - 并发下显式 epoch 仍推进计数器：create_epoch(E) 返回后的自动分配 epoch > E，
 *     且 200 个显式 + 200 个自动 epoch 两两不同；
 *   - 单写者断言：非 owner 线程的 insert/get/remove/bump_epoch 一律
 *     E_OWNER_MISMATCH(12)，epoch 查询返回 0，表状态不被破坏、不崩溃
 *     （两个方向：主线程建表/worker 访问、worker 建表/主线程访问）；
 *   - epoch 配额耗尽：计数器到 UINT64_MAX 后 lv_ht_create 一律 NULL（绝不回绕），
 *     8 线程各 100 次并发请求也全部 NULL；显式 UINT64_MAX 仍合法。
 *
 * 反脆弱纪律（沿用 test_sync.c）：每个等待都有迭代上限；实现坏掉时报 FAIL，
 * 不挂死。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "lv_mps.h"
#include "kernel/internal.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 内部测试入口的声明统一在 src/kernel/internal.h（非 ABI 面，不受接口冻结约束）；
 * 该内部符号被重命名时，本测试会在编译期响亮失败（而非静默失效）。 */
static int g_checks;
static int g_failures;

#define CHECK(cond)                                                           \
    do {                                                                      \
        g_checks += 1;                                                        \
        if (!(cond)) {                                                        \
            g_failures += 1;                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                     \
    } while (0)

#define CHECK_ERR(expr, want)                                                 \
    do {                                                                      \
        lv_err e_ = (expr);                                                   \
        g_checks += 1;                                                        \
        if (e_ != (want)) {                                                   \
            g_failures += 1;                                                  \
            fprintf(stderr, "FAIL %s:%d: %s -> %d, want %d\n", __FILE__,      \
                    __LINE__, #expr, (int)e_, (int)(want));                  \
        }                                                                     \
    } while (0)

#define CHECK_OK(expr) CHECK_ERR((expr), LV_OK)

/* 表容量上限（D03 §4.2：20 位索引） */
#define TEST_MAX_CAPACITY 0xFFFFFu

static lv_arena *make_arena(size_t bytes)
{
    lv_arena *a = lv_arena_create(bytes);
    CHECK(a != NULL);
    return a;
}

/* ---------- create 边界 ---------- */
static void test_create_bounds(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_arena *tiny;
    lv_handletab *ht;

    if (a == NULL) {
        return;
    }
    CHECK(lv_ht_create(NULL, 4u) == NULL);          /* 无 arena */
    CHECK(lv_ht_create(a, 0u) == NULL);            /* 容量 0 无意义，显式拒绝 */
    CHECK(lv_ht_create(a, 0x100000u) == NULL);     /* 超过 20 位上限：拒绝，不截断 */
    CHECK(lv_ht_create(a, 0xFFFFFFFFu) == NULL);   /* 超大：拒绝，不截断 */

    ht = lv_ht_create(a, 4u);
    CHECK(ht != NULL);

    /* arena 放不下槽位数组时必须返回 NULL，而不是给出半成品表 */
    tiny = make_arena(32u);
    if (tiny != NULL) {
        CHECK(lv_ht_create(tiny, TEST_MAX_CAPACITY) == NULL);
        lv_arena_destroy(tiny);
    }
    lv_arena_destroy(a);
}

/* ---------- insert / get 往返 ---------- */
static void test_insert_get_roundtrip(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle hs[4];
    uint32_t got = 0u;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 8u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }

    for (i = 0u; i < 4u; ++i) {
        uint32_t type = (uint32_t)KIND_READ + i;
        CHECK_OK(lv_ht_insert(ht, type, &hs[i]));
        CHECK(hs[i].resource_id == (uint64_t)i + 1u); /* 1-based，0 是哨兵 */
        CHECK(hs[i].resource_id != 0u);
        CHECK(hs[i].type == type);
        CHECK(hs[i].pool_epoch != 0u);
    }

    /* 类型以表内记录为准，且 type_out 允许为 NULL */
    CHECK_OK(lv_ht_get(ht, &hs[2], &got));
    CHECK(got == (uint32_t)KIND_EXEC);
    CHECK_OK(lv_ht_get(ht, &hs[2], NULL));

    /* type 标签是任意 u32，表原样保存 */
    {
        lv_handle tag;
        CHECK_OK(lv_ht_insert(ht, 0xDEADBEEFu, &tag));
        CHECK(tag.type == 0xDEADBEEFu);
        CHECK_OK(lv_ht_get(ht, &tag, &got));
        CHECK(got == 0xDEADBEEFu);
    }

    /* 填满容量 8 后再插入：必须 E_ARENA_FULL，不得静默截断 */
    {
        lv_handle fill[3];
        lv_handle overflow;
        CHECK_OK(lv_ht_insert(ht, KIND_NET, &fill[0]));
        CHECK_OK(lv_ht_insert(ht, KIND_PERM, &fill[1]));
        CHECK_OK(lv_ht_insert(ht, KIND_META, &fill[2]));
        CHECK_ERR(lv_ht_insert(ht, KIND_META, &overflow), E_ARENA_FULL);
    }
    lv_arena_destroy(a);
}

/* ---------- 三重校验逐项破坏 ---------- */
static void test_get_stale_three_checks(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle good;
    lv_handle bad;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 4u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_OK(lv_ht_insert(ht, KIND_READ, &good));

    bad = good;
    bad.gen += 1u; /* 代际不符 */
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &bad), E_STALE_HANDLE);

    bad = good;
    bad.pool_epoch ^= 1u; /* 池代际不符 */
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &bad), E_STALE_HANDLE);

    bad = good;
    bad.resource_id = 0u; /* 哨兵不是资源 */
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &bad), E_STALE_HANDLE);

    bad = good;
    bad.resource_id = 5u; /* 越界（容量 4） */
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &bad), E_STALE_HANDLE);

    bad = good;
    bad.resource_id = 0x100000001ull; /* 64 位超大值不得被截断成 1 而误中槽位 */
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &bad), E_STALE_HANDLE);

    bad = good;
    bad.gen = 0u;
    CHECK_ERR(lv_ht_get(ht, &bad, &type), E_STALE_HANDLE);

    /* 以上伪造全部失败后，原句柄仍然有效（校验失败不得破坏状态） */
    CHECK_OK(lv_ht_get(ht, &good, &type));
    CHECK(type == (uint32_t)KIND_READ);
    lv_arena_destroy(a);
}

/* ---------- remove 后代际递增 + 槽位复用（防 ABA） ---------- */
static void test_gen_increment_and_aba(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle h1;
    lv_handle h2;
    lv_handle h3;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 1u); /* 容量 1：强制复用同一槽位 */
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK_OK(lv_ht_insert(ht, KIND_READ, &h1));
    CHECK_OK(lv_ht_remove(ht, &h1));
    CHECK_ERR(lv_ht_get(ht, &h1, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &h1), E_STALE_HANDLE); /* 不能二次移除 */

    /* 槽位复用给新资源：resource_id 相同，gen 必须递增 */
    CHECK_OK(lv_ht_insert(ht, KIND_WRITE, &h2));
    CHECK(h2.resource_id == h1.resource_id);
    CHECK(h2.gen == h1.gen + 1u);
    CHECK_OK(lv_ht_get(ht, &h2, NULL));
    CHECK_ERR(lv_ht_get(ht, &h1, NULL), E_STALE_HANDLE);

    /* ABA 杀错对象反例：旧句柄不得移除复用槽位的新资源 */
    CHECK_ERR(lv_ht_remove(ht, &h1), E_STALE_HANDLE);
    CHECK_OK(lv_ht_get(ht, &h2, NULL));

    CHECK_OK(lv_ht_remove(ht, &h2));
    CHECK_OK(lv_ht_insert(ht, KIND_EXEC, &h3));
    CHECK(h3.gen == h2.gen + 1u);
    CHECK_OK(lv_ht_get(ht, &h3, NULL));
    CHECK_ERR(lv_ht_get(ht, &h2, NULL), E_STALE_HANDLE);

    lv_arena_destroy(a);
}

/* ---------- 容量满 / 回收 ---------- */
static void test_capacity_full_and_reclaim(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle h[3];
    lv_handle extra;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 2u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_OK(lv_ht_insert(ht, KIND_READ, &h[0]));
    CHECK_OK(lv_ht_insert(ht, KIND_WRITE, &h[1]));
    CHECK_ERR(lv_ht_insert(ht, KIND_EXEC, &extra), E_ARENA_FULL); /* 不静默截断 */

    /* 释放一个槽位后可继续插入，另一个句柄不受影响 */
    CHECK_OK(lv_ht_remove(ht, &h[0]));
    CHECK_OK(lv_ht_insert(ht, KIND_NET, &h[2]));
    CHECK(h[2].resource_id == h[0].resource_id);
    CHECK_OK(lv_ht_get(ht, &h[1], NULL));
    CHECK_ERR(lv_ht_get(ht, &h[0], NULL), E_STALE_HANDLE);

    lv_arena_destroy(a);
}

/* ---------- bump_epoch：全部已有句柄失效（池重启） ---------- */
static void test_bump_epoch(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle h[3];
    lv_handle fresh;
    uint32_t type = 0u;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 4u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }
    for (i = 0u; i < 3u; ++i) {
        CHECK_OK(lv_ht_insert(ht, (uint32_t)KIND_READ + i, &h[i]));
    }

    CHECK_OK(lv_ht_bump_epoch(ht, 7u));
    for (i = 0u; i < 3u; ++i) {
        CHECK_ERR(lv_ht_get(ht, &h[i], &type), E_STALE_HANDLE);
        CHECK_ERR(lv_ht_remove(ht, &h[i]), E_STALE_HANDLE);
    }

    /* 新申请使用新 epoch */
    CHECK_OK(lv_ht_insert(ht, KIND_META, &fresh));
    CHECK(fresh.pool_epoch == 7u);
    CHECK_OK(lv_ht_get(ht, &fresh, &type));
    CHECK(type == (uint32_t)KIND_META);

    /* 同值 bump 无法使旧句柄失效：显式拒绝，且不得破坏现有状态 */
    CHECK_ERR(lv_ht_bump_epoch(ht, 7u), E_INTERNAL);
    CHECK_OK(lv_ht_get(ht, &fresh, &type));

    /* 池重启清空在表资源：容量可重新申请 */
    CHECK_OK(lv_ht_bump_epoch(ht, 8u));
    CHECK_ERR(lv_ht_get(ht, &fresh, NULL), E_STALE_HANDLE);
    for (i = 0u; i < 4u; ++i) {
        lv_handle again;
        CHECK_OK(lv_ht_insert(ht, KIND_PERM, &again));
        CHECK(again.pool_epoch == 8u);
        CHECK_OK(lv_ht_get(ht, &again, NULL));
    }
    {
        lv_handle overflow;
        CHECK_ERR(lv_ht_insert(ht, KIND_PERM, &overflow), E_ARENA_FULL);
    }

    /* 空指针不崩溃 */
    CHECK_ERR(lv_ht_bump_epoch(NULL, 9u), E_INTERNAL);
    lv_arena_destroy(a);
}

/* ---------- 代际级联：父失效 -> 派生失效 ---------- */
static void test_cascade_derived(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle parent;
    lv_handle child;
    lv_handle parent2;
    lv_handle child2;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 8u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 派生句柄 = 父句柄共享 (resource_id, gen)、收窄 type（规格：无需新增数据结构） */
    CHECK_OK(lv_ht_insert(ht, KIND_WRITE, &parent));
    child = parent;
    child.type = KIND_READ;

    CHECK_OK(lv_ht_get(ht, &child, &type));
    CHECK(type == (uint32_t)KIND_WRITE); /* 类型以表内记录为准 */

    /* 父句柄代际递增（remove）后，派生句柄的代际检查自然失败 */
    CHECK_OK(lv_ht_remove(ht, &parent));
    CHECK_ERR(lv_ht_get(ht, &parent, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(ht, &child, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &child), E_STALE_HANDLE);

    /* 池级级联：bump_epoch 同时废止父与派生 */
    CHECK_OK(lv_ht_insert(ht, KIND_EXEC, &parent2));
    child2 = parent2;
    child2.type = KIND_NET;
    CHECK_OK(lv_ht_get(ht, &child2, NULL));
    CHECK_OK(lv_ht_bump_epoch(ht, 2u));
    CHECK_ERR(lv_ht_get(ht, &parent2, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(ht, &child2, NULL), E_STALE_HANDLE);

    lv_arena_destroy(a);
}

/* ---------- I2：空指针 / 伪造句柄不崩溃 ---------- */
static void test_null_and_corrupt_robustness(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle h;
    lv_handle zero;
    lv_handle forged;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 4u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }

    memset(&zero, 0, sizeof(zero));
    memset(&forged, 0xA5, sizeof(forged));
    forged.resource_id = UINT64_MAX;
    forged.gen = UINT32_MAX;
    forged.pool_epoch = UINT64_MAX;

    CHECK_ERR(lv_ht_get(NULL, NULL, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(NULL, &zero, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(ht, NULL, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(ht, &zero, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(ht, &forged, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(NULL, &zero), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &zero), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(ht, &forged), E_STALE_HANDLE);

    CHECK_ERR(lv_ht_insert(NULL, KIND_READ, &h), E_INTERNAL);
    CHECK_ERR(lv_ht_insert(ht, KIND_READ, NULL), E_INTERNAL);
    CHECK_ERR(lv_ht_bump_epoch(NULL, 2u), E_INTERNAL);

    /* 上述失败路径不得污染表：空表仍可正常插入 */
    CHECK_OK(lv_ht_insert(ht, KIND_READ, &h));
    CHECK_OK(lv_ht_get(ht, &h, &type));
    CHECK(type == (uint32_t)KIND_READ);
    lv_arena_destroy(a);
}

/* ---------- 多次代际循环，代际严格递增 ---------- */
static void test_many_cycles(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    uint32_t prev_gen = 0u;
    int i;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 1u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }
    for (i = 0; i < 1000; ++i) {
        lv_handle h;
        CHECK_OK(lv_ht_insert(ht, KIND_READ, &h));
        CHECK(h.gen == prev_gen + 1u); /* 每次复用都递增一代 */
        CHECK(h.resource_id == 1u);
        CHECK_OK(lv_ht_get(ht, &h, NULL));
        CHECK_OK(lv_ht_remove(ht, &h));
        CHECK_ERR(lv_ht_get(ht, &h, NULL), E_STALE_HANDLE);
        prev_gen = h.gen;
    }
    lv_arena_destroy(a);
}

/* ---------- 第二轮：显式 pool_epoch 与跨池隔离 ---------- */

static void test_epoch_create_and_query(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handletab *legacy;
    lv_handle h;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    CHECK(lv_ht_epoch(NULL) == 0u); /* 空表按 0 返回（0 不分配给真实池） */

    ht = lv_ht_create_epoch(a, 4u, 0xDEADBEEFCAFEull);
    CHECK(ht != NULL);
    if (ht != NULL) {
        CHECK(lv_ht_epoch(ht) == 0xDEADBEEFCAFEull);
        CHECK_OK(lv_ht_insert(ht, KIND_META, &h));
        CHECK(h.pool_epoch == 0xDEADBEEFCAFEull); /* insert 用本表 epoch 盖戳 */
        CHECK_OK(lv_ht_get(ht, &h, &type));
        CHECK(type == (uint32_t)KIND_META);
        CHECK_OK(lv_ht_bump_epoch(ht, 0xDEADBEEFCAFEull + 1u));
        CHECK(lv_ht_epoch(ht) == 0xDEADBEEFCAFEull + 1u);
        CHECK_ERR(lv_ht_get(ht, &h, &type), E_STALE_HANDLE);
    }

    /* 兼容接口：lv_ht_create 自动分配进程内唯一 epoch（第三轮裁定 ②） */
    legacy = lv_ht_create(a, 2u);
    CHECK(legacy != NULL);
    if (legacy != NULL) {
        uint64_t legacy_epoch = lv_ht_epoch(legacy);

        CHECK(legacy_epoch != 0u);
        CHECK_OK(lv_ht_insert(legacy, KIND_READ, &h));
        CHECK(h.pool_epoch == legacy_epoch); /* 句柄 epoch = 本表 epoch */
    }

    /* create_epoch 的入参校验与 create 一致 */
    CHECK(lv_ht_create_epoch(NULL, 4u, 9u) == NULL);
    CHECK(lv_ht_create_epoch(a, 0u, 9u) == NULL);
    CHECK(lv_ht_create_epoch(a, TEST_MAX_CAPACITY + 1u, 9u) == NULL);
    lv_arena_destroy(a);
}

/* ---------- 第三轮：legacy 接口自动唯一 epoch（裁定 ②，本轮核心） ---------- */

static void test_legacy_epoch_autounique(void)
{
    enum { N = 64 };
    lv_arena *a = make_arena(256u * 1024u);
    lv_handletab *tabs[N];
    uint64_t prev = 0u;
    int i;

    if (a == NULL) {
        return;
    }
    /* 连续建 N 张 legacy 表：epoch 非零、单调递增（因而互不相同） */
    for (i = 0; i < N; ++i) {
        uint64_t e;

        tabs[i] = lv_ht_create(a, 2u);
        CHECK(tabs[i] != NULL);
        if (tabs[i] == NULL) {
            lv_arena_destroy(a);
            return;
        }
        e = lv_ht_epoch(tabs[i]);
        CHECK(e != 0u);
        CHECK(e > prev); /* 单调递增 => 进程内唯一 */
        prev = e;
    }

    /* 核心修复：任意两张 legacy 表互不接受对方句柄（同 rid/gen 布局） */
    {
        lv_handle h0;
        lv_handle h1;
        uint32_t type = 0u;

        CHECK_OK(lv_ht_insert(tabs[0], KIND_READ, &h0));
        CHECK_OK(lv_ht_insert(tabs[1], KIND_WRITE, &h1));
        CHECK(h0.resource_id == h1.resource_id);
        CHECK(h0.gen == h1.gen);
        CHECK(h0.pool_epoch != h1.pool_epoch); /* 自动 epoch 必须互异 */
        CHECK_ERR(lv_ht_get(tabs[1], &h0, &type), E_STALE_HANDLE);
        CHECK_ERR(lv_ht_get(tabs[0], &h1, &type), E_STALE_HANDLE);
        CHECK_ERR(lv_ht_remove(tabs[1], &h0), E_STALE_HANDLE);
        CHECK_OK(lv_ht_get(tabs[0], &h0, &type));
        CHECK_OK(lv_ht_get(tabs[1], &h1, &type));

        /* 一张表 bump 不得影响另一张 */
        CHECK_OK(lv_ht_bump_epoch(tabs[0], lv_ht_epoch(tabs[0]) + 1u));
        CHECK_ERR(lv_ht_get(tabs[0], &h0, NULL), E_STALE_HANDLE);
        CHECK_OK(lv_ht_get(tabs[1], &h1, &type));
    }

    /* create_epoch 显式指定仍生效（与自动计数器互不干扰） */
    {
        lv_handletab *explicit_tab = lv_ht_create_epoch(a, 2u, 7777777u);

        CHECK(explicit_tab != NULL);
        if (explicit_tab != NULL) {
            CHECK(lv_ht_epoch(explicit_tab) == 7777777u);
        }
    }
    lv_arena_destroy(a);
}

/* ---------- 第四轮：显式 epoch 也推进计数器（字面全局唯一，裁定 ④） ---------- */

static void test_epoch_counter_advance_on_explicit(void)
{
    lv_arena *a = make_arena(256u * 1024u);
    lv_handletab *probe;
    lv_handletab *explicit_tab;
    lv_handletab *auto_tab;
    lv_handletab *max_tab;
    lv_handletab *v1;
    lv_handletab *v2;
    uint64_t e0;
    uint64_t e;

    if (a == NULL) {
        return;
    }
    /* 1. 字面要求：create_epoch(104) 后自动分配不得得到 104。
     * 不假设计数器当前值：持续自动分配直到越过 104，任一 epoch==104 即失败。
     * （修复前计数器未推进，自动分配会依次经过 104 -> 撞值别名化。） */
    {
        lv_handletab *e104 = lv_ht_create_epoch(a, 2u, 104u);
        int hit104 = 0;
        int i;

        CHECK(e104 != NULL);
        if (e104 != NULL) {
            CHECK(lv_ht_epoch(e104) == 104u);
            for (i = 0; i < 200; ++i) {
                lv_handletab *t = lv_ht_create(a, 2u);

                CHECK(t != NULL);
                if (t == NULL) {
                    break;
                }
                if (lv_ht_epoch(t) == 104u) {
                    hit104 = 1;
                    break;
                }
                if (lv_ht_epoch(t) > 104u) {
                    break; /* 自动分配已越过显式 epoch：不会再撞值 */
                }
            }
            CHECK(hit104 == 0);
        }
    }

    probe = lv_ht_create(a, 2u);
    CHECK(probe != NULL);
    if (probe == NULL) {
        lv_arena_destroy(a);
        return;
    }
    e0 = lv_ht_epoch(probe);

    /* 2. 显式 epoch 成功后计数器必须推进：自动分配不得撞上它 */
    e = e0 + 10u;
    explicit_tab = lv_ht_create_epoch(a, 2u, e);
    CHECK(explicit_tab != NULL);
    if (explicit_tab != NULL) {
        CHECK(lv_ht_epoch(explicit_tab) == e);
        auto_tab = lv_ht_create(a, 2u);
        CHECK(auto_tab != NULL);
        if (auto_tab != NULL) {
            CHECK(lv_ht_epoch(auto_tab) != e);     /* 不得撞值 */
            CHECK(lv_ht_epoch(auto_tab) == e + 1u); /* 精确：计数器跳到 E+1 */
        }
    }

    /* 3. create_epoch(UINT64_MAX)：不推进（防 E+1 溢出），后续自动分配必须正常 */
    max_tab = lv_ht_create_epoch(a, 2u, UINT64_MAX);
    CHECK(max_tab != NULL);
    if (max_tab != NULL) {
        CHECK(lv_ht_epoch(max_tab) == UINT64_MAX);
        auto_tab = lv_ht_create(a, 2u);
        CHECK(auto_tab != NULL); /* 不得因 UINT64_MAX 溢出而卡死 */
        if (auto_tab != NULL) {
            CHECK(lv_ht_epoch(auto_tab) != UINT64_MAX);
        }
    }

    /* 4. 失败不推进：非法 create_epoch 不消耗自动配额 */
    {
        lv_handletab *before = lv_ht_create(a, 2u);

        CHECK(before != NULL);
        if (before != NULL) {
            uint64_t pe = lv_ht_epoch(before);

            CHECK(lv_ht_create_epoch(a, 0u, pe + 100u) == NULL);
            CHECK(lv_ht_create_epoch(NULL, 2u, pe + 100u) == NULL);
            auto_tab = lv_ht_create(a, 2u);
            CHECK(auto_tab != NULL);
            if (auto_tab != NULL) {
                CHECK(lv_ht_epoch(auto_tab) == pe + 1u); /* 未被失败请求推进 */
            }
        }
    }

    /* 5. 两次显式同一 epoch 允许（同 epoch 两视图语义），且不推进计数器 */
    v1 = lv_ht_create_epoch(a, 2u, 7u);
    v2 = lv_ht_create_epoch(a, 2u, 7u);
    CHECK(v1 != NULL && v2 != NULL);
    if (v1 != NULL && v2 != NULL) {
        lv_handle h1;
        lv_handle h2;
        uint32_t type = 0u;

        CHECK(lv_ht_epoch(v1) == 7u);
        CHECK(lv_ht_epoch(v2) == 7u);
        CHECK_OK(lv_ht_insert(v1, KIND_READ, &h1));
        CHECK_OK(lv_ht_insert(v2, KIND_READ, &h2));
        CHECK_OK(lv_ht_get(v2, &h1, &type)); /* 同 epoch 两视图：互相接受 */
        CHECK_OK(lv_ht_get(v1, &h2, &type));
        auto_tab = lv_ht_create(a, 2u);
        CHECK(auto_tab != NULL);
        if (auto_tab != NULL) {
            CHECK(lv_ht_epoch(auto_tab) > 7u); /* 显式回退值不阻挡自动分配 */
        }
    }

    /* 6. bump 到未来 epoch 同样推进计数器（A5 NOTE 同源补齐，裁定 ④ 原则） */
    {
        lv_handletab *t = lv_ht_create(a, 2u);

        CHECK(t != NULL);
        if (t != NULL) {
            uint64_t cur = lv_ht_epoch(t);
            uint64_t future = cur + 10u;

            CHECK_OK(lv_ht_bump_epoch(t, future));
            auto_tab = lv_ht_create(a, 2u);
            CHECK(auto_tab != NULL);
            if (auto_tab != NULL) {
                CHECK(lv_ht_epoch(auto_tab) != future); /* 不得撞上 bump 的未来 epoch */
                CHECK(lv_ht_epoch(auto_tab) == future + 1u);
            }
        }
    }
    lv_arena_destroy(a);
}

/* ---------- 第四轮：epoch 分配纯函数的溢出边界（可执行覆盖） ---------- */

static void test_next_epoch_from_boundaries(void)
{
    uint64_t out = 0u;

    /* 正常值：原样发放 */
    CHECK(lv_ht_next_epoch_from(1u, &out) == TRI_LEGAL);
    CHECK(out == 1u);
    out = 0u;
    CHECK(lv_ht_next_epoch_from(42u, &out) == TRI_LEGAL);
    CHECK(out == 42u);

    /* 上界前一个值：仍可发放 */
    out = 0u;
    CHECK(lv_ht_next_epoch_from(UINT64_MAX - 1u, &out) == TRI_LEGAL);
    CHECK(out == UINT64_MAX - 1u);

    /* 上界：显式拒绝（TRI_PROBLEM），且不写 *out（无副作用） */
    out = 0x123456789ABCDEFull;
    CHECK(lv_ht_next_epoch_from(UINT64_MAX, &out) == TRI_PROBLEM);
    CHECK(out == 0x123456789ABCDEFull);

    /* NULL out 不崩溃：语义仍是「可发放」 */
    CHECK(lv_ht_next_epoch_from(7u, NULL) == TRI_LEGAL);

    /* 耗尽判定只发生在 UINT64_MAX：MAX 与 MAX-1 结果必须不同 */
    CHECK(lv_ht_next_epoch_from(UINT64_MAX, &out) == TRI_PROBLEM);
    CHECK(lv_ht_next_epoch_from(UINT64_MAX - 1u, &out) == TRI_LEGAL);
}

/* 跨池隔离（第二轮缺陷的最小复现）：两张表 rid/gen 完全相同、仅 epoch 不同，
 * 互相的句柄必须 E_STALE，且不得误删对方资源。 */
static void test_cross_table_isolation(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *t1;
    lv_handletab *t2;
    lv_handle h1;
    lv_handle h2;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    t1 = lv_ht_create_epoch(a, 4u, 11u);
    t2 = lv_ht_create_epoch(a, 4u, 22u);
    CHECK(t1 != NULL && t2 != NULL);
    if (t1 == NULL || t2 == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK_OK(lv_ht_insert(t1, KIND_READ, &h1));
    CHECK_OK(lv_ht_insert(t2, KIND_WRITE, &h2));
    CHECK(h1.resource_id == 1u && h2.resource_id == 1u);
    CHECK(h1.gen == h2.gen); /* 同 rid/gen，仅 epoch 不同 = 跨池碰撞最小例 */
    CHECK(h1.pool_epoch == 11u && h2.pool_epoch == 22u);

    CHECK_ERR(lv_ht_get(t2, &h1, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(t2, &h1), E_STALE_HANDLE);
    CHECK_OK(lv_ht_get(t2, &h2, &type));
    CHECK_OK(lv_ht_get(t1, &h1, &type));
    CHECK_ERR(lv_ht_get(t1, &h2, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(t1, &h2), E_STALE_HANDLE);
    CHECK_OK(lv_ht_get(t1, &h1, &type));

    /* t1 池重启：只让 t1 旧句柄失效，t2 与两表 epoch 均不受影响 */
    CHECK_OK(lv_ht_bump_epoch(t1, 12u));
    CHECK_ERR(lv_ht_get(t1, &h1, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_get(t2, &h1, NULL), E_STALE_HANDLE);
    CHECK_OK(lv_ht_get(t2, &h2, NULL));
    CHECK(lv_ht_epoch(t1) == 12u && lv_ht_epoch(t2) == 22u);
    lv_arena_destroy(a);
}

/* 设计问题（见 report-A2 第二轮）：同 epoch 的两张表该不该互相接受？
 * 裁决答案：接受 —— 句柄结构没有“表身份”，同 epoch 在字段层不可区分，
 * 只能定义为“同一个池的两个视图”：同步视图接受，漂移视图按 存在/gen 校验拒绝。 */
static void test_same_epoch_views(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *va;
    lv_handletab *vb;
    lv_handletab *vc;
    lv_handle ha;
    lv_handle hb;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    va = lv_ht_create_epoch(a, 4u, 5u);
    vb = lv_ht_create_epoch(a, 4u, 5u);
    vc = lv_ht_create_epoch(a, 4u, 5u); /* 未同步的空视图 */
    CHECK(va != NULL && vb != NULL && vc != NULL);
    if (va == NULL || vb == NULL || vc == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK_OK(lv_ht_insert(va, KIND_READ, &ha));
    CHECK_OK(lv_ht_insert(vb, KIND_READ, &hb));
    /* 同一池的两个视图：句柄字段完全一致，互相接受（协调者倾向的语义） */
    CHECK(ha.resource_id == hb.resource_id);
    CHECK(ha.gen == hb.gen);
    CHECK(ha.pool_epoch == hb.pool_epoch);
    CHECK_OK(lv_ht_get(vb, &ha, &type));
    CHECK_OK(lv_ht_get(va, &hb, &type));

    /* 未同步的空视图：存在校验失败 -> stale（不会凭空接受） */
    CHECK_ERR(lv_ht_get(vc, &ha, &type), E_STALE_HANDLE);
    CHECK_ERR(lv_ht_remove(vc, &ha), E_STALE_HANDLE);

    /* 视图漂移：vb 移除自己的资源后 gen 递增，va 的旧句柄在 vb 上按 gen 拒绝 */
    CHECK_OK(lv_ht_remove(vb, &hb));
    CHECK_ERR(lv_ht_get(vb, &ha, &type), E_STALE_HANDLE);
    CHECK_OK(lv_ht_get(va, &ha, &type)); /* va 视图仍持有该资源 */

    /* 一个视图 bump：只影响该视图，同 epoch 的另一视图不受影响 */
    CHECK_OK(lv_ht_bump_epoch(vb, 6u));
    CHECK(lv_ht_epoch(vb) == 6u && lv_ht_epoch(va) == 5u);
    CHECK_OK(lv_ht_get(va, &ha, &type));
    lv_arena_destroy(a);
}

/* ---------- 容量上限边界：0xFFFFF 可用，0x100000 显式拒绝 ---------- */
static void test_max_capacity_boundary(void)
{
    lv_arena *a = make_arena((size_t)40u * 1024u * 1024u);
    lv_handletab *ht;
    lv_handle h;
    uint32_t type = 0u;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, TEST_MAX_CAPACITY);
    CHECK(ht != NULL);
    if (ht != NULL) {
        CHECK_OK(lv_ht_insert(ht, KIND_META, &h));
        CHECK(h.resource_id == 1u);
        CHECK_OK(lv_ht_get(ht, &h, &type));
        CHECK(type == (uint32_t)KIND_META);
    }
    CHECK(lv_ht_create(a, TEST_MAX_CAPACITY + 1u) == NULL); /* 第 2^20 个索引会溢出 20 位 */
    lv_arena_destroy(a);
}


/* ============================================================================
 * T1-b：并发 epoch 分配与单写者断言
 *
 * 判据来源：audit/concurrency-model.md（D-025 分片所有权）+ 派单 T1-b 六条要求。
 * 测试纪律：所有并发等待都有迭代上限；断言只写精确值（两两不同 / 严格大于）。
 * ============================================================================ */

#define CONC_THREADS            8u
#define CONC_TABLES_PER_THREAD  100u
#define CONC_ROUNDS             5u
#define CONC_TABLES_TOTAL       (CONC_THREADS * CONC_TABLES_PER_THREAD * CONC_ROUNDS)
#define SPIN_BUDGET             200000000u

/* 同时起跑的门：主线程 spawn 完所有 worker 后置 1。
 * 有上限自旋：门不开时 worker 到上限继续跑（随后断言失败），不挂死。 */
static void gate_wait(const lv_atomic_u32 *go)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(go) != 0u) {
            return;
        }
    }
}

/* 有上限自旋等待一个条件，返回是否在预算内满足 */
static bool spin_until(const lv_atomic_u32 *flag, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(flag) == want) {
            return true;
        }
    }
    return false;
}

static int cmp_u64(const void *pa, const void *pb)
{
    uint64_t a = *(const uint64_t *)pa;
    uint64_t b = *(const uint64_t *)pb;

    if (a < b) {
        return -1;
    }
    if (a > b) {
        return 1;
    }
    return 0;
}

/* 断言一组 epoch 两两不同：排序后必须严格递增（与"两两不同"精确等价）。
 * 同时断言没有 0 —— 0 是"未初始化/伪造"哨兵，自动分配不得发放。 */
static void check_epochs_pairwise_distinct(const uint64_t *epochs, uint32_t n,
                                           const char *what)
{
    uint64_t *sorted = (uint64_t *)malloc((size_t)n * sizeof(*sorted));
    uint32_t i;

    CHECK(sorted != NULL);
    if (sorted == NULL) {
        return;
    }
    memcpy(sorted, epochs, (size_t)n * sizeof(*sorted));
    qsort(sorted, n, sizeof(*sorted), cmp_u64);
    for (i = 0u; i < n; ++i) {
        CHECK(sorted[i] != 0u);
        if (i > 0u && sorted[i] <= sorted[i - 1u]) {
            g_failures += 1;
            fprintf(stderr,
                    "FAIL %s: epoch 重复或乱序 at [%u]: %llu <= %llu\n",
                    what, (unsigned)i, (unsigned long long)sorted[i],
                    (unsigned long long)sorted[i - 1u]);
        }
        g_checks += 1;
    }
    free(sorted);
}

/* ---------- 判据 1/2：8 线程各建 100 张表，800 个 epoch 两两不同 ---------- */

typedef struct {
    lv_atomic_u32 *go;
    lv_atomic_u32 *failures;
    uint64_t epochs[CONC_TABLES_PER_THREAD];
    uint32_t produced;
} conc_epoch_arg;

static void *conc_epoch_worker(void *p)
{
    conc_epoch_arg *arg = (conc_epoch_arg *)p;
    lv_arena *a;
    uint32_t i;

    /* per-thread arena：arena 分配器不是线程安全的（见报告"会破坏的三种情况"②），
     * 本测试只让"epoch 计数器"这一个全局状态被并发访问。 */
    a = lv_arena_create(256u * 1024u);
    if (a == NULL) {
        (void)lv_a32_add(arg->failures, 1u);
        return NULL;
    }
    gate_wait(arg->go);
    /* 紧循环建表：不夹带别的操作，让 8 个线程尽可能同时压在 epoch 发号上。
     * 这是把"读 -> CAS 窗口重叠"拉到最大的做法（判别力优先于"看起来更像真实用法"）。 */
    for (i = 0u; i < CONC_TABLES_PER_THREAD; ++i) {
        lv_handletab *ht = lv_ht_create(a, 2u);

        if (ht == NULL) {
            (void)lv_a32_add(arg->failures, 1u);
            break;
        }
        arg->epochs[i] = lv_ht_epoch(ht);
        if (arg->epochs[i] == 0u) {
            (void)lv_a32_add(arg->failures, 1u);
        }
        arg->produced += 1u;
    }
    /* 建表完成后在同一 owner 线程内做一次插入/查询/删除：表在"无锁 + 单 owner"下可用 */
    {
        lv_handletab *last = (arg->produced > 0u)
                                 ? lv_ht_create_epoch(a, 2u, arg->epochs[arg->produced - 1u])
                                 : NULL;
        lv_handle h;
        uint32_t type = 0u;

        if (last == NULL || lv_ht_insert(last, KIND_READ, &h) != LV_OK ||
            lv_ht_get(last, &h, &type) != LV_OK || type != (uint32_t)KIND_READ ||
            lv_ht_remove(last, &h) != LV_OK) {
            (void)lv_a32_add(arg->failures, 1u);
        }
    }
    lv_arena_destroy(a);
    return NULL;
}

static void test_concurrent_epoch_unique(void)
{
    pthread_t t[CONC_THREADS];
    conc_epoch_arg args[CONC_THREADS];
    uint64_t all[CONC_TABLES_TOTAL];
    lv_atomic_u32 go;
    lv_atomic_u32 failures;
    uint32_t r;
    uint32_t i;
    uint32_t j;
    uint32_t n = 0u;

    lv_a32_init(&go, 0u);
    lv_a32_init(&failures, 0u);
    for (r = 0u; r < CONC_ROUNDS; ++r) {
        uint32_t made = 0u;

        memset(args, 0, sizeof(args));
        for (i = 0u; i < CONC_THREADS; ++i) {
            args[i].go = &go;
            args[i].failures = &failures;
        }
        lv_a32_store(&go, 0u);
        for (i = 0u; i < CONC_THREADS; ++i) {
            if (pthread_create(&t[i], NULL, conc_epoch_worker, &args[i]) != 0) {
                break;
            }
            made += 1u;
        }
        CHECK(made == CONC_THREADS);
        lv_a32_store(&go, 1u); /* 同时起跑：把并发窗口拉到最大 */
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(t[i], NULL);
        }
        for (i = 0u; i < CONC_THREADS; ++i) {
            CHECK(args[i].produced == CONC_TABLES_PER_THREAD);
            for (j = 0u; j < args[i].produced && n < CONC_TABLES_TOTAL; ++j) {
                all[n] = args[i].epochs[j];
                n += 1u;
            }
        }
    }
    CHECK(lv_a32_load(&failures) == 0u);
    CHECK(n == CONC_TABLES_TOTAL);
    if (n == CONC_TABLES_TOTAL) {
        /* 核心判据：100*8 个 epoch 两两不同（精确断言，不是"大概率"） */
        check_epochs_pairwise_distinct(all, n, "concurrent epoch uniqueness");
    }
}

/* ---------- 判据 4：并发下显式 epoch 仍推进计数器 ---------- */

#define EXPL_BASE   0x0100000000000000ull /* 2^56：远高于其它测试段推到的值 */
#define EXPL_ROUNDS 25u
#define EXPL_STRIDE_TID 1000000ull
#define EXPL_STRIDE_RND 10000ull

typedef struct {
    uint32_t tid;
    lv_atomic_u32 *go;
    lv_atomic_u32 *failures;
    uint64_t explicit_epochs[EXPL_ROUNDS];
    uint64_t auto_epochs[EXPL_ROUNDS];
    uint32_t produced;
} conc_expl_arg;

static void *conc_expl_worker(void *p)
{
    conc_expl_arg *arg = (conc_expl_arg *)p;
    lv_arena *a = lv_arena_create(256u * 1024u);
    uint32_t r;

    if (a == NULL) {
        (void)lv_a32_add(arg->failures, 1u);
        return NULL;
    }
    gate_wait(arg->go);
    for (r = 0u; r < EXPL_ROUNDS; ++r) {
        uint64_t e = EXPL_BASE + (uint64_t)arg->tid * EXPL_STRIDE_TID +
                     (uint64_t)r * EXPL_STRIDE_RND;
        lv_handletab *ht = lv_ht_create_epoch(a, 2u, e);
        lv_handletab *auto_ht;

        if (ht == NULL || lv_ht_epoch(ht) != e) {
            (void)lv_a32_add(arg->failures, 1u);
            break;
        }
        arg->explicit_epochs[r] = e;
        /* 显式 epoch 成功后计数器必须已推进：
         * 本线程紧接着的自动分配 epoch 必须严格大于 e（原语义"避免混用撞值"）。 */
        auto_ht = lv_ht_create(a, 2u);
        if (auto_ht == NULL) {
            (void)lv_a32_add(arg->failures, 1u);
            break;
        }
        arg->auto_epochs[r] = lv_ht_epoch(auto_ht);
        if (arg->auto_epochs[r] == 0u || arg->auto_epochs[r] <= e) {
            (void)lv_a32_add(arg->failures, 1u);
        }
        arg->produced += 1u;
    }
    lv_arena_destroy(a);
    return NULL;
}

static void test_concurrent_explicit_advances_counter(void)
{
    pthread_t t[CONC_THREADS];
    conc_expl_arg args[CONC_THREADS];
    uint64_t all[CONC_THREADS * EXPL_ROUNDS * 2u];
    lv_atomic_u32 go;
    lv_atomic_u32 failures;
    uint32_t made = 0u;
    uint32_t i;
    uint32_t r;
    uint32_t n = 0u;

    lv_a32_init(&go, 0u);
    lv_a32_init(&failures, 0u);
    memset(args, 0, sizeof(args));
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].tid = i;
        args[i].go = &go;
        args[i].failures = &failures;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, conc_expl_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK(made == CONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&failures) == 0u);
    for (i = 0u; i < CONC_THREADS; ++i) {
        CHECK(args[i].produced == EXPL_ROUNDS);
        for (r = 0u; r < args[i].produced; ++r) {
            g_checks += 1;
            if (!(args[i].auto_epochs[r] > args[i].explicit_epochs[r])) {
                g_failures += 1;
                fprintf(stderr,
                        "FAIL explicit→auto: auto=%llu explicit=%llu\n",
                        (unsigned long long)args[i].auto_epochs[r],
                        (unsigned long long)args[i].explicit_epochs[r]);
            }
            if (n + 2u <= (uint32_t)(sizeof(all) / sizeof(all[0]))) {
                all[n] = args[i].explicit_epochs[r];
                all[n + 1u] = args[i].auto_epochs[r];
                n += 2u;
            }
        }
    }
    if (n > 0u) {
        check_epochs_pairwise_distinct(all, n, "explicit+auto epoch set");
    }
}


/* ---------- 判据 5/6：单写者断言（跨线程访问拒绝、不崩溃） ---------- */

static lv_owner_guard g_owner_guard;

typedef struct {
    lv_handletab *ht;
    lv_handle h;
    lv_owner_guard *guard;
    lv_err insert_r;
    lv_err get_r;
    lv_err remove_r;
    lv_err bump_r;
    uint64_t epoch;
    bool guard_ok;
} cross_arg;

static void *cross_worker(void *p)
{
    cross_arg *c = (cross_arg *)p;
    lv_handle out;
    uint32_t type = 0u;

    memset(&out, 0, sizeof(out));
    /* 五个入口全部必须被单写者断言拒绝；任何一个"继续执行"都是违规 */
    c->insert_r = lv_ht_insert(c->ht, KIND_WRITE, &out);
    c->get_r = lv_ht_get(c->ht, &c->h, &type);
    c->remove_r = lv_ht_remove(c->ht, &c->h);
    c->bump_r = lv_ht_bump_epoch(c->ht, 0x5A5A5A5A5A5A5A5Aull);
    c->epoch = lv_ht_epoch(c->ht);
    c->guard_ok = lv_owner_check(c->guard); /* 裸 guard 也必须返回 false */
    return NULL;
}

/* 反向方向：worker 建表、主线程访问（验证 owner 绑定的是"创建线程"而不是"主线程"） */
static lv_handletab *g_pub_ht;
static lv_atomic_u32 g_pub_ready;
static lv_atomic_u32 g_pub_done;

static void *publisher_worker(void *p)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_handletab *ht;

    (void)p;
    if (a == NULL) {
        return NULL;
    }
    ht = lv_ht_create(a, 2u);
    g_pub_ht = ht; /* 先写表指针，再 store ready（seq_cst 发布） */
    lv_a32_store(&g_pub_ready, 1u);
    (void)spin_until(&g_pub_done, 1u); /* 有上限；主线程测完置 1 */
    lv_arena_destroy(a);
    return NULL;
}

static void test_owner_guard_cross_thread(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_handletab *ht;
    lv_handle h;
    lv_handle h2;
    uint64_t epoch;
    cross_arg c;
    pthread_t t;

    if (a == NULL) {
        return;
    }
    ht = lv_ht_create(a, 4u);
    CHECK(ht != NULL);
    if (ht == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_OK(lv_ht_insert(ht, KIND_READ, &h));
    epoch = lv_ht_epoch(ht);
    CHECK(epoch != 0u);

    /* ---- 方向 A：主线程建表 -> worker 访问 ---- */
    lv_owner_bind(&g_owner_guard);
    memset(&c, 0, sizeof(c));
    c.ht = ht;
    c.h = h;
    c.guard = &g_owner_guard;
    if (pthread_create(&t, NULL, cross_worker, &c) == 0) {
        (void)pthread_join(t, NULL);
    } else {
        CHECK(false); /* 环境起不了线程：报失败而不是静默跳过 */
    }
    CHECK(c.insert_r == E_OWNER_MISMATCH);
    CHECK(c.get_r == E_OWNER_MISMATCH);
    CHECK(c.remove_r == E_OWNER_MISMATCH);
    CHECK(c.bump_r == E_OWNER_MISMATCH);
    CHECK(c.epoch == 0u);
    CHECK(c.guard_ok == false);
    /* 主线程自己的访问仍然有效；表状态没有被跨线程操作破坏（不崩溃、不半更新） */
    CHECK(lv_owner_check(&g_owner_guard));
    CHECK_OK(lv_ht_get(ht, &h, NULL));
    CHECK(lv_ht_epoch(ht) == epoch);
    CHECK_OK(lv_ht_insert(ht, KIND_META, &h2));
    CHECK_OK(lv_ht_remove(ht, &h2));
    CHECK_OK(lv_ht_get(ht, &h, NULL));
    lv_arena_destroy(a);

    /* ---- 方向 B：worker 建表 -> 主线程访问 ---- */
    g_pub_ht = NULL;
    lv_a32_init(&g_pub_ready, 0u);
    lv_a32_init(&g_pub_done, 0u);
    if (pthread_create(&t, NULL, publisher_worker, NULL) == 0) {
        CHECK(spin_until(&g_pub_ready, 1u));
        if (g_pub_ht != NULL) {
            lv_handle out;
            lv_handle fake;
            uint32_t type = 0u;

            memset(&out, 0, sizeof(out));
            memset(&fake, 0, sizeof(fake));
            CHECK(lv_ht_insert(g_pub_ht, KIND_READ, &out) == E_OWNER_MISMATCH);
            CHECK(lv_ht_get(g_pub_ht, &fake, &type) == E_OWNER_MISMATCH);
            CHECK(lv_ht_remove(g_pub_ht, &fake) == E_OWNER_MISMATCH);
            CHECK(lv_ht_bump_epoch(g_pub_ht, 7u) == E_OWNER_MISMATCH);
            CHECK(lv_ht_epoch(g_pub_ht) == 0u);
        } else {
            CHECK(false);
        }
        lv_a32_store(&g_pub_done, 1u);
        (void)pthread_join(t, NULL);
    } else {
        CHECK(false);
    }
}

/* ---------- 判据 3：配额耗尽显式拒绝、绝不回绕（并发下同样成立） ---------- */

typedef struct {
    lv_atomic_u32 *go;
    lv_atomic_u32 *nulls;
    lv_atomic_u32 *nonnull;
} conc_exhaust_arg;

static void *conc_exhaust_worker(void *p)
{
    conc_exhaust_arg *arg = (conc_exhaust_arg *)p;
    lv_arena *a = lv_arena_create(64u * 1024u);
    uint32_t i;

    if (a == NULL) {
        (void)lv_a32_add(arg->nonnull, 1u); /* 环境失败也记违规：不允许静默跳过 */
        return NULL;
    }
    gate_wait(arg->go);
    for (i = 0u; i < CONC_TABLES_PER_THREAD; ++i) {
        lv_handletab *ht = lv_ht_create(a, 1u);

        if (ht == NULL) {
            (void)lv_a32_add(arg->nulls, 1u);
        } else {
            (void)lv_a32_add(arg->nonnull, 1u);
        }
    }
    lv_arena_destroy(a);
    return NULL;
}

/* 最后一个 epoch 的并发边界：计数器 == UINT64_MAX-1 时，8 线程各请求 1 张表，
 * 必须**恰好 1 个成功**（领到 MAX-1）、其余 7 个 NULL —— 精确计数，不是"最多一个"。 */
typedef struct {
    lv_atomic_u32 *go;
    lv_atomic_u32 *success;
    lv_atomic_u32 *nulls;
    uint64_t epoch;
} conc_last_arg;

static void *conc_last_worker(void *p)
{
    conc_last_arg *arg = (conc_last_arg *)p;
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_handletab *ht;

    if (a == NULL) {
        (void)lv_a32_add(arg->nulls, 1u); /* 环境失败也记 NULL：会让断言红 */
        return NULL;
    }
    gate_wait(arg->go);
    ht = lv_ht_create(a, 1u);
    if (ht != NULL) {
        arg->epoch = lv_ht_epoch(ht);
        (void)lv_a32_add(arg->success, 1u);
    } else {
        (void)lv_a32_add(arg->nulls, 1u);
    }
    lv_arena_destroy(a);
    return NULL;
}

/* 注意：本测试会**永久耗尽**进程级自动 epoch 配额（计数器推到 UINT64_MAX 且不可逆），
 * 因此必须放在 main 的最后。 */
static void test_epoch_quota_exhaustion_atomic(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    pthread_t t[CONC_THREADS];
    conc_exhaust_arg args[CONC_THREADS];
    lv_atomic_u32 go;
    lv_atomic_u32 nulls;
    lv_atomic_u32 nonnull;
    uint32_t made = 0u;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&nulls, 0u);
    lv_a32_init(&nonnull, 0u);

    /* 0. 把计数器推到 UINT64_MAX-1：create_epoch(MAX-2) 成功后计数器 = MAX-1
     *（"显式值也推进计数器"）。这是把"最后一个 epoch"变成可执行覆盖的手段：
     *  无需构造 2^64 张表，也不依赖任何私有符号。 */
    {
        lv_handletab *pin = lv_ht_create_epoch(a, 1u, UINT64_MAX - 2u);
        pthread_t lt[CONC_THREADS];
        conc_last_arg la[CONC_THREADS];
        lv_atomic_u32 go2;
        lv_atomic_u32 succ2;
        lv_atomic_u32 null2;
        uint32_t lm = 0u;
        uint32_t j;

        CHECK(pin != NULL);
        if (pin != NULL) {
            CHECK(lv_ht_epoch(pin) == UINT64_MAX - 2u);
        }
        /* 8 线程各请求 1 张自动表：恰好 1 个领到最后一个 epoch（MAX-1），其余 7 个 NULL。
         * 线性化点仍是那条 CAS —— 成功数必须精确为 1，不允许"两个线程都得到 MAX-1"。 */
        lv_a32_init(&go2, 0u);
        lv_a32_init(&succ2, 0u);
        lv_a32_init(&null2, 0u);
        memset(la, 0, sizeof(la));
        for (j = 0u; j < CONC_THREADS; ++j) {
            la[j].go = &go2;
            la[j].success = &succ2;
            la[j].nulls = &null2;
            if (pthread_create(&lt[j], NULL, conc_last_worker, &la[j]) != 0) {
                break;
            }
            lm += 1u;
        }
        CHECK(lm == CONC_THREADS);
        lv_a32_store(&go2, 1u);
        for (j = 0u; j < lm; ++j) {
            (void)pthread_join(lt[j], NULL);
        }
        CHECK(lv_a32_load(&succ2) == 1u);
        CHECK(lv_a32_load(&null2) == CONC_THREADS - 1u);
        for (j = 0u; j < CONC_THREADS; ++j) {
            if (la[j].epoch != 0u) {
                CHECK(la[j].epoch == UINT64_MAX - 1u);
            }
        }
        /* 此块结束时计数器 = UINT64_MAX（最后一个自动 epoch 已被领走）。 */
    }
    /* 1. 到顶：自动分配显式拒绝，绝不回绕 */
    CHECK(lv_ht_create(a, 1u) == NULL);
    CHECK(lv_ht_create(a, 1u) == NULL);
    /* 3. 并发下同样一律 NULL：8 线程 × 100 次自动分配 */
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].go = &go;
        args[i].nulls = &nulls;
        args[i].nonnull = &nonnull;
        if (pthread_create(&t[i], NULL, conc_exhaust_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK(made == CONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&nonnull) == 0u);
    CHECK(lv_a32_load(&nulls) == CONC_THREADS * CONC_TABLES_PER_THREAD);
    /* 4. 仍然耗尽：没有因为一次失败而"恢复"，更没有回绕 */
    CHECK(lv_ht_create(a, 1u) == NULL);
    /* 5. 显式 epoch 仍可用（create_epoch 不依赖自动域），且不改变耗尽状态 */
    {
        lv_handletab *mx = lv_ht_create_epoch(a, 1u, UINT64_MAX);

        CHECK(mx != NULL);
        if (mx != NULL) {
            CHECK(lv_ht_epoch(mx) == UINT64_MAX);
        }
    }
    CHECK(lv_ht_create(a, 1u) == NULL);
    lv_arena_destroy(a);
}

int main(void)
{
    test_create_bounds();
    test_insert_get_roundtrip();
    test_get_stale_three_checks();
    test_gen_increment_and_aba();
    test_capacity_full_and_reclaim();
    test_bump_epoch();
    test_cascade_derived();
    test_epoch_counter_advance_on_explicit();
    test_next_epoch_from_boundaries();
    test_epoch_create_and_query();
    test_legacy_epoch_autounique();
    test_cross_table_isolation();
    test_same_epoch_views();
    test_null_and_corrupt_robustness();
    test_many_cycles();
    test_max_capacity_boundary();

    /* T1-b 并发（D-025）：epoch 原子分配 / 显式推进 / 单写者断言 / 配额耗尽。
     * 最后一项会永久耗尽自动配额，必须排在所有自动建表测试之后。 */
    test_concurrent_epoch_unique();
    test_concurrent_explicit_advances_counter();
    test_owner_guard_cross_thread();
    test_epoch_quota_exhaustion_atomic();

    if (g_failures == 0) {
        printf("test_handle: %d checks passed\n", g_checks);
        return 0;
    }
    fprintf(stderr, "test_handle: %d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
