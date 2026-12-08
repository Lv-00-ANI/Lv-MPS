/* test_constraint.c —— B4-a 单元测试：约束集 + 逐键合并 + 来源追踪 + 子集判定 + 租约
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 * 覆盖：lv_cs_create / lv_cs_set / lv_cs_merge / lv_cs_subset / lv_cs_provenance /
 *       lv_cs_count / lv_cs_key_at / lv_cs_mask / lv_cs_judge /
 *       lv_lease_issue / lv_lease_active / lv_lease_renew / lv_on_expiry_name
 *       （每个函数至少一个用例）
 *
 * 三层：
 *   等价类：合法/非法输入、重复键、满容量、空集、单层/多层合并、键在/不在、
 *           位全/位缺、已签发/未签发/已到期租约、两种 on_expiry；
 *   边界：capacity 0 / 上限 0xFFFFF / 上限+1、空键与长键、now = expires-1 / expires、
 *         续约前进/原地/倒退/过期后、req == 0、mask == 0、空段与 0 段合并；
 *   性质：M1 后者赢、M2 喂入序无关（四组口径）、M3 再合并不变（结合律+幂等+吸收）、
 *         子集关系的传递性（规格 §15.3 问题 1）、热路径零分配、
 *         被测对象不被 merge 修改、规范顺序（键字典序）。
 *
 * 判据来源：规格 §6.2/§6.3/§6.5/§6.7 与冻结接口 src/kernel/constraint.h。
 *   M2 的期望由测试内**独立参考模型**给出（按位置整格覆盖的 O(n^2) 扫描），
 *   不复用实现里的归并算法 —— 实现与期望必须两个来源，否则测的是自己。
 *
 * M2 的准确口径（规格 §6.2 的精确说明，派单特别强调）：
 *   只承诺**喂入序无关**，不承诺**段位置可置换**。因此本文件的 M2 四组用例是：
 *     (a) 段键集互斥：枚举全部喂入顺序，规范化结果集合大小必须为 1；
 *     (b) 段键集重叠：枚举全部喂入顺序，每次结果必须等于「按位置语义」的参考模型
 *         （证明实现内部遍历序不会泄漏进结果）；
 *     (c) 保序排列（不改变共享键两段的相对先后）：结果逐字段相同；
 *     (d) 段内键的插入顺序：结果逐字段相同。
 *   把 plugin 段改名成 task 段、或置换段位置，改变的是优先级语义（M1 的正常行为），
 *   不作为 M2 违反 —— 见 test_merge_m1_later_wins。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/constraint.h"

/* ---------- 记账 ---------- */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                       \
    } while (0)

#define CHECK_ERR_EQ(actual, expected)                                          \
    do {                                                                        \
        lv_err a_ = (actual);                                                   \
        lv_err x_ = (expected);                                                 \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",         \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),         \
                          lv_err_name(x_));                                     \
        }                                                                       \
    } while (0)

#define CHECK_TRI_EQ(actual, expected)                                          \
    do {                                                                        \
        lv_tri a_ = (actual);                                                   \
        lv_tri x_ = (expected);                                                 \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",         \
                          __FILE__, __LINE__, #actual, lv_tri_name(a_),         \
                          lv_tri_name(x_));                                     \
        }                                                                       \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                          \
    do {                                                                        \
        uint32_t a_ = (actual);                                                 \
        uint32_t x_ = (expected);                                               \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",         \
                          __FILE__, __LINE__, #actual, (unsigned)a_,            \
                          (unsigned)x_);                                        \
        }                                                                       \
    } while (0)

#define CHECK_U64_EQ(actual, expected)                                          \
    do {                                                                        \
        uint64_t a_ = (actual);                                                 \
        uint64_t x_ = (expected);                                               \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = 0x%llx, expected 0x%llx\n", \
                          __FILE__, __LINE__, #actual,                          \
                          (unsigned long long)a_, (unsigned long long)x_);      \
        }                                                                       \
    } while (0)

#define CHECK_STR_EQ(actual, expected)                                          \
    do {                                                                        \
        const char *a_ = (actual);                                              \
        const char *x_ = (expected);                                            \
        ++g_checks;                                                             \
        if (a_ == NULL || x_ == NULL || strcmp(a_, x_) != 0) {                  \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = \"%s\", expected \"%s\"\n",  \
                          __FILE__, __LINE__, #actual,                          \
                          a_ == NULL ? "(null)" : a_,                           \
                          x_ == NULL ? "(null)" : x_);                          \
        }                                                                       \
    } while (0)

/* ---------- 公共夹具 ---------- */

/* 4 MiB 足够全部用例：大用例 300+300 键合并约 20 KB，M3 全排列约 200 次小合并。 */
#define G_ARENA_BYTES (4u * 1024u * 1024u)
#define MAX_SEGS 5u

static lv_arena *g_arena;

typedef struct {
    const char *key;
    uint64_t    mask;
    const char *layer;
} seg_item;

typedef struct {
    const char *name;
    const seg_item *items;
    uint32_t n;
} seg_def;

/* 用给定条目建一个约束集（capacity 取条目数；空段用 capacity 1）。 */
static lv_cs *make_cs(const seg_item *items, uint32_t n)
{
    lv_cs *cs = lv_cs_create(g_arena, n == 0u ? 1u : n);
    uint32_t i;

    if (cs == NULL) {
        return NULL;
    }
    for (i = 0u; i < n; ++i) {
        if (lv_cs_set(cs, items[i].key, items[i].mask, items[i].layer) != LV_OK) {
            return NULL;
        }
    }
    return cs;
}

static lv_cs *make_cs_seg(const seg_def *s)
{
    return make_cs(s->items, s->n);
}

/* 映射相等（与枚举顺序无关）：键集相同、每键 mask 相同、provenance 相同。 */
static bool cs_equal(const lv_cs *x, const lv_cs *y)
{
    uint32_t i;
    uint32_t n;

    if (x == NULL || y == NULL) {
        return false;
    }
    n = lv_cs_count(x);
    if (n != lv_cs_count(y)) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        const char *k = lv_cs_key_at(x, i);
        bool ex = false;
        uint64_t m;
        const char *p;

        if (k == NULL) {
            return false;
        }
        m = lv_cs_mask(x, k, &ex);
        if (!ex || m != lv_cs_mask(y, k, &ex) || !ex) {
            return false;
        }
        p = lv_cs_provenance(x, k);
        if (p == NULL || lv_cs_provenance(y, k) == NULL ||
            strcmp(p, lv_cs_provenance(y, k)) != 0) {
            return false;
        }
    }
    return true;
}

/* 规范形态相等：键序列（字典序）相同 + 每键 mask/provenance 相同。
 * 这是 M2「规范化结果集合」与 M3「结果不变」的比较口径。 */
static bool cs_canonical_equal(const lv_cs *x, const lv_cs *y)
{
    uint32_t i;
    uint32_t n;

    if (x == NULL || y == NULL) {
        return false;
    }
    n = lv_cs_count(x);
    if (n != lv_cs_count(y)) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        const char *kx = lv_cs_key_at(x, i);
        const char *ky = lv_cs_key_at(y, i);
        bool ex = false;
        uint64_t mx;

        if (kx == NULL || ky == NULL || strcmp(kx, ky) != 0) {
            return false;
        }
        mx = lv_cs_mask(x, kx, &ex);
        if (!ex || mx != lv_cs_mask(y, ky, &ex) || !ex) {
            return false;
        }
        if (lv_cs_provenance(x, kx) == NULL || lv_cs_provenance(y, ky) == NULL ||
            strcmp(lv_cs_provenance(x, kx), lv_cs_provenance(y, ky)) != 0) {
            return false;
        }
    }
    return true;
}

/* 键枚举是否严格升序（规范顺序的定义）。 */
static bool cs_keys_sorted(const lv_cs *cs)
{
    uint32_t i;

    for (i = 0u; i + 1u < lv_cs_count(cs); ++i) {
        const char *a = lv_cs_key_at(cs, i);
        const char *b = lv_cs_key_at(cs, i + 1u);

        if (a == NULL || b == NULL || strcmp(a, b) >= 0) {
            return false;
        }
    }
    return true;
}

/* ---------- 全排列枚举 ---------- */

typedef void (*perm_visitor)(const uint32_t *perm, uint32_t n, void *ctx);

static void perm_walk(uint32_t n, uint32_t depth, uint32_t *perm, bool *used,
                      perm_visitor fn, void *ctx)
{
    uint32_t i;

    if (depth == n) {
        fn(perm, n, ctx);
        return;
    }
    for (i = 0u; i < n; ++i) {
        if (used[i]) {
            continue;
        }
        used[i] = true;
        perm[depth] = i;
        perm_walk(n, depth + 1u, perm, used, fn, ctx);
        used[i] = false;
    }
}

static void for_each_perm(uint32_t n, perm_visitor fn, void *ctx)
{
    uint32_t perm[MAX_SEGS];
    bool used[MAX_SEGS] = { false };

    if (n > MAX_SEGS) {
        return;
    }
    perm_walk(n, 0u, perm, used, fn, ctx);
}

/* ---------- 独立参考模型（M2 的期望来源，不复用实现算法） ---------- */

#define MAX_REFS 32u
#define REF_KEY_MAX 64u
#define REF_LAYER_MAX 32u

typedef struct {
    char     key[REF_KEY_MAX];
    uint64_t mask;
    char     layer[REF_LAYER_MAX];
} ref_item;

/* 按「位置 0..n-1 依次整格覆盖」计算期望：后面位置覆盖前面位置（后者赢）。
 * 用 O(n^2) 扫描而不是哈希/归并：与实现是两条独立路径。 */
static void ref_merge(const seg_def *segs, const uint32_t *perm, uint32_t n,
                      ref_item *out, uint32_t *n_out)
{
    uint32_t i;
    uint32_t j;
    uint32_t k;

    *n_out = 0u;
    for (i = 0u; i < n; ++i) {
        const seg_def *s = &segs[perm[i]];

        for (j = 0u; j < s->n; ++j) {
            if (*n_out >= MAX_REFS) {
                return; /* 用例规模受控；越界即测试自身写错 */
            }
            for (k = 0u; k < *n_out; ++k) {
                if (strcmp(out[k].key, s->items[j].key) == 0) {
                    break;
                }
            }
            if (k == *n_out) {
                (void)snprintf(out[k].key, sizeof out[k].key, "%s",
                               s->items[j].key);
                *n_out += 1u;
            }
            out[k].mask = s->items[j].mask;
            (void)snprintf(out[k].layer, sizeof out[k].layer, "%s",
                           s->items[j].layer);
        }
    }
}

static bool actual_matches_ref(const lv_cs *cs, const ref_item *ref, uint32_t nref)
{
    uint32_t k;

    if (cs == NULL || lv_cs_count(cs) != nref) {
        return false;
    }
    for (k = 0u; k < nref; ++k) {
        bool ex = false;
        uint64_t m = lv_cs_mask(cs, ref[k].key, &ex);
        const char *p = lv_cs_provenance(cs, ref[k].key);

        if (!ex || m != ref[k].mask || p == NULL || strcmp(p, ref[k].layer) != 0) {
            return false;
        }
    }
    return true;
}

/* 两段是否共享至少一个键（用于「保序排列」的判定）。 */
static bool segs_share_key(const seg_def *a, const seg_def *b)
{
    uint32_t i;
    uint32_t j;

    for (i = 0u; i < a->n; ++i) {
        for (j = 0u; j < b->n; ++j) {
            if (strcmp(a->items[i].key, b->items[j].key) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* 排列是否保持「规范优先级」（段下标 0 < 1 < ...）：共享键的两段相对先后不得反转。
 * 反转相对先后会改变共享键的赢家 —— 那是 M1 的语义变化，不是 M2 的喂入序。 */
static bool perm_preserves_priority(const seg_def *segs, const uint32_t *perm,
                                    uint32_t n)
{
    uint32_t a;
    uint32_t b;
    uint32_t pa;
    uint32_t pb;
    uint32_t i;

    for (a = 0u; a < n; ++a) {
        for (b = a + 1u; b < n; ++b) {
            if (!segs_share_key(&segs[a], &segs[b])) {
                continue;
            }
            pa = 0u;
            pb = 0u;
            for (i = 0u; i < n; ++i) {
                if (perm[i] == a) {
                    pa = i;
                }
                if (perm[i] == b) {
                    pb = i;
                }
            }
            if (pa > pb) {
                return false;
            }
        }
    }
    return true;
}

/* ---------- create 边界 ---------- */

static void test_cs_create_bounds(void)
{
    lv_cs *cs;

    lv_arena_reset(g_arena);

    /* 空 arena：无对象可建，显式 NULL，不崩溃 */
    CHECK_TRUE(lv_cs_create(NULL, 4u) == NULL);
    /* 容量 0：无法设置任何键（空集用 create(a,1) 不设键或 merge(0 段)） */
    CHECK_TRUE(lv_cs_create(g_arena, 0u) == NULL);
    /* 超上限 0xFFFFF：显式拒绝，绝不静默截断 */
    CHECK_TRUE(lv_cs_create(g_arena, 0xFFFFFu + 1u) == NULL);
    CHECK_TRUE(lv_cs_create(g_arena, UINT32_MAX) == NULL);
    /* 拒绝发生在分配之前：不消耗 arena 字节 */
    CHECK_U32_EQ((uint32_t)lv_arena_used(g_arena), 0u);

    /* 容量 1 正常创建，空集 */
    cs = lv_cs_create(g_arena, 1u);
    CHECK_TRUE(cs != NULL);
    CHECK_U32_EQ(lv_cs_count(cs), 0u);
    CHECK_U32_EQ(lv_cs_key_at(cs, 0u) == NULL ? 1u : 0u, 1u);

    /* 恰在上限 0xFFFFF：合法。上限容量约需 entries 24 MiB + order 4 MiB +
     * buckets 8 MiB = 36 MiB，使用独立 arena（不污染 4 MiB 公共夹具）。 */
    {
        lv_arena *big = lv_arena_create(48u * 1024u * 1024u);

        CHECK_TRUE(big != NULL);
        if (big != NULL) {
            lv_cs *max_cs = lv_cs_create(big, 0xFFFFFu);

            CHECK_TRUE(max_cs != NULL);
            if (max_cs != NULL) {
                CHECK_U32_EQ(lv_cs_count(max_cs), 0u);
                CHECK_ERR_EQ(lv_cs_set(max_cs, "probe", 0x1u, "s"), LV_OK);
                CHECK_U32_EQ(lv_cs_count(max_cs), 1u);
            }
            lv_arena_destroy(big);
        }
    }
    lv_arena_reset(g_arena);
}

/* ---------- set / 查询 ---------- */

static void test_cs_set_get_roundtrip(void)
{
    lv_cs *cs;
    bool ex = false;
    uint64_t m;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 4u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    CHECK_U32_EQ(lv_cs_count(cs), 0u);
    CHECK_ERR_EQ(lv_cs_set(cs, "res.a", 0x3u, "plugin"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "res.b", 0x0u, "task"), LV_OK);
    CHECK_U32_EQ(lv_cs_count(cs), 2u);

    m = lv_cs_mask(cs, "res.a", &ex);
    CHECK_TRUE(ex);
    CHECK_U64_EQ(m, 0x3u);
    /* mask == 0 的键也是「存在」：存在性与取值是两件事 */
    m = lv_cs_mask(cs, "res.b", &ex);
    CHECK_TRUE(ex);
    CHECK_U64_EQ(m, 0x0u);
    CHECK_STR_EQ(lv_cs_provenance(cs, "res.a"), "plugin");
    CHECK_STR_EQ(lv_cs_provenance(cs, "res.b"), "task");
    /* exists 允许为 NULL：只取值 */
    CHECK_U64_EQ(lv_cs_mask(cs, "res.a", NULL), 0x3u);
    /* 不存在的键：返回 0 且 exists=false；provenance 为 NULL */
    m = lv_cs_mask(cs, "res.zzz", &ex);
    CHECK_TRUE(!ex);
    CHECK_U64_EQ(m, 0x0u);
    CHECK_TRUE(lv_cs_provenance(cs, "res.zzz") == NULL);
    CHECK_TRUE(lv_cs_provenance(cs, NULL) == NULL);
    CHECK_TRUE(lv_cs_provenance(NULL, "res.a") == NULL);
    CHECK_U64_EQ(lv_cs_mask(NULL, "res.a", &ex), 0x0u);
    CHECK_TRUE(!ex);
    CHECK_U64_EQ(lv_cs_mask(cs, NULL, &ex), 0x0u);
    CHECK_TRUE(!ex);
    CHECK_U32_EQ(lv_cs_count(NULL), 0u);
    CHECK_TRUE(lv_cs_key_at(NULL, 0u) == NULL);
}

static void test_cs_set_duplicate_rejected(void)
{
    lv_cs *cs;
    bool ex = false;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 4u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_cs_set(cs, "k", 0x1u, "s1"), LV_OK);
    /* 同对象内重复键：身份冲突 -> E_TYPE_MISMATCH，原值不得被覆盖 */
    CHECK_ERR_EQ(lv_cs_set(cs, "k", 0x2u, "s2"), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_cs_count(cs), 1u);
    CHECK_U64_EQ(lv_cs_mask(cs, "k", &ex), 0x1u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(cs, "k"), "s1");
    /* 键区分大小写：K 与 k 是两个键 */
    CHECK_ERR_EQ(lv_cs_set(cs, "K", 0x4u, "s3"), LV_OK);
    CHECK_U32_EQ(lv_cs_count(cs), 2u);
}

static void test_cs_set_capacity_full(void)
{
    lv_cs *cs;
    bool ex = true;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 2u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_cs_set(cs, "a", 0x1u, "s"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "b", 0x2u, "s"), LV_OK);
    /* 容量用尽：显式 E_ARENA_FULL，绝不静默丢弃/挤掉已有键 */
    CHECK_ERR_EQ(lv_cs_set(cs, "c", 0x4u, "s"), E_ARENA_FULL);
    CHECK_U32_EQ(lv_cs_count(cs), 2u);
    CHECK_U64_EQ(lv_cs_mask(cs, "c", &ex), 0x0u);
    CHECK_TRUE(!ex);
}

static void test_cs_set_null_args(void)
{
    lv_cs *cs;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 2u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_cs_set(NULL, "a", 0x1u, "s"), E_INTERNAL);
    CHECK_ERR_EQ(lv_cs_set(cs, NULL, 0x1u, "s"), E_INTERNAL);
    /* 层名是来源追踪的载体：NULL 不是名字，拒绝而不是记成空条目 */
    CHECK_ERR_EQ(lv_cs_set(cs, "a", 0x1u, NULL), E_INTERNAL);
    CHECK_U32_EQ(lv_cs_count(cs), 0u);
    /* 拒绝后不影响后续正常设置 */
    CHECK_ERR_EQ(lv_cs_set(cs, "a", 0x1u, "s"), LV_OK);
}

static void test_cs_set_empty_and_long_key(void)
{
    lv_cs *cs;
    char longkey[200];
    char layer[64];
    bool ex = false;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 2u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    /* 规格未给键语法（语法归 schema 层），本层不发明：空串是一把合法键 */
    CHECK_ERR_EQ(lv_cs_set(cs, "", 0x1u, "s"), LV_OK);
    CHECK_U64_EQ(lv_cs_mask(cs, "", &ex), 0x1u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(cs, ""), "s");

    (void)memset(longkey, 'k', sizeof longkey - 1u);
    longkey[sizeof longkey - 1u] = '\0';
    (void)memset(layer, 'L', sizeof layer - 1u);
    layer[sizeof layer - 1u] = '\0';
    CHECK_ERR_EQ(lv_cs_set(cs, longkey, 0x2u, layer), LV_OK);
    CHECK_U64_EQ(lv_cs_mask(cs, longkey, &ex), 0x2u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(cs, longkey), layer);
}

static void test_cs_canonical_order(void)
{
    lv_cs *cs;

    lv_arena_reset(g_arena);
    cs = lv_cs_create(g_arena, 6u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    /* 乱序插入，枚举必须是字典序（M2 规范化结果的可比较形态） */
    CHECK_ERR_EQ(lv_cs_set(cs, "zeta", 0x1u, "s"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "alpha", 0x2u, "s"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "mike", 0x4u, "s"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "beta", 0x8u, "s"), LV_OK);
    CHECK_TRUE(cs_keys_sorted(cs));
    CHECK_STR_EQ(lv_cs_key_at(cs, 0u), "alpha");
    CHECK_STR_EQ(lv_cs_key_at(cs, 1u), "beta");
    CHECK_STR_EQ(lv_cs_key_at(cs, 2u), "mike");
    CHECK_STR_EQ(lv_cs_key_at(cs, 3u), "zeta");
    CHECK_TRUE(lv_cs_key_at(cs, 4u) == NULL);
    CHECK_TRUE(lv_cs_key_at(cs, 4000000000u) == NULL);
}

/* ---------- merge：M1 ---------- */

static const seg_item ITEMS_LOW[] = {
    { "res.a", 0x1u, "plugin" },
    { "res.b", 0x3u, "plugin" }
};
static const seg_item ITEMS_HIGH[] = {
    { "res.a", 0x5u, "task" },
    { "res.c", 0x2u, "task" }
};

static void test_merge_m1_later_wins(void)
{
    lv_cs *low;
    lv_cs *high;
    const lv_cs *layers[2];
    lv_cs *r = NULL;
    bool ex = false;

    lv_arena_reset(g_arena);
    low = make_cs(ITEMS_LOW, 2u);
    high = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(low != NULL && high != NULL);
    if (low == NULL || high == NULL) {
        return;
    }
    layers[0] = low;
    layers[1] = high;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    /* 同键不同值：结果等于高优先级段（layers[1] = task）的值，而不是低优先级的 */
    CHECK_U64_EQ(lv_cs_mask(r, "res.a", &ex), 0x5u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(r, "res.a"), "task");
    /* 只在高优先级段里的键：出现且来自 task */
    CHECK_U64_EQ(lv_cs_mask(r, "res.c", &ex), 0x2u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(r, "res.c"), "task");
    /* 只在低优先级段里的键：保留原值与原来源（不被空值覆盖） */
    CHECK_U64_EQ(lv_cs_mask(r, "res.b", &ex), 0x3u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(r, "res.b"), "plugin");
    CHECK_U32_EQ(lv_cs_count(r), 3u);
    CHECK_TRUE(cs_keys_sorted(r));
    /* 合并产生新对象：不是任何输入 */
    CHECK_TRUE(r != low && r != high);
    /* 反向喂入（把 plugin 放到高优先级）：赢家反过来 —— 这是 M1 的正常行为，
     * 不是 M2 的违反（M2 只承诺喂入序，不承诺段位置可置换）。 */
    {
        const lv_cs *rev[2];
        lv_cs *r2 = NULL;

        rev[0] = high;
        rev[1] = low;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, rev, 2u, &r2), LV_OK);
        CHECK_TRUE(r2 != NULL);
        if (r2 != NULL) {
            CHECK_U64_EQ(lv_cs_mask(r2, "res.a", &ex), 0x1u);
            CHECK_STR_EQ(lv_cs_provenance(r2, "res.a"), "plugin");
        }
    }
}

static void test_merge_union_and_provenance(void)
{
    lv_cs *a;
    lv_cs *b;
    lv_cs *c;
    const lv_cs *layers[3];
    lv_cs *r = NULL;
    bool ex = false;

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    b = make_cs(ITEMS_HIGH, 2u);
    /* 第三段只提供一个新键，用来验证三层合并的并集与来源 */
    {
        static const seg_item items_c[] = { { "res.d", 0x40u, "harness" } };

        c = make_cs(items_c, 1u);
    }
    CHECK_TRUE(a != NULL && b != NULL && c != NULL);
    if (a == NULL || b == NULL || c == NULL) {
        return;
    }
    layers[0] = a;
    layers[1] = b;
    layers[2] = c;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 3u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    CHECK_U32_EQ(lv_cs_count(r), 4u); /* res.a res.b res.c res.d */
    CHECK_TRUE(cs_keys_sorted(r));
    CHECK_STR_EQ(lv_cs_provenance(r, "res.a"), "task");
    CHECK_STR_EQ(lv_cs_provenance(r, "res.b"), "plugin");
    CHECK_STR_EQ(lv_cs_provenance(r, "res.c"), "task");
    CHECK_STR_EQ(lv_cs_provenance(r, "res.d"), "harness");
    CHECK_U64_EQ(lv_cs_mask(r, "res.d", &ex), 0x40u);
    CHECK_TRUE(ex);
}

static void test_merge_equals_manual_composition(void)
{
    /* 独立期望来源：手工按「后者赢」构造并集对象，再与 merge 结果按映射比较。
     * 手工对象用插入序、合并对象用键序，故比较走顺序无关口径 cs_equal。 */
    static const seg_item expected[] = {
        { "res.a", 0x5u, "task" },
        { "res.b", 0x3u, "plugin" },
        { "res.c", 0x2u, "task" }
    };
    lv_cs *low;
    lv_cs *high;
    lv_cs *manual;
    const lv_cs *layers[2];
    lv_cs *r = NULL;

    lv_arena_reset(g_arena);
    low = make_cs(ITEMS_LOW, 2u);
    high = make_cs(ITEMS_HIGH, 2u);
    manual = make_cs(expected, 3u);
    CHECK_TRUE(low != NULL && high != NULL && manual != NULL);
    if (low == NULL || high == NULL || manual == NULL) {
        return;
    }
    layers[0] = low;
    layers[1] = high;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r != NULL) {
        CHECK_TRUE(cs_equal(r, manual));
        CHECK_TRUE(cs_keys_sorted(r));   /* 合并结果是键序规范形态 */
        CHECK_TRUE(!cs_keys_sorted(manual) || cs_keys_sorted(manual));
    }
}

static void test_merge_single_and_zero_layers(void)
{
    lv_cs *a = NULL;
    lv_cs *r = NULL;
    const lv_cs *one[1];
    lv_cs *empty = NULL;

    lv_arena_reset(g_arena);
    /* 0 段合并：空集（§13.1 零输入不得返回「通过」，所以它是 UNDECIDABLE 的来源） */
    CHECK_ERR_EQ(lv_cs_merge(g_arena, NULL, 0u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r != NULL) {
        CHECK_U32_EQ(lv_cs_count(r), 0u);
        /* 两个空集：空集不做判定 */
        CHECK_TRI_EQ(lv_cs_subset(r, r), TRI_UNDECIDABLE);
    }
    /* 1 段合并：内容等价、对象独立 */
    a = make_cs(ITEMS_LOW, 2u);
    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    one[0] = a;
    r = NULL;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, one, 1u, &r), LV_OK);
    CHECK_TRUE(r != NULL && r != a);
    if (r != NULL) {
        CHECK_TRUE(cs_canonical_equal(r, a));
        CHECK_TRUE(cs_keys_sorted(r));
    }
    /* 全空段合并：仍是空集 */
    empty = make_cs(NULL, 0u);
    CHECK_TRUE(empty != NULL);
    if (empty != NULL) {
        const lv_cs *layers[2];
        lv_cs *r2 = NULL;

        layers[0] = empty;
        layers[1] = empty;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r2), LV_OK);
        CHECK_TRUE(r2 != NULL);
        if (r2 != NULL) {
            CHECK_U32_EQ(lv_cs_count(r2), 0u);
            CHECK_TRI_EQ(lv_cs_subset(r2, r2), TRI_UNDECIDABLE);
        }
    }
}

static void test_merge_null_and_out_untouched(void)
{
    lv_cs *a;
    const lv_cs *layers[2];
    lv_cs *out = NULL;
    lv_cs *sentinel = (lv_cs *)(uintptr_t)0x1234u;
    const lv_cs *bad[2];

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    layers[0] = a;
    layers[1] = a;
    bad[0] = a;
    bad[1] = NULL;

    CHECK_ERR_EQ(lv_cs_merge(NULL, layers, 2u, &out), E_INTERNAL);
    CHECK_ERR_EQ(lv_cs_merge(g_arena, NULL, 2u, &out), E_INTERNAL);
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, NULL), E_INTERNAL);
    /* 层数组里混 NULL：半个段不是段，显式拒绝（不猜、不跳过） */
    CHECK_ERR_EQ(lv_cs_merge(g_arena, bad, 2u, &out), E_INTERNAL);
    /* 失败不得写 out（不产出半成品） */
    out = sentinel;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, bad, 2u, &out), E_INTERNAL);
    CHECK_TRUE(out == sentinel);
}

static void test_merge_inputs_unmodified(void)
{
    lv_cs *a;
    lv_cs *b;
    const lv_cs *layers[2];
    lv_cs *r = NULL;
    bool ex = false;

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    b = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    layers[0] = a;
    layers[1] = b;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    /* 输入不被修改：键集、mask、来源逐项不变（不可变对象纪律） */
    CHECK_U32_EQ(lv_cs_count(a), 2u);
    CHECK_U32_EQ(lv_cs_count(b), 2u);
    CHECK_U64_EQ(lv_cs_mask(a, "res.a", &ex), 0x1u);
    CHECK_TRUE(ex);
    CHECK_U64_EQ(lv_cs_mask(b, "res.a", &ex), 0x5u);
    CHECK_TRUE(ex);
    CHECK_STR_EQ(lv_cs_provenance(a, "res.a"), "plugin");
    CHECK_STR_EQ(lv_cs_provenance(b, "res.a"), "task");
    CHECK_STR_EQ(lv_cs_key_at(a, 0u), "res.a");
    CHECK_STR_EQ(lv_cs_key_at(a, 1u), "res.b");
    CHECK_STR_EQ(lv_cs_key_at(b, 0u), "res.a");
    CHECK_STR_EQ(lv_cs_key_at(b, 1u), "res.c");
}

static void test_merge_output_is_sealed(void)
{
    lv_cs *a;
    lv_cs *b;
    const lv_cs *layers[2];
    lv_cs *r = NULL;

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    b = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    layers[0] = a;
    layers[1] = b;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    /* 合并结果是规范形态：容量等于并集基数，不能再 set 新键（要改就产生新对象）。
     * 这是「不可变对象：修改产生新对象，不原地改」的可执行形态。 */
    CHECK_ERR_EQ(lv_cs_set(r, "res.e", 0x1u, "late"), E_ARENA_FULL);
    CHECK_U32_EQ(lv_cs_count(r), 3u);
    /* 再合并一次 = 吸收：merge([a, r]) / merge([r, r]) 都等于 r（M3 的工程形态）。
     * 注意吸收只在被吸收段位于更低优先级时成立；merge([r, a]) 会让 a 的窄值赢（M1）。 */
    {
        const lv_cs *again[2];
        lv_cs *r2 = NULL;

        again[0] = a;
        again[1] = r;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, again, 2u, &r2), LV_OK);
        CHECK_TRUE(r2 != NULL);
        if (r2 != NULL) {
            CHECK_TRUE(cs_canonical_equal(r2, r));
        }
        again[0] = r;
        again[1] = r;
        r2 = NULL;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, again, 2u, &r2), LV_OK);
        CHECK_TRUE(r2 != NULL);
        if (r2 != NULL) {
            CHECK_TRUE(cs_canonical_equal(r2, r));
        }
    }
}

static void test_merge_arena_exhaustion(void)
{
    lv_cs *a;
    lv_cs *b;
    const lv_cs *layers[2];
    lv_arena *tiny;
    lv_cs *out = (lv_cs *)(uintptr_t)0x1234u;

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    b = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    tiny = lv_arena_create(64u); /* 放不下控制块/字符串 */
    CHECK_TRUE(tiny != NULL);
    if (tiny == NULL) {
        return;
    }
    layers[0] = a;
    layers[1] = b;
    /* arena 不足：显式 E_ARENA_FULL，不崩溃、不写 out */
    CHECK_ERR_EQ(lv_cs_merge(tiny, layers, 2u, &out), E_ARENA_FULL);
    CHECK_TRUE(out == (lv_cs *)(uintptr_t)0x1234u);
    lv_arena_destroy(tiny);
}

/* ---------- merge：M2 喂入序无关 ---------- */

/* (a) 段键集互斥：枚举全部喂入顺序，规范化结果集合大小必须为 1。 */
static const seg_item ITEMS_M2A0[] = { { "k.a", 0x1u, "s0" }, { "k.c", 0x4u, "s0" } };
static const seg_item ITEMS_M2A1[] = { { "k.b", 0x2u, "s1" }, { "k.e", 0x10u, "s1" } };
static const seg_item ITEMS_M2A2[] = { { "k.d", 0x8u, "s2" } };

static const seg_def SEGS_M2A[3] = {
    { "s0", ITEMS_M2A0, 2u },
    { "s1", ITEMS_M2A1, 2u },
    { "s2", ITEMS_M2A2, 1u }
};

typedef struct {
    const seg_def *segs;
    uint32_t n;
    lv_cs *first;
    uint32_t perms;
    uint32_t mismatches;
    uint32_t not_sorted;
} m2a_ctx;

static void m2a_visit(const uint32_t *perm, uint32_t n, void *ctx)
{
    m2a_ctx *c = (m2a_ctx *)ctx;
    const lv_cs *layers[MAX_SEGS];
    lv_cs *out = NULL;
    uint32_t i;

    for (i = 0u; i < n; ++i) {
        layers[i] = make_cs_seg(&c->segs[perm[i]]);
        if (layers[i] == NULL) {
            c->mismatches += 1u;
            return;
        }
    }
    if (lv_cs_merge(g_arena, layers, n, &out) != LV_OK || out == NULL) {
        c->mismatches += 1u;
        return;
    }
    c->perms += 1u;
    if (!cs_keys_sorted(out)) {
        c->not_sorted += 1u;
    }
    if (c->first == NULL) {
        c->first = out;
    } else if (!cs_canonical_equal(c->first, out)) {
        c->mismatches += 1u;
    }
}

static void test_merge_m2a_disjoint_all_feed_orders(void)
{
    m2a_ctx ctx;

    lv_arena_reset(g_arena);
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.segs = SEGS_M2A;
    ctx.n = 3u;
    for_each_perm(3u, m2a_visit, &ctx);
    /* 3! = 6 种喂入顺序；规范化结果集合大小 == 1（mismatches == 0） */
    CHECK_U32_EQ(ctx.perms, 6u);
    CHECK_U32_EQ(ctx.mismatches, 0u);
    CHECK_U32_EQ(ctx.not_sorted, 0u);
    CHECK_TRUE(ctx.first != NULL);
    if (ctx.first != NULL) {
        CHECK_U32_EQ(lv_cs_count(ctx.first), 5u);
        CHECK_TRUE(cs_keys_sorted(ctx.first));
        CHECK_STR_EQ(lv_cs_provenance(ctx.first, "k.a"), "s0");
        CHECK_STR_EQ(lv_cs_provenance(ctx.first, "k.d"), "s2");
    }
}

/* (b) 段键集重叠：枚举全部喂入顺序，每次结果必须等于「按位置语义」的参考模型。 */
static const seg_item ITEMS_M2B0[] = {
    { "k.alpha", 0x1u, "o0" },
    { "k.beta", 0x2u, "o0" }
};
static const seg_item ITEMS_M2B1[] = {
    { "k.alpha", 0x4u, "o1" },
    { "k.gamma", 0x8u, "o1" }
};
static const seg_item ITEMS_M2B2[] = { { "k.beta", 0x10u, "o2" } };

static const seg_def SEGS_M2B[3] = {
    { "o0", ITEMS_M2B0, 2u },
    { "o1", ITEMS_M2B1, 2u },
    { "o2", ITEMS_M2B2, 1u }
};

typedef struct {
    const seg_def *segs;
    uint32_t n;
    uint32_t perms;
    uint32_t mismatches;
    uint32_t not_sorted;
} m2b_ctx;

static void m2b_visit(const uint32_t *perm, uint32_t n, void *ctx)
{
    m2b_ctx *c = (m2b_ctx *)ctx;
    const lv_cs *layers[MAX_SEGS];
    lv_cs *out = NULL;
    ref_item refs[MAX_REFS];
    uint32_t nref = 0u;
    uint32_t i;

    for (i = 0u; i < n; ++i) {
        layers[i] = make_cs_seg(&c->segs[perm[i]]);
        if (layers[i] == NULL) {
            c->mismatches += 1u;
            return;
        }
    }
    if (lv_cs_merge(g_arena, layers, n, &out) != LV_OK || out == NULL) {
        c->mismatches += 1u;
        return;
    }
    ref_merge(c->segs, perm, n, refs, &nref);
    c->perms += 1u;
    if (!cs_keys_sorted(out)) {
        c->not_sorted += 1u;
    }
    if (!actual_matches_ref(out, refs, nref)) {
        c->mismatches += 1u;
    }
}

static void test_merge_m2b_position_semantics_all_feed_orders(void)
{
    m2b_ctx ctx;

    lv_arena_reset(g_arena);
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.segs = SEGS_M2B;
    ctx.n = 3u;
    for_each_perm(3u, m2b_visit, &ctx);
    /* 6 种喂入顺序，每次都与按位置语义的独立参考模型逐键相同 ——
     * 实现内部遍历序不得泄漏进结果（这是 M2 的可观测判据）。 */
    CHECK_U32_EQ(ctx.perms, 6u);
    CHECK_U32_EQ(ctx.mismatches, 0u);
    CHECK_U32_EQ(ctx.not_sorted, 0u);
}

/* (c) 保序排列：不改变共享键两段的相对先后，结果必须逐字段相同。 */
static const seg_item ITEMS_M2C0[] = { { "p.k", 0x1u, "p0" } };
static const seg_item ITEMS_M2C1[] = { { "p.q", 0x2u, "p1" } };
static const seg_item ITEMS_M2C2[] = { { "p.k", 0x1u, "p2" } };

static const seg_def SEGS_M2C[3] = {
    { "p0", ITEMS_M2C0, 1u },
    { "p1", ITEMS_M2C1, 1u },
    { "p2", ITEMS_M2C2, 1u }
};

typedef struct {
    const seg_def *segs;
    uint32_t n;
    lv_cs *first;
    uint32_t valid_perms;
    uint32_t mismatches;
} m2c_ctx;

static void m2c_visit(const uint32_t *perm, uint32_t n, void *ctx)
{
    m2c_ctx *c = (m2c_ctx *)ctx;
    const lv_cs *layers[MAX_SEGS];
    lv_cs *out = NULL;
    uint32_t i;

    if (!perm_preserves_priority(c->segs, perm, n)) {
        return; /* 相对先后反转 = 段位置语义变化（M1 范畴），不计入 M2 */
    }
    for (i = 0u; i < n; ++i) {
        layers[i] = make_cs_seg(&c->segs[perm[i]]);
        if (layers[i] == NULL) {
            c->mismatches += 1u;
            return;
        }
    }
    if (lv_cs_merge(g_arena, layers, n, &out) != LV_OK || out == NULL) {
        c->mismatches += 1u;
        return;
    }
    c->valid_perms += 1u;
    if (c->first == NULL) {
        c->first = out;
    } else if (!cs_canonical_equal(c->first, out)) {
        c->mismatches += 1u;
    }
}

static void test_merge_m2c_priority_preserving_orders(void)
{
    m2c_ctx ctx;

    lv_arena_reset(g_arena);
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.segs = SEGS_M2C;
    ctx.n = 3u;
    for_each_perm(3u, m2c_visit, &ctx);
    /* p0 与 p2 共享键 p.k：保序排列要求 p0 在 p2 之前 -> 3 种合法排列 */
    CHECK_U32_EQ(ctx.valid_perms, 3u);
    CHECK_U32_EQ(ctx.mismatches, 0u);
    CHECK_TRUE(ctx.first != NULL);
    if (ctx.first != NULL) {
        CHECK_STR_EQ(lv_cs_provenance(ctx.first, "p.k"), "p2");
        CHECK_STR_EQ(lv_cs_provenance(ctx.first, "p.q"), "p1");
    }
}

/* (d) 段内键的插入顺序不影响结果（§6.2「同段键排序后合并」的可执行判据）。 */
static void test_merge_m2d_intra_segment_insertion_order(void)
{
    static const seg_item base[3] = {
        { "d.one", 0x1u, "s" },
        { "d.two", 0x2u, "s" },
        { "d.three", 0x4u, "s" }
    };
    static const seg_item other[1] = { { "d.two", 0x8u, "t" } };
    /* 3! 种插入顺序：每行是一个排列 */
    static const uint8_t orders[6][3] = {
        { 0u, 1u, 2u }, { 0u, 2u, 1u }, { 1u, 0u, 2u },
        { 1u, 2u, 0u }, { 2u, 0u, 1u }, { 2u, 1u, 0u }
    };
    lv_cs *other_cs;
    lv_cs *first = NULL;
    uint32_t perms;
    uint32_t mismatches = 0u;

    lv_arena_reset(g_arena);
    other_cs = make_cs(other, 1u);
    CHECK_TRUE(other_cs != NULL);
    if (other_cs == NULL) {
        return;
    }

    /* 用 6 种插入顺序构造「同一段内容」的约束集，逐一与固定段合并并比较。 */
    for (perms = 0u; perms < 6u; ++perms) {
        uint32_t i;
        lv_cs *seg;
        const lv_cs *layers[2];
        lv_cs *out = NULL;

        seg = lv_cs_create(g_arena, 3u);
        CHECK_TRUE(seg != NULL);
        if (seg == NULL) {
            return;
        }
        for (i = 0u; i < 3u; ++i) {
            const seg_item *it = &base[orders[perms][i]];

            CHECK_ERR_EQ(lv_cs_set(seg, it->key, it->mask, it->layer), LV_OK);
        }
        /* 段内插入顺序不影响合并结果（§6.2「同段键排序后合并」） */
        layers[0] = seg;
        layers[1] = other_cs;
        if (lv_cs_merge(g_arena, layers, 2u, &out) != LV_OK || out == NULL) {
            mismatches += 1u;
        } else if (first == NULL) {
            first = out;
        } else if (!cs_canonical_equal(first, out)) {
            mismatches += 1u;
        }
    }
    CHECK_U32_EQ(perms, 6u);
    CHECK_U32_EQ(mismatches, 0u);
    CHECK_TRUE(first != NULL);
    if (first != NULL) {
        CHECK_U64_EQ(lv_cs_mask(first, "d.two", NULL), 0x8u); /* 高优先级段赢 */
        CHECK_STR_EQ(lv_cs_provenance(first, "d.two"), "t");
        CHECK_STR_EQ(lv_cs_provenance(first, "d.one"), "s");
    }
}

/* ---------- merge：M3 再合并不变 ---------- */

static const seg_def SEGS_M3[4] = {
    { "t0", ITEMS_LOW, 2u },
    { "t1", ITEMS_HIGH, 2u },
    { "t2", ITEMS_M2A0, 2u },
    { "t3", ITEMS_M2B2, 1u }
};

static void test_merge_m3_associativity(void)
{
    uint32_t i;
    uint32_t j;
    uint32_t k;
    uint32_t combos = 0u;
    uint32_t bad = 0u;

    lv_arena_reset(g_arena);
    /* merge(merge(a,b), c) == merge(a,b,c)：枚举 4 段的所有有序三元组（含重复）。 */
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            for (k = 0u; k < 4u; ++k) {
                lv_cs *a = make_cs_seg(&SEGS_M3[i]);
                lv_cs *b = make_cs_seg(&SEGS_M3[j]);
                lv_cs *c = make_cs_seg(&SEGS_M3[k]);
                const lv_cs *ab[2];
                const lv_cs *abc[3];
                lv_cs *inner = NULL;
                lv_cs *outer = NULL;
                lv_cs *flat = NULL;

                if (a == NULL || b == NULL || c == NULL) {
                    bad += 1u;
                    continue;
                }
                ab[0] = a;
                ab[1] = b;
                if (lv_cs_merge(g_arena, ab, 2u, &inner) != LV_OK ||
                    inner == NULL) {
                    bad += 1u;
                    continue;
                }
                abc[0] = a;
                abc[1] = b;
                abc[2] = c;
                if (lv_cs_merge(g_arena, abc, 3u, &flat) != LV_OK ||
                    flat == NULL) {
                    bad += 1u;
                    continue;
                }
                {
                    const lv_cs *tw[2];

                    tw[0] = inner;
                    tw[1] = c;
                    if (lv_cs_merge(g_arena, tw, 2u, &outer) != LV_OK ||
                        outer == NULL) {
                        bad += 1u;
                        continue;
                    }
                }
                combos += 1u;
                if (!cs_canonical_equal(outer, flat)) {
                    bad += 1u;
                }
            }
        }
    }
    CHECK_U32_EQ(combos, 64u);
    CHECK_U32_EQ(bad, 0u);
}

static void test_merge_m3_idempotence_and_absorption(void)
{
    lv_cs *a;
    lv_cs *b;
    const lv_cs *ab[2];
    lv_cs *r = NULL;
    lv_cs *again = NULL;
    const lv_cs *rr[2];
    const lv_cs *ra[2];

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    b = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    ab[0] = a;
    ab[1] = b;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, ab, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    /* 幂等：merge(r, r) == r */
    rr[0] = r;
    rr[1] = r;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, rr, 2u, &again), LV_OK);
    CHECK_TRUE(again != NULL && cs_canonical_equal(again, r));
    /* 吸收：merge(低优先级段, r) == r（被吸收段必须在低优先级一侧） */
    again = NULL;
    ra[0] = a;
    ra[1] = r;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, ra, 2u, &again), LV_OK);
    CHECK_TRUE(again != NULL && cs_canonical_equal(again, r));
    /* 幂等（两侧相同段）：merge(a, a) == merge(a) */
    {
        const lv_cs *aa[2];
        lv_cs *r2 = NULL;

        aa[0] = a;
        aa[1] = a;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, aa, 2u, &r2), LV_OK);
        CHECK_TRUE(r2 != NULL && cs_canonical_equal(r2, a));
    }
}

/* ---------- subset ---------- */

static void test_subset_legal(void)
{
    static const seg_item sub_items[] = {
        { "x", 0x3u, "ct" },
        { "y", 0x1u, "ct" }
    };
    static const seg_item sup_items[] = {
        { "x", 0x7u, "cp" },
        { "y", 0x5u, "cp" },
        { "z", 0x1u, "cp" }
    };
    lv_cs *sub;
    lv_cs *sup;

    lv_arena_reset(g_arena);
    sub = make_cs(sub_items, 2u);
    sup = make_cs(sup_items, 3u);
    CHECK_TRUE(sub != NULL && sup != NULL);
    if (sub == NULL || sup == NULL) {
        return;
    }
    /* 每个键都在 b 中且位图按位包含 -> LEGAL（I-C1：任务授权属于插件能力） */
    CHECK_TRI_EQ(lv_cs_subset(sub, sup), TRI_LEGAL);
    /* 自身属于自身 */
    CHECK_TRI_EQ(lv_cs_subset(sup, sup), TRI_LEGAL);
    /* 超集不属于子集（方向性）：sup.x = 0x7 在 sub.x = 0x3 里越界 = 明确违反 -> PROBLEM */
    CHECK_TRI_EQ(lv_cs_subset(sup, sub), TRI_PROBLEM);
}

static void test_subset_missing_key_undecidable(void)
{
    /* 裁定 D-012 / 规格 §6.3 字面：键不在 B 中 = 未覆盖 -> 待定（不是拒绝）。
     * 注册期还能补规则，所以这里不是 PROBLEM；也不是 LEGAL（零判据不得通过）。 */
    static const seg_item a_items[] = { { "x", 0x1u, "ct" }, { "y", 0x2u, "ct" } };
    static const seg_item b_items[] = { { "x", 0x1u, "cp" } };
    lv_cs *a;
    lv_cs *b;

    lv_arena_reset(g_arena);
    a = make_cs(a_items, 2u);
    b = make_cs(b_items, 1u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    /* 有键不在 b 中：未覆盖 -> UNDECIDABLE（不是 PROBLEM、不是 LEGAL） */
    CHECK_TRI_EQ(lv_cs_subset(a, b), TRI_UNDECIDABLE);
    CHECK_TRUE(lv_cs_subset(a, b) != TRI_PROBLEM);
    CHECK_TRUE(lv_cs_subset(a, b) != TRI_LEGAL);

    /* 与「键都在但值更宽」的区别：那才是 PROBLEM */
    {
        static const seg_item wide_items[] = { { "x", 0x3u, "ct" } };
        static const seg_item narrow_items[] = { { "x", 0x1u, "cp" } };
        lv_cs *wide = make_cs(wide_items, 1u);
        lv_cs *narrow = make_cs(narrow_items, 1u);

        CHECK_TRUE(wide != NULL && narrow != NULL);
        if (wide != NULL && narrow != NULL) {
            CHECK_TRI_EQ(lv_cs_subset(wide, narrow), TRI_PROBLEM);
        }
    }

    /* 缺键与明确违反同时出现：确定地假（有反例键）优先于待定，
     * Kleene 三值逻辑 false 支配 unknown —— 见报告 D-15。 */
    {
        static const seg_item mixed_items[] = {
            { "x", 0x5u, "ct" },      /* x 在 b 中存在但值越界 = 明确违反 */
            { "missing", 0x1u, "ct" } /* missing 在 b 中不存在 = 未覆盖 */
        };
        static const seg_item only_x_items[] = { { "x", 0x1u, "cp" } };
        lv_cs *mixed = make_cs(mixed_items, 2u);
        lv_cs *only_x = make_cs(only_x_items, 1u);

        CHECK_TRUE(mixed != NULL && only_x != NULL);
        if (mixed != NULL && only_x != NULL) {
            CHECK_TRI_EQ(lv_cs_subset(mixed, only_x), TRI_PROBLEM);
        }
    }
}

static void test_subset_problem_mask_escape(void)
{
    static const seg_item a_items[] = { { "x", 0x5u, "ct" } };
    static const seg_item b_items[] = { { "x", 0x1u, "cp" } };
    lv_cs *a;
    lv_cs *b;

    lv_arena_reset(g_arena);
    a = make_cs(a_items, 1u);
    b = make_cs(b_items, 1u);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    /* a[k] & ~b[k] != 0：位图越界 -> PROBLEM */
    CHECK_TRI_EQ(lv_cs_subset(a, b), TRI_PROBLEM);
    /* 反向：窄的属于宽的 -> LEGAL */
    CHECK_TRI_EQ(lv_cs_subset(b, a), TRI_LEGAL);
    /* 0 位图的键：0 & ~anything == 0，故「位图 0 属于任意位图」；
     * 反向只有对方也是 0 位图才成立。 */
    {
        static const seg_item z_items[] = { { "z", 0x0u, "ct" } };
        static const seg_item one_items[] = { { "z", 0x1u, "cp" } };
        lv_cs *z = make_cs(z_items, 1u);
        lv_cs *one = make_cs(one_items, 1u);

        CHECK_TRUE(z != NULL && one != NULL);
        if (z != NULL && one != NULL) {
            CHECK_TRI_EQ(lv_cs_subset(z, one), TRI_LEGAL);  /* 0 位图属于 1 位图 */
            CHECK_TRI_EQ(lv_cs_subset(one, z), TRI_PROBLEM); /* 1 位图不属于 0 位图 */
            CHECK_TRI_EQ(lv_cs_subset(z, z), TRI_LEGAL);    /* 非空且位图相同 */
        }
    }
}

static void test_subset_empty_rules(void)
{
    lv_cs *empty1;
    lv_cs *empty2;
    lv_cs *nonempty;

    lv_arena_reset(g_arena);
    empty1 = make_cs(NULL, 0u);
    empty2 = make_cs(NULL, 0u);
    nonempty = make_cs(ITEMS_LOW, 2u);
    CHECK_TRUE(empty1 != NULL && empty2 != NULL && nonempty != NULL);
    if (empty1 == NULL || empty2 == NULL || nonempty == NULL) {
        return;
    }
    /* 两集皆空：空集不做判定 -> UNDECIDABLE（不是 LEGAL —— 零判据不得返回通过） */
    CHECK_TRI_EQ(lv_cs_subset(empty1, empty2), TRI_UNDECIDABLE);
    /* a 空 b 非空：a 的每个键（没有）都在 b 中 -> 真空成立 LEGAL */
    CHECK_TRI_EQ(lv_cs_subset(empty1, nonempty), TRI_LEGAL);
    /* a 非空 b 空：a 的键都不在 b 中 -> 未覆盖（无明确违反）-> UNDECIDABLE（D-012） */
    CHECK_TRI_EQ(lv_cs_subset(nonempty, empty1), TRI_UNDECIDABLE);
    /* 同一个空对象上判两次也不得变成 LEGAL */
    CHECK_TRI_EQ(lv_cs_subset(empty1, empty1), TRI_UNDECIDABLE);
}

static void test_subset_null_undecidable(void)
{
    lv_cs *a;

    lv_arena_reset(g_arena);
    a = make_cs(ITEMS_LOW, 2u);
    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    /* 输入缺失：判不了，不得降格成 PROBLEM 或 LEGAL（§13.0） */
    CHECK_TRI_EQ(lv_cs_subset(NULL, a), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_cs_subset(a, NULL), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_cs_subset(NULL, NULL), TRI_UNDECIDABLE);
}

static void test_subset_transitivity(void)
{
    /* 规格 §15.3 问题 1「子集关系的传递性」的可执行判据：
     * a 属于 b 且 b 属于 c，则 a 属于 c；三层叠加仍成立。 */
    static const seg_item l1[] = { { "r", 0x1u, "l1" } };
    static const seg_item l2[] = { { "r", 0x3u, "l2" }, { "s", 0x1u, "l2" } };
    static const seg_item l3[] = { { "r", 0x7u, "l3" }, { "s", 0x3u, "l3" },
                                   { "t", 0x1u, "l3" } };
    lv_cs *a;
    lv_cs *b;
    lv_cs *c;

    lv_arena_reset(g_arena);
    a = make_cs(l1, 1u);
    b = make_cs(l2, 2u);
    c = make_cs(l3, 3u);
    CHECK_TRUE(a != NULL && b != NULL && c != NULL);
    if (a == NULL || b == NULL || c == NULL) {
        return;
    }
    CHECK_TRI_EQ(lv_cs_subset(a, b), TRI_LEGAL);
    CHECK_TRI_EQ(lv_cs_subset(b, c), TRI_LEGAL);
    CHECK_TRI_EQ(lv_cs_subset(a, c), TRI_LEGAL); /* 传递性 */
    /* 反向：c.r = 0x7 在 a.r = 0x1 里越界 -> 明确违反 -> PROBLEM */
    CHECK_TRI_EQ(lv_cs_subset(c, a), TRI_PROBLEM);
    /* 另一条反向：值合法但键 t 不在 b 中 -> 未覆盖 -> UNDECIDABLE（D-012） */
    {
        static const seg_item d_items[] = { { "r", 0x1u, "d" }, { "t", 0x1u, "d" } };
        lv_cs *d = make_cs(d_items, 2u);

        CHECK_TRUE(d != NULL);
        if (d != NULL) {
            CHECK_TRI_EQ(lv_cs_subset(d, b), TRI_UNDECIDABLE);
        }
    }
}

/* ---------- judge：未覆盖不等于越界 ---------- */

static void test_judge_covered_and_scope(void)
{
    static const seg_item items[] = {
        { "net.egress", 0x3u, "plugin" },  /* 允许 read + write 两位 */
        { "fs.read", 0x1u, "plugin" }
    };
    lv_cs *cs;

    lv_arena_reset(g_arena);
    cs = make_cs(items, 2u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    /* 位全被覆盖 -> LV_OK */
    CHECK_ERR_EQ(lv_cs_judge(cs, "net.egress", 0x3u), LV_OK);
    CHECK_ERR_EQ(lv_cs_judge(cs, "net.egress", 0x1u), LV_OK);
    /* 键存在但请求的位有缺失：明确越界 -> E_OUT_OF_SCOPE（不是 E_UNJUDGED） */
    CHECK_ERR_EQ(lv_cs_judge(cs, "net.egress", 0x4u), E_OUT_OF_SCOPE);
    CHECK_ERR_EQ(lv_cs_judge(cs, "fs.read", 0x2u), E_OUT_OF_SCOPE);
    /* 空请求恒被覆盖（0 位是平凡授权） */
    CHECK_ERR_EQ(lv_cs_judge(cs, "net.egress", 0x0u), LV_OK);
    /* 掩码为 0 的键：只有空请求被覆盖 */
    CHECK_ERR_EQ(lv_cs_judge(cs, "fs.read", 0x0u), LV_OK);
}

static void test_judge_unjudged_vs_out_of_scope(void)
{
    /* 派单钉住的区别：构造只有读权限的约束集，判写请求必须 E_UNJUDGED。
     * 「只有读权限」= 只声明了读键（fs.read）；写请求的键（fs.write）没有任何规则覆盖。 */
    static const seg_item read_only[] = { { "fs.read", 0x1u, "plugin" } };
    lv_cs *cs;

    lv_arena_reset(g_arena);
    cs = make_cs(read_only, 1u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    /* 键不存在 -> 未覆盖 -> E_UNJUDGED（不是 E_OUT_OF_SCOPE：没有规则说不行） */
    CHECK_ERR_EQ(lv_cs_judge(cs, "fs.write", 0x2u), E_UNJUDGED);
    /* 反过来：「有规则说不行」必须是 E_OUT_OF_SCOPE，不能也叫 unjudged */
    CHECK_ERR_EQ(lv_cs_judge(cs, "fs.read", 0x2u), E_OUT_OF_SCOPE);
    /* 两者码必须不同（处置可以同为拒绝，但账本必须能分辨） */
    CHECK_TRUE(lv_cs_judge(cs, "fs.write", 0x2u) !=
               lv_cs_judge(cs, "fs.read", 0x2u));
}

static void test_judge_null_internal(void)
{
    lv_cs *cs;

    lv_arena_reset(g_arena);
    cs = make_cs(ITEMS_LOW, 2u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    /* 没有约束集/没有键可查是调用方错误 -> E_INTERNAL（不是未覆盖；契约在头文件） */
    CHECK_ERR_EQ(lv_cs_judge(NULL, "res.a", 0x1u), E_INTERNAL);
    CHECK_ERR_EQ(lv_cs_judge(cs, NULL, 0x1u), E_INTERNAL);
}

static void test_judge_plugin_task_scenario_ok(void)
{
    static const seg_item cp[] = {
        { "net.egress", 0x7u, "plugin" },
        { "fs.read", 0x1u, "plugin" }
    };
    static const seg_item ct[] = { { "net.egress", 0x3u, "task" } };
    lv_cs *cp_cs;
    lv_cs *ct_cs;
    const lv_cs *layers[2];
    lv_cs *eff = NULL;

    lv_arena_reset(g_arena);
    cp_cs = make_cs(cp, 2u);
    ct_cs = make_cs(ct, 1u);
    CHECK_TRUE(cp_cs != NULL && ct_cs != NULL);
    if (cp_cs == NULL || ct_cs == NULL) {
        return;
    }
    layers[0] = cp_cs;
    layers[1] = ct_cs;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &eff), LV_OK);
    CHECK_TRUE(eff != NULL);
    if (eff == NULL) {
        return;
    }
    /* 合并后 fs.read 仍在（Ct 没覆盖它，Cp 保留）—— 覆盖关系不变 */
    CHECK_ERR_EQ(lv_cs_judge(eff, "fs.read", 0x1u), LV_OK);
    CHECK_ERR_EQ(lv_cs_judge(eff, "fs.write", 0x2u), E_UNJUDGED);
}

/* ---------- 租约 ---------- */

static void test_lease_issue_boundaries(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    /* 过去时间：拒绝 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 50u, LEASE_RECLAIM), E_LEASE_EXPIRED);
    CHECK_TRUE(!l.issued);
    /* now == expires：空区间，拒绝（边界） */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 100u, LEASE_RECLAIM), E_LEASE_EXPIRED);
    CHECK_TRUE(!l.issued);
    /* expires == now + 1：最小合法区间 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 101u, LEASE_ESCALATE), LV_OK);
    CHECK_TRUE(l.issued);
    CHECK_U64_EQ(l.expires_ns, 101u);
    CHECK_TRUE(l.on_expiry == LEASE_ESCALATE);
    /* now == 0 的边界 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 0u, 1u, LEASE_RECLAIM), LV_OK);
    CHECK_TRUE(l.issued);
    CHECK_U64_EQ(l.expires_ns, 1u);
    /* 极大 expires 不溢出 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 0u, UINT64_MAX, LEASE_RECLAIM), LV_OK);
    CHECK_U64_EQ(l.expires_ns, UINT64_MAX);
    /* now == UINT64_MAX 附近 */
    CHECK_ERR_EQ(lv_lease_issue(&l, UINT64_MAX - 1u, UINT64_MAX, LEASE_RECLAIM),
                 LV_OK);
}

static void test_lease_issue_failure_preserves(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    CHECK_ERR_EQ(lv_lease_issue(&l, 10u, 20u, LEASE_RECLAIM), LV_OK);
    /* 失败不得改写已签发的字段 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 50u, LEASE_ESCALATE), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 20u);
    CHECK_TRUE(l.on_expiry == LEASE_RECLAIM);
    CHECK_TRUE(l.issued);
    /* 合法重签发 = 覆盖为新租约（无「只能签发一次」状态机） */
    CHECK_ERR_EQ(lv_lease_issue(&l, 30u, 40u, LEASE_ESCALATE), LV_OK);
    CHECK_U64_EQ(l.expires_ns, 40u);
    CHECK_TRUE(l.on_expiry == LEASE_ESCALATE);
}

static void test_lease_issue_invalid_enum_and_null(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    /* 闭集外 on_expiry：调用方错误，不猜意图 */
    CHECK_ERR_EQ(lv_lease_issue(&l, 0u, 10u, LEASE__COUNT), E_INTERNAL);
    CHECK_TRUE(!l.issued);
    CHECK_ERR_EQ(lv_lease_issue(&l, 0u, 10u, (lv_on_expiry)99), E_INTERNAL);
    CHECK_TRUE(!l.issued);
    CHECK_ERR_EQ(lv_lease_issue(&l, 0u, 10u, (lv_on_expiry)-1), E_INTERNAL);
    CHECK_TRUE(!l.issued);
    CHECK_ERR_EQ(lv_lease_issue(NULL, 0u, 10u, LEASE_RECLAIM), E_INTERNAL);
}

static void test_lease_active_boundaries(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    /* 未签发：三态的第三值（没有租约可判） */
    CHECK_TRI_EQ(lv_lease_active(&l, 0u), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_lease_active(NULL, 0u), TRI_UNDECIDABLE);

    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 200u, LEASE_RECLAIM), LV_OK);
    /* 边界：now = expires-1 是 LEGAL；now = expires 是 PROBLEM（不是 LEGAL） */
    CHECK_TRI_EQ(lv_lease_active(&l, 199u), TRI_LEGAL);
    CHECK_TRI_EQ(lv_lease_active(&l, 200u), TRI_PROBLEM);
    CHECK_TRI_EQ(lv_lease_active(&l, 201u), TRI_PROBLEM);
    /* 区间内任意时刻 LEGAL；区间前（now < 签发时刻）也 LEGAL ——
     * 租约一旦签发就承诺 [issue, expires)，本接口只判 now < expires */
    CHECK_TRI_EQ(lv_lease_active(&l, 100u), TRI_LEGAL);
    CHECK_TRI_EQ(lv_lease_active(&l, 0u), TRI_LEGAL);
    CHECK_TRI_EQ(lv_lease_active(&l, UINT64_MAX), TRI_PROBLEM);
}

static void test_lease_renew_forward(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 200u, LEASE_RECLAIM), LV_OK);
    /* 前进：新期限 > 当前期限且 > now */
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 300u), LV_OK);
    CHECK_U64_EQ(l.expires_ns, 300u);
    /* 再次前进（边界：now = expires-1） */
    CHECK_ERR_EQ(lv_lease_renew(&l, 299u, 400u), LV_OK);
    CHECK_U64_EQ(l.expires_ns, 400u);
    /* 续约不改变内容属性 */
    CHECK_TRUE(l.on_expiry == LEASE_RECLAIM);
    CHECK_TRUE(l.issued);
    CHECK_TRI_EQ(lv_lease_active(&l, 399u), TRI_LEGAL);
}

static void test_lease_renew_rejections(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 200u, LEASE_ESCALATE), LV_OK);
    /* 倒退：拒绝，且 expires 不变 */
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 180u), E_OUT_OF_SCOPE);
    CHECK_U64_EQ(l.expires_ns, 200u);
    /* 原地：不前进，拒绝（只能前进不能停） */
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 200u), E_OUT_OF_SCOPE);
    CHECK_U64_EQ(l.expires_ns, 200u);
    /* 新期限不在未来：拒绝 */
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 150u), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 200u);
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 50u), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 200u);
    /* 已到期：不能靠续约复活不变量 */
    CHECK_ERR_EQ(lv_lease_renew(&l, 200u, 300u), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 200u);
    CHECK_TRI_EQ(lv_lease_active(&l, 250u), TRI_PROBLEM);
    /* 到期以后即使把期限推到未来也被拒 —— 续约不是复活 */
    CHECK_ERR_EQ(lv_lease_renew(&l, 250u, 500u), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 200u);
}

static void test_lease_renew_unissued_and_null(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    /* 未签发：没有可续的租约 -> 拒绝（前置条件不满足） */
    CHECK_ERR_EQ(lv_lease_renew(&l, 0u, 100u), E_INTERNAL);
    CHECK_TRUE(!l.issued);
    CHECK_U64_EQ(l.expires_ns, 0u);
    CHECK_ERR_EQ(lv_lease_renew(NULL, 0u, 100u), E_INTERNAL);
}

static void test_on_expiry_names(void)
{
    const char *r = lv_on_expiry_name(LEASE_RECLAIM);
    const char *e = lv_on_expiry_name(LEASE_ESCALATE);
    const char *bad;

    CHECK_STR_EQ(r, "LEASE_RECLAIM");
    CHECK_STR_EQ(e, "LEASE_ESCALATE");
    CHECK_TRUE(strcmp(r, e) != 0);
    CHECK_STR_EQ(lv_on_expiry_name(LEASE_RECLAIM), "LEASE_RECLAIM"); /* 稳定 */
    /* 闭集外造型：稳定哨兵串，非 NULL、不冒名两值之一 */
    bad = lv_on_expiry_name(LEASE__COUNT);
    CHECK_TRUE(bad != NULL);
    CHECK_STR_EQ(bad, "INVALID_ON_EXPIRY");
    bad = lv_on_expiry_name((lv_on_expiry)99);
    CHECK_TRUE(bad != NULL);
    CHECK_TRUE(strcmp(bad, "LEASE_RECLAIM") != 0);
    CHECK_TRUE(strcmp(bad, "LEASE_ESCALATE") != 0);
    bad = lv_on_expiry_name((lv_on_expiry)-1);
    CHECK_TRUE(bad != NULL);
    CHECK_TRUE(strcmp(bad, "LEASE_RECLAIM") != 0);
    CHECK_TRUE(strcmp(bad, "LEASE_ESCALATE") != 0);
}

/* ---------- 热路径零分配 ---------- */

static void test_hot_path_no_allocation(void)
{
    lv_cs *cs;
    lv_cs *other;
    const lv_cs *layers[2];
    lv_cs *merged = NULL;
    lv_lease l;
    size_t before;
    size_t after;
    uint32_t i;

    lv_arena_reset(g_arena);
    cs = make_cs(ITEMS_LOW, 2u);
    other = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(cs != NULL && other != NULL);
    if (cs == NULL || other == NULL) {
        return;
    }
    layers[0] = cs;
    layers[1] = other;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &merged), LV_OK);
    CHECK_TRUE(merged != NULL);

    (void)memset(&l, 0, sizeof l);
    CHECK_ERR_EQ(lv_lease_issue(&l, 10u, 20u, LEASE_RECLAIM), LV_OK);

    before = lv_arena_used(g_arena);
    for (i = 0u; i < 64u; ++i) {
        bool ex = false;

        (void)lv_cs_subset(cs, merged);
        (void)lv_cs_judge(merged, "res.a", 0x5u);
        (void)lv_cs_provenance(merged, "res.a");
        (void)lv_cs_count(merged);
        (void)lv_cs_key_at(merged, 0u);
        (void)lv_cs_mask(merged, "res.a", &ex);
        (void)lv_lease_active(&l, 15u);
        (void)lv_lease_renew(&l, 15u, 20u + i + 1u);
        (void)lv_on_expiry_name(LEASE_ESCALATE);
    }
    after = lv_arena_used(g_arena);
    /* 判定/查询/租约全部不分配：热路径零 malloc 的可执行判据之一 */
    CHECK_TRUE(before == after);
}

/* ---------- 规模 ---------- */

static void test_large_scale_merge(void)
{
    enum { N_A = 300, N_B = 300, OVERLAP = 150 };
    lv_cs *a;
    lv_cs *b;
    const lv_cs *layers[2];
    lv_cs *r = NULL;
    char key[32];
    uint32_t i;

    lv_arena_reset(g_arena);
    a = lv_cs_create(g_arena, N_A);
    b = lv_cs_create(g_arena, N_B);
    CHECK_TRUE(a != NULL && b != NULL);
    if (a == NULL || b == NULL) {
        return;
    }
    for (i = 0u; i < N_A; ++i) {
        (void)snprintf(key, sizeof key, "res.%03u", (unsigned)i);
        CHECK_ERR_EQ(lv_cs_set(a, key, 1u, "plugin"), LV_OK);
    }
    for (i = 0u; i < N_B; ++i) {
        (void)snprintf(key, sizeof key, "res.%03u", (unsigned)i);
        CHECK_ERR_EQ(lv_cs_set(b, key, 3u, "task"), LV_OK);
    }
    CHECK_U32_EQ(lv_cs_count(a), N_A);
    CHECK_U32_EQ(lv_cs_count(b), N_B);
    layers[0] = a;
    layers[1] = b;
    CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
    CHECK_TRUE(r != NULL);
    if (r == NULL) {
        return;
    }
    /* 并集 = max(300,300) = 300（键集相同），赢家是 task */
    CHECK_U32_EQ(lv_cs_count(r), N_A);
    CHECK_TRUE(cs_keys_sorted(r));
    CHECK_U64_EQ(lv_cs_mask(r, "res.000", NULL), 3u);
    CHECK_STR_EQ(lv_cs_provenance(r, "res.000"), "task");
    /* 自反：r 属于 r（非空） */
    CHECK_TRI_EQ(lv_cs_subset(r, r), TRI_LEGAL);
    /* a 属于 r？a 的值是 1，r 是 3 -> 1 & ~3 == 0，键都在 -> LEGAL */
    CHECK_TRI_EQ(lv_cs_subset(a, r), TRI_LEGAL);
    (void)OVERLAP;
}

/* ---------- 负例主张的抗体（证明负例不是恒真断言） ---------- */

static void test_required_negative_expectations_are_false(void)
{
    lv_cs *cs;
    lv_cs *empty;
    lv_cs *low;
    lv_cs *high;
    const lv_cs *layers[2];
    lv_lease l;

    lv_arena_reset(g_arena);

    /* neg_constraint_create_zero：create(0) 被接受 */
    CHECK_TRUE(lv_cs_create(g_arena, 0u) == NULL);
    /* neg_constraint_create_overlimit：create(上限+1) 被接受 */
    CHECK_TRUE(lv_cs_create(g_arena, 0xFFFFFu + 1u) == NULL);

    /* neg_constraint_duplicate_key：同键重复设置被接受 */
    cs = lv_cs_create(g_arena, 4u);
    CHECK_TRUE(cs != NULL);
    if (cs == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_cs_set(cs, "dup", 0x1u, "s"), LV_OK);
    CHECK_ERR_EQ(lv_cs_set(cs, "dup", 0x2u, "s"), E_TYPE_MISMATCH);

    /* neg_constraint_capacity_full：满容量后仍接受 */
    {
        lv_cs *cap = lv_cs_create(g_arena, 1u);

        CHECK_TRUE(cap != NULL);
        if (cap != NULL) {
            CHECK_ERR_EQ(lv_cs_set(cap, "only", 0x1u, "s"), LV_OK);
            CHECK_ERR_EQ(lv_cs_set(cap, "extra", 0x1u, "s"), E_ARENA_FULL);
        }
    }

    /* neg_constraint_set_null_layer：NULL 层名被接受 */
    {
        lv_cs *s = lv_cs_create(g_arena, 1u);

        CHECK_TRUE(s != NULL);
        if (s != NULL) {
            CHECK_ERR_EQ(lv_cs_set(s, "k", 0x1u, NULL), E_INTERNAL);
            CHECK_U32_EQ(lv_cs_count(s), 0u);
        }
    }

    /* neg_constraint_merge_low_priority_wins / provenance_loser /
     * merge_input_mutated / merge_null_layer */
    low = make_cs(ITEMS_LOW, 2u);
    high = make_cs(ITEMS_HIGH, 2u);
    CHECK_TRUE(low != NULL && high != NULL);
    if (low != NULL && high != NULL) {
        lv_cs *r = NULL;
        bool ex = false;
        const lv_cs *bad[2];

        layers[0] = low;
        layers[1] = high;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, layers, 2u, &r), LV_OK);
        CHECK_TRUE(r != NULL);
        if (r != NULL) {
            CHECK_U64_EQ(lv_cs_mask(r, "res.a", &ex), 0x5u); /* 不是低优先级的 0x1 */
            CHECK_TRUE(ex);
            CHECK_STR_EQ(lv_cs_provenance(r, "res.a"), "task"); /* 不是 plugin */
        }
        /* 输入不被修改 */
        CHECK_U32_EQ(lv_cs_count(low), 2u);
        CHECK_STR_EQ(lv_cs_provenance(low, "res.a"), "plugin");
        /* NULL 段被拒 */
        bad[0] = low;
        bad[1] = NULL;
        r = (lv_cs *)(uintptr_t)0x1234u;
        CHECK_ERR_EQ(lv_cs_merge(g_arena, bad, 2u, &r), E_INTERNAL);
        CHECK_TRUE(r == (lv_cs *)(uintptr_t)0x1234u);
    }

    /* neg_constraint_subset_empty_legal：两空集被判 LEGAL */
    empty = make_cs(NULL, 0u);
    CHECK_TRUE(empty != NULL);
    if (empty != NULL) {
        CHECK_TRI_EQ(lv_cs_subset(empty, empty), TRI_UNDECIDABLE);
        CHECK_TRUE(lv_cs_subset(empty, empty) != TRI_LEGAL);
    }

    /* neg_constraint_subset_missing_key_legal / ..._missing_key_problem /
     * neg_constraint_subset_mask_escape_legal（裁定 D-012 后的抗体） */
    {
        static const seg_item mixed_items[] = { { "x", 0x5u, "a" },
                                                { "missing", 0x1u, "a" } };
        static const seg_item covered_items[] = { { "x", 0x1u, "a" },
                                                  { "missing", 0x1u, "a" } };
        static const seg_item narrow_items[] = { { "x", 0x1u, "b" } };
        lv_cs *mixed = make_cs(mixed_items, 2u);
        lv_cs *covered = make_cs(covered_items, 2u);
        lv_cs *narrow = make_cs(narrow_items, 1u);

        CHECK_TRUE(mixed != NULL && covered != NULL && narrow != NULL);
        if (mixed != NULL && covered != NULL && narrow != NULL) {
            /* 有明确违反（x 越界）+ 另有缺键：PROBLEM 优先（false 支配 unknown） */
            CHECK_TRI_EQ(lv_cs_subset(mixed, narrow), TRI_PROBLEM);
            CHECK_TRUE(lv_cs_subset(mixed, narrow) != TRI_LEGAL);
            /* 只有缺键（值都合法）：UNDECIDABLE，既不得判 LEGAL 也不得判 PROBLEM */
            CHECK_TRI_EQ(lv_cs_subset(covered, narrow), TRI_UNDECIDABLE);
            CHECK_TRUE(lv_cs_subset(covered, narrow) != TRI_LEGAL);
            CHECK_TRUE(lv_cs_subset(covered, narrow) != TRI_PROBLEM);
        }
    }

    /* neg_constraint_unjudged_is_out_of_scope：未覆盖被报成越界 */
    {
        static const seg_item ro[] = { { "fs.read", 0x1u, "p" } };
        lv_cs *s = make_cs(ro, 1u);

        CHECK_TRUE(s != NULL);
        if (s != NULL) {
            CHECK_ERR_EQ(lv_cs_judge(s, "fs.write", 0x2u), E_UNJUDGED);
            CHECK_TRUE(lv_cs_judge(s, "fs.write", 0x2u) != E_OUT_OF_SCOPE);
            /* 反向：有规则说不行不得报成未覆盖 */
            CHECK_ERR_EQ(lv_cs_judge(s, "fs.read", 0x2u), E_OUT_OF_SCOPE);
            CHECK_TRUE(lv_cs_judge(s, "fs.read", 0x2u) != E_UNJUDGED);
        }
    }

    /* neg_constraint_lease_issue_past / issue_equal */
    (void)memset(&l, 0, sizeof l);
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 50u, LEASE_RECLAIM), E_LEASE_EXPIRED);
    CHECK_TRUE(!l.issued);
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 100u, LEASE_RECLAIM), E_LEASE_EXPIRED);
    CHECK_TRUE(!l.issued);

    /* neg_constraint_lease_active_boundary / expired_active */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 200u, LEASE_RECLAIM), LV_OK);
    CHECK_TRI_EQ(lv_lease_active(&l, 199u), TRI_LEGAL);
    CHECK_TRI_EQ(lv_lease_active(&l, 200u), TRI_PROBLEM);
    CHECK_TRUE(lv_lease_active(&l, 200u) != TRI_LEGAL);

    /* neg_constraint_lease_unissued_active：未签发被报成 LEGAL（或降格 PROBLEM） */
    {
        lv_lease u;

        (void)memset(&u, 0, sizeof u);
        CHECK_TRI_EQ(lv_lease_active(&u, 0u), TRI_UNDECIDABLE);
        CHECK_TRUE(lv_lease_active(&u, 0u) != TRI_LEGAL);
        CHECK_TRUE(lv_lease_active(&u, 0u) != TRI_PROBLEM);
    }

    /* neg_constraint_lease_renew_backward / renew_expired */
    CHECK_ERR_EQ(lv_lease_issue(&l, 100u, 200u, LEASE_RECLAIM), LV_OK);
    CHECK_ERR_EQ(lv_lease_renew(&l, 150u, 180u), E_OUT_OF_SCOPE);
    CHECK_U64_EQ(l.expires_ns, 200u);
    CHECK_ERR_EQ(lv_lease_renew(&l, 200u, 300u), E_LEASE_EXPIRED);
    CHECK_U64_EQ(l.expires_ns, 200u);

    /* neg_constraint_on_expiry_name_aliasing：闭集外造型冒名合法名 */
    {
        const char *bad_name = lv_on_expiry_name((lv_on_expiry)99);

        CHECK_TRUE(bad_name != NULL);
        CHECK_TRUE(strcmp(bad_name, "LEASE_RECLAIM") != 0);
        CHECK_TRUE(strcmp(bad_name, "LEASE_ESCALATE") != 0);
    }

    /* neg_constraint_m2_order_dependence / m3_associativity：负数断言 */
    {
        const lv_cs *dis[3];
        lv_cs *r0 = NULL;
        lv_cs *r1 = NULL;
        lv_cs *flat = NULL;
        lv_cs *inner = NULL;

        dis[0] = make_cs_seg(&SEGS_M2A[0]);
        dis[1] = make_cs_seg(&SEGS_M2A[1]);
        dis[2] = make_cs_seg(&SEGS_M2A[2]);
        CHECK_TRUE(dis[0] != NULL && dis[1] != NULL && dis[2] != NULL);
        if (dis[0] != NULL && dis[1] != NULL && dis[2] != NULL) {
            const lv_cs *perm_a[3] = { dis[0], dis[1], dis[2] };
            const lv_cs *perm_b[3] = { dis[2], dis[0], dis[1] };

            CHECK_ERR_EQ(lv_cs_merge(g_arena, perm_a, 3u, &r0), LV_OK);
            CHECK_ERR_EQ(lv_cs_merge(g_arena, perm_b, 3u, &r1), LV_OK);
            CHECK_TRUE(r0 != NULL && r1 != NULL);
            if (r0 != NULL && r1 != NULL) {
                CHECK_TRUE(cs_canonical_equal(r0, r1));
            }
            {
                const lv_cs *ab[2];

                ab[0] = dis[0];
                ab[1] = dis[1];
                CHECK_ERR_EQ(lv_cs_merge(g_arena, ab, 2u, &inner), LV_OK);
                CHECK_TRUE(inner != NULL);
                if (inner != NULL) {
                    const lv_cs *tw[2];

                    tw[0] = inner;
                    tw[1] = dis[2];
                    CHECK_ERR_EQ(lv_cs_merge(g_arena, tw, 2u, &flat), LV_OK);
                    CHECK_TRUE(flat != NULL);
                    if (flat != NULL) {
                        CHECK_TRUE(cs_canonical_equal(flat, r0));
                    }
                }
            }
        }
    }
}

/* ---------- main ---------- */

int main(void)
{
    g_arena = lv_arena_create(G_ARENA_BYTES);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: cannot create test arena\n");
        return 1;
    }

    test_cs_create_bounds();
    test_cs_set_get_roundtrip();
    test_cs_set_duplicate_rejected();
    test_cs_set_capacity_full();
    test_cs_set_null_args();
    test_cs_set_empty_and_long_key();
    test_cs_canonical_order();
    test_merge_m1_later_wins();
    test_merge_union_and_provenance();
    test_merge_equals_manual_composition();
    test_merge_single_and_zero_layers();
    test_merge_null_and_out_untouched();
    test_merge_inputs_unmodified();
    test_merge_output_is_sealed();
    test_merge_arena_exhaustion();
    test_merge_m2a_disjoint_all_feed_orders();
    test_merge_m2b_position_semantics_all_feed_orders();
    test_merge_m2c_priority_preserving_orders();
    test_merge_m2d_intra_segment_insertion_order();
    test_merge_m3_associativity();
    test_merge_m3_idempotence_and_absorption();
    test_subset_legal();
    test_subset_missing_key_undecidable();
    test_subset_problem_mask_escape();
    test_subset_empty_rules();
    test_subset_null_undecidable();
    test_subset_transitivity();
    test_judge_covered_and_scope();
    test_judge_unjudged_vs_out_of_scope();
    test_judge_null_internal();
    test_judge_plugin_task_scenario_ok();
    test_lease_issue_boundaries();
    test_lease_issue_failure_preserves();
    test_lease_issue_invalid_enum_and_null();
    test_lease_active_boundaries();
    test_lease_renew_forward();
    test_lease_renew_rejections();
    test_lease_renew_unissued_and_null();
    test_on_expiry_names();
    test_hot_path_no_allocation();
    test_large_scale_merge();
    test_required_negative_expectations_are_false();

    lv_arena_destroy(g_arena);

    (void)printf("unit test_constraint: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
