/* tests/unit/test_arena.c —— A1 per-call arena 单元测试（规格 §7.7）
 *
 * 覆盖（每条 API 至少一个用例 + 边界）：
 *   create/destroy：正常创建、capacity==0、溢出拒绝、空指针销毁
 *   alloc：基本分配与不重叠、精确装满、单次超量、arena 满返回 NULL（不推进 used）、
 *          NULL arena、零长度、对齐闭集 1/2/4/8/16、非法对齐（0/非 2 的幂/32/64/SIZE_MAX）、
 *          非法对齐与失败分配不消耗容量、两个 arena 互不干扰（不跨分配器）
 *   reset：O(1) 回绕（首块地址复用）、幂等、reset 后整块可再用、空指针 reset
 *   used：初值、含对齐填充的精确计数、永不超容量
 */
#include "lv_mps.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                          #cond);                                            \
        }                                                                    \
    } while (0)

static bool lv_is_aligned(const void *p, size_t align)
{
    return ((uintptr_t)p & ((uintptr_t)align - 1u)) == 0u;
}

static bool lv_bytes_are(const void *p, size_t n, unsigned char value)
{
    const unsigned char *b = (const unsigned char *)p;

    for (size_t i = 0; i < n; i++) {
        if (b[i] != value) {
            return false;
        }
    }
    return true;
}

/* ---------- create / destroy ---------- */

static void test_create_destroy(void)
{
    lv_arena *a = lv_arena_create(1024u);

    CHECK(a != NULL);
    CHECK(lv_arena_used(a) == 0u);
    CHECK(lv_arena_alloc(a, 16u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 16u);
    lv_arena_destroy(a);

    /* 空指针销毁是空操作 */
    lv_arena_destroy(NULL);
}

static void test_create_rejects_impossible_capacity(void)
{
    /* 头部 + 对齐余量会溢出 size_t：必须拒绝，不得静默截断 */
    CHECK(lv_arena_create(SIZE_MAX) == NULL);

    /* 能通过溢出检查、但物理上不可分配：malloc 失败 → NULL */
    CHECK(lv_arena_create(SIZE_MAX / 2u) == NULL);
}

static void test_zero_capacity(void)
{
    lv_arena *a = lv_arena_create(0u);

    CHECK(a != NULL);
    CHECK(lv_arena_used(a) == 0u);
    CHECK(lv_arena_alloc(a, 1u, 1u) == NULL);   /* 容量 0：任何正长度都失败 */
    CHECK(lv_arena_alloc(a, 0u, 1u) != NULL);   /* 零长度仍可满足 */
    CHECK(lv_arena_alloc(a, 0u, 16u) != NULL);
    CHECK(lv_arena_used(a) == 0u);              /* 零长度不推进 bump 指针 */
    lv_arena_destroy(a);
}

/* ---------- alloc ---------- */

static void test_basic_alloc(void)
{
    lv_arena *a = lv_arena_create(64u);
    unsigned char *p1;
    unsigned char *p2;
    unsigned char *p3;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    p1 = (unsigned char *)lv_arena_alloc(a, 16u, 1u);
    p2 = (unsigned char *)lv_arena_alloc(a, 8u, 1u);
    CHECK(p1 != NULL);
    CHECK(p2 != NULL);
    CHECK(lv_arena_used(a) == 24u);

    (void)memset(p1, 0xAA, 16u);
    (void)memset(p2, 0xBB, 8u);
    CHECK(lv_bytes_are(p1, 16u, 0xAA));
    CHECK(lv_bytes_are(p2, 8u, 0xBB));
    CHECK((uintptr_t)p2 >= (uintptr_t)p1 + 16u);   /* 不重叠 */

    p3 = (unsigned char *)lv_arena_alloc(a, 40u, 1u);   /* 24 + 40 == 64：精确装满 */
    CHECK(p3 != NULL);
    CHECK(lv_arena_used(a) == 64u);
    (void)memset(p3, 0xCC, 40u);
    CHECK(lv_bytes_are(p3, 40u, 0xCC));
    CHECK(lv_bytes_are(p1, 16u, 0xAA));   /* 前面的块未被踩踏 */
    CHECK(lv_bytes_are(p2, 8u, 0xBB));

    /* arena 满：返回 NULL，且不推进已用字节数 */
    CHECK(lv_arena_alloc(a, 1u, 1u) == NULL);
    CHECK(lv_arena_used(a) == 64u);

    lv_arena_destroy(a);
}

static void test_single_request_too_big(void)
{
    lv_arena *a = lv_arena_create(32u);

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    CHECK(lv_arena_alloc(a, 33u, 1u) == NULL);
    CHECK(lv_arena_used(a) == 0u);              /* 失败不消耗容量 */
    CHECK(lv_arena_alloc(a, 32u, 1u) != NULL);  /* 精确装满仍可满足 */
    CHECK(lv_arena_used(a) == 32u);
    lv_arena_destroy(a);
}

static void test_alignment_closure(void)
{
    static const size_t aligns[] = { 1u, 2u, 4u, 8u, 16u };

    for (size_t k = 0; k < sizeof(aligns) / sizeof(aligns[0]); k++) {
        lv_arena *a = lv_arena_create(512u);
        unsigned char *prev = NULL;

        CHECK(a != NULL);
        if (a == NULL) {
            return;
        }

        for (size_t round = 0; round < 4u; round++) {
            unsigned char *p;

            (void)lv_arena_alloc(a, 1u, 1u);   /* 制造非对齐偏移，强制填充 */
            p = (unsigned char *)lv_arena_alloc(a, 3u, aligns[k]);
            CHECK(p != NULL);
            CHECK(lv_is_aligned(p, aligns[k]));
            if (prev != NULL) {
                CHECK((uintptr_t)p >= (uintptr_t)prev + 3u);   /* 不重叠 */
            }
            prev = p;
            CHECK(lv_arena_used(a) <= 512u);
        }
        lv_arena_destroy(a);
    }
}

static void test_invalid_alignment(void)
{
    /* 闭集 {1,2,4,8,16} 之外一律非法：0、非 2 的幂、以及 32/64（虽是 2 的幂但不在闭集内） */
    static const size_t bad[] = { 0u, 3u, 5u, 6u, 7u, 9u, 12u, 17u, 24u, 32u, 64u, SIZE_MAX };
    lv_arena *a = lv_arena_create(64u);
    size_t used_before;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    CHECK(lv_arena_alloc(a, 1u, 1u) != NULL);
    used_before = lv_arena_used(a);
    CHECK(used_before == 1u);

    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        CHECK(lv_arena_alloc(a, 1u, bad[k]) == NULL);
    }
    CHECK(lv_arena_used(a) == used_before);   /* 非法对齐不消耗容量 */

    /* 容量未被偷走：剩余 63 字节仍可一次拿走 */
    CHECK(lv_arena_alloc(a, 63u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 64u);
    lv_arena_destroy(a);
}

static void test_null_arena(void)
{
    CHECK(lv_arena_alloc(NULL, 1u, 1u) == NULL);
    CHECK(lv_arena_alloc(NULL, 0u, 16u) == NULL);
    CHECK(lv_arena_alloc(NULL, 8u, 32u) == NULL);
    CHECK(lv_arena_used(NULL) == 0u);
    lv_arena_reset(NULL);
    lv_arena_destroy(NULL);
}

static void test_zero_length(void)
{
    lv_arena *a = lv_arena_create(16u);

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    CHECK(lv_arena_alloc(a, 0u, 1u) != NULL);
    CHECK(lv_arena_alloc(a, 0u, 16u) != NULL);
    CHECK(lv_is_aligned(lv_arena_alloc(a, 0u, 16u), 16u));
    CHECK(lv_arena_used(a) == 0u);              /* 零长度不推进 bump 指针 */

    CHECK(lv_arena_alloc(a, 1u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 1u);
    CHECK(lv_is_aligned(lv_arena_alloc(a, 0u, 8u), 8u));
    CHECK(lv_arena_used(a) == 1u);

    lv_arena_destroy(a);

    /* 对齐填充越过容量时，零长度也无法满足（NULL 严格等价于「无法满足」） */
    a = lv_arena_create(10u);
    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(lv_arena_alloc(a, 10u, 1u) != NULL);
    CHECK(lv_arena_alloc(a, 0u, 16u) == NULL);
    CHECK(lv_arena_used(a) == 10u);
    lv_arena_destroy(a);

    /* 边界（cap-3 已用 + 16 对齐填充放不下）：零长度仍返回 NULL，且不推进 used */
    a = lv_arena_create(15u);            /* 12 -> 16 的对齐填充需要 16 > 15 */
    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(lv_arena_alloc(a, 12u, 1u) != NULL);    /* cap - 3 */
    CHECK(lv_arena_used(a) == 12u);
    CHECK(lv_arena_alloc(a, 0u, 16u) == NULL);    /* 填充放不下 -> NULL */
    CHECK(lv_arena_used(a) == 12u);               /* 失败不消耗容量 */
    lv_arena_destroy(a);

    /* 对照：填充恰好放得下时，零长度成功且不推进 used */
    a = lv_arena_create(17u);            /* 14 -> 16 的填充 <= 17 */
    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(lv_arena_alloc(a, 14u, 1u) != NULL);    /* cap - 3 */
    CHECK(lv_arena_used(a) == 14u);
    CHECK(lv_arena_alloc(a, 0u, 16u) != NULL);
    CHECK(lv_arena_used(a) == 14u);
    lv_arena_destroy(a);
}

/* ---------- used ---------- */

static void test_used_accounting(void)
{
    lv_arena *a = lv_arena_create(64u);

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    CHECK(lv_arena_used(a) == 0u);
    CHECK(lv_arena_alloc(a, 1u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 1u);
    CHECK(lv_arena_alloc(a, 1u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 2u);
    CHECK(lv_arena_alloc(a, 1u, 8u) != NULL);    /* 填充 2 -> 8，再 +1 */
    CHECK(lv_arena_used(a) == 9u);
    CHECK(lv_arena_alloc(a, 1u, 4u) != NULL);    /* 填充 9 -> 12，再 +1 */
    CHECK(lv_arena_used(a) == 13u);
    CHECK(lv_arena_alloc(a, 3u, 16u) != NULL);   /* 填充 13 -> 16，再 +3 */
    CHECK(lv_arena_used(a) == 19u);
    CHECK(lv_arena_alloc(a, 0u, 1u) != NULL);    /* 零长度不推进 */
    CHECK(lv_arena_used(a) == 19u);
    CHECK(lv_arena_alloc(a, 45u, 1u) != NULL);   /* 剩余 45 字节一次拿走 */
    CHECK(lv_arena_used(a) == 64u);
    lv_arena_destroy(a);
}

/* ---------- reset ---------- */

static void test_reset_is_rewind(void)
{
    lv_arena *a = lv_arena_create(64u);
    unsigned char *p1;
    unsigned char *p2;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    p1 = (unsigned char *)lv_arena_alloc(a, 8u, 1u);
    CHECK(p1 != NULL);
    (void)memset(p1, 0x5A, 8u);
    CHECK(lv_arena_used(a) == 8u);

    lv_arena_reset(a);
    CHECK(lv_arena_used(a) == 0u);

    p2 = (unsigned char *)lv_arena_alloc(a, 8u, 1u);
    CHECK(p2 != NULL);
    CHECK(p2 == p1);                             /* O(1) 回绕：首块回到同一地址 */
    CHECK(lv_arena_used(a) == 8u);

    /* reset 后整块容量可再次用满（容量没有丢失） */
    lv_arena_reset(a);
    CHECK(lv_arena_alloc(a, 64u, 1u) != NULL);
    CHECK(lv_arena_used(a) == 64u);

    /* reset 幂等，且不释放控制块 */
    lv_arena_reset(a);
    lv_arena_reset(a);
    CHECK(lv_arena_used(a) == 0u);
    CHECK(lv_arena_alloc(a, 64u, 1u) != NULL);
    lv_arena_destroy(a);
}

static void test_reset_cycles_no_drift(void)
{
    lv_arena *a = lv_arena_create(256u);
    const unsigned char *first = NULL;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    for (size_t cycle = 0; cycle < 1000u; cycle++) {
        const unsigned char *p = (const unsigned char *)lv_arena_alloc(a, 256u, 1u);

        CHECK(p != NULL);
        if (cycle == 0u) {
            first = p;
        } else {
            CHECK(p == first);   /* 每轮回绕到同一地址：不累积、不泄漏 */
        }
        CHECK(lv_arena_used(a) == 256u);
        lv_arena_reset(a);
        CHECK(lv_arena_used(a) == 0u);
    }
    lv_arena_destroy(a);
}

/* ---------- 分配器隔离（I3：不得跨分配器） ---------- */

static void test_arena_isolation(void)
{
    lv_arena *a = lv_arena_create(96u);
    lv_arena *b = lv_arena_create(96u);
    unsigned char *pa;
    unsigned char *pb;
    uintptr_t ua;
    uintptr_t ub;

    CHECK(a != NULL);
    CHECK(b != NULL);
    if (a == NULL || b == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(b);
        return;
    }

    pa = (unsigned char *)lv_arena_alloc(a, 32u, 1u);
    pb = (unsigned char *)lv_arena_alloc(b, 32u, 1u);
    CHECK(pa != NULL);
    CHECK(pb != NULL);
    (void)memset(pa, 0x11, 32u);
    (void)memset(pb, 0x22, 32u);

    ua = (uintptr_t)pa;
    ub = (uintptr_t)pb;
    CHECK(ua + 32u <= ub || ub + 32u <= ua);   /* 两块内存不重叠 */

    lv_arena_reset(a);
    CHECK(lv_arena_used(a) == 0u);
    CHECK(lv_bytes_are(pb, 32u, 0x22));         /* 重置 A 不影响 B */
    lv_arena_destroy(a);
    CHECK(lv_bytes_are(pb, 32u, 0x22));         /* 销毁 A 不影响 B */
    CHECK(lv_arena_alloc(b, 32u, 1u) != NULL);  /* B 仍可继续分配 */
    CHECK(lv_arena_used(b) == 64u);
    lv_arena_destroy(b);
}

/* ---------- 混合压力 ---------- */

static void test_mixed_stress(void)
{
    enum { STRESS_BLOCKS = 128, STRESS_CAPACITY = 8192 };
    static const size_t aligns[] = { 1u, 2u, 4u, 8u, 16u };
    lv_arena *a = lv_arena_create(STRESS_CAPACITY);
    void *ptrs[STRESS_BLOCKS];
    size_t sizes[STRESS_BLOCKS];
    size_t placed = 0;
    size_t requested = 0;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    for (size_t i = 0; i < STRESS_BLOCKS; i++) {
        size_t align = aligns[i % (sizeof(aligns) / sizeof(aligns[0]))];
        size_t n = (i % 29u) + 1u;
        void *p = lv_arena_alloc(a, n, align);

        CHECK(p != NULL);
        if (p == NULL) {
            break;
        }
        CHECK(lv_is_aligned(p, align));
        CHECK(lv_arena_used(a) <= STRESS_CAPACITY);
        ptrs[placed] = p;
        sizes[placed] = n;
        (void)memset(p, (int)(i & 0xFFu), n);
        placed++;
        requested += n;
    }

    CHECK(placed == STRESS_BLOCKS);
    CHECK(lv_arena_used(a) >= requested);   /* 填充只会让 used 不小于请求总和 */

    /* 所有块在后续分配中未被踩踏：边界不重叠 */
    for (size_t i = 0; i < placed; i++) {
        CHECK(lv_bytes_are(ptrs[i], sizes[i], (unsigned char)(i & 0xFFu)));
    }
    lv_arena_destroy(a);
}

int main(void)
{
    test_create_destroy();
    test_create_rejects_impossible_capacity();
    test_zero_capacity();
    test_basic_alloc();
    test_single_request_too_big();
    test_alignment_closure();
    test_invalid_alignment();
    test_null_arena();
    test_zero_length();
    test_used_accounting();
    test_reset_is_rewind();
    test_reset_cycles_no_drift();
    test_arena_isolation();
    test_mixed_stress();

    (void)printf("test_arena: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
