/* test_bridge.c —— B8-b 单元测试：跨语言桥协议层
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 * 覆盖：lv_bridge_create / lv_bridge_register / lv_bridge_attach / lv_bridge_detach /
 *       lv_bridge_transfer_in / lv_bridge_transfer_out / lv_bridge_check_constraints /
 *       lv_bridge_count / lv_bridge_lang_at —— bridge.h 全部 9 个函数符号，无遗漏。
 *
 * 本层验证的是「桥」这个抽象，不是某一门语言（PROJECT.md 10.3）：
 * 这里没有 CPython，只有桩运行时 —— 语言侧 5 个 ops 函数由本文件实现，
 * 用来观测桥协议本身：三约束、句柄搬运、引用计数、attach/detach 时序。
 *
 * 记账（B8v U-3/U-4，bridge.h 契约）：按 (lang,handle) 分别记账；detach 要求全部句柄归零；
 * 语言侧 retain/release 失败必须零效果（先校验后修改）。这两条在 15b/15c/15d 有专门用例。
 *
 * 三层覆盖（与 test_registry / test_plugin 同法）：
 *   等价类：必填/可选成员、已注册/未注册语言、attached/detached、有/无在途引用、
 *           闭集内/外返回码、合法/伪造/语法无效句柄、三态的全部三值；
 *   边界：capacity 0 / 上限+1、语言名 0/63/64 字节、重复注册、容量满、
 *          引用计数 0/1/2、记账饱和、热路径零分配；
 *   性质：搬运成功即 retain(+1)、transfer_out 是 transfer_in 的逆、
 *          detach 是 attach 的逆（state 往返 + rt 身份）、有在途引用不得 detach、
 *         ops 失败不得留下半成品/不得记账、注册按值拷贝（调用方内存不参与）、
 *         语言侧收到的指针不含内核对象（C2）、三约束 check 不降格三态。
 *
 * 判据来源：派单表 + bridge.h 契约 + 规格 S4.4 / §14.2 I2 / §13.0；
 * 期望值不抄 bridge.c 的实现（实现与期望两个来源，否则测的是自己）。
 */
#include "bridge/bridge.h"
#include "kernel/sync.h"
#include "lv_mps.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 测试专用内部符号：定义在 src/bridge/bridge.c，不进公共头，不是 ABI 面
 * （与 B8-a 的 lv_host__inject_state、B8v 的注入入口同法、同裁定）。 */
extern lv_err lv_bridge__inject(lv_bridge *b, const char *lang, int which);
extern lv_err lv_bridge__inject_ref_sat(lv_bridge *b, const char *lang, const lv_handle *h);

/* 注入码：必须与 src/bridge/bridge.c 里的 LV_BRIDGE_INJ_* 一致（不能共享宏，故在此注明）。 */
#define INJ_C1_NO_HANDLE_OPS 1
#define INJ_C2_RETAINED_RT   2
#define INJ_C3_NO_ARENA      3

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
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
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
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_tri_name(a_),         \
                          lv_tri_name(x_));                                     \
        }                                                                       \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                          \
    do {                                                                        \
        uint32_t a_ = (uint32_t)(actual);                                       \
        uint32_t x_ = (uint32_t)(expected);                                     \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",        \
                          __FILE__, __LINE__, #actual, (unsigned)a_,            \
                          (unsigned)x_);                                        \
        }                                                                       \
    } while (0)

#define CHECK_STR_EQ(actual, expected)                                          \
    do {                                                                        \
        const char *a_ = (actual);                                              \
        const char *x_ = (expected);                                            \
        ++g_checks;                                                             \
        if (a_ == NULL || strcmp(a_, x_) != 0) {                                \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual,                          \
                          (a_ == NULL) ? "(null)" : a_, x_);                    \
        }                                                                       \
    } while (0)

/* ---------- 论域形态的编译期见证（C1 的结构部分） ----------
 *
 * C1「只搬句柄」不靠注释保证，靠类型：
 *   - 跨边界的数据类型只有 lv_handle（§7.3 的四字段句柄，24 字节值）；
 *   - lv_bridge_ops 只有 6 个指针大小的成员（1 个语言名 + 5 个函数指针），
 *     没有任何具名语言对象类型可以进来。
 * 若有人给 ops 表加一个「语言对象」字段，下面的 sizeof 断言立即编译失败。
 * 注意（报告 C-I1）：rt 是 void* —— 它是语言侧对象指针，但是**不透明**的；
 * 内核侧没有类型可以解释它，只能原样交回。 */
_Static_assert(sizeof(lv_handle) == 24u, "lv_handle 必须是 §7.3 的四字段 24 字节值");
_Static_assert(sizeof(lv_bridge_ops) == 6u * sizeof(void *),
               "lv_bridge_ops 只能有 6 个指针大小的成员（语言名 + 5 个函数指针）");

/* ---------- 桩运行时：语言侧 lv_bridge_ops 的实现 ----------
 *
 * 它记录每一次调用与每个指针参数，因此测试能观测：
 *   - 桥是否调用了 retain/release（以及次数、句柄值）；
 *   - 引用计数是否真的 ±1（语言侧自己的计数器）；
 *   - 桥是否把内核对象指针交给语言侧（C2 的运行时见证）；
 *   - 语言侧到零释放（frees）。
 */
#define STUB_MAX_REFS 64u
#define STUB_MAX_SEEN 64u

typedef struct {
    unsigned attach_calls;
    unsigned detach_calls;
    unsigned retain_calls;
    unsigned release_calls;
    unsigned refcount_calls;

    lv_err attach_rc;   /* 可注入失败 */
    lv_err detach_rc;
    lv_err retain_rc;
    lv_err release_rc;

    void *rt_next;      /* 下一次 attach 交出的运行时令牌 */
    void *rt_returned;  /* 最近一次成功 attach 交出的令牌 */
    void *detach_arg;   /* detach 收到的 rt（用于验证「逆接的是同一条命」） */

    lv_handle last_retain;
    lv_handle last_release;

    void *seen[STUB_MAX_SEEN]; /* 语言侧收到过的每个指针参数 */
    unsigned seen_len;

    struct { lv_handle h; uint32_t n; } refs[STUB_MAX_REFS];
    unsigned refs_len;
    unsigned frees;     /* 引用归零后由语言侧释放的次数 */
} stub_rt;

static stub_rt g_py;
static stub_rt g_lua;

static void stub_reset(stub_rt *s, uintptr_t token)
{
    (void)memset(s, 0, sizeof(*s));
    s->attach_rc = LV_OK;
    s->detach_rc = LV_OK;
    s->retain_rc = LV_OK;
    s->release_rc = LV_OK;
    s->rt_next = (void *)token;
}

static void stub_note(stub_rt *s, const void *p)
{
    if (s->seen_len < STUB_MAX_SEEN) {
        s->seen[s->seen_len] = (void *)p;
        s->seen_len += 1u;
    }
}

static int stub_ref_index(const stub_rt *s, const lv_handle *h)
{
    unsigned i;

    if (h == NULL) {
        return -1;
    }
    for (i = 0u; i < s->refs_len; ++i) {
        if (memcmp(&s->refs[i].h, h, sizeof(*h)) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static lv_err stub_attach(stub_rt *s, void **out_rt)
{
    s->attach_calls += 1u;
    stub_note(s, out_rt);
    if (out_rt != NULL) {
        *out_rt = s->rt_next;
    }
    if (s->attach_rc != LV_OK) {
        return s->attach_rc; /* 失败时故意把令牌写进 out 参数：检验桥不落半成品 */
    }
    s->rt_returned = s->rt_next;
    return LV_OK;
}

static lv_err stub_detach(stub_rt *s, void *rt)
{
    s->detach_calls += 1u;
    s->detach_arg = rt;
    stub_note(s, rt);
    return s->detach_rc;
}

static lv_err stub_retain(stub_rt *s, const lv_handle *h)
{
    int i;

    s->retain_calls += 1u;
    stub_note(s, h);
    if (h != NULL) {
        s->last_retain = *h;
    }
    if (s->retain_rc != LV_OK) {
        return s->retain_rc;
    }
    i = stub_ref_index(s, h);
    if (i < 0) {
        if (s->refs_len >= STUB_MAX_REFS) {
            return E_ARENA_FULL; /* 语言侧自己的额度耗尽 */
        }
        i = (int)s->refs_len;
        s->refs_len += 1u;
        s->refs[i].h = *h;
        s->refs[i].n = 0u;
    }
    s->refs[i].n += 1u;
    return LV_OK;
}

static lv_err stub_release(stub_rt *s, const lv_handle *h)
{
    int i;

    s->release_calls += 1u;
    stub_note(s, h);
    if (h != NULL) {
        s->last_release = *h;
    }
    if (s->release_rc != LV_OK) {
        return s->release_rc;
    }
    i = stub_ref_index(s, h);
    if (i < 0 || s->refs[i].n == 0u) {
        return E_STALE_HANDLE; /* 语言侧拒绝把计数减成负数（桥不该发出这种调用） */
    }
    s->refs[i].n -= 1u;
    if (s->refs[i].n == 0u) {
        s->frees += 1u; /* 到零由语言侧释放 */
    }
    return LV_OK;
}

static uint32_t stub_refcount(stub_rt *s, const lv_handle *h)
{
    int i;

    s->refcount_calls += 1u;
    stub_note(s, h);
    i = stub_ref_index(s, h);
    return (i < 0) ? 0u : s->refs[i].n;
}

/* 每个语言一套独立符号：ops 没有上下文参数，语言之间不能共享回调 */
static lv_err py_attach(void **out_rt) { return stub_attach(&g_py, out_rt); }
static lv_err py_detach(void *rt) { return stub_detach(&g_py, rt); }
static lv_err py_retain(const lv_handle *h) { return stub_retain(&g_py, h); }
static lv_err py_release(const lv_handle *h) { return stub_release(&g_py, h); }
static uint32_t py_refcount(const lv_handle *h) { return stub_refcount(&g_py, h); }

static lv_err lua_attach(void **out_rt) { return stub_attach(&g_lua, out_rt); }
static lv_err lua_detach(void *rt) { return stub_detach(&g_lua, rt); }
static lv_err lua_retain(const lv_handle *h) { return stub_retain(&g_lua, h); }
static lv_err lua_release(const lv_handle *h) { return stub_release(&g_lua, h); }
static uint32_t lua_refcount(const lv_handle *h) { return stub_refcount(&g_lua, h); }

static const lv_bridge_ops g_ops_py = { "python", py_attach, py_detach, py_retain,
                                        py_release, py_refcount };
static const lv_bridge_ops g_ops_lua = { "lua", lua_attach, lua_detach, lua_retain,
                                         lua_release, lua_refcount };

/* C1 的类型见证：每个函数指针只能接「句柄 / 标量 / 自身 rt」的签名。
 * 若有人把语言对象类型塞进参数，下面的初始化就在编译期失败。 */
static lv_err (*const g_c1_attach_witness)(void **) = py_attach;
static lv_err (*const g_c1_detach_witness)(void *) = py_detach;
static lv_err (*const g_c1_retain_witness)(const lv_handle *) = py_retain;
static lv_err (*const g_c1_release_witness)(const lv_handle *) = py_release;
static uint32_t (*const g_c1_refcount_witness)(const lv_handle *) = py_refcount;

/* ---------- 夹具 ---------- */

static lv_arena *g_arena;
static lv_handletab *g_ht;

static lv_bridge *make_bridge(uint32_t capacity)
{
    lv_bridge *b = lv_bridge_create(g_arena, capacity);

    ++g_checks;
    if (b == NULL) {
        ++g_failures;
        (void)fprintf(stderr, "FAIL make_bridge(%u): create 返回 NULL\n",
                      (unsigned)capacity);
    }
    return b;
}

static void fresh(void)
{
    stub_reset(&g_py, 0x1000u);
    stub_reset(&g_lua, 0x2000u);
}

/* 用真实句柄表产出句柄：桥只搬真实内核会发出的形状 */
static bool handle_new(lv_handle *out)
{
    if (lv_ht_insert(g_ht, KIND_READ, out) != LV_OK) {
        ++g_checks;
        ++g_failures;
        (void)fprintf(stderr, "FAIL handle_new: handletab 满\n");
        return false;
    }
    return true;
}

/* ================================================================ 测试 */

/* 1. create 的入参域与空桥观测 */
static void test_create_and_observers(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    CHECK_TRUE(lv_bridge_create(NULL, 4u) == NULL);
    CHECK_TRUE(lv_bridge_create(g_arena, 0u) == NULL);
    CHECK_TRUE(lv_bridge_create(g_arena, 0xFFFFFu + 1u) == NULL);

    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }
    CHECK_U32_EQ(lv_bridge_count(b), 0u);
    CHECK_TRUE(lv_bridge_lang_at(b, 0u) == NULL);
    CHECK_TRUE(lv_bridge_lang_at(b, 99u) == NULL);

    /* 空入参：只返回码/零，不崩溃（I2 的空指针面） */
    CHECK_U32_EQ(lv_bridge_count(NULL), 0u);
    CHECK_TRUE(lv_bridge_lang_at(NULL, 0u) == NULL);
    CHECK_ERR_EQ(lv_bridge_register(NULL, &g_ops_py), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_register(b, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_attach(NULL, "python"), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_attach(b, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_detach(NULL, "python"), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_detach(b, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_transfer_in(NULL, "python", &h), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, NULL, &h), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_transfer_out(NULL, "python", &h), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, NULL, &h), E_INTERNAL);
    CHECK_TRI_EQ(lv_bridge_check_constraints(NULL, "python"), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, NULL), TRI_UNDECIDABLE);
    /* 空桥：任何语言名都没注册 -> 判不了（不是 PROBLEM、更不是 LEGAL） */
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_UNDECIDABLE);

    /* 未 attach 的空桥的拒绝码 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_TYPE_MISMATCH);
}

/* 2. 必填项：attach / detach / retain / release 任一为 NULL 即拒绝注册 */
static void test_register_required_members(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;

    fresh();
    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }

    ops = g_ops_py;
    ops.attach = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_bridge_count(b), 0u);

    ops = g_ops_py;
    ops.detach = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_bridge_count(b), 0u);

    ops = g_ops_py;
    ops.retain = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_bridge_count(b), 0u);

    ops = g_ops_py;
    ops.release = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_bridge_count(b), 0u);

    /* 被拒的注册不得留下半成品：该语言仍未注册，attach 必须失败 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), E_TYPE_MISMATCH);

    /* refcount 是可选观测钩子：本层不消费它，因此不作必填（极小性）。
     * 缺它仍必须能注册、attach、搬运 —— 若谁把它改成必填，这两条会红。 */
    ops = g_ops_py;
    ops.refcount = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    {
        lv_handle h;
        if (handle_new(&h)) {
            CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
            CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
        }
    }
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 3. 语言名：NULL / 空串 / 63 / 64 字节 */
static void test_register_language_name(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;
    static char name63[64];
    static char name64[65];

    fresh();
    (void)memset(name63, 'a', 63u);
    name63[63] = '\0';
    (void)memset(name64, 'a', 64u);
    name64[64] = '\0';

    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }

    ops = g_ops_py;
    ops.lang = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_INTERNAL);
    ops.lang = "";
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_INTERNAL);
    ops.lang = name64;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_INTERNAL);
    CHECK_U32_EQ(lv_bridge_count(b), 0u);

    ops.lang = name63;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);
    CHECK_STR_EQ(lv_bridge_lang_at(b, 0u), name63);
    CHECK_ERR_EQ(lv_bridge_attach(b, name63), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, name63), LV_OK);
    /* 空串在生命周期入口上是「未注册语言」，不是 E_INTERNAL（码选择见报告） */
    CHECK_ERR_EQ(lv_bridge_attach(b, ""), E_TYPE_MISMATCH);
}

/* 4. 一个语言一个桥：重复注册被拒，首个注册保持有效 */
static void test_register_duplicate_language(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;

    fresh();
    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);

    /* 首个注册仍然有效：attach 走的是第一次注册的表 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.attach_calls, 1u);
    CHECK_U32_EQ(g_lua.attach_calls, 0u);

    /* 名字是身份：大小写/前后缀不同 -> 不同语言（不别名化） */
    ops = g_ops_lua;
    ops.lang = "python2";
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), LV_OK);
    ops.lang = "Python";
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), LV_OK); /* 大小写是不同语言名 */
    CHECK_U32_EQ(lv_bridge_count(b), 3u);
    CHECK_ERR_EQ(lv_bridge_attach(b, "Python"), LV_OK);
    CHECK_U32_EQ(g_lua.attach_calls, 1u);
    /* "python" 不会被 "python2"/"Python" 命中，也不会命中它们 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "pytho"), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python2x", &(lv_handle){1u, 1u, 1u, 0u}),
                 E_TYPE_MISMATCH);
}

/* 5. 容量：语言数上限与满额拒绝 */
static void test_register_capacity(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_lua), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 2u);

    /* 满额：第三个语言显式拒绝，不静默截断、不淘汰已注册项 */
    ops = g_ops_lua;
    ops.lang = "ruby";
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_ARENA_FULL);
    CHECK_U32_EQ(lv_bridge_count(b), 2u);
    /* 满额时重复注册仍是身份冲突（判据先于额度） */
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), E_TYPE_MISMATCH);
    /* 已注册的两个仍可用 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "lua"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "lua"), LV_OK);
}

/* 6. 注册按值拷贝：调用方的表/名字缓冲区之后改掉也不影响桥 */
static void test_register_copy_semantics(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;
    lv_handle h;
    char namebuf[16];

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    (void)strcpy(namebuf, "python");
    ops = g_ops_py;
    ops.lang = namebuf;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), LV_OK);

    /* 注册后把调用方的表与名字全部改掉（若桥存的是指针，下面全红） */
    (void)strcpy(namebuf, "hacked");
    ops.lang = namebuf;
    ops.attach = lua_attach;
    ops.retain = lua_retain;
    ops.release = lua_release;
    ops.detach = lua_detach;

    CHECK_STR_EQ(lv_bridge_lang_at(b, 0u), "python");
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.attach_calls, 1u);
    CHECK_U32_EQ(g_lua.attach_calls, 0u);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_U32_EQ(g_py.retain_calls, 1u);
        CHECK_U32_EQ(g_lua.retain_calls, 0u);
        CHECK_U32_EQ(py_refcount(&h), 1u);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    }
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_lua.detach_calls, 0u);
}

/* 7. attach / detach 是互逆的一对：state 往返 + rt 身份 */
static void test_attach_detach_inverse(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 未 attach 就 detach：逆不存在 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);

    /* attach：语言侧初始化被调用一次，桥记住交出的 rt */
    g_py.rt_next = (void *)(uintptr_t)0x1111u;
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.attach_calls, 1u);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 重复 attach：会再建一个运行时并丢掉第一个 -> 必须拒绝 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.attach_calls, 1u);

    /* detach：把 attach 交出的同一个 rt 交回去 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.detach_calls, 1u);
    CHECK_TRUE(g_py.detach_arg == (void *)(uintptr_t)0x1111u);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 重复 detach：逆只有一次 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 1u);

    /* 往返：detach 后可以重新 attach，且用新的运行时令牌 */
    g_py.rt_next = (void *)(uintptr_t)0x2222u;
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.attach_calls, 2u);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    }
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_TRUE(g_py.detach_arg == (void *)(uintptr_t)0x2222u);
    CHECK_U32_EQ(g_py.detach_calls, 2u);
}

/* 8. ops 失败：不得留下半成品，不得改状态，可原地重试 */
static void test_ops_failure_no_state(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);

    /* attach 失败：语言侧仍把令牌写进了 out 参数 -> 桥不得落任何状态 */
    g_py.attach_rc = E_NOT_READY;
    g_py.rt_next = (void *)(uintptr_t)0xBAD1u;
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), E_NOT_READY);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_NOT_READY);
    }
    /* 修复后原地重试成功，且 detach 接的是「成功那次」的令牌 */
    g_py.attach_rc = LV_OK;
    g_py.rt_next = (void *)(uintptr_t)0x600D1u;
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.attach_calls, 2u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_TRUE(g_py.detach_arg == (void *)(uintptr_t)0x600D1u);

    /* detach 失败：逆未完成 -> 必须保持 attached，允许重试 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    g_py.detach_rc = E_ARENA_FULL;
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_ARENA_FULL);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    }
    g_py.detach_rc = LV_OK;
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.detach_calls, 3u);

    /* 闭集外返回码归一化为 E_INTERNAL（外部代码不得把码表外的值穿进内核账本） */
    g_py.attach_rc = (lv_err)7;
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), E_INTERNAL);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
}

/* 9. transfer 的前置：目标语言已注册且已 attach */
static void test_transfer_prerequisites(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    if (!handle_new(&h)) {
        return;
    }

    /* 目标语言未注册 -> E_TYPE_MISMATCH（不是 E_NOT_READY / E_STALE） */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "lua", &h), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "lua", &h), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "", &h), E_TYPE_MISMATCH);

    /* 未 attach 就 transfer -> E_NOT_READY，语言侧一次都不该被叫 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_NOT_READY);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), E_NOT_READY);
    CHECK_U32_EQ(g_py.retain_calls, 0u);
    CHECK_U32_EQ(g_py.release_calls, 0u);

    /* attach 后放行 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    /* 已 attach 但没有任何搬入时搬出：桥侧账为 0，必须拒绝且不调 release
     * （若少了这条检查，语言侧计数会被减成负 / underflow） */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), E_NOT_READY);
    CHECK_U32_EQ(g_py.release_calls, 0u);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_U32_EQ(g_py.retain_calls, 1u);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    CHECK_U32_EQ(g_py.release_calls, 1u);

    /* detach 之后又回到「不能 transfer」 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_NOT_READY);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), E_NOT_READY);
    CHECK_U32_EQ(g_py.retain_calls, 1u);
    CHECK_U32_EQ(g_py.release_calls, 1u);
}

/* 10. 搬运成功即 retain(+1)：transfer_in 一次，语言侧计数 +1 */
static void test_transfer_increments_refcount(void)
{
    lv_bridge *b;
    lv_handle h1;
    lv_handle h2;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h1) || !handle_new(&h2)) {
        return;
    }

    CHECK_U32_EQ(py_refcount(&h1), 0u);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 1u);
    CHECK_U32_EQ(g_py.retain_calls, 1u);
    CHECK_TRUE(memcmp(&g_py.last_retain, &h1, sizeof(h1)) == 0);

    /* 同一句柄搬两次 -> 两次 retain */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 2u);
    CHECK_U32_EQ(g_py.retain_calls, 2u);

    /* 另一个句柄独立计数 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h2), LV_OK);
    CHECK_U32_EQ(py_refcount(&h2), 1u);
    CHECK_U32_EQ(py_refcount(&h1), 2u);

    /* transfer_out 是逆：每次 -1，到零由语言侧释放 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 1u);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 0u);
    CHECK_U32_EQ(g_py.frees, 1u);
    CHECK_U32_EQ(g_py.release_calls, 2u);
    CHECK_TRUE(memcmp(&g_py.last_release, &h1, sizeof(h1)) == 0);
    CHECK_U32_EQ(py_refcount(&h2), 1u);

    /* 第三次 out h1：h1 的记账项已出表（计数到零即移除），但 h2 还有 1 笔在途。
     * U-3 之后桥按 (lang,handle) 记账：h1 没有记账项 -> 桥直接 E_STALE_HANDLE，
     * 不把 release 转给语言侧（不靠语言侧「宽松返回 OK」兜底）。 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), E_STALE_HANDLE);
    CHECK_U32_EQ(g_py.release_calls, 2u);
    CHECK_U32_EQ(py_refcount(&h1), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY); /* h2 那笔还在途 */

    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h2), LV_OK);
    CHECK_U32_EQ(py_refcount(&h2), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 11. detach 时仍有在途引用：E_NOT_READY，不静默丢弃 */
static void test_detach_with_outstanding_refs(void)
{
    lv_bridge *b;
    lv_handle h1;
    lv_handle h2;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h1) || !handle_new(&h2)) {
        return;
    }

    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 2u);

    /* 两次搬运 = 两个在途引用：直接 detach 必须被拒，且不得静默替调用方 release */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);
    CHECK_U32_EQ(py_refcount(&h1), 2u);
    CHECK_U32_EQ(g_py.release_calls, 0u);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 只还一个仍不够 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);

    /* 跨句柄的不平衡：h1 还有一个在途，h2 的释放不能抵消它 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h2), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h2), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);

    /* 全部归还后才允许 detach，且引用计数确为 0 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_U32_EQ(g_py.detach_calls, 1u);
}

/* 12. ops 失败不得记账（retain 失败不 credit；release 失败不 drop） */
static void test_ops_failure_no_credit(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h)) {
        return;
    }

    /* retain 失败：搬运报错，语言侧 0 引用，桥侧也不得记在途（detach 仍可） */
    g_py.retain_rc = E_ARENA_FULL;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_ARENA_FULL);
    CHECK_U32_EQ(py_refcount(&h), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);

    /* 闭集内的失败码原样透传 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    g_py.retain_rc = E_STALE_HANDLE;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_STALE_HANDLE);
    CHECK_U32_EQ(py_refcount(&h), 0u);
    /* 闭集外归一化 */
    g_py.retain_rc = (lv_err)200;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_INTERNAL);
    CHECK_U32_EQ(py_refcount(&h), 0u);

    /* release 失败：transfer_out 报错，桥侧在途账保留 -> detach 仍被拒 */
    g_py.retain_rc = LV_OK;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_U32_EQ(py_refcount(&h), 1u);
    g_py.release_rc = E_NOT_READY;
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), E_NOT_READY);
    CHECK_U32_EQ(py_refcount(&h), 1u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 1u);
    /* 修复后可以完成逆 */
    g_py.release_rc = LV_OK;
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    CHECK_U32_EQ(py_refcount(&h), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 13. 句柄的语法有效性（I2 的可判定部分） */
static void test_handle_syntactic_validity(void)
{
    lv_bridge *b;
    lv_handle h;
    lv_handle bad;
    uint64_t epoch;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h)) {
        return;
    }
    epoch = lv_ht_epoch(g_ht);

    /* NULL / 零句柄 / resource_id==0 / gen==0：句柄表永远不会发出的形状 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", NULL), E_STALE_HANDLE);
    bad = (lv_handle){0u, 0u, 0u, 0u};
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &bad), E_STALE_HANDLE);
    bad = (lv_handle){epoch, 0u, 1u, 0u};
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &bad), E_STALE_HANDLE);
    bad = (lv_handle){epoch, 5u, 0u, 0u};
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &bad), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", NULL), E_STALE_HANDLE);
    CHECK_U32_EQ(g_py.retain_calls, 0u);
    CHECK_U32_EQ(g_py.release_calls, 0u);

    /* 真实句柄表产出的句柄：放行 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);

    /* 已知边界（报告 C-I3 / G-B8b-2）：语义有效性需要句柄表，本接口没有参数。
     * 伪造句柄（resource_id 超出表容量）在桥层判不了，会被接受 —— 这里把它钉住，
     * 以免有人误以为桥层已经校验过语义有效性。 */
    bad = (lv_handle){epoch, 9999u, 1u, 0u};
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &bad), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &bad), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 14. 三约束检查：三态不降格 */
static void test_check_constraints_three_state(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_lua), LV_OK);

    /* LEGAL：已注册、未 attach、载体齐全 */
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "lua"), TRI_LEGAL);

    /* UNDECIDABLE：输入缺失 / 对象不存在（不得降格成 PROBLEM 或 LEGAL） */
    CHECK_TRI_EQ(lv_bridge_check_constraints(NULL, "python"), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, NULL), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, ""), TRI_UNDECIDABLE);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "ruby"), TRI_UNDECIDABLE);

    /* attached 与「有在途引用」都是合法状态，不是违反 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    }
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 注入码：未注册语言 / 非法码 -> 显式错误，不改任何状态 */
    CHECK_ERR_EQ(lv_bridge__inject(b, "ruby", INJ_C1_NO_HANDLE_OPS), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_bridge__inject(b, "python", 99), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge__inject(NULL, "python", INJ_C1_NO_HANDLE_OPS), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge__inject(b, NULL, INJ_C1_NO_HANDLE_OPS), E_INTERNAL);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 每一条约束的载体被破坏 -> PROBLEM（每条用独立桥，互不污染） */
    {
        lv_bridge *bc1 = make_bridge(2u);
        lv_bridge *bc2 = make_bridge(2u);
        lv_bridge *bc3 = make_bridge(2u);

        if (bc1 != NULL) {
            CHECK_ERR_EQ(lv_bridge_register(bc1, &g_ops_py), LV_OK);
            CHECK_TRI_EQ(lv_bridge_check_constraints(bc1, "python"), TRI_LEGAL);
            CHECK_ERR_EQ(lv_bridge__inject(bc1, "python", INJ_C1_NO_HANDLE_OPS), LV_OK);
            CHECK_TRI_EQ(lv_bridge_check_constraints(bc1, "python"), TRI_PROBLEM);
        }
        if (bc2 != NULL) {
            CHECK_ERR_EQ(lv_bridge_register(bc2, &g_ops_py), LV_OK);
            CHECK_ERR_EQ(lv_bridge_attach(bc2, "python"), LV_OK);
            CHECK_ERR_EQ(lv_bridge__inject(bc2, "python", INJ_C2_RETAINED_RT), LV_OK);
            CHECK_TRI_EQ(lv_bridge_check_constraints(bc2, "python"), TRI_PROBLEM);
        }
        if (bc3 != NULL) {
            CHECK_ERR_EQ(lv_bridge_register(bc3, &g_ops_py), LV_OK);
            CHECK_ERR_EQ(lv_bridge__inject(bc3, "python", INJ_C3_NO_ARENA), LV_OK);
            CHECK_TRI_EQ(lv_bridge_check_constraints(bc3, "python"), TRI_PROBLEM);
        }
    }
}

/* 15. 记账饱和：不得回绕把「有在途」变成「无在途」（按句柄饱和） */
static void test_outstanding_saturation(void)
{
    lv_bridge *b;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h)) {
        return;
    }

    CHECK_ERR_EQ(lv_bridge__inject_ref_sat(b, "python", &h), LV_OK);
    /* 饱和不是约束违反：它仍是可解释的状态 */
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    /* 额度耗尽：显式拒绝，且不得调语言侧产生无法记账的引用 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_ARENA_FULL);
    CHECK_U32_EQ(g_py.retain_calls, 0u);
    CHECK_U32_EQ(g_py.refcount_calls, 0u);
    /* 有在途账（饱和）时 detach 必须被拒 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);
    /* 注入入口自己的入参域 */
    CHECK_ERR_EQ(lv_bridge__inject_ref_sat(NULL, "python", &h), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge__inject_ref_sat(b, NULL, &h), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge__inject_ref_sat(b, "python", NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge__inject_ref_sat(b, "ruby", &h), E_STALE_HANDLE);
}

/* 15b. U-3：按 (lang, handle) 分别记账 —— 错配搬出不能抵账 */
static void test_per_handle_accounting(void)
{
    lv_bridge *b;
    lv_handle h1;
    lv_handle h2;

    fresh();
    b = make_bridge(2u);
    if (b == NULL || !handle_new(&h1) || !handle_new(&h2)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);

    /* in h1：只有 h1 有账 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(g_py.retain_calls, 1u);

    /* out h2：h2 从未搬入 -> 桥自己拒绝（不调语言侧，不靠语言侧兜底） */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h2), E_STALE_HANDLE);
    CHECK_U32_EQ(g_py.release_calls, 0u);
    CHECK_U32_EQ(py_refcount(&h2), 0u);

    /* 错配搬出之后 detach 仍被拒：h1 的账还在（关键：不能只看总数） */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_U32_EQ(g_py.detach_calls, 0u);
    CHECK_U32_EQ(py_refcount(&h1), 1u);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    /* 配对归还后 detach 才成功 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py_refcount(&h1), 0u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);

    /* 两个语言对同一句柄各自记账，互不抵消 */
    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_lua), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "lua"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "lua", &h1), E_NOT_READY); /* lua 无账 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "lua"), LV_OK);                  /* lua 可单独 detach */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);         /* python 的账还在 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 15c. U-4：语言侧失败必须零效果（先校验、后修改） */
static void test_failure_zero_effect(void)
{
    lv_bridge *b;
    lv_handle h1;
    lv_handle h2;

    fresh();
    b = make_bridge(2u);
    if (b == NULL || !handle_new(&h1) || !handle_new(&h2)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);

    /* release 失败：账不得被吞掉（否则 detach 提前放行 = 静默丢弃） */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    g_py.release_rc = E_ARENA_FULL;
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), E_ARENA_FULL);
    CHECK_U32_EQ(py_refcount(&h1), 1u);
    CHECK_U32_EQ(g_py.release_calls, 1u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY); /* 账原样保留 */
    /* 语言侧修复后可重试 */
    g_py.release_rc = LV_OK;
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);

    /* retain 失败：新句柄不得留下记账项（否则 detach 永不可达） */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    g_py.retain_rc = E_ARENA_FULL;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h2), E_ARENA_FULL);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK); /* 失败零效果 */
    /* 闭集外码同样零效果（归一化后仍不记账） */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    g_py.retain_rc = (lv_err)200;
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h2), E_INTERNAL);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    g_py.retain_rc = LV_OK;
    g_py.release_rc = LV_OK;
}

/* 15d. 记账表扩容：不同句柄数超过初始容量后仍逐句柄记账 */
static void test_ref_table_growth(void)
{
    lv_bridge *b;
    lv_handle hs[24];
    uint32_t i;
    bool ok = true;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    for (i = 0u; i < 24u; ++i) {
        if (!handle_new(&hs[i])) {
            ok = false;
            break;
        }
    }
    CHECK_TRUE(ok);
    if (!ok) {
        return;
    }
    for (i = 0u; i < 24u; ++i) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &hs[i]), LV_OK);
    }
    CHECK_U32_EQ(g_py.retain_calls, 24u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY); /* 24 笔在途 */
    for (i = 0u; i < 24u; ++i) {
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &hs[i]), LV_OK);
    }
    CHECK_U32_EQ(g_py.release_calls, 24u);
    CHECK_U32_EQ(g_py.frees, 24u);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
}

/* 15e. 记账表扩容失败：E_ARENA_FULL 且零效果（容量路径） */
static void test_ref_table_growth_failure(void)
{
    /* 用探测 arena 量出 create 的精确占用，再用「刚好够 create + 64 B」的 arena 重建桥：
     * 第 17 个不同句柄需要 16 -> 32 项扩容（1024 B），必然分配失败。句柄表用独立 arena。 */
    lv_arena *ht_arena = lv_arena_create((size_t)1u << 20);
    lv_handletab *ht = NULL;
    lv_arena *probe = NULL;
    lv_arena *a = NULL;
    lv_bridge *b = NULL;
    lv_handle hs[17];
    size_t need;
    uint32_t i;
    unsigned retain_before;

    fresh();
    if (ht_arena == NULL) {
        return;
    }
    ht = lv_ht_create(ht_arena, 64u);
    if (ht == NULL) {
        lv_arena_destroy(ht_arena);
        return;
    }
    for (i = 0u; i < 17u; ++i) {
        if (lv_ht_insert(ht, KIND_READ, &hs[i]) != LV_OK) {
            lv_arena_destroy(ht_arena);
            return;
        }
    }
    probe = lv_arena_create(4096u);
    if (probe == NULL) {
        lv_arena_destroy(ht_arena);
        return;
    }
    b = lv_bridge_create(probe, 1u);
    if (b == NULL) {
        lv_arena_destroy(probe);
        lv_arena_destroy(ht_arena);
        return;
    }
    need = lv_arena_used(probe);
    lv_arena_destroy(probe);

    a = lv_arena_create(need + 64u);
    if (a == NULL) {
        lv_arena_destroy(ht_arena);
        return;
    }
    b = lv_bridge_create(a, 1u);
    CHECK_TRUE(b != NULL);
    if (b != NULL) {
        CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
        CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
        for (i = 0u; i < 16u; ++i) {
            CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &hs[i]), LV_OK);
        }
        retain_before = g_py.retain_calls;
        /* 扩容失败：显式拒绝、不调语言侧（零效果） */
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &hs[16]), E_ARENA_FULL);
        CHECK_U32_EQ(g_py.retain_calls, retain_before);
        CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
        for (i = 0u; i < 16u; ++i) {
            CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &hs[i]), LV_OK);
        }
        CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    }
    lv_arena_destroy(a);
    lv_arena_destroy(ht_arena);
}

/* 16. 语言侧收到的指针：只有自己的 rt 与 const lv_handle*（C2 运行时见证） */
static void test_c2_no_kernel_pointer_reaches_language(void)
{
    lv_bridge *b;
    lv_handle h;
    uint32_t i;
    bool bridge_seen = false;
    bool arena_seen = false;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (!handle_new(&h)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);

    /* 桩记录了 attach 的 out 指针、detach 的 rt、retain/release 的句柄指针。
     * 其中不得出现桥对象或 arena 的地址 —— 那才是「把内核指针交给语言侧」。 */
    CHECK_TRUE(g_py.seen_len >= 4u);
    for (i = 0u; i < g_py.seen_len; ++i) {
        if (g_py.seen[i] == (void *)b) {
            bridge_seen = true;
        }
        if (g_py.seen[i] == (void *)g_arena) {
            arena_seen = true;
        }
    }
    CHECK_TRUE(!bridge_seen);
    CHECK_TRUE(!arena_seen);

    /* rt 身份：detach 收到的是 attach 交出的那个令牌，不是内核对象 */
    CHECK_TRUE(g_py.detach_arg == g_py.rt_returned);
    /* 句柄按值/按指针传递：语言侧看到的句柄值就是调用方给的 */
    CHECK_TRUE(memcmp(&g_py.last_retain, &h, sizeof(h)) == 0);
    CHECK_TRUE(memcmp(&g_py.last_release, &h, sizeof(h)) == 0);
}

/* 17. 观测接口：count 与 lang_at */
static void test_count_and_lang_at(void)
{
    lv_bridge *b;
    const char *name0 = NULL;
    const char *name1 = NULL;

    fresh();
    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }
    CHECK_U32_EQ(lv_bridge_count(b), 0u);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);
    name0 = lv_bridge_lang_at(b, 0u);
    CHECK_STR_EQ(name0, "python");
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_lua), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 2u);
    name1 = lv_bridge_lang_at(b, 1u);
    CHECK_STR_EQ(name1, "lua");
    /* 顺序 = 注册序 */
    CHECK_STR_EQ(lv_bridge_lang_at(b, 0u), "python");
    CHECK_STR_EQ(lv_bridge_lang_at(b, 1u), "lua");
    CHECK_TRUE(lv_bridge_lang_at(b, 2u) == NULL);
    CHECK_TRUE(lv_bridge_lang_at(b, 0xFFFFFFFFu) == NULL);
    /* 指针生命周期：桥活着时返回的串稳定可用（再次查询内容一致） */
    CHECK_STR_EQ(lv_bridge_lang_at(b, 0u), lv_bridge_lang_at(b, 0u));
}

/* 18. 热路径零分配：create 之后不再消耗 arena 字节 */
static void test_zero_alloc_hot_path(void)
{
    lv_bridge *b;
    lv_handle h;
    size_t used;

    fresh();
    b = make_bridge(4u);
    if (b == NULL) {
        return;
    }
    used = lv_arena_used(g_arena);
    if (!handle_new(&h)) {
        return;
    }
    used = lv_arena_used(g_arena);

    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_lua), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
    (void)lv_bridge_count(b);
    (void)lv_bridge_lang_at(b, 1u);
    CHECK_U32_EQ(lv_arena_used(g_arena), (uint32_t)used);
}

/* 19. C1 类型见证（运行期引用，确保静态见证真的参与编译） */
static void test_c1_type_witness(void)
{
    CHECK_TRUE(g_c1_attach_witness == py_attach);
    CHECK_TRUE(g_c1_detach_witness == py_detach);
    CHECK_TRUE(g_c1_retain_witness == py_retain);
    CHECK_TRUE(g_c1_release_witness == py_release);
    CHECK_TRUE(g_c1_refcount_witness == py_refcount);
    /* 句柄是 24 字节值；ops 表是 6 个指针 —— 没有语言对象类型的位置 */
    CHECK_U32_EQ(sizeof(lv_handle), 24u);
    CHECK_U32_EQ(sizeof(lv_bridge_ops), (uint32_t)(6u * sizeof(void *)));
}

/* 20. 与负例一一对应的「核心拒绝」再断言（负例指向的行为在本文件自证） */
static void test_required_negative_expectations(void)
{
    lv_bridge *b;
    lv_bridge_ops ops;
    lv_bridge *bc;
    lv_handle h;

    fresh();
    b = make_bridge(2u);
    if (b == NULL) {
        return;
    }

    /* 必填项缺失（负例 neg_bridge_ops_null_*） */
    ops = g_ops_py;
    ops.attach = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    ops = g_ops_py;
    ops.detach = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    ops = g_ops_py;
    ops.retain = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);
    ops = g_ops_py;
    ops.release = NULL;
    CHECK_ERR_EQ(lv_bridge_register(b, &ops), E_TYPE_MISMATCH);

    /* 重复注册（neg_bridge_duplicate_lang） */
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_py), E_TYPE_MISMATCH);
    /* 未注册语言搬运（neg_bridge_unregistered_lang） */
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "lua", &h), E_TYPE_MISMATCH);
    }
    /* 未 attach 就 transfer（neg_bridge_transfer_before_attach） */
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), E_NOT_READY);
    }
    /* 在途引用未归还就 detach（neg_bridge_detach_with_refs） */
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    if (handle_new(&h)) {
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
        CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
        CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    }
    /* 重复 detach（neg_bridge_detach_twice） */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);

    /* 三约束注入（neg_bridge_constraint_c1/c2/c3） */
    bc = make_bridge(2u);
    if (bc != NULL) {
        CHECK_ERR_EQ(lv_bridge_register(bc, &g_ops_py), LV_OK);
        CHECK_ERR_EQ(lv_bridge__inject(bc, "python", INJ_C1_NO_HANDLE_OPS), LV_OK);
        CHECK_TRI_EQ(lv_bridge_check_constraints(bc, "python"), TRI_PROBLEM);
    }
}

/* ======================================================================
 * T3 并发测试：桥的 (lang, handle) 记账原子化 + 记账表锁（D-025 表第 6 项）
 *
 * 判据（派单「必须有的并发测试」第 2 条）：
 *   1. 8 线程并发 retain/release **同一 handle** -> 最终计数精确归零；
 *   2. 中途账面必须精确：8 次并发搬入后 detach 必须被拒（少记一笔就会成功）；
 *   3. 语言侧观察到的 retain/release 次数与桥侧记账双向一致（无丢更新、无幽灵引用）。
 *
 * 为什么「最终归零」要用 detach 证明：本层没有 outstanding 观测接口，而 detach 的
 * 前置恰好是「该语言没有任何句柄的记账项」（U-3）。所以 detach 成功 = 账面归零的
 * 可判定证据；detach 被拒 = 确实还有在途账。
 *
 * 反脆弱纪律：等待有迭代上限；工作线程只调 API，断言在主线程 join 后做。
 * ====================================================================== */

#define BCONC_THREADS     8u
#define BCONC_PER_THREAD  100u
#define BCONC_SPIN_BUDGET 200000000u

/* 并发测试专用语言桩：计数器必须是原子的 —— 否则被测的是测试自己的数据竞争，
 * 而不是桥的记账。语言侧自身引用计数也用原子（它模拟「语言运行时」的账）。 */
typedef struct {
    lv_atomic_u32 attach_calls;
    lv_atomic_u32 detach_calls;
    lv_atomic_u32 retain_calls;
    lv_atomic_u32 release_calls;
    lv_atomic_u32 lang_ok;      /* 语言侧自持引用数（模拟运行时引用计数） */
    lv_atomic_u32 block;        /* 1 = retain 回调停在窗口里（供 detach 竞争测试） */
    lv_atomic_u32 block_entered;/* 已进入被阻塞 retain 的线程数 */
    lv_atomic_u32 block_release;/* 1 = 放行被阻塞的 retain */
} bconc_stub;

static bconc_stub   g_bconc;
static lv_atomic_u32 g_bconc_go;

static lv_err bconc_attach(void **out_rt)
{
    (void)lv_a32_add(&g_bconc.attach_calls, 1u);
    if (out_rt != NULL) {
        *out_rt = (void *)&g_bconc; /* 不透明令牌 */
    }
    return LV_OK;
}

static lv_err bconc_detach(void *rt)
{
    if (rt != (void *)&g_bconc) {
        return E_INTERNAL; /* 逆必须收到 attach 交出的同一个令牌 */
    }
    (void)lv_a32_add(&g_bconc.detach_calls, 1u);
    return LV_OK;
}

static lv_err bconc_retain(const lv_handle *h)
{
    (void)h;
    (void)lv_a32_add(&g_bconc.retain_calls, 1u);
    if (lv_a32_load(&g_bconc.block) != 0u) {
        uint32_t i;

        (void)lv_a32_add(&g_bconc.block_entered, 1u);
        /* 把「语言侧调用在途」做成稳定窗口：主线程在此时尝试 detach */
        for (i = 0u; i < BCONC_SPIN_BUDGET; ++i) {
            if (lv_a32_load(&g_bconc.block_release) != 0u) {
                break;
            }
        }
    }
    (void)lv_a32_add(&g_bconc.lang_ok, 1u);
    return LV_OK;
}

static lv_err bconc_release(const lv_handle *h)
{
    (void)h;
    (void)lv_a32_add(&g_bconc.release_calls, 1u);
    (void)lv_a32_sub(&g_bconc.lang_ok, 1u);
    return LV_OK;
}

static const lv_bridge_ops g_ops_conc = { "conc", bconc_attach, bconc_detach, bconc_retain,
                                          bconc_release, NULL };

static void bconc_reset(void)
{
    lv_a32_init(&g_bconc.attach_calls, 0u);
    lv_a32_init(&g_bconc.detach_calls, 0u);
    lv_a32_init(&g_bconc.retain_calls, 0u);
    lv_a32_init(&g_bconc.release_calls, 0u);
    lv_a32_init(&g_bconc.lang_ok, 0u);
    lv_a32_init(&g_bconc.block, 0u);
    lv_a32_init(&g_bconc.block_entered, 0u);
    lv_a32_init(&g_bconc.block_release, 0u);
    lv_a32_init(&g_bconc_go, 0u);
}

static void bconc_gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < BCONC_SPIN_BUDGET; ++i) {
        if (lv_a32_load(&g_bconc_go) != 0u) {
            return;
        }
    }
}

/* 每个线程做 rounds 次搬入、再 rounds 次搬出（同一 handle）。 */
typedef struct {
    lv_bridge      *b;
    const lv_handle *h;
    uint32_t        rounds;
    lv_atomic_u32  *in_ok;
    lv_atomic_u32  *out_ok;
    lv_atomic_u32  *bad;
} bconc_arg;

static void *bconc_worker(void *v)
{
    bconc_arg *a = (bconc_arg *)v;
    uint32_t   i;

    bconc_gate_wait();
    for (i = 0u; i < a->rounds; ++i) {
        if (lv_bridge_transfer_in(a->b, "conc", a->h) == LV_OK) {
            (void)lv_a32_add(a->in_ok, 1u);
        } else {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    for (i = 0u; i < a->rounds; ++i) {
        if (lv_bridge_transfer_out(a->b, "conc", a->h) == LV_OK) {
            (void)lv_a32_add(a->out_ok, 1u);
        } else {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    return NULL;
}

/* 判据 1：8 线程 x 100 次 retain/release 同一 handle -> 最终计数精确归零。 */
static void test_bridge_concurrent_same_handle(void)
{
    lv_bridge      *b = make_bridge(2u);
    pthread_t       t[BCONC_THREADS];
    bconc_arg       args[BCONC_THREADS];
    lv_atomic_u32   in_ok;
    lv_atomic_u32   out_ok;
    lv_atomic_u32   bad;
    lv_handle       h;
    uint32_t        made = 0u;
    uint32_t        i;

    fresh();
    bconc_reset();
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_conc), LV_OK);
    if (!handle_new(&h)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_attach(b, "conc"), LV_OK);

    lv_a32_init(&in_ok, 0u);
    lv_a32_init(&out_ok, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < BCONC_THREADS; ++i) {
        args[i].b = b;
        args[i].h = &h;
        args[i].rounds = BCONC_PER_THREAD;
        args[i].in_ok = &in_ok;
        args[i].out_ok = &out_ok;
        args[i].bad = &bad;
    }
    for (i = 0u; i < BCONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, bconc_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_TRUE(made == BCONC_THREADS);
    lv_a32_store(&g_bconc_go, 1u); /* 同时起跑 */
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    /* 每一笔搬入/搬出都必须成功（记账表不因并发而满/丢项） */
    CHECK_U32_EQ(lv_a32_load(&in_ok), BCONC_THREADS * BCONC_PER_THREAD);
    CHECK_U32_EQ(lv_a32_load(&out_ok), BCONC_THREADS * BCONC_PER_THREAD);
    CHECK_U32_EQ(lv_a32_load(&bad), 0u);
    /* 桥侧发出的 +1/-1 与语言侧收到的次数严格相等（无丢更新、无幽灵调用） */
    CHECK_U32_EQ(lv_a32_load(&g_bconc.retain_calls), BCONC_THREADS * BCONC_PER_THREAD);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.release_calls), BCONC_THREADS * BCONC_PER_THREAD);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.lang_ok), 0u);

    /* 精确归零的最强证据：detach 的前置是「该语言没有任何句柄记账项」（U-3） */
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.detach_calls), 1u);
    /* 重新 attach 后：账面上已无 h 的记账项（残留会在这里暴露）。
     * 先看第一道门：该语言账目全空 -> E_NOT_READY（U-3 的生命周期式拒绝）。 */
    CHECK_ERR_EQ(lv_bridge_attach(b, "conc"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "conc", &h), E_NOT_READY);
    /* 给同语言的**另一个**句柄记一笔，使账目非空；此时对 h 的搬出必须 E_STALE_HANDLE
     * —— 若 h 还有残留记账项，这里会变成 LV_OK（静默泄漏的痕迹）。 */
    {
        lv_handle h2;

        if (handle_new(&h2)) {
            CHECK_ERR_EQ(lv_bridge_transfer_in(b, "conc", &h2), LV_OK);
            CHECK_ERR_EQ(lv_bridge_transfer_out(b, "conc", &h), E_STALE_HANDLE);
            CHECK_ERR_EQ(lv_bridge_transfer_out(b, "conc", &h2), LV_OK);
        }
    }
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), LV_OK);
}

/* 判据 2：并发「各搬入一次」后账面必须精确为 8 —— 少记一笔 detach 就会成功。 */
typedef struct {
    lv_bridge       *b;
    const lv_handle *h;
    bool             is_in;   /* true = transfer_in，false = transfer_out */
    lv_err           rc;
} bconc_once_arg;

static void *bconc_once_worker(void *v)
{
    bconc_once_arg *a = (bconc_once_arg *)v;

    bconc_gate_wait();
    if (a->is_in) {
        a->rc = lv_bridge_transfer_in(a->b, "conc", a->h);
    } else {
        a->rc = lv_bridge_transfer_out(a->b, "conc", a->h);
    }
    return NULL;
}

static uint32_t bconc_run_once(const lv_bridge *b, const lv_handle *h, bool is_in)
{
    pthread_t      t[BCONC_THREADS];
    bconc_once_arg args[BCONC_THREADS];
    uint32_t       made = 0u;
    uint32_t       ok = 0u;
    uint32_t       i;

    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < BCONC_THREADS; ++i) {
        args[i].b = (lv_bridge *)(void *)b;
        args[i].h = h;
        args[i].is_in = is_in;
        args[i].rc = E_INTERNAL;
    }
    lv_a32_store(&g_bconc_go, 0u);
    for (i = 0u; i < BCONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, bconc_once_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_TRUE(made == BCONC_THREADS);
    lv_a32_store(&g_bconc_go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    for (i = 0u; i < BCONC_THREADS; ++i) {
        if (args[i].rc == LV_OK) {
            ok += 1u;
        } else {
            CHECK_ERR_EQ(args[i].rc, is_in ? E_ARENA_FULL : E_NOT_READY);
        }
    }
    return ok;
}

static void test_bridge_concurrent_outstanding_exact(void)
{
    lv_bridge *b = make_bridge(2u);
    lv_handle  h;

    fresh();
    bconc_reset();
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_conc), LV_OK);
    if (!handle_new(&h)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_attach(b, "conc"), LV_OK);

    /* 8 笔并发搬入：账面必须恰好 8（少一笔 detach 就会"成功"并静默泄漏） */
    CHECK_U32_EQ(bconc_run_once(b, &h, true), BCONC_THREADS);
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.detach_calls), 0u);

    /* 8 笔并发搬出：账面精确归零 */
    CHECK_U32_EQ(bconc_run_once(b, &h, false), BCONC_THREADS);
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.lang_ok), 0u);
}

/* 判据 3（U-3 的并发形态）：transfer_in 在语言侧调用在途时，记账必须**已经**发生，
 * 否则并发的 detach 会看到「账面为 0」并成功 —— 那正是「成功 + 泄漏 + 无痕迹」。
 * 本测试用「retain 回调停在窗口里」把这一刻做成稳定状态：
 *   在途 retain -> detach 必须被拒 -> 放行 -> 搬入成功 -> 账面 1 笔 -> 归还 -> detach 成功。
 * 反例面：若实现改成「先调语言侧、成功后才记账」，这里 detach 会在在途窗口里成功。 */
typedef struct {
    lv_bridge       *b;
    const lv_handle *h;
    lv_err           rc;
} bconc_block_arg;

static void *bconc_block_worker(void *v)
{
    bconc_block_arg *a = (bconc_block_arg *)v;

    a->rc = lv_bridge_transfer_in(a->b, "conc", a->h);
    return NULL;
}

static void test_bridge_concurrent_detach_vs_transfer(void)
{
    lv_bridge       *b = make_bridge(2u);
    bconc_block_arg  a;
    pthread_t        t;
    lv_handle        h;
    uint32_t         made = 0u;
    uint32_t         i;

    fresh();
    bconc_reset();
    CHECK_ERR_EQ(lv_bridge_register(b, &g_ops_conc), LV_OK);
    if (!handle_new(&h)) {
        return;
    }
    CHECK_ERR_EQ(lv_bridge_attach(b, "conc"), LV_OK);

    lv_a32_store(&g_bconc.block, 1u); /* 让下一次 retain 停在窗口里 */
    a.b = b;
    a.h = &h;
    a.rc = E_INTERNAL;
    if (pthread_create(&t, NULL, bconc_block_worker, &a) == 0) {
        made = 1u;
    }
    CHECK_TRUE(made == 1u);
    for (i = 0u; i < BCONC_SPIN_BUDGET; ++i) {
        if (lv_a32_load(&g_bconc.block_entered) != 0u) {
            break;
        }
    }
    CHECK_U32_EQ(lv_a32_load(&g_bconc.block_entered), 1u); /* 确实停在窗口里 */

    /* 关键断言：语言侧调用在途时账面必须非零 -> detach 必须被拒 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.detach_calls), 0u); /* 语言侧 detach 一次都没被调 */

    lv_a32_store(&g_bconc.block_release, 1u); /* 放行在途 retain */
    if (made == 1u) {
        (void)pthread_join(t, NULL);
    }
    CHECK_ERR_EQ(a.rc, LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), E_NOT_READY); /* 账面 1 笔 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "conc", &h), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "conc"), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&g_bconc.lang_ok), 0u);
}

/* ================================================================ main */

int main(void)
{
    g_arena = lv_arena_create((size_t)4u * 1024u * 1024u);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: cannot create test arena\n");
        return 1;
    }
    g_ht = lv_ht_create(g_arena, 64u);
    if (g_ht == NULL) {
        (void)fprintf(stderr, "FATAL: cannot create handle table\n");
        lv_arena_destroy(g_arena);
        return 1;
    }

    test_create_and_observers();
    test_register_required_members();
    test_register_language_name();
    test_register_duplicate_language();
    test_register_capacity();
    test_register_copy_semantics();
    test_attach_detach_inverse();
    test_ops_failure_no_state();
    test_transfer_prerequisites();
    test_transfer_increments_refcount();
    test_detach_with_outstanding_refs();
    test_ops_failure_no_credit();
    test_handle_syntactic_validity();
    test_check_constraints_three_state();
    test_outstanding_saturation();
    test_per_handle_accounting();
    test_failure_zero_effect();
    test_ref_table_growth();
    test_ref_table_growth_failure();
    test_c2_no_kernel_pointer_reaches_language();
    test_count_and_lang_at();
    test_zero_alloc_hot_path();
    test_c1_type_witness();
    test_required_negative_expectations();
    test_bridge_concurrent_same_handle();
    test_bridge_concurrent_outstanding_exact();
    test_bridge_concurrent_detach_vs_transfer();

    lv_arena_destroy(g_arena);

    (void)printf("unit test_bridge: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
