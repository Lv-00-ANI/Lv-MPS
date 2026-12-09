/* test_pool.c —— B4-b 资源池单元测试（规格 §4.5 / §7.3 / §7.4 / §14.7）
 *
 * 论域版本：DOMAIN-1
 * 覆盖：lv_pool_create / declare_type / is_poolable / acquire / release /
 *       validate / destroy / in_use / capacity / epoch（每条函数至少一个用例）。
 * 每条规格判据都有对应用例：
 *   - Poolable = queryable 且 releasable 且 serializable，三谓词缺一不可；
 *   - 未声明类型不是默认可入池：is_poolable=UNDECIDABLE，acquire=E_NOT_POOLABLE；
 *   - 四条 E_POOL_* 分开发射：E_NOT_POOLABLE / E_POOL_FULL / E_POOL_EPOCH / E_POOL_GONE；
 *   - acquire 颁发句柄：pool_epoch=本池 epoch，resource_id 1-based，gen 从 1 起；
 *   - release 后同槽复用 gen+1（防 ABA），已归还句柄 E_STALE_HANDLE；
 *   - 池 epoch 不符 E_POOL_EPOCH（不是 E_STALE_HANDLE），且 epoch 先于 rid 界内判定；
 *   - 容量满 E_POOL_FULL，不静默截断、不淘汰在池资源；
 *   - destroy 后所有操作 E_POOL_GONE、查询归零、重复 destroy 不崩溃；
 *   - 失败路径不写半成品句柄（out 保持原值）、不消耗容量/声明槽；
 *   - 热路径零 malloc：操作前后 arena_used 不变；
 *   - I2：空指针 / 伪造句柄 / 64 位超大 resource_id 只返回错误码，绝不崩溃。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/pool.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

#define CHECK_ERR(expr, want)                                                  \
    do {                                                                       \
        lv_err e_ = (expr);                                                    \
        ++g_checks;                                                            \
        if (e_ != (want)) {                                                    \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> %d, want %d\n", __FILE__, \
                          __LINE__, #expr, (int)e_, (int)(want));              \
        }                                                                      \
    } while (0)

#define CHECK_OK(expr) CHECK_ERR((expr), LV_OK)

#define CHECK_TRI(expr, want)                                                  \
    do {                                                                       \
        lv_tri t_ = (expr);                                                    \
        ++g_checks;                                                            \
        if (t_ != (want)) {                                                    \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s -> %d, want %d\n", __FILE__, \
                          __LINE__, #expr, (int)t_, (int)(want));              \
        }                                                                      \
    } while (0)

/* 20 位对象索引上限（D03 §4.2，与 handle.c 同口径） */
#define TEST_MAX_CAPACITY 0xFFFFFu

/* ---------- 小工具 ---------- */

static lv_arena *make_arena(size_t bytes)
{
    lv_arena *a = lv_arena_create(bytes);

    CHECK_TRUE(a != NULL);
    return a;
}

static lv_pool *make_pool(lv_arena *a, uint32_t capacity, uint64_t epoch)
{
    lv_pool *p = lv_pool_create(a, capacity, epoch);

    CHECK_TRUE(p != NULL);
    return p;
}

static void declare_all(lv_pool *p, uint32_t type)
{
    CHECK_OK(lv_pool_declare_type(p, type, true, true, true));
}

/* 句柄哨兵：用于断言失败路径不写半成品（lv_handle 无填充空洞） */
static lv_handle make_sentinel(void)
{
    lv_handle h;

    h.pool_epoch = 0xDEADBEEFCAFEF00Dull;
    h.resource_id = 0x0123456789ABCDEFull;
    h.gen = 0xFEDCBA98u;
    h.type = 0x76543210u;
    return h;
}

static bool handle_equal(const lv_handle *x, const lv_handle *y)
{
    return x->pool_epoch == y->pool_epoch && x->resource_id == y->resource_id &&
           x->gen == y->gen && x->type == y->type;
}

/* ---------- create 边界与查询 ---------- */

static void test_create_bounds_and_queries(void)
{
    lv_arena *a = make_arena(128u * 1024u);
    lv_arena *tiny = make_arena(64u);
    lv_pool *p;
    lv_pool *p_zero;
    lv_pool *p_max_epoch;
    lv_handle h;
    uint32_t type = 7u;

    if (a == NULL) {
        return;
    }
    CHECK_TRUE(lv_pool_create(NULL, 4u, 1u) == NULL);          /* 无 arena */
    CHECK_TRUE(lv_pool_create(a, 0u, 1u) == NULL);             /* 容量 0 无意义，显式拒绝 */
    CHECK_TRUE(lv_pool_create(a, TEST_MAX_CAPACITY + 1u, 1u) == NULL); /* 超过 20 位上限 */
    CHECK_TRUE(lv_pool_create(a, 0xFFFFFFFFu, 1u) == NULL);    /* 超大：拒绝，不截断 */

    p = make_pool(a, 4u, 7u);
    if (p == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(tiny);
        return;
    }
    CHECK_TRUE(lv_pool_capacity(p) == 4u);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    CHECK_TRUE(lv_pool_epoch(p) == 7u);

    /* arena 放不下槽位数组时必须返回 NULL，而不是给出半成品池（不静默截断容量） */
    if (tiny != NULL) {
        CHECK_TRUE(lv_pool_create(tiny, TEST_MAX_CAPACITY, 1u) == NULL);
        lv_arena_destroy(tiny);
    }

    /* epoch 0 / UINT64_MAX 都是合法「启动代际」：create 不加规格外的额外禁令
     * （最小性：伪造零句柄已被 resource_id==0 与 gen==0 挡住） */
    p_zero = make_pool(a, 1u, 0u);
    p_max_epoch = make_pool(a, 1u, UINT64_MAX);
    if (p_zero != NULL && p_max_epoch != NULL) {
        CHECK_TRUE(lv_pool_epoch(p_zero) == 0u);
        CHECK_TRUE(lv_pool_epoch(p_max_epoch) == UINT64_MAX);
        declare_all(p_zero, type);
        CHECK_OK(lv_pool_acquire(p_zero, type, &h));
        CHECK_TRUE(h.pool_epoch == 0u);
        CHECK_OK(lv_pool_validate(p_zero, &h));
        CHECK_OK(lv_pool_release(p_zero, &h));
    }
    lv_arena_destroy(a);
}

/* ---------- Poolable 三谓词 ---------- */

static void test_declare_predicates(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 8u, 1u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 三谓词全真 -> LEGAL；缺任一 -> PROBLEM；未声明 -> UNDECIDABLE */
    CHECK_OK(lv_pool_declare_type(p, 100u, true, true, true));
    CHECK_TRI(lv_pool_is_poolable(p, 100u), TRI_LEGAL);

    CHECK_OK(lv_pool_declare_type(p, 101u, true, true, false));
    CHECK_TRI(lv_pool_is_poolable(p, 101u), TRI_PROBLEM);

    CHECK_OK(lv_pool_declare_type(p, 102u, true, false, true));
    CHECK_TRI(lv_pool_is_poolable(p, 102u), TRI_PROBLEM);

    CHECK_OK(lv_pool_declare_type(p, 103u, false, true, true));
    CHECK_TRI(lv_pool_is_poolable(p, 103u), TRI_PROBLEM);

    CHECK_OK(lv_pool_declare_type(p, 104u, false, false, false));
    CHECK_TRI(lv_pool_is_poolable(p, 104u), TRI_PROBLEM);

    CHECK_OK(lv_pool_declare_type(p, 105u, true, false, false));
    CHECK_TRI(lv_pool_is_poolable(p, 105u), TRI_PROBLEM);

    CHECK_TRI(lv_pool_is_poolable(p, 999u), TRI_UNDECIDABLE); /* 未声明 */

    /* 只有三谓词全真的类型可入池；其余一律 E_NOT_POOLABLE */
    CHECK_OK(lv_pool_acquire(p, 100u, &h));
    CHECK_OK(lv_pool_release(p, &h));
    CHECK_ERR(lv_pool_acquire(p, 101u, &h), E_NOT_POOLABLE);
    CHECK_ERR(lv_pool_acquire(p, 102u, &h), E_NOT_POOLABLE);
    CHECK_ERR(lv_pool_acquire(p, 103u, &h), E_NOT_POOLABLE);
    CHECK_ERR(lv_pool_acquire(p, 104u, &h), E_NOT_POOLABLE);
    CHECK_ERR(lv_pool_acquire(p, 105u, &h), E_NOT_POOLABLE);
    CHECK_ERR(lv_pool_acquire(p, 999u, &h), E_NOT_POOLABLE); /* 未声明不是默认可入池 */
    CHECK_TRUE(lv_pool_in_use(p) == 0u);

    /* 类型标签是不透明 u32（台账 B1 裁决 2）：0 与 UINT32_MAX 都是合法标签 */
    CHECK_OK(lv_pool_declare_type(p, 0u, true, true, true));
    CHECK_TRI(lv_pool_is_poolable(p, 0u), TRI_LEGAL);
    CHECK_OK(lv_pool_acquire(p, 0u, &h));
    CHECK_TRUE(h.type == 0u);
    CHECK_OK(lv_pool_release(p, &h));

    CHECK_OK(lv_pool_declare_type(p, UINT32_MAX, true, true, true));
    CHECK_TRI(lv_pool_is_poolable(p, UINT32_MAX), TRI_LEGAL);
    CHECK_OK(lv_pool_acquire(p, UINT32_MAX, &h));
    CHECK_TRUE(h.type == UINT32_MAX);
    CHECK_OK(lv_pool_release(p, &h));

    lv_arena_destroy(a);
}

/* ---------- 类型身份：同值幂等、异值拒绝、声明表容量 ---------- */

static void test_declare_identity_and_table_capacity(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 8u, 1u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK_OK(lv_pool_declare_type(p, 200u, true, true, true));
    /* 同值重复声明幂等：不占新槽、不改变判定 */
    CHECK_OK(lv_pool_declare_type(p, 200u, true, true, true));
    CHECK_TRI(lv_pool_is_poolable(p, 200u), TRI_LEGAL);
    /* 异值重声明 = 同一类型标签改判：显式拒绝，绝不静默后者赢 */
    CHECK_ERR(lv_pool_declare_type(p, 200u, true, true, false), E_TYPE_MISMATCH);
    CHECK_ERR(lv_pool_declare_type(p, 200u, false, false, false), E_TYPE_MISMATCH);
    CHECK_TRI(lv_pool_is_poolable(p, 200u), TRI_LEGAL); /* 原声明保持不变 */
    CHECK_OK(lv_pool_acquire(p, 200u, &h));            /* 仍可入池 */
    CHECK_OK(lv_pool_release(p, &h));

    /* 声明表容量 64：满则 E_ARENA_FULL（登记表容量满的既有口径），不淘汰既有声明 */
    for (i = 1000u; i < 1000u + 63u; ++i) {
        CHECK_OK(lv_pool_declare_type(p, i, true, true, true));
    }
    CHECK_ERR(lv_pool_declare_type(p, 2000u, true, true, true), E_ARENA_FULL);
    CHECK_TRI(lv_pool_is_poolable(p, 2000u), TRI_UNDECIDABLE); /* 失败声明是原子的 */
    CHECK_ERR(lv_pool_acquire(p, 2000u, &h), E_NOT_POOLABLE);
    /* 表满时，已声明类型的同值重声明仍幂等放行；异值仍拒绝 */
    CHECK_OK(lv_pool_declare_type(p, 1000u, true, true, true));
    CHECK_ERR(lv_pool_declare_type(p, 1000u, true, true, false), E_TYPE_MISMATCH);
    CHECK_ERR(lv_pool_declare_type(p, 2001u, true, true, true), E_ARENA_FULL);
    CHECK_TRI(lv_pool_is_poolable(p, 200u), TRI_LEGAL); /* 既有声明不受溢出影响 */
    CHECK_OK(lv_pool_acquire(p, 200u, &h));
    CHECK_OK(lv_pool_release(p, &h));

    lv_arena_destroy(a);
}

/* ---------- acquire 颁发的句柄字段 ---------- */

static void test_acquire_fields(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle hs[4];
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 8u, 0xA1B2C3D4E5ull);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 7u);
    declare_all(p, 9u);

    for (i = 0u; i < 3u; ++i) {
        CHECK_OK(lv_pool_acquire(p, 7u, &hs[i]));
        CHECK_TRUE(hs[i].pool_epoch == 0xA1B2C3D4E5ull); /* 本池 epoch 盖戳 */
        CHECK_TRUE(hs[i].resource_id == (uint64_t)i + 1u); /* 1-based，0 是哨兵 */
        CHECK_TRUE(hs[i].gen == 1u);                     /* gen 从 1 起 */
        CHECK_TRUE(hs[i].type == 7u);
    }
    CHECK_OK(lv_pool_acquire(p, 9u, &hs[3]));
    CHECK_TRUE(hs[3].resource_id == 4u);
    CHECK_TRUE(hs[3].type == 9u);
    CHECK_TRUE(lv_pool_in_use(p) == 4u);
    CHECK_TRUE(lv_pool_capacity(p) == 8u);

    for (i = 0u; i < 4u; ++i) {
        CHECK_OK(lv_pool_validate(p, &hs[i]));
    }
    for (i = 0u; i < 4u; ++i) {
        CHECK_OK(lv_pool_release(p, &hs[i]));
    }
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    lv_arena_destroy(a);
}

/* ---------- 失败原子性：不写半成品句柄、不消耗槽位、类型门先于容量门 ---------- */

static void test_acquire_failure_atomicity(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle sentinel = make_sentinel();
    lv_handle out = sentinel;
    lv_handle h;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 1u, 3u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 7u);
    /* 已声明但缺谓词：不是可入池类型 */
    CHECK_OK(lv_pool_declare_type(p, 8u, true, true, false));

    /* out == NULL：E_INTERNAL，不崩溃、不消耗状态 */
    CHECK_ERR(lv_pool_acquire(p, 7u, NULL), E_INTERNAL);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);

    /* 类型层拒绝（未声明 / 缺谓词）：失败的 acquire 不写 out、不消耗容量 */
    out = sentinel;
    CHECK_ERR(lv_pool_acquire(p, 999u, &out), E_NOT_POOLABLE);
    CHECK_TRUE(handle_equal(&out, &sentinel));
    CHECK_ERR(lv_pool_acquire(p, 8u, &out), E_NOT_POOLABLE);
    CHECK_TRUE(handle_equal(&out, &sentinel));
    CHECK_TRUE(lv_pool_in_use(p) == 0u);

    /* 成功：得到 rid=1（失败请求没有消耗槽位） */
    CHECK_OK(lv_pool_acquire(p, 7u, &h));
    CHECK_TRUE(h.resource_id == 1u);

    /* 容量满：类型门先于容量门 —— 满池 + 坏类型报类型，不是 E_POOL_FULL */
    out = sentinel;
    CHECK_ERR(lv_pool_acquire(p, 999u, &out), E_NOT_POOLABLE);
    CHECK_TRUE(handle_equal(&out, &sentinel));
    CHECK_ERR(lv_pool_acquire(p, 7u, &out), E_POOL_FULL);
    CHECK_TRUE(handle_equal(&out, &sentinel)); /* 满池失败也不写半成品句柄 */
    CHECK_TRUE(lv_pool_in_use(p) == 1u);
    CHECK_OK(lv_pool_validate(p, &h)); /* 已入池资源不受失败请求影响 */

    lv_arena_destroy(a);
}

/* ---------- release 后同槽复用、gen 递增 ---------- */

static void test_release_reuse_gen(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    uint32_t cycle;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 1u, 7u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 5u);

    for (cycle = 0u; cycle < 8u; ++cycle) {
        CHECK_OK(lv_pool_acquire(p, 5u, &h));
        CHECK_TRUE(h.resource_id == 1u); /* 容量 1：唯一槽位 */
        CHECK_TRUE(h.gen == cycle + 1u); /* 每次复用代际 +1 */
        CHECK_OK(lv_pool_validate(p, &h));
        CHECK_OK(lv_pool_release(p, &h));
        CHECK_ERR(lv_pool_validate(p, &h), E_STALE_HANDLE); /* 归还后原句柄失效 */
        CHECK_ERR(lv_pool_release(p, &h), E_STALE_HANDLE);
        CHECK_TRUE(lv_pool_in_use(p) == 0u);
    }
    lv_arena_destroy(a);
}

/* ---------- ABA：旧句柄不得杀死复用槽位的新资源 ---------- */

static void test_aba_old_handle_rejected(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h1, h2, h3, h4;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 2u, 500u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 5u);

    CHECK_OK(lv_pool_acquire(p, 5u, &h1)); /* rid 1, gen 1 */
    CHECK_OK(lv_pool_acquire(p, 5u, &h2)); /* rid 2, gen 1 */
    CHECK_TRUE(h1.resource_id == 1u && h2.resource_id == 2u);

    CHECK_OK(lv_pool_release(p, &h1));     /* 槽 1 空闲 */
    CHECK_OK(lv_pool_acquire(p, 5u, &h3)); /* 复用槽 1，gen 2 */
    CHECK_TRUE(h3.resource_id == 1u);
    CHECK_TRUE(h3.gen == 2u);

    /* 旧句柄 h1 不得归还掉新资源 h3 */
    CHECK_ERR(lv_pool_release(p, &h1), E_STALE_HANDLE);
    CHECK_ERR(lv_pool_validate(p, &h1), E_STALE_HANDLE);
    CHECK_OK(lv_pool_validate(p, &h3)); /* 新资源未被误伤 */
    CHECK_TRUE(lv_pool_in_use(p) == 2u);

    CHECK_OK(lv_pool_release(p, &h2));     /* 槽 2 空闲 */
    CHECK_OK(lv_pool_acquire(p, 5u, &h4)); /* 复用槽 2，gen 2 */
    CHECK_TRUE(h4.resource_id == 2u);
    CHECK_TRUE(h4.gen == 2u);
    CHECK_ERR(lv_pool_release(p, &h1), E_STALE_HANDLE);
    CHECK_ERR(lv_pool_release(p, &h2), E_STALE_HANDLE);
    CHECK_OK(lv_pool_validate(p, &h3));
    CHECK_OK(lv_pool_validate(p, &h4));

    CHECK_OK(lv_pool_release(p, &h3));
    CHECK_OK(lv_pool_release(p, &h4));
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    lv_arena_destroy(a);
}

/* ---------- 已归还句柄：E_STALE_HANDLE（二次归还） ---------- */

static void test_double_release(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 4u, 8u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 3u);
    CHECK_OK(lv_pool_acquire(p, 3u, &h));
    CHECK_OK(lv_pool_release(p, &h));
    CHECK_ERR(lv_pool_release(p, &h), E_STALE_HANDLE); /* 不得重复入空闲链 */
    CHECK_ERR(lv_pool_release(p, &h), E_STALE_HANDLE);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    CHECK_ERR(lv_pool_validate(p, &h), E_STALE_HANDLE);
    lv_arena_destroy(a);
}

/* ---------- 容量满：E_POOL_FULL，不静默截断、不淘汰 ---------- */

static void test_capacity_full_no_eviction(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle hs[4];
    lv_handle sentinel = make_sentinel();
    lv_handle out = sentinel;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 3u, 11u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 6u);

    for (i = 0u; i < 3u; ++i) {
        CHECK_OK(lv_pool_acquire(p, 6u, &hs[i]));
    }
    CHECK_TRUE(lv_pool_in_use(p) == 3u);

    /* 满池拒绝：必须是 E_POOL_FULL（不是 E_ARENA_FULL：不同机制必须分辨） */
    CHECK_ERR(lv_pool_acquire(p, 6u, &out), E_POOL_FULL);
    CHECK_TRUE(out.pool_epoch == sentinel.pool_epoch); /* 失败不写半成品句柄 */
    CHECK_TRUE(handle_equal(&out, &sentinel));
    CHECK_TRUE(lv_pool_in_use(p) == 3u);
    for (i = 0u; i < 3u; ++i) {
        CHECK_OK(lv_pool_validate(p, &hs[i])); /* 不淘汰在池资源 */
    }

    /* 归还一个后才有空位，且复用该槽位、代际递增 */
    CHECK_OK(lv_pool_release(p, &hs[1]));
    CHECK_TRUE(lv_pool_in_use(p) == 2u);
    CHECK_OK(lv_pool_acquire(p, 6u, &hs[3]));
    CHECK_TRUE(hs[3].resource_id == hs[1].resource_id);
    CHECK_TRUE(hs[3].gen == hs[1].gen + 1u);
    CHECK_ERR(lv_pool_validate(p, &hs[1]), E_STALE_HANDLE);
    CHECK_OK(lv_pool_validate(p, &hs[0]));
    CHECK_OK(lv_pool_validate(p, &hs[2]));
    CHECK_OK(lv_pool_validate(p, &hs[3]));
    lv_arena_destroy(a);
}

/* ---------- 池代际：E_POOL_EPOCH（不是 E_STALE_HANDLE） ---------- */

static void test_epoch_mismatch_across_pools(void)
{
    lv_arena *a = make_arena(128u * 1024u);
    lv_pool *p1, *p2, *p3;
    lv_handle h1, h2, h3;

    if (a == NULL) {
        return;
    }
    p1 = make_pool(a, 4u, 100u);
    p2 = make_pool(a, 4u, 200u);
    if (p1 == NULL || p2 == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p1, 5u);
    declare_all(p2, 5u);

    /* 跨池碰撞最小例：rid/gen 完全相同，仅 epoch 不同 */
    declare_all(p1, 5u);
    CHECK_OK(lv_pool_acquire(p1, 5u, &h1));
    CHECK_OK(lv_pool_acquire(p2, 5u, &h2));
    CHECK_TRUE(h1.resource_id == h2.resource_id);
    CHECK_TRUE(h1.gen == h2.gen);
    CHECK_TRUE(h1.pool_epoch == 100u && h2.pool_epoch == 200u);

    /* 机制分离：跨池句柄必须得到 E_POOL_EPOCH，而不是 E_STALE_HANDLE */
    CHECK_ERR(lv_pool_release(p2, &h1), E_POOL_EPOCH);
    CHECK_ERR(lv_pool_validate(p2, &h1), E_POOL_EPOCH);
    CHECK_ERR(lv_pool_release(p1, &h2), E_POOL_EPOCH);
    CHECK_ERR(lv_pool_validate(p1, &h2), E_POOL_EPOCH);
    CHECK_TRUE(lv_pool_in_use(p1) == 1u && lv_pool_in_use(p2) == 1u);
    CHECK_OK(lv_pool_validate(p1, &h1));
    CHECK_OK(lv_pool_validate(p2, &h2));

    /* 池重启：旧池销毁 -> 新池（新 epoch）重建；旧句柄对新池必须 E_POOL_EPOCH。
     * 注意此时新池槽 1 恰好在用且 gen 相同 —— 只有 epoch 能挡住它（池重启 vs 句柄失效）。 */
    lv_pool_destroy(p1);
    p3 = make_pool(a, 4u, 101u);
    if (p3 != NULL) {
        declare_all(p3, 5u);
        CHECK_OK(lv_pool_acquire(p3, 5u, &h3)); /* {101, rid 1, gen 1} */
        CHECK_TRUE(h3.resource_id == 1u && h3.gen == 1u);
        CHECK_ERR(lv_pool_release(p3, &h1), E_POOL_EPOCH);  /* {100, rid 1, gen 1} */
        CHECK_ERR(lv_pool_validate(p3, &h1), E_POOL_EPOCH);
        CHECK_OK(lv_pool_validate(p3, &h3));
    }

    /* 边界（调用方义务，见报告「会破坏的三种情况」1）：两个池给同一个 epoch 时，
     * 句柄字段层不可区分（G9 同源），跨池校验会通过 —— 这不是缺陷，是契约依赖。 */
    {
        lv_pool *pa = make_pool(a, 1u, 300u);
        lv_pool *pb = make_pool(a, 1u, 300u);
        lv_handle ha, hb;

        if (pa != NULL && pb != NULL) {
            declare_all(pa, 5u);
            declare_all(pb, 5u);
            CHECK_OK(lv_pool_acquire(pa, 5u, &ha));
            CHECK_OK(lv_pool_acquire(pb, 5u, &hb));
            CHECK_TRUE(handle_equal(&ha, &hb)); /* 同 epoch 两视图：字段完全一致 */
            CHECK_OK(lv_pool_validate(pb, &ha));
        }
    }
    lv_arena_destroy(a);
}

/* ---------- epoch 先于 rid 界内：跨池/重启句柄不误报 stale；rid 不截断 ---------- */

static void test_epoch_priority_and_no_truncation(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_handle forge;
    uint32_t type = 5u;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 2u, 50u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, type);
    CHECK_OK(lv_pool_acquire(p, type, &h)); /* {50, 1, 1} */

    /* epoch 不符 + rid 越界/哨兵：epoch 码优先（跨池句柄不因 rid 被误报 stale） */
    forge = h;
    forge.pool_epoch = 51u;
    forge.resource_id = 0u;
    forge.gen = 0u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_POOL_EPOCH);
    forge.resource_id = 1000000u;
    CHECK_ERR(lv_pool_release(p, &forge), E_POOL_EPOCH);
    forge.resource_id = 0x1u;
    forge.gen = 999u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_POOL_EPOCH);

    /* epoch 正确时，rid 哨兵/越界 -> E_STALE_HANDLE（I2，不崩溃） */
    forge = h;
    forge.resource_id = 0u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_STALE_HANDLE);
    forge.resource_id = 3u; /* 容量 2，越界 */
    CHECK_ERR(lv_pool_validate(p, &forge), E_STALE_HANDLE);
    /* 64 位超大 rid 绝不得截断成 1 而误中真实槽位 */
    forge.resource_id = 0x100000001ull;
    forge.gen = 1u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_STALE_HANDLE);
    CHECK_ERR(lv_pool_release(p, &forge), E_STALE_HANDLE);

    /* 槽位存在但 gen 不符 -> E_STALE_HANDLE（不是 E_POOL_EPOCH） */
    forge = h;
    forge.gen = h.gen + 1u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_STALE_HANDLE);
    CHECK_OK(lv_pool_validate(p, &h));
    lv_arena_destroy(a);
}

/* ---------- validate 只验不取 ---------- */

static void test_validate_no_take(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 2u, 4u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 3u);
    CHECK_OK(lv_pool_acquire(p, 3u, &h));
    CHECK_TRUE(lv_pool_in_use(p) == 1u);

    /* 多次校验不消耗、不改变状态 */
    CHECK_OK(lv_pool_validate(p, &h));
    CHECK_OK(lv_pool_validate(p, &h));
    CHECK_TRUE(lv_pool_in_use(p) == 1u);
    CHECK_OK(lv_pool_release(p, &h)); /* 校验后仍可归还 */
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    CHECK_ERR(lv_pool_validate(p, &h), E_STALE_HANDLE); /* 归还后才失效 */
    lv_arena_destroy(a);
}

/* ---------- destroy：所有操作 E_POOL_GONE，不崩溃 ---------- */

static void test_destroy_semantics(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h1, h2;
    lv_handle sentinel = make_sentinel();
    lv_handle out = sentinel;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 4u, 9u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 6u);
    CHECK_OK(lv_pool_acquire(p, 6u, &h1));
    CHECK_OK(lv_pool_acquire(p, 6u, &h2));
    CHECK_TRUE(lv_pool_in_use(p) == 2u);

    lv_pool_destroy(p);

    /* 所有带错误的操作 -> E_POOL_GONE（不是 E_STALE / E_INTERNAL 混用） */
    CHECK_ERR(lv_pool_acquire(p, 6u, &out), E_POOL_GONE);
    CHECK_TRUE(handle_equal(&out, &sentinel));
    CHECK_ERR(lv_pool_release(p, &h1), E_POOL_GONE);   /* 销毁前在池的句柄 */
    CHECK_ERR(lv_pool_validate(p, &h1), E_POOL_GONE);
    CHECK_ERR(lv_pool_validate(p, NULL), E_POOL_GONE); /* 池不可达优先于句柄非法 */
    CHECK_ERR(lv_pool_release(p, NULL), E_POOL_GONE);
    CHECK_ERR(lv_pool_declare_type(p, 7u, true, true, true), E_POOL_GONE);
    CHECK_ERR(lv_pool_declare_type(p, 6u, true, true, true), E_POOL_GONE);

    /* 查询归零：池没了 = 无可分配容量、无在池资源、无存活 epoch */
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    CHECK_TRUE(lv_pool_capacity(p) == 0u);
    CHECK_TRUE(lv_pool_epoch(p) == 0u);

    /* 三态：外部状态不可得 -> UNDECIDABLE（不得降格成 PROBLEM/LEGAL） */
    CHECK_TRI(lv_pool_is_poolable(p, 6u), TRI_UNDECIDABLE);

    /* destroy 幂等；destroy(NULL) 是空操作 */
    lv_pool_destroy(p);
    lv_pool_destroy(NULL);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    lv_arena_destroy(a);
}

/* ---------- 空指针与伪造句柄（I2：只返回错误码，绝不崩溃） ---------- */

static void test_null_and_corrupt_robustness(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_handle forge;
    uint32_t type = 2u;

    if (a == NULL) {
        return;
    }
    /* NULL 池：不可达 -> E_POOL_GONE；查询 -> 0；三态 -> UNDECIDABLE */
    CHECK_ERR(lv_pool_acquire(NULL, type, &h), E_POOL_GONE);
    CHECK_ERR(lv_pool_release(NULL, &h), E_POOL_GONE);
    CHECK_ERR(lv_pool_validate(NULL, &h), E_POOL_GONE);
    CHECK_ERR(lv_pool_declare_type(NULL, type, true, true, true), E_POOL_GONE);
    CHECK_TRUE(lv_pool_in_use(NULL) == 0u);
    CHECK_TRUE(lv_pool_capacity(NULL) == 0u);
    CHECK_TRUE(lv_pool_epoch(NULL) == 0u);
    CHECK_TRI(lv_pool_is_poolable(NULL, type), TRI_UNDECIDABLE);

    p = make_pool(a, 4u, 2u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, type);

    /* NULL 句柄：E_STALE_HANDLE（句柄不存在），绝不崩溃、不改变状态 */
    CHECK_ERR(lv_pool_release(p, NULL), E_STALE_HANDLE);
    CHECK_ERR(lv_pool_validate(p, NULL), E_STALE_HANDLE);
    /* 全零句柄：其 pool_epoch=0 与本池 epoch=2 不符 -> E_POOL_EPOCH（epoch 先于 rid 界内） */
    memset(&forge, 0, sizeof(forge));
    CHECK_ERR(lv_pool_validate(p, &forge), E_POOL_EPOCH);
    CHECK_ERR(lv_pool_release(p, &forge), E_POOL_EPOCH);
    /* epoch 对但 rid=0 的伪造句柄 -> E_STALE_HANDLE */
    memset(&forge, 0, sizeof(forge));
    forge.pool_epoch = 2u;
    CHECK_ERR(lv_pool_validate(p, &forge), E_STALE_HANDLE);
    CHECK_ERR(lv_pool_release(p, &forge), E_STALE_HANDLE);

    CHECK_OK(lv_pool_acquire(p, type, &h));
    CHECK_TRUE(lv_pool_in_use(p) == 1u);

    /* 句柄的 type 是不透明标签，不是有效性谓词（§7.3 校验只有 存在/epoch/gen） */
    forge = h;
    forge.type = 0xFFFFFFFFu;
    CHECK_OK(lv_pool_validate(p, &forge));
    CHECK_OK(lv_pool_release(p, &forge)); /* 归还以表内槽位为准，type 标签不参与 */
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    CHECK_ERR(lv_pool_validate(p, &h), E_STALE_HANDLE);
    lv_arena_destroy(a);
}

/* ---------- 热路径零 malloc：操作前后 arena_used 不变 ---------- */

static void test_no_alloc_hot_path(void)
{
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle hs[4];
    size_t after_create;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, 4u, 21u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 1u);
    after_create = lv_arena_used(a);

    for (i = 0u; i < 4u; ++i) {
        CHECK_OK(lv_pool_acquire(p, 1u, &hs[i]));
    }
    CHECK_TRUE(lv_arena_used(a) == after_create); /* acquire 不分配 */
    for (i = 0u; i < 4u; ++i) {
        CHECK_OK(lv_pool_validate(p, &hs[i]));
        CHECK_OK(lv_pool_release(p, &hs[i]));
    }
    CHECK_TRUE(lv_arena_used(a) == after_create); /* validate/release 不分配 */
    CHECK_OK(lv_pool_declare_type(p, 2u, true, true, true));
    CHECK_TRUE(lv_arena_used(a) == after_create); /* declare 写预分配表，不分配 */
    CHECK_TRUE(lv_pool_is_poolable(p, 2u) == TRI_LEGAL);
    CHECK_TRUE(lv_arena_used(a) == after_create);
    lv_pool_destroy(p);
    CHECK_TRUE(lv_arena_used(a) == after_create); /* destroy 不释放 arena 内存 */
    lv_arena_destroy(a);
}

/* ---------- 容量上限边界：0xFFFFF 可用，0x100000 显式拒绝 ---------- */

static void test_max_capacity_boundary(void)
{
    lv_arena *a = make_arena((size_t)24u * 1024u * 1024u);
    lv_arena *a2 = make_arena((size_t)24u * 1024u * 1024u);
    lv_pool *p;
    lv_handle h;

    if (a == NULL || a2 == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    p = lv_pool_create(a, TEST_MAX_CAPACITY, 1u);
    CHECK_TRUE(p != NULL);
    if (p != NULL) {
        CHECK_TRUE(lv_pool_capacity(p) == TEST_MAX_CAPACITY);
        declare_all(p, 4u);
        CHECK_OK(lv_pool_acquire(p, 4u, &h));
        CHECK_TRUE(h.resource_id == 1u);
        CHECK_TRUE(h.gen == 1u);
        CHECK_OK(lv_pool_validate(p, &h));
        CHECK_OK(lv_pool_release(p, &h));
    }
    /* 第 2^20 个索引溢出 20 位：显式拒绝，不静默截断（arena 余量充足） */
    CHECK_TRUE(lv_pool_create(a2, TEST_MAX_CAPACITY + 1u, 1u) == NULL);
    lv_arena_destroy(a);
    lv_arena_destroy(a2);
}

/* ---------- 大量循环：容量不增长、代际单调、旧句柄全失效 ---------- */

static void test_many_cycles(void)
{
    enum { CYCLES = 500, CAP = 5 };
    lv_arena *a = make_arena(64u * 1024u);
    lv_pool *p;
    lv_handle prev[CYCLES > 0 ? CAP : 1];
    uint32_t cycle;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, CAP, 77u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    declare_all(p, 2u);

    for (cycle = 0u; cycle < CYCLES; ++cycle) {
        lv_handle hs[CAP];

        for (i = 0u; i < CAP; ++i) {
            CHECK_OK(lv_pool_acquire(p, 2u, &hs[i]));
            CHECK_TRUE(hs[i].gen == cycle + 1u); /* 每轮复用同槽位，代际恰好 +1 */
            CHECK_OK(lv_pool_validate(p, &hs[i]));
        }
        CHECK_ERR(lv_pool_acquire(p, 2u, &hs[0]), E_POOL_FULL); /* 满池拒绝，不增长 */
        CHECK_TRUE(lv_pool_in_use(p) == CAP);
        /* 上一轮的句柄全部失效（旧代际） */
        if (cycle > 0u) {
            for (i = 0u; i < CAP; ++i) {
                CHECK_ERR(lv_pool_validate(p, &prev[i]), E_STALE_HANDLE);
            }
        }
        for (i = 0u; i < CAP; ++i) {
            prev[i] = hs[i];
        }
        /* 乱序归还：槽位全部回收 */
        CHECK_OK(lv_pool_release(p, &hs[2]));
        CHECK_OK(lv_pool_release(p, &hs[0]));
        CHECK_OK(lv_pool_release(p, &hs[4]));
        CHECK_OK(lv_pool_release(p, &hs[1]));
        CHECK_OK(lv_pool_release(p, &hs[3]));
        CHECK_TRUE(lv_pool_in_use(p) == 0u);
    }
    /* 结束后仍只有 CAP 个槽位，capacity 不变 */
    CHECK_TRUE(lv_pool_capacity(p) == CAP);
    lv_arena_destroy(a);
}


/* ======================================================================
 * T2 并发测试（D-025 分片所有权模型 / 槽位按 resource_id 分片 + 声明按 type 分片 /
 * 方案 A 原子总数）
 *
 * 判据（派单「必须有的并发测试」4 + 声明表并发）：
 *   4. N 线程各 acquire M 次 -> 总数**精确**；并发释放后 in_use 归零；
 *   5. 并发 declare_type：64 条全局声明上限精确、同值声明幂等。
 *
 * 反脆弱纪律：每个等待都有迭代上限；池只在主线程 create/destroy。
 * ====================================================================== */

/* 8 线程 x 500 = 4000 次 acquire（原 8x50）：非原子槽位领取的"读-写"窗口只有两条
 * 指令宽，400 次领取在变异测试里 10/10 都撞不出来；4000 次后稳定撞出。
 * 这是"判别力优先"，与 report-T1b §3 对 M2 的处置同法。 */
#define PCONC_THREADS 8u
#define PCONC_PER     500u
#define PCONC_TOTAL   (PCONC_THREADS * PCONC_PER) /* 4000 = 容量，两个方向都精确 */
#define PCONC_SPIN_BUDGET 200000000u

static void pool_gate_wait(const lv_atomic_u32 *go)
{
    uint32_t i;

    for (i = 0u; i < PCONC_SPIN_BUDGET; ++i) {
        if (lv_a32_load(go) != 0u) {
            return;
        }
    }
}

typedef struct {
    lv_pool       *p;
    lv_atomic_u32 *go;
    lv_atomic_u32 *failures;
    uint32_t       tid;
    lv_handle      hs[PCONC_PER];
    uint32_t       produced; /* 仅本线程写；join 后读 */
} pool_conc_arg;

static void *pool_conc_acquire_worker(void *v)
{
    pool_conc_arg *a = (pool_conc_arg *)v;
    uint32_t i;

    pool_gate_wait(a->go);
    for (i = 0u; i < PCONC_PER; ++i) {
        if (lv_pool_acquire(a->p, a->tid + 1u, &a->hs[i]) == LV_OK) {
            a->produced += 1u;
        } else {
            (void)lv_a32_add(a->failures, 1u);
        }
    }
    return NULL;
}

static void *pool_conc_validate_worker(void *v)
{
    pool_conc_arg *a = (pool_conc_arg *)v;
    uint32_t i;

    pool_gate_wait(a->go);
    for (i = 0u; i < a->produced; ++i) {
        if (lv_pool_validate(a->p, &a->hs[i]) != LV_OK) {
            (void)lv_a32_add(a->failures, 1u);
        }
    }
    return NULL;
}

static void *pool_conc_release_worker(void *v)
{
    pool_conc_arg *a = (pool_conc_arg *)v;
    uint32_t i;

    pool_gate_wait(a->go);
    for (i = 0u; i < a->produced; ++i) {
        if (lv_pool_release(a->p, &a->hs[i]) != LV_OK) {
            (void)lv_a32_add(a->failures, 1u);
        }
    }
    return NULL;
}

/* 跑一个阶段的 N 线程门控任务；返回实际创建的线程数。 */
static uint32_t pool_conc_run(pthread_t *t, pool_conc_arg *args, uint32_t nthreads,
                              lv_atomic_u32 *go,
                              void *(*fn)(void *))
{
    uint32_t made = 0u;
    uint32_t i;

    lv_a32_store(go, 0u);
    for (i = 0u; i < nthreads; ++i) {
        if (pthread_create(&t[i], NULL, fn, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    lv_a32_store(go, 1u); /* 同时起跑 */
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    return made;
}

static void test_pool_concurrent_acquire_release_exact(void)
{
    lv_arena *a = make_arena(4u * 1024u * 1024u);
    lv_pool *p;
    pthread_t t[PCONC_THREADS];
    pool_conc_arg args[PCONC_THREADS];
    lv_atomic_u32 go;
    lv_atomic_u32 failures;
    lv_handle all[PCONC_TOTAL];
    uint8_t seen[PCONC_TOTAL + 1u];
    uint32_t made;
    uint32_t total_ok = 0u;
    uint32_t dup = 0u;
    uint32_t oor = 0u;
    uint32_t missing = 0u;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, PCONC_TOTAL, 0x544F3254ull); /* 容量 = 精确总数 */
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    for (i = 0u; i < PCONC_THREADS; ++i) {
        declare_all(p, i + 1u);
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&failures, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < PCONC_THREADS; ++i) {
        args[i].p = p;
        args[i].go = &go;
        args[i].failures = &failures;
        args[i].tid = i;
    }

    /* ---- 阶段 1：8 线程各 acquire 500 次，总数必须精确 = 4000 ---- */
    made = pool_conc_run(t, args, PCONC_THREADS, &go, pool_conc_acquire_worker);
    CHECK_TRUE(made == PCONC_THREADS);
    for (i = 0u; i < PCONC_THREADS; ++i) {
        CHECK_TRUE(args[i].produced == PCONC_PER);
        total_ok += args[i].produced;
    }
    CHECK_TRUE(total_ok == PCONC_TOTAL);
    CHECK_TRUE(lv_a32_load(&failures) == 0u);
    CHECK_TRUE(lv_pool_in_use(p) == PCONC_TOTAL);

    /* 资源 id 精确：恰好 1..4000 各一次（没有 double issue，没有越界，没有漏发） */
    (void)memset(seen, 0, sizeof seen);
    for (i = 0u; i < PCONC_THREADS; ++i) {
        uint32_t k;

        for (k = 0u; k < args[i].produced; ++k) {
            uint64_t rid = args[i].hs[k].resource_id;

            if (rid == 0u || rid > (uint64_t)PCONC_TOTAL) {
                oor += 1u;
            } else if (seen[rid] != 0u) {
                dup += 1u;
            } else {
                seen[rid] = 1u;
            }
        }
    }
    for (i = 1u; i <= PCONC_TOTAL; ++i) {
        if (seen[i] == 0u) {
            missing += 1u;
        }
    }
    CHECK_TRUE(oor == 0u);
    CHECK_TRUE(dup == 0u);
    CHECK_TRUE(missing == 0u);

    /* ---- 阶段 2：并发 validate（只验不取，不消耗句柄） ---- */
    made = pool_conc_run(t, args, PCONC_THREADS, &go, pool_conc_validate_worker);
    CHECK_TRUE(made == PCONC_THREADS);
    CHECK_TRUE(lv_a32_load(&failures) == 0u);
    CHECK_TRUE(lv_pool_in_use(p) == PCONC_TOTAL);

    /* ---- 阶段 3：并发 release，之后 in_use 必须归零 ---- */
    made = pool_conc_run(t, args, PCONC_THREADS, &go, pool_conc_release_worker);
    CHECK_TRUE(made == PCONC_THREADS);
    CHECK_TRUE(lv_a32_load(&failures) == 0u);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);

    /* ---- 阶段 4：顺序重取满容量（并发释放的槽位被全局复用，不出现分片假满） ---- */
    for (i = 0u; i < PCONC_TOTAL; ++i) {
        CHECK_OK(lv_pool_acquire(p, 1u, &all[i]));
    }
    CHECK_TRUE(lv_pool_in_use(p) == PCONC_TOTAL);
    {
        lv_handle extra;

        CHECK_ERR(lv_pool_acquire(p, 1u, &extra), E_POOL_FULL); /* 容量精确 */
    }
    CHECK_TRUE(lv_pool_in_use(p) == PCONC_TOTAL);
    for (i = 0u; i < PCONC_TOTAL; ++i) {
        CHECK_OK(lv_pool_validate(p, &all[i]));
        CHECK_OK(lv_pool_release(p, &all[i]));
    }
    CHECK_TRUE(lv_pool_in_use(p) == 0u);

    lv_pool_destroy(p);
    lv_arena_destroy(a);
}

/* ---------- 判据 5：并发 declare_type（全局 64 条上限 + 同值幂等） ---------- */

#define PDECL_PER_THREAD 8u
#define PDECL_TOTAL      (PCONC_THREADS * PDECL_PER_THREAD) /* 64 = 全局上限 */

typedef struct {
    lv_pool       *p;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *failures;
    uint32_t       tid;
} pool_decl_arg;

static void *pool_decl_worker(void *v)
{
    pool_decl_arg *a = (pool_decl_arg *)v;
    uint32_t k;

    pool_gate_wait(a->go);
    for (k = 0u; k < PDECL_PER_THREAD; ++k) {
        uint32_t type = 100u + a->tid * PDECL_PER_THREAD + k;

        if (lv_pool_declare_type(a->p, type, true, true, true) == LV_OK) {
            (void)lv_a32_add(a->ok, 1u);
        } else {
            (void)lv_a32_add(a->failures, 1u);
        }
        /* 同值重复声明幂等：并发下也必须放行（不得变成"第二个人报错"） */
        if (lv_pool_declare_type(a->p, type, true, true, true) != LV_OK) {
            (void)lv_a32_add(a->failures, 1u);
        }
        /* 异值重声明必须 E_TYPE_MISMATCH（身份只绑定一次） */
        if (lv_pool_declare_type(a->p, type, false, false, false) != E_TYPE_MISMATCH) {
            (void)lv_a32_add(a->failures, 1u);
        }
    }
    return NULL;
}

static void test_pool_concurrent_declare_exact_capacity(void)
{
    lv_arena *a = make_arena(1024u * 1024u);
    lv_pool *p;
    pthread_t t[PCONC_THREADS];
    pool_decl_arg args[PCONC_THREADS];
    lv_atomic_u32 go;
    lv_atomic_u32 ok;
    lv_atomic_u32 failures;
    lv_handle h;
    uint32_t made = 0u;
    uint32_t type;
    uint32_t i;

    if (a == NULL) {
        return;
    }
    p = make_pool(a, PDECL_TOTAL, 7u);
    if (p == NULL) {
        lv_arena_destroy(a);
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&failures, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < PCONC_THREADS; ++i) {
        args[i].p = p;
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].failures = &failures;
        args[i].tid = i;
    }
    for (i = 0u; i < PCONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, pool_decl_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_TRUE(made == PCONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    /* 64 条声明精确：成功数 = 64（不是"最多 64"），失败数 = 0 */
    CHECK_TRUE(lv_a32_load(&ok) == PDECL_TOTAL);
    CHECK_TRUE(lv_a32_load(&failures) == 0u);
    for (i = 0u; i < PDECL_TOTAL; ++i) {
        type = 100u + i;
        CHECK_TRUE(lv_pool_is_poolable(p, type) == TRI_LEGAL);
    }
    /* 第 65 条：E_ARENA_FULL（全局上限，不是每片 64*8=512） */
    CHECK_ERR(lv_pool_declare_type(p, 5000u, true, true, true), E_ARENA_FULL);
    CHECK_TRUE(lv_pool_is_poolable(p, 5000u) == TRI_UNDECIDABLE);

    /* 声明并发正确后，每类型各取一个资源（跨类型分片） */
    for (i = 0u; i < PDECL_TOTAL; ++i) {
        CHECK_OK(lv_pool_acquire(p, 100u + i, &h));
    }
    CHECK_TRUE(lv_pool_in_use(p) == PDECL_TOTAL);
    lv_pool_destroy(p);
    CHECK_TRUE(lv_pool_in_use(p) == 0u);
    lv_arena_destroy(a);
}

int main(void)
{
    test_create_bounds_and_queries();
    test_declare_predicates();
    test_declare_identity_and_table_capacity();
    test_acquire_fields();
    test_acquire_failure_atomicity();
    test_release_reuse_gen();
    test_aba_old_handle_rejected();
    test_double_release();
    test_capacity_full_no_eviction();
    test_epoch_mismatch_across_pools();
    test_epoch_priority_and_no_truncation();
    test_validate_no_take();
    test_destroy_semantics();
    test_null_and_corrupt_robustness();
    test_no_alloc_hot_path();
    test_max_capacity_boundary();
    test_many_cycles();
    test_pool_concurrent_acquire_release_exact();
    test_pool_concurrent_declare_exact_capacity();

    if (g_failures == 0u) {
        (void)printf("test_pool: %u checks passed\n", g_checks);
        return 0;
    }
    (void)fprintf(stderr, "test_pool: %u/%u checks FAILED\n", g_failures, g_checks);
    return 1;
}