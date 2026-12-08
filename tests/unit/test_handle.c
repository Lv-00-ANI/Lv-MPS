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
 */
#include "lv_mps.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 内部测试入口（不在 src/lv_mps.h；定义在 src/kernel/handle.c）：
 * 可注入计数器初值的纯函数，用于可执行覆盖 epoch 溢出边界。
 * 若该内部符号被重命名，本测试会在编译期响亮失败（而非静默失效）。 */
lv_tri lv_ht_next_epoch_from(uint64_t cur, uint64_t *out);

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

    if (g_failures == 0) {
        printf("test_handle: %d checks passed\n", g_checks);
        return 0;
    }
    fprintf(stderr, "test_handle: %d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
