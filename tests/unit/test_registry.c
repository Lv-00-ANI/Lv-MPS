/* test_registry.c —— B3-a 单元测试：登记表 / 生命周期强制 / 模块组分类 / END 处置
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 * 覆盖：lv_reg_create / insert / lookup / transition / end / active_count
 *       lv_mg_create / add_protocol / classify
 *       lv_state_name / lv_end_kind_name
 *       （每个函数至少一个用例）
 * 三层：
 *   等价类：合法/非法转移、type==0/非零、空/非空协议集、三种 END kind、未登记/已登记 id；
 *   边界：8x8=64 格逐格、id 长度 63/64、容量 0xFFFFF/0xFFFFF+1、协议集 0/64/65、
 *         空 implements / NULL implements / NULL 元素；
 *   性质：12 条合法转移计数、终止态不可复活、非法转移不改状态不改 type、
 *         transition 保留登记项 vs END 删除登记项、classify 不分配/确定/不记成员。
 *
 * 判据来源：audit/domain-registry.md 的转移闭集表与「终止态」说明（逐行抄录，
 * 不从 registry.c 复制 —— 实现与期望必须两个来源，否则测的是自己）。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/registry.h"
#include "kernel/sync.h"

/* ---------- 记账 ---------- */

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

#define CHECK_ERR_EQ(actual, expected)                                         \
    do {                                                                       \
        lv_err a_ = (actual);                                                  \
        lv_err x_ = (expected);                                                \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),        \
                          lv_err_name(x_));                                    \
        }                                                                      \
    } while (0)

#define CHECK_STATE_EQ(actual, expected)                                       \
    do {                                                                       \
        lv_state a_ = (actual);                                                \
        lv_state x_ = (expected);                                              \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_state_name(a_),      \
                          lv_state_name(x_));                                  \
        }                                                                      \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                         \
    do {                                                                       \
        uint32_t a_ = (actual);                                                \
        uint32_t x_ = (expected);                                              \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",        \
                          __FILE__, __LINE__, #actual, (unsigned)a_,           \
                          (unsigned)x_);                                        \
        }                                                                      \
    } while (0)

/* 64 格专用：失败时打印 (from -> to)，便于变异测试定位到具体格 */
#define CHECK_GRID(cond, from_, to_)                                           \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  grid[%s -> %s]  %s\n",          \
                          __FILE__, __LINE__, lv_state_name(from_),            \
                          lv_state_name(to_), #cond);                          \
        }                                                                      \
    } while (0)

/* ---------- 公共夹具 ---------- */

/* 1 MiB 足够所有小容量用例：64 槽 * 76 B + 64 协议 id 副本 << 1 MiB。 */
#define G_ARENA_BYTES (1024u * 1024u)

static lv_arena *g_arena;

static lv_registry *make_registry(uint32_t capacity)
{
    lv_arena_reset(g_arena);
    return lv_reg_create(g_arena, capacity);
}

static lv_module_group *make_group(const char *name)
{
    lv_arena_reset(g_arena);
    return lv_mg_create(g_arena, name);
}

/* 生成 n 个字符的 id（n <= 127），字符循环 a..z */
static void make_id(char *buf, size_t n)
{
    size_t i;

    for (i = 0u; i < n; ++i) {
        buf[i] = (char)('a' + (char)(i % 26u));
    }
    buf[n] = '\0';
}

/* 把实例从 CREATED 驱动到 target（路径全部取自合法转移闭集）。
 * 返回 false 表示路径上出现非法转移（实现坏了/表抄错了）。 */
static bool drive_to(lv_registry *r, const char *id, lv_state target)
{
    static const lv_state p_loading[]  = { ST_LOADING };
    static const lv_state p_ready[]    = { ST_LOADING, ST_READY };
    static const lv_state p_running[]  = { ST_LOADING, ST_READY, ST_RUNNING };
    static const lv_state p_draining[] = { ST_LOADING, ST_READY, ST_RUNNING, ST_DRAINING };
    static const lv_state p_drained[]  = { ST_LOADING, ST_READY, ST_RUNNING, ST_DRAINING,
                                           ST_DRAINED };
    static const lv_state p_failed[]   = { ST_LOADING, ST_FAILED };
    static const lv_state p_destroyed[] = { ST_DESTROYED };

    const lv_state *path;
    uint32_t npath;
    uint32_t i;

    switch (target) {
    case ST_CREATED:
        path = NULL;
        npath = 0u;
        break;
    case ST_LOADING:
        path = p_loading;
        npath = (uint32_t)(sizeof p_loading / sizeof p_loading[0]);
        break;
    case ST_READY:
        path = p_ready;
        npath = (uint32_t)(sizeof p_ready / sizeof p_ready[0]);
        break;
    case ST_RUNNING:
        path = p_running;
        npath = (uint32_t)(sizeof p_running / sizeof p_running[0]);
        break;
    case ST_DRAINING:
        path = p_draining;
        npath = (uint32_t)(sizeof p_draining / sizeof p_draining[0]);
        break;
    case ST_DRAINED:
        path = p_drained;
        npath = (uint32_t)(sizeof p_drained / sizeof p_drained[0]);
        break;
    case ST_FAILED:
        path = p_failed;
        npath = (uint32_t)(sizeof p_failed / sizeof p_failed[0]);
        break;
    case ST_DESTROYED:
        path = p_destroyed;
        npath = (uint32_t)(sizeof p_destroyed / sizeof p_destroyed[0]);
        break;
    case ST__COUNT:
        return false; /* 计数哨兵不是状态 */
    default:
        return false;
    }
    for (i = 0u; i < npath; ++i) {
        lv_err e = lv_reg_transition(r, id, path[i]);

        if (e != LV_OK) {
            (void)fprintf(stderr, "DRIVE FAILED %s -> %s: %s\n", id,
                          lv_state_name(path[i]), lv_err_name(e));
            return false;
        }
    }
    return true;
}

/* ---------- 登记表：create 边界 ---------- */

static void test_reg_create_rejects_null_zero_and_overlimit(void)
{
    lv_arena_reset(g_arena);

    /* 空 arena：无对象可建，显式 NULL，不崩溃 */
    CHECK_TRUE(lv_reg_create(NULL, 4u) == NULL);
    /* 容量 0：无法登记任何实例，不是有用对象（与句柄表同口径） */
    CHECK_TRUE(lv_reg_create(g_arena, 0u) == NULL);
    /* 超上限 0xFFFFF：显式拒绝，绝不静默截断成 0xFFFFF */
    CHECK_TRUE(lv_reg_create(g_arena, 0xFFFFFu + 1u) == NULL);
    /* 超上限的边界外值同样 NULL */
    CHECK_TRUE(lv_reg_create(g_arena, UINT32_MAX) == NULL);
    /* 小容量正常创建 */
    lv_registry *r = lv_reg_create(g_arena, 4u);
    CHECK_TRUE(r != NULL);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_capacity_ceiling_boundary(void)
{
    /* 0xFFFFF 与 0xFFFFF+1 的边界。arena 一次性给到足够容纳 0xFFFFF+1 个槽位
     * （槽 76 B * 1,048,576 + 桶 4 MiB ≈ 84 MB，这里给 96 MiB），
     * 使「删掉上限检查」的变异体 create(0xFFFFF+1) 会真的成功 —— 边界用例因此有判别力。
     * 这里用独立 arena：不污染 1 MiB 公共夹具。 */
    lv_arena *big = lv_arena_create(96u * 1024u * 1024u);

    CHECK_TRUE(big != NULL);
    if (big == NULL) {
        return;
    }

    /* 超上限一格：必须 NULL，且拒绝发生在分配之前（不消耗 arena 字节） */
    CHECK_TRUE(lv_reg_create(big, 0xFFFFFu + 1u) == NULL);
    CHECK_U32_EQ((uint32_t)lv_arena_used(big), 0u);

    /* 恰在上限：必须成功（否则「上限」就成了 0xFFFFE） */
    lv_registry *r = lv_reg_create(big, 0xFFFFFu);
    CHECK_TRUE(r != NULL);
    if (r != NULL) {
        CHECK_TRUE(lv_reg_insert(r, "probe", 1u) == LV_OK);
        lv_state st = ST__COUNT;
        uint32_t ty = 0u;
        CHECK_ERR_EQ(lv_reg_lookup(r, "probe", &st, &ty), LV_OK);
        CHECK_STATE_EQ(st, ST_CREATED);
        CHECK_U32_EQ(ty, 1u);
        CHECK_U32_EQ(lv_reg_active_count(r), 0u);
    }
    lv_arena_destroy(big);
}

/* ---------- 登记表：insert / lookup ---------- */

static void test_reg_insert_lookup_roundtrip(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;
    uint32_t ty = 0u;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "plugin.a", 3u) == LV_OK);
    /* 初始状态必须是 ST_CREATED（registry.h） */
    CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.a", &st, &ty), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    CHECK_U32_EQ(ty, 3u);
    /* CREATED 不是可服务状态 */
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);

    /* 输出指针允许只查其一 */
    st = ST__COUNT;
    CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.a", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    ty = 99u;
    CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.a", NULL, &ty), LV_OK);
    CHECK_U32_EQ(ty, 3u);
    /* 两个输出都可为 NULL：只判存在性 */
    CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.a", NULL, NULL), LV_OK);
}

static void test_reg_insert_rejects_type_zero(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    /* type==0 是非法类型槽（本层只管非零；合法性归 schema 层） */
    CHECK_ERR_EQ(lv_reg_insert(r, "zero", 0u), E_TYPE_MISMATCH);
    /* 拒绝后不得留下半登记项 */
    CHECK_ERR_EQ(lv_reg_lookup(r, "zero", &st, NULL), E_STALE_HANDLE);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_insert_rejects_duplicate_id(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;
    uint32_t ty = 0u;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "dup", 5u) == LV_OK);
    /* 同 id 重复登记：id 是身份，不是可覆盖标签 -> E_TYPE_MISMATCH */
    CHECK_ERR_EQ(lv_reg_insert(r, "dup", 5u), E_TYPE_MISMATCH);
    /* 换了 type 也不得覆盖原登记项 */
    CHECK_ERR_EQ(lv_reg_insert(r, "dup", 6u), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_reg_lookup(r, "dup", &st, &ty), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    CHECK_U32_EQ(ty, 5u); /* 原 type 未被覆盖 */
}

static void test_reg_lookup_unregistered(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;
    uint32_t ty = 0u;

    CHECK_TRUE(r != NULL);
    CHECK_ERR_EQ(lv_reg_lookup(r, "absent", &st, &ty), E_STALE_HANDLE);
    /* 未登记查询不得写输出（不产出半成品） */
    CHECK_STATE_EQ(st, ST__COUNT);
    CHECK_U32_EQ(ty, 0u);
    /* 空 id 在空表上也是未登记 */
    CHECK_ERR_EQ(lv_reg_lookup(r, "", NULL, NULL), E_STALE_HANDLE);
}

static void test_reg_id_length_boundary(void)
{
    lv_registry *r = make_registry(8u);
    char id63[128];
    char id64[128];
    lv_state st = ST__COUNT;
    lv_end_record rec;

    CHECK_TRUE(r != NULL);
    make_id(id63, 63u);
    make_id(id64, 64u);

    /* 63 字符（+NUL = 64 B）是承载上限内的最大值：合法登记 */
    CHECK_TRUE(lv_reg_insert(r, id63, 2u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, id63, &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);

    /* 64 字符超出 lv_end_record.id[64] 的承载能力：一律 E_INTERNAL，不截断 */
    CHECK_ERR_EQ(lv_reg_insert(r, id64, 2u), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_lookup(r, id64, NULL, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_transition(r, id64, ST_LOADING), E_INTERNAL);
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR_EQ(lv_reg_end(r, id64, END_RELEASE, &rec), E_INTERNAL);
    /* 超长 id 不得被登记（截断成 63 字符会与真实 id 撞车） */
    CHECK_ERR_EQ(lv_reg_lookup(r, id64, NULL, NULL), E_INTERNAL);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_ids_are_case_sensitive(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;
    uint32_t ty = 0u;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "Plugin.A", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_insert(r, "plugin.a", 2u) == LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
    CHECK_ERR_EQ(lv_reg_lookup(r, "Plugin.A", &st, &ty), LV_OK);
    CHECK_U32_EQ(ty, 1u);
    CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.a", &st, &ty), LV_OK);
    CHECK_U32_EQ(ty, 2u);
    CHECK_ERR_EQ(lv_reg_lookup(r, "PLUGIN.A", NULL, NULL), E_STALE_HANDLE);
}

static void test_reg_empty_id_is_accepted(void)
{
    /* 规格未给 id 语法（语法归 schema 层），本层不发明约束：空串是一把合法钥匙。
     * 该语义登记于 audit/report-B3a.md 降级说明 D-2。 */
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "", 1u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    CHECK_ERR_EQ(lv_reg_insert(r, "", 1u), E_TYPE_MISMATCH); /* 空串也只能登记一次 */
}

static void test_reg_capacity_full_and_slot_reuse(void)
{
    lv_registry *r = make_registry(3u);
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "a", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_insert(r, "b", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_insert(r, "c", 1u) == LV_OK);
    /* 容量耗尽：显式 E_ARENA_FULL，绝不静默丢弃登记项 */
    CHECK_ERR_EQ(lv_reg_insert(r, "d", 1u), E_ARENA_FULL);
    CHECK_ERR_EQ(lv_reg_lookup(r, "d", NULL, NULL), E_STALE_HANDLE);
    /* 原有登记项不得被挤掉 */
    CHECK_ERR_EQ(lv_reg_lookup(r, "a", &st, NULL), LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "c", &st, NULL), LV_OK);

    /* END 注销一个后槽位可复用：容量口径是「当前登记数」而不是「历史登记数」 */
    lv_end_record rec;
    CHECK_ERR_EQ(lv_reg_end(r, "b", END_RELEASE, &rec), LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "b", NULL, NULL), E_STALE_HANDLE);
    CHECK_TRUE(lv_reg_insert(r, "d", 2u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "d", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    CHECK_ERR_EQ(lv_reg_insert(r, "e", 1u), E_ARENA_FULL);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

/* ---------- 生命周期：8x8 全格 ---------- */

/* 期望表：从 audit/domain-registry.md「生命周期合法转移闭集」逐行抄录。
 * 行 = from，列 = to：CREATED / LOADING / READY / RUNNING / DRAINING / DRAINED / FAILED / DESTROYED
 *
 * 12 条合法（LV_OK）：
 *   CREATED->LOADING    CREATED->DESTROYED   LOADING->READY     LOADING->FAILED
 *   READY->RUNNING      READY->DESTROYED     RUNNING->DRAINING  RUNNING->FAILED
 *   DRAINING->DRAINED   DRAINING->FAILED     DRAINED->DESTROYED FAILED->DESTROYED
 * 终止态规则（协调者裁定 A，2026-12-09）：
 *   DESTROYED 绝对终止：出发一律 E_DESTROYED（含自转移）
 *   FAILED 唯一合法出口 DESTROYED；其余（含自转移）E_DESTROYED
 * 其余非法转移：E_NOT_READY
 */
static const lv_err k_expected[ST__COUNT][ST__COUNT] = {
    /* CREATED   */ { E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* LOADING   */ { E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY },
    /* READY     */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* RUNNING   */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, LV_OK,       E_NOT_READY },
    /* DRAINING  */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       LV_OK,       E_NOT_READY },
    /* DRAINED   */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* FAILED    */ { E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  LV_OK       },
    /* DESTROYED */ { E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED }
};

static void test_reg_lifecycle_all_64_cells(void)
{
    lv_registry *r = make_registry((uint32_t)ST__COUNT * (uint32_t)ST__COUNT);
    uint32_t from;
    uint32_t to;
    uint32_t n_ok = 0u;
    uint32_t n_not_ready = 0u;
    uint32_t n_destroyed = 0u;

    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }

    for (from = 0u; from < (uint32_t)ST__COUNT; ++from) {
        for (to = 0u; to < (uint32_t)ST__COUNT; ++to) {
            char id[32];
            char before_id[32];
            lv_state st = ST__COUNT;
            lv_state after = ST__COUNT;
            uint32_t ty = 0u;
            uint32_t ty2 = 0u;
            lv_err expected = k_expected[from][to];
            lv_err got;

            (void)snprintf(id, sizeof id, "cell-%u-%u", (unsigned)from, (unsigned)to);
            (void)snprintf(before_id, sizeof before_id, "%s", id);

            CHECK_TRUE(lv_reg_insert(r, id, 7u) == LV_OK);
            CHECK_TRUE(drive_to(r, id, (lv_state)from));

            /* 驱动后确认确实在 from 态，且 type 未在转移中被改写 */
            CHECK_ERR_EQ(lv_reg_lookup(r, id, &st, &ty), LV_OK);
            CHECK_STATE_EQ(st, (lv_state)from);
            CHECK_U32_EQ(ty, 7u);

            got = lv_reg_transition(r, id, (lv_state)to);
            CHECK_GRID(got == expected, (lv_state)from, (lv_state)to);

            /* 错误不得改变状态；成功必须落到目标态。绝不静默忽略。 */
            CHECK_ERR_EQ(lv_reg_lookup(r, id, &after, &ty2), LV_OK);
            if (expected == LV_OK) {
                CHECK_GRID(after == (lv_state)to, (lv_state)from, (lv_state)to);
                n_ok += 1u;
            } else {
                CHECK_GRID(after == (lv_state)from, (lv_state)from, (lv_state)to);
                if (expected == E_NOT_READY) {
                    n_not_ready += 1u;
                } else if (expected == E_DESTROYED) {
                    n_destroyed += 1u;
                }
            }
            CHECK_GRID(ty2 == 7u, (lv_state)from, (lv_state)to);

            /* 错误码必须落在 §14.7 闭集内（不新增码、不返回裸整数） */
            CHECK_GRID(got == LV_OK || got == E_NOT_READY || got == E_DESTROYED,
                       (lv_state)from, (lv_state)to);
        }
    }

    /* 性质：闭集表恰好 12 条合法转移；其余 52 格 = 37 非法(E_NOT_READY) + 15 终止态(E_DESTROYED) */
    CHECK_U32_EQ(n_ok, 12u);
    CHECK_U32_EQ(n_not_ready, 37u);
    CHECK_U32_EQ(n_destroyed, 15u);
}

static void test_reg_lifecycle_legal_chain(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "chain", 4u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_LOADING), LV_OK);
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_READY), LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 1u); /* READY 可服务 */
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_RUNNING), LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 1u); /* RUNNING 可服务 */
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_DRAINING), LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u); /* DRAINING 不再接新任务 */
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_DRAINED), LV_OK);
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_DESTROYED), LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "chain", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_DESTROYED);
    /* 终止态不可复活：DESTROYED 出发一律 E_DESTROYED，且状态不变 */
    CHECK_ERR_EQ(lv_reg_transition(r, "chain", ST_READY), E_DESTROYED);
    CHECK_ERR_EQ(lv_reg_lookup(r, "chain", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_DESTROYED);
    /* transition 到 DESTROYED 保留登记项（与 END 的「注销」是两件事，裁定 B） */
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_terminal_states_cannot_revive(void)
{
    lv_registry *r = make_registry(8u);
    uint32_t to;

    CHECK_TRUE(r != NULL);

    /* DESTROYED 绝对终止：8 个目标全部 E_DESTROYED（包括 DESTROYED 自转移） */
    CHECK_TRUE(lv_reg_insert(r, "dead", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "dead", ST_DESTROYED));
    for (to = 0u; to < (uint32_t)ST__COUNT; ++to) {
        lv_state st = ST__COUNT;
        CHECK_ERR_EQ(lv_reg_transition(r, "dead", (lv_state)to), E_DESTROYED);
        CHECK_ERR_EQ(lv_reg_lookup(r, "dead", &st, NULL), LV_OK);
        CHECK_STATE_EQ(st, ST_DESTROYED);
    }

    /* FAILED：唯一合法出口 DESTROYED；其余（含 FAILED 自转移）E_DESTROYED */
    CHECK_TRUE(lv_reg_insert(r, "failed", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "failed", ST_FAILED));
    for (to = 0u; to < (uint32_t)ST__COUNT; ++to) {
        lv_state st = ST__COUNT;
        lv_err expected = (to == (uint32_t)ST_DESTROYED) ? LV_OK : E_DESTROYED;

        CHECK_ERR_EQ(lv_reg_transition(r, "failed", (lv_state)to), expected);
        if (expected == E_DESTROYED) {
            CHECK_ERR_EQ(lv_reg_lookup(r, "failed", &st, NULL), LV_OK);
            CHECK_STATE_EQ(st, ST_FAILED); /* 失败态不因非法请求而改变 */
        }
    }
    CHECK_ERR_EQ(lv_reg_lookup(r, "failed", NULL, NULL), LV_OK); /* 仍登记 */
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_transition_invalid_target(void)
{
    lv_registry *r = make_registry(8u);
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "t", 1u) == LV_OK);
    /* 八态闭集外的目标不是「转移」，是调用方错误 -> E_INTERNAL */
    CHECK_ERR_EQ(lv_reg_transition(r, "t", ST__COUNT), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_transition(r, "t", (lv_state)99), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_transition(r, "t", (lv_state)-1), E_INTERNAL);
    /* 目标非法不得改变状态 */
    CHECK_ERR_EQ(lv_reg_lookup(r, "t", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
}

static void test_reg_transition_null_and_unregistered(void)
{
    lv_registry *r = make_registry(8u);
    char id64[128];

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "t", 1u) == LV_OK);

    /* 调用方编程错误：E_INTERNAL，不崩溃 */
    CHECK_ERR_EQ(lv_reg_transition(NULL, "t", ST_LOADING), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_transition(r, NULL, ST_LOADING), E_INTERNAL);
    /* 未登记 id 的转移：E_STALE_HANDLE（I2 精神） */
    CHECK_ERR_EQ(lv_reg_transition(r, "absent", ST_LOADING), E_STALE_HANDLE);
    /* 超长 id 与 lookup 同口径 */
    make_id(id64, 64u);
    CHECK_ERR_EQ(lv_reg_transition(r, id64, ST_LOADING), E_INTERNAL);
    /* 原有登记项不受影响 */
    {
        lv_state st = ST__COUNT;
        CHECK_ERR_EQ(lv_reg_lookup(r, "t", &st, NULL), LV_OK);
        CHECK_STATE_EQ(st, ST_CREATED);
    }
}

/* ---------- active_count ---------- */

static void test_reg_active_count_states(void)
{
    uint32_t from;

    for (from = 0u; from < (uint32_t)ST__COUNT; ++from) {
        lv_registry *r = make_registry(4u);
        uint32_t expected = (from == (uint32_t)ST_READY || from == (uint32_t)ST_RUNNING) ? 1u : 0u;
        lv_state st = ST__COUNT;

        CHECK_TRUE(r != NULL);
        CHECK_TRUE(lv_reg_insert(r, "x", 1u) == LV_OK);
        CHECK_TRUE(drive_to(r, "x", (lv_state)from));
        CHECK_ERR_EQ(lv_reg_lookup(r, "x", &st, NULL), LV_OK);
        CHECK_STATE_EQ(st, (lv_state)from);
        CHECK_U32_EQ(lv_reg_active_count(r), expected);
    }
}

static void test_reg_active_count_multiple_and_end(void)
{
    lv_registry *r = make_registry(8u);
    lv_end_record rec;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "ready", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "ready", ST_READY));
    CHECK_TRUE(lv_reg_insert(r, "running", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "running", ST_RUNNING));
    CHECK_TRUE(lv_reg_insert(r, "created", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_insert(r, "failed", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "failed", ST_FAILED));
    CHECK_U32_EQ(lv_reg_active_count(r), 2u);

    /* END 处置后实例离开登记表：可服务计数同步下降 */
    CHECK_ERR_EQ(lv_reg_end(r, "ready", END_RELEASE, &rec), LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 1u);
    CHECK_ERR_EQ(lv_reg_end(r, "running", END_POOL, &rec), LV_OK);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);
}

static void test_reg_active_count_null(void)
{
    /* 空入参约定与 lv_arena_used(NULL)==0 一致 */
    CHECK_U32_EQ(lv_reg_active_count(NULL), 0u);
}

/* ---------- END 处置 ---------- */

static void test_reg_end_three_kinds(void)
{
    static const lv_end_kind kinds[3] = { END_RELEASE, END_TRANSFER, END_POOL };
    static const bool expect_recoverable[3] = { false, false, true };
    uint32_t i;

    for (i = 0u; i < 3u; ++i) {
        lv_registry *r = make_registry(4u);
        lv_end_record rec;
        lv_end_record untouched;
        lv_state st = ST__COUNT;

        CHECK_TRUE(r != NULL);
        CHECK_TRUE(lv_reg_insert(r, "plugin.x", 2u) == LV_OK);
        CHECK_TRUE(drive_to(r, "plugin.x", ST_READY));
        CHECK_U32_EQ(lv_reg_active_count(r), 1u);

        (void)memset(&rec, 0, sizeof rec);
        CHECK_ERR_EQ(lv_reg_end(r, "plugin.x", kinds[i], &rec), LV_OK);
        /* 记录三字段：id / kind / recoverable —— 只有 END_POOL 可恢复（§7.2） */
        CHECK_TRUE(strcmp(rec.id, "plugin.x") == 0);
        CHECK_TRUE(rec.kind == kinds[i]);
        CHECK_TRUE(rec.recoverable == expect_recoverable[i]);

        /* 三种 END 都删除登记项（裁定 B）：之后 lookup 必须 E_STALE_HANDLE */
        CHECK_ERR_EQ(lv_reg_lookup(r, "plugin.x", &st, NULL), E_STALE_HANDLE);
        CHECK_U32_EQ(lv_reg_active_count(r), 0u);

        /* 内部状态未被记录写出即失败：再次 END 必须 E_STALE_HANDLE */
        untouched = rec;
        CHECK_ERR_EQ(lv_reg_end(r, "plugin.x", kinds[i], &rec), E_STALE_HANDLE);
        CHECK_TRUE(memcmp(&rec, &untouched, sizeof rec) == 0);
    }
}

static void test_reg_end_from_every_state(void)
{
    uint32_t from;

    for (from = 0u; from < (uint32_t)ST__COUNT; ++from) {
        lv_registry *r = make_registry(4u);
        lv_end_record rec;
        lv_state st = ST__COUNT;

        CHECK_TRUE(r != NULL);
        CHECK_TRUE(lv_reg_insert(r, "e", 1u) == LV_OK);
        CHECK_TRUE(drive_to(r, "e", (lv_state)from));
        /* END 前置条件：规格 §7.2 未设（任务 END 可在任意生命周期态发起） */
        CHECK_ERR_EQ(lv_reg_end(r, "e", END_RELEASE, &rec), LV_OK);
        CHECK_TRUE(strcmp(rec.id, "e") == 0);
        CHECK_ERR_EQ(lv_reg_lookup(r, "e", &st, NULL), E_STALE_HANDLE);
    }
}

static void test_reg_end_invalid_kind(void)
{
    lv_registry *r = make_registry(4u);
    lv_end_record poisoned;
    lv_end_record snapshot;
    lv_state st = ST__COUNT;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "k", 1u) == LV_OK);

    (void)memset(&poisoned, 0x5A, sizeof poisoned);
    snapshot = poisoned;
    /* 三值闭集外：E_INTERNAL；失败不得写 out、不得注销登记项 */
    CHECK_ERR_EQ(lv_reg_end(r, "k", END__COUNT, &poisoned), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_end(r, "k", (lv_end_kind)99, &poisoned), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_end(r, "k", (lv_end_kind)-1, &poisoned), E_INTERNAL);
    CHECK_TRUE(memcmp(&poisoned, &snapshot, sizeof poisoned) == 0);
    CHECK_ERR_EQ(lv_reg_lookup(r, "k", &st, NULL), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
}

static void test_reg_end_unregistered_and_null(void)
{
    lv_registry *r = make_registry(4u);
    lv_end_record rec;
    lv_end_record poisoned;
    lv_end_record snapshot;

    CHECK_TRUE(r != NULL);
    (void)memset(&poisoned, 0x3C, sizeof poisoned);
    snapshot = poisoned;

    /* 未登记 id：E_STALE_HANDLE（registry.h），失败不写 out */
    CHECK_ERR_EQ(lv_reg_end(r, "absent", END_RELEASE, &poisoned), E_STALE_HANDLE);
    CHECK_TRUE(memcmp(&poisoned, &snapshot, sizeof poisoned) == 0);
    /* 空 id 在空表上也是未登记 */
    CHECK_ERR_EQ(lv_reg_end(r, "", END_RELEASE, &poisoned), E_STALE_HANDLE);

    /* 调用方编程错误：E_INTERNAL，不崩溃 */
    (void)memset(&rec, 0, sizeof rec);
    CHECK_TRUE(lv_reg_insert(r, "x", 1u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_end(NULL, "x", END_RELEASE, &rec), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_end(r, NULL, END_RELEASE, &rec), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_end(r, "x", END_RELEASE, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_reg_lookup(r, "x", NULL, NULL), LV_OK); /* 失败不得注销 */
}

static void test_reg_end_id_record_exact(void)
{
    lv_registry *r = make_registry(4u);
    char id63[128];
    lv_end_record rec;

    CHECK_TRUE(r != NULL);
    make_id(id63, 63u);
    CHECK_TRUE(lv_reg_insert(r, id63, 1u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_end(r, id63, END_TRANSFER, &rec), LV_OK);
    /* 记录 id 必须逐字节等于请求 id（最长 63 字符不截断） */
    CHECK_TRUE(strcmp(rec.id, id63) == 0);
    CHECK_U32_EQ((uint32_t)strlen(rec.id), 63u);
}

static void test_reg_end_is_inverse_of_insert(void)
{
    /* B3-b「D 是加载的逆」的登记表层判据：load(insert+transitions) -> unload(END)
     * 之后，同 id 可重新登记，且得到全新 ST_CREATED，不继承旧状态。 */
    lv_registry *r = make_registry(4u);
    lv_end_record rec;
    lv_state st = ST__COUNT;
    uint32_t ty = 0u;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "reload", 9u) == LV_OK);
    CHECK_TRUE(drive_to(r, "reload", ST_RUNNING));
    CHECK_U32_EQ(lv_reg_active_count(r), 1u);

    CHECK_ERR_EQ(lv_reg_end(r, "reload", END_RELEASE, &rec), LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "reload", NULL, NULL), E_STALE_HANDLE);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u);

    /* 重新登记：id 已释放 -> LV_OK，状态回到 ST_CREATED（不是 RUNNING） */
    CHECK_TRUE(lv_reg_insert(r, "reload", 9u) == LV_OK);
    CHECK_ERR_EQ(lv_reg_lookup(r, "reload", &st, &ty), LV_OK);
    CHECK_STATE_EQ(st, ST_CREATED);
    CHECK_U32_EQ(ty, 9u);
}

static void test_reg_end_does_not_allocate(void)
{
    /* 「内核只通知不执行」的可观测证据之一：END 不释放、不转移、也不从 arena
     * 再要内存 —— 它只注销登记项并返回记录。 */
    lv_registry *r = make_registry(4u);
    lv_end_record rec;
    size_t before;
    size_t after;

    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "n", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "n", ST_READY));
    before = lv_arena_used(g_arena);
    CHECK_ERR_EQ(lv_reg_end(r, "n", END_POOL, &rec), LV_OK);
    after = lv_arena_used(g_arena);
    CHECK_TRUE(before == after);
}

/* ---------- 模块组 ---------- */

static void test_mg_create(void)
{
    lv_module_group *mg;

    lv_arena_reset(g_arena);
    CHECK_TRUE(lv_mg_create(NULL, "x") == NULL);
    /* name 可以为 NULL（本层无 getter；name 只为诊断驻留） */
    mg = lv_mg_create(g_arena, NULL);
    CHECK_TRUE(mg != NULL);
    lv_arena_reset(g_arena);
    mg = lv_mg_create(g_arena, "module.auth");
    CHECK_TRUE(mg != NULL);
    /* 空协议集：判定集不具备判定条件 */
    CHECK_TRUE(lv_mg_classify(mg, NULL, 0u) == TRI_UNDECIDABLE);
}

static void test_mg_add_protocol_duplicate(void)
{
    lv_module_group *mg = make_group("m");

    CHECK_TRUE(mg != NULL);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
    /* 重复加入：协议集是判定集，重复会让交集判定变成多选题 -> E_TYPE_MISMATCH */
    CHECK_ERR_EQ(lv_mg_add_protocol(mg, "proto.a"), E_TYPE_MISMATCH);
    /* 大小写不同是不同协议（本层按字面判，不归一） */
    CHECK_TRUE(lv_mg_add_protocol(mg, "Proto.A") == LV_OK);
    {
        static const char *const impls[] = { "proto.a" };
        CHECK_TRUE(lv_mg_classify(mg, impls, 1u) == TRI_LEGAL);
    }
}

static void test_mg_add_protocol_capacity_64(void)
{
    lv_module_group *mg = make_group("m");
    char pid[32];
    uint32_t i;

    CHECK_TRUE(mg != NULL);
    for (i = 0u; i < 64u; ++i) {
        (void)snprintf(pid, sizeof pid, "proto.%u", (unsigned)i);
        CHECK_TRUE(lv_mg_add_protocol(mg, pid) == LV_OK);
    }
    /* 超过 64 条：E_ARENA_FULL（registry.h） */
    CHECK_ERR_EQ(lv_mg_add_protocol(mg, "proto.64"), E_ARENA_FULL);
    /* 满 64 条时重复项仍判重复（身份冲突优先于容量） */
    CHECK_ERR_EQ(lv_mg_add_protocol(mg, "proto.0"), E_TYPE_MISMATCH);
    {
        static const char *const impls[] = { "proto.63" };
        CHECK_TRUE(lv_mg_classify(mg, impls, 1u) == TRI_LEGAL);
    }
}

static void test_mg_add_protocol_null(void)
{
    lv_module_group *mg = make_group("m");

    CHECK_TRUE(mg != NULL);
    CHECK_ERR_EQ(lv_mg_add_protocol(NULL, "p"), E_INTERNAL);
    CHECK_ERR_EQ(lv_mg_add_protocol(mg, NULL), E_INTERNAL);
    /* 空串协议 id 不发明约束（语法归 schema 层）：可加入，且按字面判 */
    CHECK_TRUE(lv_mg_add_protocol(mg, "") == LV_OK);
    {
        static const char *const impls[] = { "" };
        CHECK_TRUE(lv_mg_classify(mg, impls, 1u) == TRI_LEGAL);
    }
}

static void test_mg_classify_empty_protocol_set_undecidable(void)
{
    lv_module_group *mg = make_group("empty");
    static const char *const impls[] = { "proto.a" };
    static const char *const impls_absent[] = { "proto.zzz" };

    CHECK_TRUE(mg != NULL);
    /* 协议集为空 = 判定集不具备判定条件：UNDECIDABLE，不是 PROBLEM（§13.0 不降格） */
    CHECK_TRUE(lv_mg_classify(mg, impls, 1u) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_mg_classify(mg, impls_absent, 1u) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_mg_classify(mg, NULL, 0u) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_mg_classify(mg, NULL, 7u) == TRI_UNDECIDABLE);
    /* 判定集缺失（mg == NULL）同样无法判定 */
    CHECK_TRUE(lv_mg_classify(NULL, impls, 1u) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_mg_classify(NULL, NULL, 0u) == TRI_UNDECIDABLE);
}

static void test_mg_classify_legal_and_problem(void)
{
    lv_module_group *mg = make_group("m");
    static const char *const match[] = { "proto.a" };
    static const char *const no_match[] = { "proto.zzz" };
    static const char *const partial[] = { "proto.b", "proto.a" };
    static const char *const prefix[] = { "proto" };
    static const char *const longer[] = { "proto.aa" };

    CHECK_TRUE(mg != NULL);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.b") == LV_OK);

    /* 交集非空 -> LEGAL（位置无关：首、中、末） */
    CHECK_TRUE(lv_mg_classify(mg, match, 1u) == TRI_LEGAL);
    CHECK_TRUE(lv_mg_classify(mg, partial, 2u) == TRI_LEGAL);
    /* 一条都不实现 -> PROBLEM */
    CHECK_TRUE(lv_mg_classify(mg, no_match, 1u) == TRI_PROBLEM);
    CHECK_TRUE(lv_mg_classify(mg, NULL, 0u) == TRI_PROBLEM);
    /* 按字面相等判：前缀/更长都不是同一协议 */
    CHECK_TRUE(lv_mg_classify(mg, prefix, 1u) == TRI_PROBLEM);
    CHECK_TRUE(lv_mg_classify(mg, longer, 1u) == TRI_PROBLEM);
}

static void test_mg_classify_missing_input_not_downgraded(void)
{
    lv_module_group *mg = make_group("m");

    CHECK_TRUE(mg != NULL);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
    {
        const char *with_null_no_match[2];
        const char *with_null_match[2];

        /* 声明里含 NULL：该项缺失，不能当作「不实现」 */
        with_null_no_match[0] = "proto.zzz";
        with_null_no_match[1] = NULL;
        CHECK_TRUE(lv_mg_classify(mg, with_null_no_match, 2u) == TRI_UNDECIDABLE);

        /* 有任一命中即 LEGAL（至少实现一条本组协议）：缺失项不影响已成立的结论 */
        with_null_match[0] = "proto.a";
        with_null_match[1] = NULL;
        CHECK_TRUE(lv_mg_classify(mg, with_null_match, 2u) == TRI_LEGAL);

        /* 全缺失 */
        {
            const char *only_null[1];
            only_null[0] = NULL;
            CHECK_TRUE(lv_mg_classify(mg, only_null, 1u) == TRI_UNDECIDABLE);
        }
    }
    /* n>0 但数组缺失：输入不完整 -> UNDECIDABLE，不得判 PROBLEM */
    CHECK_TRUE(lv_mg_classify(mg, NULL, 3u) == TRI_UNDECIDABLE);
}

static void test_mg_classify_no_allocation_and_deterministic(void)
{
    lv_module_group *mg = make_group("m");
    static const char *const impls[] = { "proto.b", "proto.a" };
    static const char *const no_match[] = { "proto.zzz" };
    size_t before;
    size_t after;
    lv_tri v1;
    lv_tri v2;

    CHECK_TRUE(mg != NULL);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
    CHECK_TRUE(lv_mg_add_protocol(mg, "proto.b") == LV_OK);

    before = lv_arena_used(g_arena);
    v1 = lv_mg_classify(mg, impls, 2u);
    v2 = lv_mg_classify(mg, no_match, 1u);
    after = lv_arena_used(g_arena);

    /* 分类器只按声明判：不记成员名单，因此不分配、不改变判定集 */
    CHECK_TRUE(before == after);
    CHECK_TRUE(v1 == TRI_LEGAL);
    CHECK_TRUE(v2 == TRI_PROBLEM);
    CHECK_TRUE(v1 == lv_mg_classify(mg, impls, 2u)); /* 确定性 */
    CHECK_TRUE(v2 == lv_mg_classify(mg, no_match, 1u));
    /* 空协议集先于「一条都不实现」检查：空判定集不得被误判为 PROBLEM */
    {
        lv_module_group *empty = make_group("empty");
        CHECK_TRUE(empty != NULL);
        CHECK_TRUE(lv_mg_classify(empty, no_match, 1u) == TRI_UNDECIDABLE);
    }
}

/* ---------- 名称表 ---------- */

static void test_state_names(void)
{
    static const struct {
        lv_state    value;
        const char *name;
    } cases[] = {
        { ST_CREATED,   "CREATED" },
        { ST_LOADING,   "LOADING" },
        { ST_READY,     "READY" },
        { ST_RUNNING,   "RUNNING" },
        { ST_DRAINING,  "DRAINING" },
        { ST_DRAINED,   "DRAINED" },
        { ST_FAILED,    "FAILED" },
        { ST_DESTROYED, "DESTROYED" }
    };
    size_t n = sizeof cases / sizeof cases[0];
    size_t i;
    size_t j;

    for (i = 0u; i < n; ++i) {
        const char *name = lv_state_name(cases[i].value);
        CHECK_TRUE(name != NULL);
        CHECK_TRUE(strcmp(name, cases[i].name) == 0);
        CHECK_TRUE(strcmp(name, lv_state_name(cases[i].value)) == 0); /* 稳定 */
    }
    for (i = 0u; i < n; ++i) {
        for (j = i + 1u; j < n; ++j) {
            CHECK_TRUE(strcmp(lv_state_name(cases[i].value),
                              lv_state_name(cases[j].value)) != 0);
        }
    }
    /* 闭集外造型：稳定哨兵串，非 NULL、不冒名八态之一 */
    {
        static const int out_of_set[] = { ST__COUNT, 9, 99, -1 };
        size_t m = sizeof out_of_set / sizeof out_of_set[0];
        size_t k;

        for (k = 0u; k < m; ++k) {
            const char *name = lv_state_name((lv_state)out_of_set[k]);
            CHECK_TRUE(name != NULL);
            CHECK_TRUE(strcmp(name, "INVALID_STATE") == 0);
            for (i = 0u; i < n; ++i) {
                CHECK_TRUE(strcmp(name, cases[i].name) != 0);
            }
        }
    }
}

static void test_end_kind_names(void)
{
    CHECK_TRUE(strcmp(lv_end_kind_name(END_RELEASE), "END_RELEASE") == 0);
    CHECK_TRUE(strcmp(lv_end_kind_name(END_TRANSFER), "END_TRANSFER") == 0);
    CHECK_TRUE(strcmp(lv_end_kind_name(END_POOL), "END_POOL") == 0);
    /* 三者两两不同 */
    CHECK_TRUE(strcmp(lv_end_kind_name(END_RELEASE), lv_end_kind_name(END_TRANSFER)) != 0);
    CHECK_TRUE(strcmp(lv_end_kind_name(END_RELEASE), lv_end_kind_name(END_POOL)) != 0);
    CHECK_TRUE(strcmp(lv_end_kind_name(END_TRANSFER), lv_end_kind_name(END_POOL)) != 0);
    /* 闭集外造型：稳定哨兵串，非 NULL、不冒名三值之一 */
    {
        static const int out_of_set[] = { END__COUNT, 3, 99, -1 };
        size_t m = sizeof out_of_set / sizeof out_of_set[0];
        size_t k;

        for (k = 0u; k < m; ++k) {
            const char *name = lv_end_kind_name((lv_end_kind)out_of_set[k]);
            CHECK_TRUE(name != NULL);
            CHECK_TRUE(strcmp(name, "INVALID_END_KIND") == 0);
            CHECK_TRUE(strcmp(name, "END_RELEASE") != 0);
            CHECK_TRUE(strcmp(name, "END_TRANSFER") != 0);
            CHECK_TRUE(strcmp(name, "END_POOL") != 0);
        }
    }
}

/* ---------- 负例主张的抗体（证明负例不是恒真断言） ---------- */

static void test_required_negative_expectations_are_false(void)
{
    lv_registry *r;
    lv_state st = ST__COUNT;

    /* neg_registry_illegal_transition：CREATED->RUNNING 被接受 */
    r = make_registry(4u);
    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "n", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_transition(r, "n", ST_RUNNING) != LV_OK);

    /* neg_registry_terminal_revive：终止态出发返回的不是 E_DESTROYED */
    CHECK_TRUE(lv_reg_insert(r, "d", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "d", ST_DESTROYED));
    CHECK_TRUE(lv_reg_transition(r, "d", ST_READY) == E_DESTROYED);
    CHECK_TRUE(lv_reg_insert(r, "f", 1u) == LV_OK);
    CHECK_TRUE(drive_to(r, "f", ST_FAILED));
    CHECK_TRUE(lv_reg_transition(r, "f", ST_RUNNING) == E_DESTROYED);
    CHECK_TRUE(lv_reg_transition(r, "f", ST_FAILED) == E_DESTROYED); /* 自转移不是复活 */

    /* neg_registry_capacity_ceiling：超过 0xFFFFF 被接受 */
    lv_arena_reset(g_arena);
    CHECK_TRUE(lv_reg_create(g_arena, 0xFFFFFu + 1u) == NULL);

    /* neg_registry_duplicate_id：同 id 重复登记被接受 */
    r = make_registry(4u);
    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "dup", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_insert(r, "dup", 2u) != LV_OK);

    /* neg_registry_type_zero：type==0 被接受 */
    CHECK_TRUE(lv_reg_insert(r, "zero", 0u) != LV_OK);

    /* neg_registry_capacity_full：容量满仍被接受 */
    {
        lv_registry *full = make_registry(1u);
        CHECK_TRUE(full != NULL);
        CHECK_TRUE(lv_reg_insert(full, "only", 1u) == LV_OK);
        CHECK_TRUE(lv_reg_insert(full, "extra", 1u) != LV_OK);
    }

    /* neg_registry_active_count：CREATED 被计入可服务数 */
    r = make_registry(4u);
    CHECK_TRUE(r != NULL);
    CHECK_TRUE(lv_reg_insert(r, "c", 1u) == LV_OK);
    CHECK_TRUE(lv_reg_active_count(r) != 1u);

    /* neg_registry_id_too_long：64 字符 id 被接受 */
    {
        char id64[128];
        make_id(id64, 64u);
        CHECK_TRUE(lv_reg_insert(r, id64, 1u) != LV_OK);
    }

    /* neg_registry_end_invalid_kind：非法 kind 被接受 */
    {
        lv_end_record rec;
        CHECK_TRUE(lv_reg_insert(r, "e", 1u) == LV_OK);
        (void)memset(&rec, 0, sizeof rec);
        CHECK_TRUE(lv_reg_end(r, "e", END__COUNT, &rec) != LV_OK);
    }

    /* neg_registry_end_recoverable：END_RELEASE 被标为可恢复 / END_POOL 不可恢复 */
    {
        lv_end_record rec;
        r = make_registry(4u);
        CHECK_TRUE(r != NULL);
        CHECK_TRUE(lv_reg_insert(r, "rel", 1u) == LV_OK);
        CHECK_TRUE(lv_reg_end(r, "rel", END_RELEASE, &rec) == LV_OK);
        CHECK_TRUE(!rec.recoverable);
        CHECK_TRUE(lv_reg_insert(r, "pool", 1u) == LV_OK);
        CHECK_TRUE(lv_reg_end(r, "pool", END_POOL, &rec) == LV_OK);
        CHECK_TRUE(rec.recoverable);
    }

    /* neg_registry_end_unregisters：END 后 id 仍被登记 */
    {
        lv_end_record rec;
        r = make_registry(4u);
        CHECK_TRUE(r != NULL);
        CHECK_TRUE(lv_reg_insert(r, "gone", 1u) == LV_OK);
        CHECK_TRUE(lv_reg_end(r, "gone", END_RELEASE, &rec) == LV_OK);
        CHECK_TRUE(lv_reg_lookup(r, "gone", &st, NULL) != LV_OK);
    }

    /* neg_registry_empty_protocols：空协议集被判 PROBLEM（降格） */
    {
        lv_module_group *mg = make_group("empty");
        static const char *const impls[] = { "proto.a" };

        CHECK_TRUE(mg != NULL);
        CHECK_TRUE(lv_mg_classify(mg, impls, 1u) != TRI_PROBLEM);
        CHECK_TRUE(lv_mg_classify(mg, impls, 1u) == TRI_UNDECIDABLE);
    }

    /* neg_registry_classify_false_legal：无交集被判 LEGAL */
    {
        lv_module_group *mg = make_group("m");
        static const char *const no_match[] = { "proto.zzz" };

        CHECK_TRUE(mg != NULL);
        CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
        CHECK_TRUE(lv_mg_classify(mg, no_match, 1u) != TRI_LEGAL);
    }

    /* neg_registry_classify_missing_input：NULL implements（n>0）被判 PROBLEM */
    {
        lv_module_group *mg = make_group("m");

        CHECK_TRUE(mg != NULL);
        CHECK_TRUE(lv_mg_add_protocol(mg, "proto.a") == LV_OK);
        CHECK_TRUE(lv_mg_classify(mg, NULL, 3u) != TRI_PROBLEM);
    }

    /* neg_registry_mg_duplicate_protocol：重复协议被接受 */
    {
        lv_module_group *mg = make_group("m");

        CHECK_TRUE(mg != NULL);
        CHECK_TRUE(lv_mg_add_protocol(mg, "p") == LV_OK);
        CHECK_TRUE(lv_mg_add_protocol(mg, "p") != LV_OK);
    }

    /* neg_registry_mg_protocol_overflow：第 65 条协议被接受 */
    {
        lv_module_group *mg = make_group("m");
        char pid[32];
        uint32_t i;

        CHECK_TRUE(mg != NULL);
        for (i = 0u; i < 64u; ++i) {
            (void)snprintf(pid, sizeof pid, "proto.%u", (unsigned)i);
            CHECK_TRUE(lv_mg_add_protocol(mg, pid) == LV_OK);
        }
        CHECK_TRUE(lv_mg_add_protocol(mg, "proto.64") != LV_OK);
    }

    /* neg_registry_state_name_aliasing：闭集外状态冒名为某个合法名 */
    {
        static const char *const valid[] = { "CREATED", "LOADING", "READY", "RUNNING",
                                             "DRAINING", "DRAINED", "FAILED",
                                             "DESTROYED" };
        const char *name = lv_state_name((lv_state)99);
        size_t i;

        CHECK_TRUE(name != NULL);
        for (i = 0u; i < 8u; ++i) {
            CHECK_TRUE(strcmp(name, valid[i]) != 0);
        }
    }
}


/* ======================================================================
 * T2 并发测试（D-025 分片所有权模型 / 8 分片 + 每片锁 / 方案 A 原子总数）
 *
 * 三条判据（派单「必须有的并发测试」1..3）：
 *   1. N 线程各登记 M 个不同 id -> 总数必须**精确**等于 N*M（不是"接近"）；
 *   2. N 线程对**同一 id** 竞争登记 -> **恰好 1 个成功**，其余 E_TYPE_MISMATCH；
 *   3. 并发 insert/lookup/transition/end 混合 -> 最终 active_count 与真实状态一致
 *      （方案 A 的语义：单条原子 load 的线性化点上精确）。
 *
 * 反脆弱纪律（沿用 test_sync.c / test_handle.c）：每个等待都有迭代上限，
 * 实现坏掉时报 FAIL，不挂死；测试只在主线程建/拆 registry，工作线程只调 API。
 * ====================================================================== */

#define CONC_THREADS        8u
#define CONC_IDS_PER_THREAD 100u
#define CONC_TOTAL_IDS      (CONC_THREADS * CONC_IDS_PER_THREAD)
#define CONC_SPIN_BUDGET    200000000u

/* 同时起跑的门：有上限自旋，实现坏掉时报 FAIL，不挂死。 */
static void gate_wait(const lv_atomic_u32 *go)
{
    uint32_t i;

    for (i = 0u; i < CONC_SPIN_BUDGET; ++i) {
        if (lv_a32_load(go) != 0u) {
            return;
        }
    }
}

/* 并发 id：唯一、长度 < 64。本轮实测：'r<tid>-<i>' 的 FNV-1a 低位在 8 个分片上
 * 恰好各 100 个（见 audit/report-T2.md §2），故并发测试不是"撞运气的分布"。 */
static void conc_id(char *buf, size_t cap, uint32_t tid, uint32_t i)
{
    (void)snprintf(buf, cap, "r%u-%u", (unsigned)tid, (unsigned)i);
}

/* ---------- 判据 1：N 线程各登记 M 个不同 id，总数精确 = N*M ---------- */

typedef struct {
    lv_registry   *r;
    lv_atomic_u32 *go;
    lv_atomic_u32 *failures;
    uint32_t       tid;
    uint32_t       ok; /* 仅本线程写；join 后读（无数据竞争） */
} conc_insert_arg;

static void *conc_insert_worker(void *v)
{
    conc_insert_arg *a = (conc_insert_arg *)v;
    char id[32];
    uint32_t i;

    gate_wait(a->go);
    for (i = 0u; i < CONC_IDS_PER_THREAD; ++i) {
        conc_id(id, sizeof id, a->tid, i);
        if (lv_reg_insert(a->r, id, a->tid + 1u) == LV_OK) {
            a->ok += 1u;
        } else {
            (void)lv_a32_add(a->failures, 1u);
        }
    }
    return NULL;
}

static void test_reg_concurrent_insert_exact_total(void)
{
    pthread_t t[CONC_THREADS];
    conc_insert_arg args[CONC_THREADS];
    lv_atomic_u32 go;
    lv_atomic_u32 failures;
    lv_registry *r;
    uint32_t made = 0u;
    uint32_t ok_total = 0u;
    uint32_t missing = 0u;
    uint32_t i;

    lv_arena_reset(g_arena);
    /* 容量取**精确总数**：既不许少登记，也不许超额登记（两个方向都由精确断言钉住）。 */
    r = lv_reg_create(g_arena, CONC_TOTAL_IDS);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&failures, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].r = r;
        args[i].go = &go;
        args[i].failures = &failures;
        args[i].tid = i;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, conc_insert_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_TRUE(made == CONC_THREADS);
    lv_a32_store(&go, 1u); /* 同时起跑 */
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    for (i = 0u; i < CONC_THREADS; ++i) {
        CHECK_U32_EQ(args[i].ok, CONC_IDS_PER_THREAD);
        ok_total += args[i].ok;
    }
    /* 精确判据：成功数 = 800（一条不多、一条不少） */
    CHECK_U32_EQ(ok_total, CONC_TOTAL_IDS);
    CHECK_U32_EQ(lv_a32_load(&failures), 0u);
    CHECK_U32_EQ(lv_reg_active_count(r), 0u); /* 全部 CREATED，都不是可服务态 */

    /* 逐条复核：800 个 id 全部可查（登记项没有互相覆盖/丢失） */
    for (i = 0u; i < CONC_THREADS; ++i) {
        uint32_t k;

        for (k = 0u; k < CONC_IDS_PER_THREAD; ++k) {
            char id[32];

            conc_id(id, sizeof id, i, k);
            if (lv_reg_lookup(r, id, NULL, NULL) != LV_OK) {
                missing += 1u;
            }
        }
    }
    CHECK_U32_EQ(missing, 0u);

    /* 容量精确：再登记一个必须 E_ARENA_FULL（不是假满，也不是超额接受） */
    CHECK_ERR_EQ(lv_reg_insert(r, "overflow-probe", 1u), E_ARENA_FULL);
    /* 释放一个槽位后必须能**跨分片**复用它：新 id 的哈希分片通常与旧 id 不同，
     * 只有"全局槽位供给"才能让这次登记成功（分片各留空闲链会在这里假满）。 */
    {
        lv_end_record rec;

        CHECK_ERR_EQ(lv_reg_end(r, "r0-0", END_RELEASE, &rec), LV_OK);
        CHECK_ERR_EQ(lv_reg_insert(r, "overflow-probe", 1u), LV_OK);
        CHECK_ERR_EQ(lv_reg_insert(r, "overflow-probe-2", 1u), E_ARENA_FULL);
    }
}

/* ---------- 判据 2：N 线程对同一 id 竞争登记，恰好 1 个成功 ---------- */

#define CONC_RACE_ROUNDS 25u

typedef struct {
    lv_registry   *r;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *mismatch;
    lv_atomic_u32 *failures;
    const char    *id;
    uint32_t       tid;
    lv_err         result; /* 仅本线程写；join 后读 */
} conc_race_arg;

static void *conc_race_worker(void *v)
{
    conc_race_arg *a = (conc_race_arg *)v;
    lv_err e;

    gate_wait(a->go);
    e = lv_reg_insert(a->r, a->id, a->tid + 1u);
    a->result = e;
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else if (e == E_TYPE_MISMATCH) {
        (void)lv_a32_add(a->mismatch, 1u);
    } else {
        (void)lv_a32_add(a->failures, 1u);
    }
    return NULL;
}

static void test_reg_concurrent_same_id_exactly_one_winner(void)
{
    uint32_t round;

    for (round = 0u; round < CONC_RACE_ROUNDS; ++round) {
        pthread_t t[CONC_THREADS];
        conc_race_arg args[CONC_THREADS];
        lv_atomic_u32 go;
        lv_atomic_u32 ok;
        lv_atomic_u32 mismatch;
        lv_atomic_u32 failures;
        lv_registry *r;
        char id[32];
        lv_state st = ST__COUNT;
        uint32_t ty = 0u;
        uint32_t made = 0u;
        uint32_t winner = UINT32_MAX;
        uint32_t i;

        lv_arena_reset(g_arena);
        r = lv_reg_create(g_arena, CONC_THREADS);
        CHECK_TRUE(r != NULL);
        if (r == NULL) {
            return;
        }
        (void)snprintf(id, sizeof id, "race-%u", (unsigned)round);
        lv_a32_init(&go, 0u);
        lv_a32_init(&ok, 0u);
        lv_a32_init(&mismatch, 0u);
        lv_a32_init(&failures, 0u);
        (void)memset(args, 0, sizeof args);
        for (i = 0u; i < CONC_THREADS; ++i) {
            args[i].r = r;
            args[i].go = &go;
            args[i].ok = &ok;
            args[i].mismatch = &mismatch;
            args[i].failures = &failures;
            args[i].id = id;
            args[i].tid = i;
            args[i].result = E_INTERNAL;
        }
        for (i = 0u; i < CONC_THREADS; ++i) {
            if (pthread_create(&t[i], NULL, conc_race_worker, &args[i]) != 0) {
                break;
            }
            made += 1u;
        }
        CHECK_TRUE(made == CONC_THREADS);
        lv_a32_store(&go, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(t[i], NULL);
        }

        /* 精确判据：恰好 1 个 LV_OK、7 个 E_TYPE_MISMATCH、0 个其它错误 */
        CHECK_U32_EQ(lv_a32_load(&ok), 1u);
        CHECK_U32_EQ(lv_a32_load(&mismatch), CONC_THREADS - 1u);
        CHECK_U32_EQ(lv_a32_load(&failures), 0u);
        for (i = 0u; i < CONC_THREADS; ++i) {
            if (args[i].result == LV_OK) {
                CHECK_TRUE(winner == UINT32_MAX); /* 至多一个赢家 */
                winner = i;
            }
        }
        CHECK_TRUE(winner != UINT32_MAX);
        /* 赢家的 type 必须被登记表保留（输家不得覆盖赢家的登记项） */
        if (winner != UINT32_MAX) {
            CHECK_ERR_EQ(lv_reg_lookup(r, id, &st, &ty), LV_OK);
            CHECK_STATE_EQ(st, ST_CREATED);
            CHECK_U32_EQ(ty, winner + 1u);
        }
        CHECK_U32_EQ(lv_reg_active_count(r), 0u);
    }
}

/* ---------- 判据 3：并发混合操作后 active_count 与真实状态一致 ---------- */

/* 每线程 200 个 id（48 -> 200 是在变异测试里逼出来的：非原子 active 计数的丢更新窗口
 * 只有几条指令宽，144 次"进入可服务态"只能 4/5 撞出错误；600 次后稳定撞出。
 * 这是"判别力优先于跑得快"，与 report-T1b §3 对 M2 的处置同法）。 */
#define MIX_PER_THREAD 200u
#define MIX_TOTAL      (CONC_THREADS * MIX_PER_THREAD)
#define MIX_ACTIVE_PER_THREAD 75u /* 见下 mix_expect：mode1 的 50 个 + mode2 保留的 25 个 */
#define MIX_ACTIVE_TOTAL (CONC_THREADS * MIX_ACTIVE_PER_THREAD)
#define MIX_ENDED_PER_THREAD 25u /* mode2 中 (i/4)%2==0 的 25 个被 END 移除 */

/* 本线程第 i 个 id 在全部操作后的期望：(是否存在, 状态)。
 *   模式 0（i%4==0）：CREATED->LOADING->READY->RUNNING->DRAINING->DRAINED（存在、不可服务）
 *   模式 1（i%4==1）：...->READY->RUNNING（存在、可服务）
 *   模式 2（i%4==2）：...->READY；其中 (i/4)%2==0 的 25 个被 END 移除（不存在），其余 25 个可服务
 *   模式 3（i%4==3）：CREATED->LOADING->FAILED（存在、不可服务） */
static void mix_expect(uint32_t i, bool *present_out, lv_state *state_out)
{
    uint32_t mode = i % 4u;

    if (mode == 0u) {
        *present_out = true;
        *state_out = ST_DRAINED;
    } else if (mode == 1u) {
        *present_out = true;
        *state_out = ST_RUNNING;
    } else if (mode == 2u) {
        *present_out = ((i / 4u) % 2u) != 0u;
        *state_out = ST_READY;
    } else {
        *present_out = true;
        *state_out = ST_FAILED;
    }
}

typedef struct {
    lv_registry   *r;
    lv_atomic_u32 *go;
    lv_atomic_u32 *failures;
    uint32_t       tid;
    uint32_t       active; /* 本线程最终可服务实例数；join 后读 */
} conc_mix_arg;

static void mix_fail(lv_atomic_u32 *failures)
{
    (void)lv_a32_add(failures, 1u);
}

static void *conc_mix_worker(void *v)
{
    conc_mix_arg *a = (conc_mix_arg *)v;
    uint32_t i;

    gate_wait(a->go);
    for (i = 0u; i < MIX_PER_THREAD; ++i) {
        char id[32];
        uint32_t mode = i % 4u;
        lv_state st = ST__COUNT;
        bool present = false;
        lv_state expect_st = ST__COUNT;

        conc_id(id, sizeof id, a->tid, i);
        if (lv_reg_insert(a->r, id, 1u) != LV_OK) {
            mix_fail(a->failures);
            continue;
        }
        /* 并发 lookup：别的线程在别处 insert/end，本 id 只有本线程操作 -> 结果确定 */
        if (lv_reg_lookup(a->r, id, &st, NULL) != LV_OK || st != ST_CREATED) {
            mix_fail(a->failures);
        }
        if (mode == 3u) {
            if (lv_reg_transition(a->r, id, ST_LOADING) != LV_OK ||
                lv_reg_transition(a->r, id, ST_FAILED) != LV_OK) {
                mix_fail(a->failures);
            }
        } else {
            if (lv_reg_transition(a->r, id, ST_LOADING) != LV_OK ||
                lv_reg_transition(a->r, id, ST_READY) != LV_OK) {
                mix_fail(a->failures);
            }
            if (mode == 0u) {
                if (lv_reg_transition(a->r, id, ST_RUNNING) != LV_OK ||
                    lv_reg_transition(a->r, id, ST_DRAINING) != LV_OK ||
                    lv_reg_transition(a->r, id, ST_DRAINED) != LV_OK) {
                    mix_fail(a->failures);
                }
            } else if (mode == 1u) {
                if (lv_reg_transition(a->r, id, ST_RUNNING) != LV_OK) {
                    mix_fail(a->failures);
                }
            } else { /* mode 2：一半 END 掉（与 insert 并发地删登记项） */
                if (((i / 4u) % 2u) == 0u) {
                    lv_end_record rec;

                    if (lv_reg_end(a->r, id, END_RELEASE, &rec) != LV_OK) {
                        mix_fail(a->failures);
                    }
                }
            }
        }
        mix_expect(i, &present, &expect_st);
        if (present) {
            if (lv_reg_lookup(a->r, id, &st, NULL) != LV_OK || st != expect_st) {
                mix_fail(a->failures);
            }
            if (expect_st == ST_READY || expect_st == ST_RUNNING) {
                a->active += 1u;
            }
        } else if (lv_reg_lookup(a->r, id, NULL, NULL) != E_STALE_HANDLE) {
            mix_fail(a->failures);
        }
    }
    return NULL;
}

static void test_reg_concurrent_mixed_active_truth(void)
{
    pthread_t t[CONC_THREADS];
    conc_mix_arg args[CONC_THREADS];
    lv_atomic_u32 go;
    lv_atomic_u32 failures;
    lv_registry *r;
    uint32_t made = 0u;
    uint32_t expected_active = 0u;
    uint32_t present = 0u;
    uint32_t active_scan = 0u;
    uint32_t mismatches = 0u;
    uint32_t i;

    lv_arena_reset(g_arena);
    r = lv_reg_create(g_arena, MIX_TOTAL);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&failures, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].r = r;
        args[i].go = &go;
        args[i].failures = &failures;
        args[i].tid = i;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, conc_mix_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_TRUE(made == CONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    CHECK_U32_EQ(lv_a32_load(&failures), 0u);
    for (i = 0u; i < CONC_THREADS; ++i) {
        CHECK_U32_EQ(args[i].active, MIX_ACTIVE_PER_THREAD);
        expected_active += args[i].active;
    }
    /* 判据（方案 A 语义）：并发混合操作结束后，active_count 必须等于真实可服务数 */
    CHECK_U32_EQ(expected_active, MIX_ACTIVE_TOTAL);
    CHECK_U32_EQ(lv_reg_active_count(r), expected_active);

    /* 真值扫描：用公共 lookup 逐条复核（期望表 mix_expect 与实现无关，来自设计） */
    for (i = 0u; i < CONC_THREADS; ++i) {
        uint32_t k;

        for (k = 0u; k < MIX_PER_THREAD; ++k) {
            char id[32];
            bool expect_present = false;
            lv_state expect_st = ST__COUNT;
            lv_state st = ST__COUNT;
            lv_err e;

            conc_id(id, sizeof id, i, k);
            mix_expect(k, &expect_present, &expect_st);
            e = lv_reg_lookup(r, id, &st, NULL);
            if (expect_present) {
                if (e != LV_OK || st != expect_st) {
                    mismatches += 1u;
                } else {
                    present += 1u;
                    if (expect_st == ST_READY || expect_st == ST_RUNNING) {
                        active_scan += 1u;
                    }
                }
            } else if (e != E_STALE_HANDLE) {
                mismatches += 1u;
            }
        }
    }
    CHECK_U32_EQ(mismatches, 0u);
    CHECK_U32_EQ(present, MIX_TOTAL - CONC_THREADS * MIX_ENDED_PER_THREAD);
    /* 最终：active_count == 真实扫描值 == 设计期望值（三者一致才叫"与真实状态一致"） */
    CHECK_U32_EQ(active_scan, MIX_ACTIVE_TOTAL);
    CHECK_U32_EQ(lv_reg_active_count(r), active_scan);
}

/* ---------- main ---------- */

int main(void)
{
    g_arena = lv_arena_create(G_ARENA_BYTES);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: cannot create test arena\n");
        return 1;
    }

    test_reg_create_rejects_null_zero_and_overlimit();
    test_reg_capacity_ceiling_boundary();
    test_reg_insert_lookup_roundtrip();
    test_reg_insert_rejects_type_zero();
    test_reg_insert_rejects_duplicate_id();
    test_reg_lookup_unregistered();
    test_reg_id_length_boundary();
    test_reg_ids_are_case_sensitive();
    test_reg_empty_id_is_accepted();
    test_reg_capacity_full_and_slot_reuse();
    test_reg_lifecycle_all_64_cells();
    test_reg_lifecycle_legal_chain();
    test_reg_terminal_states_cannot_revive();
    test_reg_transition_invalid_target();
    test_reg_transition_null_and_unregistered();
    test_reg_active_count_states();
    test_reg_active_count_multiple_and_end();
    test_reg_active_count_null();
    test_reg_end_three_kinds();
    test_reg_end_from_every_state();
    test_reg_end_invalid_kind();
    test_reg_end_unregistered_and_null();
    test_reg_end_id_record_exact();
    test_reg_end_is_inverse_of_insert();
    test_reg_end_does_not_allocate();
    test_mg_create();
    test_mg_add_protocol_duplicate();
    test_mg_add_protocol_capacity_64();
    test_mg_add_protocol_null();
    test_mg_classify_empty_protocol_set_undecidable();
    test_mg_classify_legal_and_problem();
    test_mg_classify_missing_input_not_downgraded();
    test_mg_classify_no_allocation_and_deterministic();
    test_state_names();
    test_end_kind_names();
    test_reg_concurrent_insert_exact_total();
    test_reg_concurrent_same_id_exactly_one_winner();
    test_reg_concurrent_mixed_active_truth();
    test_required_negative_expectations_are_false();

    lv_arena_destroy(g_arena);

    (void)printf("unit test_registry: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}