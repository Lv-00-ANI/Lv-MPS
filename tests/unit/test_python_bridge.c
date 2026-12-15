/* test_python_bridge.c -- B8-py 单元测试：真实 CPython 桥
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 * 覆盖：lv_bridge_ops 五个函数（lang / attach / detach / retain / release / refcount）
 *       在**真实 CPython 3.14** 上的行为，以及 attach/detach 与解释器生命周期、
 *       GIL 纪律、PyLong 句柄承载、Python 侧 del 触发 release、并发 retain/release。
 *
 * 与 test_bridge.c 的分工（PROJECT.md 10.3）：
 *   - test_bridge.c 用桩运行时验证「与语言无关的桥协议」；
 *   - 本文件用真解释器验证「CPython 集成」：Py_Initialize/Py_Finalize、GIL、
 *     PyObject 操作、Python 侧对象的析构语义。
 * 两者验证的东西不同，不能互相替代（规格 S10.3）。
 *
 * 判据来源：派单表 1-5 + bridge.h 契约 + 规格 S4.4 / §7.3 / §13.0。
 * 期望值不抄 python_bridge.c 的实现（实现与期望两个来源，否则测的是自己）。
 *
 * 测试入口全部经 src/bridge/python_internal.h（内部头，非 ABI 面）；
 * 本文件不 include Python.h，因此测试编译行不需要 CPython 头路径，
 * 只需要链接期导入库（Makefile 的 $(PY_LIB)）。
 */
#include "bridge/python_internal.h"
#include "lv_mps.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- 编译期形态见证：跨语言只有 lv_handle 值 ---------- */

/* 句柄是 24 字节四字段值（规格 §7.3）；ops 表是 6 个指针（1 语言名 + 5 函数指针），
 * 没有任何具名语言对象类型的位置。若有人给 ops 加「语言对象」字段，编译立即失败。 */
_Static_assert(sizeof(lv_handle) == 24u, "lv_handle must stay a 24-byte value");
_Static_assert(sizeof(lv_bridge_ops) == 6u * sizeof(void *),
               "lv_bridge_ops must have no language-object slot");

/* 函数指针类型见证：ops 的搬运入口只接受 const lv_handle*。
 * 若签名被改成 void* / 语言对象指针，下面的赋值在 -Werror 下编译失败。 */
typedef lv_err (*lv_py_retain_fn)(const lv_handle *h);
typedef lv_err (*lv_py_release_fn)(const lv_handle *h);
typedef uint32_t (*lv_py_refcount_fn)(const lv_handle *h);

/* ---------- 记账 ---------- */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(cond)) {                                                            \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                         \
    } while (0)

#define CHECK_ERR_EQ(actual, expected)                                            \
    do {                                                                          \
        lv_err a_ = (actual);                                                     \
        lv_err x_ = (expected);                                                   \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",           \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),           \
                          lv_err_name(x_));                                       \
        }                                                                         \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                            \
    do {                                                                          \
        uint32_t a_ = (uint32_t)(actual);                                         \
        uint32_t x_ = (uint32_t)(expected);                                       \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",           \
                          __FILE__, __LINE__, #actual, (unsigned)a_, (unsigned)x_); \
        }                                                                         \
    } while (0)

#define CHECK_I64_EQ(actual, expected)                                            \
    do {                                                                          \
        long long a_ = (long long)(actual);                                       \
        long long x_ = (long long)(expected);                                     \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %lld, expected %lld\n",       \
                          __FILE__, __LINE__, #actual, a_, x_);                   \
        }                                                                         \
    } while (0)

#define CHECK_STR_EQ(actual, expected)                                            \
    do {                                                                          \
        const char *a_ = (actual);                                                \
        const char *x_ = (expected);                                              \
        ++g_checks;                                                               \
        if (a_ == NULL || strcmp(a_, x_) != 0) {                                  \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",           \
                          __FILE__, __LINE__, #actual,                            \
                          (a_ == NULL) ? "(null)" : a_, x_);                       \
        }                                                                         \
    } while (0)

/* ---------- 夹具 ---------- */

static const lv_bridge_ops *g_ops = NULL;
static void *g_rt = NULL;

/* 每个用例自己 attach/detach，保证 attach/detach 的成对性被反复验证。
 * 失败路径也必须走到 detach（CHECK 不 return），否则后续用例会踩到 E_NOT_READY。 */
static bool fixture_attach(void)
{
    lv_err rc;

    g_rt = NULL;
    rc = g_ops->attach(&g_rt);
    CHECK_ERR_EQ(rc, LV_OK);
    return rc == LV_OK && g_rt != NULL;
}

static void fixture_detach(void)
{
    if (g_rt != NULL) {
        (void)g_ops->detach(g_rt);
        g_rt = NULL;
    }
}

static void make_handle(lv_handle *h, uint64_t epoch, uint64_t rid, uint32_t gen, uint32_t type)
{
    h->pool_epoch = epoch;
    h->resource_id = rid;
    h->gen = gen;
    h->type = type;
}

/* Python 侧 tuple 的 str() 形态：(epoch, rid, gen, type)，逗号后带一个空格。 */
static void expected_fields(char *buf, size_t n, const lv_handle *h)
{
    (void)snprintf(buf, n, "(%llu, %llu, %u, %u)",
                   (unsigned long long)h->pool_epoch,
                   (unsigned long long)h->resource_id, (unsigned)h->gen, (unsigned)h->type);
}

/* ============================ 1. ops 表的形态 ============================ */

static void test_ops_table(void)
{
    lv_py_retain_fn retain_witness = NULL;
    lv_py_release_fn release_witness = NULL;
    lv_py_refcount_fn refcount_witness = NULL;

    g_ops = lv_bridge_python_ops();
    CHECK_TRUE(g_ops != NULL);
    if (g_ops == NULL) {
        return;
    }
    CHECK_STR_EQ(g_ops->lang, "python");
    CHECK_TRUE(g_ops->attach != NULL);
    CHECK_TRUE(g_ops->detach != NULL);
    CHECK_TRUE(g_ops->retain != NULL);
    CHECK_TRUE(g_ops->release != NULL);
    CHECK_TRUE(g_ops->refcount != NULL);

    /* 签名见证（编译期 + 运行期双重）：搬运入口只收 lv_handle 值。 */
    retain_witness = g_ops->retain;
    release_witness = g_ops->release;
    refcount_witness = g_ops->refcount;
    CHECK_TRUE(retain_witness == g_ops->retain);
    CHECK_TRUE(release_witness == g_ops->release);
    CHECK_TRUE(refcount_witness == g_ops->refcount);

    /* 解释器在 attach 前不存在：detach 之前 retain 必须 E_NOT_READY（不碰 Python）。 */
    {
        lv_handle h;
        make_handle(&h, 1u, 1u, 1u, 0u);
        CHECK_ERR_EQ(g_ops->retain(&h), E_NOT_READY);
        CHECK_ERR_EQ(g_ops->release(&h), E_NOT_READY);
        CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    }
    /* attach(NULL) 是编程错误，不崩溃、不留状态 */
    CHECK_ERR_EQ(g_ops->attach(NULL), E_INTERNAL);
    CHECK_ERR_EQ(g_ops->detach(NULL), E_STALE_HANDLE);
}

/* ============================ 2. attach 是 detach 的逆（真解释器） ============================ */

static void test_attach_detach_inverse(void)
{
    int initialized = -1;
    int gil_held = -1;

    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1); /* 真解释器已初始化 */
    CHECK_I64_EQ(gil_held, 0);    /* attach 返回后调用线程不持 GIL（PyEval_SaveThread） */

    /* 显式报错而非幂等（报告 L-1）：重复 attach 不得静默建立第二个运行时 */
    {
        void *rt2 = (void *)(uintptr_t)0x1u;
        CHECK_ERR_EQ(g_ops->attach(&rt2), E_NOT_READY);
        CHECK_TRUE(rt2 == NULL); /* 失败不写 out 参数（零效果） */
    }
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);

    CHECK_ERR_EQ(g_ops->detach(g_rt), LV_OK);
    g_rt = NULL;
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 0); /* 判据 5：detach 后 Py_IsInitialized 为假 */
    CHECK_I64_EQ(gil_held, 0);

    /* 未 attach 时 detach 拒绝（attach 的逆不存在） */
    CHECK_ERR_EQ(g_ops->detach((void *)(uintptr_t)0x1u), E_NOT_READY);

    /* detach 后可以重新 attach（本机 3.14 实测支持；报告登记为环境事实） */
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);
    CHECK_ERR_EQ(g_ops->detach(g_rt), LV_OK);
    g_rt = NULL;
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 0);

    /* 已 detach 的旧 rt 值不得被当作有效运行时（不崩溃、返回码） */
    CHECK_ERR_EQ(g_ops->detach((void *)(uintptr_t)0x1u), E_NOT_READY);
}

/* ============================ 3. 判据 1：真解释器能执行 Python 代码 ============================ */

static void test_execute_python(void)
{
    long long value = 0;
    char errbuf[256];
    char version[128];

    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    /* 1+1 在真解释器里求值 */
    CHECK_ERR_EQ(lv_pybridge__eval_int("1+1", &value), LV_OK);
    CHECK_I64_EQ(value, 2);
    CHECK_ERR_EQ(lv_pybridge__eval_int("6 * 7", &value), LV_OK);
    CHECK_I64_EQ(value, 42);
    /* 复合表达式：走同一套 builtins / 列表推导 */
    CHECK_ERR_EQ(lv_pybridge__eval_int("sum(i * i for i in range(5))", &value), LV_OK);
    CHECK_I64_EQ(value, 30);

    /* 语句执行（Py_file_input）：变量写入持久命名空间 */
    CHECK_ERR_EQ(lv_pybridge__exec("acc = 0\nfor i in range(10):\n    acc += i\n", errbuf,
                                   sizeof errbuf),
                 LV_OK);
    CHECK_ERR_EQ(lv_pybridge__eval_int("acc", &value), LV_OK);
    CHECK_I64_EQ(value, 45);

    /* Python 异常被捕获成错误码 + 诊断文本，不穿成崩溃 */
    errbuf[0] = '\0';
    CHECK_ERR_EQ(lv_pybridge__exec("raise ValueError('boom-from-python')", errbuf, sizeof errbuf),
                 E_INTERNAL);
    CHECK_TRUE(strstr(errbuf, "boom-from-python") != NULL);

    /* 版本来自真解释器，而不是写死常量（防「假装已初始化」） */
    version[0] = '\0';
    CHECK_ERR_EQ(lv_pybridge__version(version, sizeof version), LV_OK);
 CHECK_ERR_EQ(lv_pybridge__exec("lv_mps.bind(-1,2,3,4)",errbuf,sizeof errbuf),E_INTERNAL);
 CHECK_ERR_EQ(lv_pybridge__exec("lv_mps.bind(1,2**64+1,3,4)",errbuf,sizeof errbuf),E_INTERNAL);
 CHECK_ERR_EQ(lv_pybridge__exec("lv_mps.bind(1,2,3,2**32)",errbuf,sizeof errbuf),E_INTERNAL);
 CHECK_ERR_EQ(lv_pybridge__exec("assert lv_mps.bind(2**64-1,2**64-1,2**32-1,2**32-1).fields()==(2**64-1,2**64-1,2**32-1,2**32-1)",errbuf,sizeof errbuf),LV_OK);
 CHECK_ERR_EQ(lv_pybridge__eval_int("__import__('sys').version_info.minor", &value), LV_OK);
 char expected[32];
 snprintf(expected, sizeof expected, "3.%lld.", value);
 CHECK_TRUE(strncmp(version, expected, strlen(expected)) ==0);
    /* 真桥证据：输出的是被嵌入的 CPython 自己的版本串（不是桩、不是常量）。 */
    (void)printf("[python_bridge] embedded CPython: %s\n", version);

    fixture_detach();
    /* detach 后执行入口一律 E_NOT_READY，不碰已 finalize 的解释器 */
    CHECK_ERR_EQ(lv_pybridge__eval_int("1+1", &value), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__exec("x = 1", errbuf, sizeof errbuf), E_NOT_READY);
}

/* ============================ 4. 判据 4 的可观测部分：GIL 纪律自检 ============================ */

static void test_gil_discipline(void)
{
    long long value = 0;

    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    {
        int initialized = -1;
        int gil_held = -1;
        CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
        CHECK_I64_EQ(initialized, 1);
        CHECK_I64_EQ(gil_held, 0); /* 调用线程不持 GIL：ops 必须自己取 */
    }
    /* Python 代码内部必须持 GIL（lv_mps.gil_held 走 PyGILState_Check） */
    CHECK_ERR_EQ(lv_pybridge__eval_int("lv_mps.gil_held()", &value), LV_OK);
    CHECK_I64_EQ(value, 1);
    {
        char errbuf[256];
        CHECK_ERR_EQ(lv_pybridge__exec("assert lv_mps.gil_held() == 1", errbuf, sizeof errbuf),
                     LV_OK);
    }
    /* ops.retain/release/refcount 都从「不持 GIL 的调用线程」进入并内部取 GIL；
     * 若某条路径漏取，CPython 会崩溃或 assertion 失败 —— 这里的行为本身就是见证。 */
    {
        lv_handle h;
        make_handle(&h, 8u, 9u, 10u, 11u);
        CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
        CHECK_U32_EQ(g_ops->refcount(&h), 1u);
        CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
        CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    }
    fixture_detach();
}

/* ============================ 5. 判据 2：Python 侧对象承载 lv_handle 四元组往返 ============================ */

static void test_handle_roundtrip(void)
{
    static const uint64_t EPOCHS[] = { 1u, 0x0123456789ABCDEFull, UINT64_MAX };
    static const uint64_t RIDS[] = { 1u, 0xFEDCBA9876543210ull, UINT64_MAX };
    static const uint32_t GENS[] = { 1u, 0x12345678u, UINT32_MAX };
    static const uint32_t TYPES[] = { 0u, 0x9ABCDEF0u, UINT32_MAX };
    size_t i;

    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    for (i = 0u; i < (sizeof EPOCHS / sizeof EPOCHS[0]); ++i) {
        lv_handle h;
        char expected[128];
        char actual[256];
        char errbuf[256];

        make_handle(&h, EPOCHS[i], RIDS[i], GENS[i], TYPES[i]);
        expected_fields(expected, sizeof expected, &h);

        /* 语言侧先持有一份引用（ops.retain），再由 Python 侧对象承载同一句柄。 */
        CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
        CHECK_U32_EQ(g_ops->refcount(&h), 1u);

        actual[0] = '\0';
        CHECK_ERR_EQ(lv_pybridge__eval_handle(&h, "handle.fields()", actual, sizeof actual), LV_OK);
        CHECK_STR_EQ(actual, expected); /* 四元组逐字段往返：epoch/rid/gen/type */

        /* Python 侧同样能读出当前计数（语言侧计数与桥协议记账是两本账）。 */
        actual[0] = '\0';
        CHECK_ERR_EQ(lv_pybridge__eval_handle(&h, "handle.count()", actual, sizeof actual), LV_OK);
        CHECK_STR_EQ(actual, "1");

        CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
        CHECK_U32_EQ(g_ops->refcount(&h), 0u);

        /* bind 入口：Python 侧自己构造句柄对象，fields() 读回同一四元组。 */
        {
            char code[512];
            (void)snprintf(code, sizeof code,
                           "bound = lv_mps.bind(%llu, %llu, %u, %u)\n"
                           "assert bound.fields() == (%llu, %llu, %u, %u)\n",
                           (unsigned long long)h.pool_epoch, (unsigned long long)h.resource_id,
                           (unsigned)h.gen, (unsigned)h.type, (unsigned long long)h.pool_epoch,
                           (unsigned long long)h.resource_id, (unsigned)h.gen, (unsigned)h.type);
            CHECK_ERR_EQ(lv_pybridge__exec(code, errbuf, sizeof errbuf), LV_OK);
            CHECK_ERR_EQ(lv_pybridge__exec("del bound", errbuf, sizeof errbuf), LV_OK);
        }
    }
    CHECK_U32_EQ(g_ops->refcount(&(lv_handle){ 1u, 1u, 1u, 0u }), 0u);
    fixture_detach();
}

/* ============================ 6. 判据 3：引用计数与零效果 ============================ */

static void test_refcount_semantics(void)
{
    lv_handle h;
    lv_handle other;
    uint64_t released = 0u;
    uint32_t live = 0u;

    make_handle(&h, 21u, 22u, 23u, 24u);
    make_handle(&other, 31u, 32u, 33u, 34u);
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released), LV_OK);
    CHECK_U32_EQ(released, 0u);

    /* +1 三次 */
    CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
    CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
    CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 3u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 1u);

    /* -1 两次，未归零：不得触发 release */
    CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
    CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released), LV_OK);
    CHECK_U32_EQ(released, 0u);

    /* 零效果：归还一个「语言侧没有引用」的句柄 -> E_STALE_HANDLE，且别人的计数不变 */
    CHECK_ERR_EQ(g_ops->release(&other), E_STALE_HANDLE);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u);
    CHECK_U32_EQ(g_ops->refcount(&other), 0u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 1u);

    /* 归零：删除表项 + 记一次 release 事件 */
    CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released), LV_OK);
    CHECK_U32_EQ(released, 1u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);

    /* 再归还：E_STALE_HANDLE（零效果；计数不会变成负数/回绕） */
    CHECK_ERR_EQ(g_ops->release(&h), E_STALE_HANDLE);
    CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released), LV_OK);
    CHECK_U32_EQ(released, 1u);

    /* 语法无效句柄：不进入语言侧表（零效果） */
    {
        lv_handle bad_null = { 0u, 0u, 0u, 0u };
        lv_handle bad_gen = { 1u, 1u, 0u, 0u };
        CHECK_ERR_EQ(g_ops->retain(NULL), E_STALE_HANDLE);
        CHECK_ERR_EQ(g_ops->retain(&bad_null), E_STALE_HANDLE);
        CHECK_ERR_EQ(g_ops->retain(&bad_gen), E_STALE_HANDLE);
        CHECK_ERR_EQ(g_ops->release(&bad_null), E_STALE_HANDLE);
        CHECK_U32_EQ(g_ops->refcount(&bad_null), 0u);
        CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
        CHECK_U32_EQ(live, 0u);
    }

    /* 注入：release 在「校验已过、尚未修改」处失败 -> 零效果，可重试 */
    CHECK_ERR_EQ(g_ops->retain(&other), LV_OK);
    CHECK_ERR_EQ(g_ops->retain(&other), LV_OK);
    CHECK_ERR_EQ(lv_pybridge__inject(LV_PY_INJ_RELEASE_FAIL), LV_OK);
    CHECK_ERR_EQ(g_ops->release(&other), E_INTERNAL);
    CHECK_U32_EQ(g_ops->refcount(&other), 2u); /* 失败零效果 */
    CHECK_ERR_EQ(lv_pybridge__inject(LV_PY_INJ_RELEASE_FAIL), LV_OK);
    CHECK_ERR_EQ(g_ops->release(&other), E_INTERNAL);
    CHECK_U32_EQ(g_ops->refcount(&other), 2u);
    CHECK_ERR_EQ(lv_pybridge__inject(LV_PY_INJ_NONE), LV_OK);
    CHECK_ERR_EQ(g_ops->release(&other), LV_OK);
    CHECK_ERR_EQ(g_ops->release(&other), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&other), 0u);

    /* 注入：retain 失败 -> 不建表项（零效果） */
    {
        lv_handle fresh;
        make_handle(&fresh, 41u, 42u, 43u, 44u);
        CHECK_ERR_EQ(lv_pybridge__inject(LV_PY_INJ_RETAIN_FAIL), LV_OK);
        CHECK_ERR_EQ(g_ops->retain(&fresh), E_INTERNAL);
        CHECK_U32_EQ(g_ops->refcount(&fresh), 0u);
        CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
        CHECK_U32_EQ(live, 0u);
        CHECK_ERR_EQ(lv_pybridge__inject(LV_PY_INJ_NONE), LV_OK);
        CHECK_ERR_EQ(g_ops->retain(&fresh), LV_OK);
        CHECK_U32_EQ(g_ops->refcount(&fresh), 1u);
        CHECK_ERR_EQ(g_ops->release(&fresh), LV_OK);
    }
    CHECK_ERR_EQ(lv_pybridge__inject(999), E_INTERNAL); /* 注入码域外：显式拒绝 */
    fixture_detach();
}

/* ============================ 7. 判据 3：Python 侧 del 后计数归零触发 release ============================ */

static void test_python_del_triggers_release(void)
{
    lv_handle h;
    uint64_t released_before = 0u;
    uint64_t released_after = 0u;
    uint32_t live = 0u;
    char errbuf[256];

    make_handle(&h, 51u, 52u, 53u, 54u);
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR_EQ(lv_pybridge__released_count(&released_before), LV_OK);

    /* Python 侧 bind：语言侧 +1，并且 Python 变量 h 持有一个 owns=1 的对象 */
    CHECK_ERR_EQ(lv_pybridge__exec("h = lv_mps.bind(51, 52, 53, 54)", errbuf, sizeof errbuf),
                 LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 1u);
    {
        long long count = 0;
        CHECK_ERR_EQ(lv_pybridge__eval_int("h.count()", &count), LV_OK);
        CHECK_I64_EQ(count, 1);
    }

    /* Python 侧 del：对象析构 -> owns 引用 release -> 计数归零 -> 触发一次归零释放 */
    CHECK_ERR_EQ(lv_pybridge__exec("del h", errbuf, sizeof errbuf), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 0u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released_after), LV_OK);
    CHECK_U32_EQ(released_after, released_before + 1u);

    /* 同一个句柄可以再次 bind（不是一次性消耗品） */
    CHECK_ERR_EQ(lv_pybridge__exec("h2 = lv_mps.bind(51, 52, 53, 54)", errbuf, sizeof errbuf),
                 LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u);
    CHECK_ERR_EQ(lv_pybridge__exec("del h2", errbuf, sizeof errbuf), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 0u);

    /* bind 的入参合法性：rid/gen 为 0 不是合法句柄 -> Python 异常 -> E_INTERNAL，且零效果 */
    CHECK_ERR_EQ(lv_pybridge__exec("bad = lv_mps.bind(1, 0, 1, 0)", errbuf, sizeof errbuf),
                 E_INTERNAL);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);

    /* Handle 类型不可被 Python 直接实例化（没有 tp_new）：非 lv_handle 结构进不来 */
    CHECK_ERR_EQ(lv_pybridge__exec("X = lv_mps.Handle()", errbuf, sizeof errbuf), E_INTERNAL);
    CHECK_ERR_EQ(lv_pybridge__exec("Y = lv_mps.Handle(1)", errbuf, sizeof errbuf), E_INTERNAL);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);

    fixture_detach();
}

/* ============================ 8. 判据 4：两线程并发 retain/release 不崩、计数不丢 ============================ */

#define CONC_THREADS 2u
#define CONC_ITERS   200u

typedef struct {
    const lv_bridge_ops *ops;
    const lv_handle     *h;
    unsigned             iters;
    unsigned             errors;
} conc_arg;

static void *conc_retain_worker(void *p)
{
    conc_arg *a = (conc_arg *)p;
    unsigned i;
    for (i = 0u; i < a->iters; ++i) {
        if (a->ops->retain(a->h) != LV_OK) {
            a->errors += 1u;
        }
    }
    return NULL;
}

static void *conc_release_worker(void *p)
{
    conc_arg *a = (conc_arg *)p;
    unsigned i;
    for (i = 0u; i < a->iters; ++i) {
        if (a->ops->release(a->h) != LV_OK) {
            a->errors += 1u;
        }
    }
    return NULL;
}

/* 在不持 GIL 的裸线程上调用 ops：每个入口内部都必须自己取 GIL。 */
static void *conc_probe_worker(void *p)
{
    conc_arg *a = (conc_arg *)p;
    unsigned i;
    for (i = 0u; i < a->iters; ++i) {
        uint32_t n = a->ops->refcount(a->h);
        if (n == 0u) {
            a->errors += 1u; /* 主线程已 retain，观测不到即计数丢失 */
        }
    }
    return NULL;
}

static void test_gil_concurrent(void)
{
    lv_handle shared;
    lv_handle own[CONC_THREADS];
    pthread_t t[CONC_THREADS];
    conc_arg args[CONC_THREADS];
    unsigned i;

    make_handle(&shared, 61u, 62u, 63u, 64u);
    for (i = 0u; i < CONC_THREADS; ++i) {
        make_handle(&own[i], 100u + i, 200u + i, 300u + i, 400u + i);
    }
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }

    /* (a) 裸线程并发 retain 同一句柄：每线程 CONC_ITERS 次，最终计数必须精确 = 2*N。 */
    memset(args, 0, sizeof args);
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].ops = g_ops;
        args[i].h = &shared;
        args[i].iters = CONC_ITERS;
        if (pthread_create(&t[i], NULL, conc_retain_worker, &args[i]) != 0) {
            CHECK_TRUE(false);
            args[i].h = NULL;
        }
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (args[i].h != NULL) {
            (void)pthread_join(t[i], NULL);
        }
        CHECK_U32_EQ(args[i].errors, 0u);
    }
    CHECK_U32_EQ(g_ops->refcount(&shared), CONC_THREADS * CONC_ITERS); /* 计数不丢 */
    /* GIL 内观测可见，释放一半后仍精确 */
    memset(args, 0, sizeof args);
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].ops = g_ops;
        args[i].h = &shared;
        args[i].iters = CONC_ITERS;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, conc_release_worker, &args[i]) != 0) {
            CHECK_TRUE(false);
            args[i].h = NULL;
        }
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (args[i].h != NULL) {
            (void)pthread_join(t[i], NULL);
        }
        CHECK_U32_EQ(args[i].errors, 0u);
    }
    CHECK_U32_EQ(g_ops->refcount(&shared), 0u);
    CHECK_ERR_EQ(g_ops->release(&shared), E_STALE_HANDLE); /* 归零后表项已出表 */

    /* (b) 独立句柄并发 +1：两个句柄各自精确 N，互不串账 */
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].ops = g_ops;
        args[i].h = &own[i];
        args[i].iters = CONC_ITERS;
        args[i].errors = 0u;
        if (pthread_create(&t[i], NULL, conc_retain_worker, &args[i]) != 0) {
            CHECK_TRUE(false);
        }
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        (void)pthread_join(t[i], NULL);
        CHECK_U32_EQ(args[i].errors, 0u);
        CHECK_U32_EQ(g_ops->refcount(&own[i]), CONC_ITERS);
    }

    /* (c) 裸线程观测：refcount 内部取 GIL；主线程持有的引用必须被看到 */
    {
        conc_arg probe;
        pthread_t tp;
        probe.ops = g_ops;
        probe.h = &own[0];
        probe.iters = CONC_ITERS;
        probe.errors = 0u;
        if (pthread_create(&tp, NULL, conc_probe_worker, &probe) == 0) {
            (void)pthread_join(tp, NULL);
        } else {
            CHECK_TRUE(false);
        }
        CHECK_U32_EQ(probe.errors, 0u);
    }

    /* 收账：并发 -1 回到零 */
    for (i = 0u; i < CONC_THREADS; ++i) {
        conc_arg a;
        pthread_t tr;
        a.ops = g_ops;
        a.h = &own[i];
        a.iters = CONC_ITERS;
        a.errors = 0u;
        if (pthread_create(&tr, NULL, conc_release_worker, &a) != 0) {
            CHECK_TRUE(false);
            continue;
        }
        (void)pthread_join(tr, NULL);
        CHECK_U32_EQ(a.errors, 0u);
        CHECK_U32_EQ(g_ops->refcount(&own[i]), 0u);
    }
    {
        uint32_t live = 0u;
        CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
        CHECK_U32_EQ(live, 0u);
    }
    fixture_detach();
}

/* ============================ 9. 语言侧引用对 detach 的门（G72 补强） ============================ */

typedef struct {
    const lv_bridge_ops *ops;
    void                *rt_arg;
    lv_err               rc;
} detach_arg;

static void *detach_worker(void *p)
{
    detach_arg *a = (detach_arg *)p;
    a->rc = a->ops->detach(a->rt_arg);
    return NULL;
}

static void test_detach_gates(void)
{
    lv_handle h;
    int initialized = -1;
    int gil_held = -1;
    char errbuf[256];

    make_handle(&h, 71u, 72u, 73u, 74u);
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }

    /* 门 1：语言侧仍有引用 -> detach 拒绝，且解释器保持可用（不静默丢弃） */
    CHECK_ERR_EQ(g_ops->retain(&h), LV_OK);
    CHECK_ERR_EQ(g_ops->detach(g_rt), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u); /* 被拒的 detach 不得替调用方 release */
    CHECK_ERR_EQ(g_ops->release(&h), LV_OK);
    CHECK_ERR_EQ(g_ops->detach(g_rt), LV_OK);
    g_rt = NULL;
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 0);

    /* 门 2：非 attach 线程不得 detach（PyThreadState 归属） */
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    {
        detach_arg a;
        pthread_t t;
        a.ops = g_ops;
        a.rt_arg = g_rt;
        a.rc = LV_OK;
        if (pthread_create(&t, NULL, detach_worker, &a) == 0) {
            (void)pthread_join(t, NULL);
        } else {
            CHECK_TRUE(false);
        }
        CHECK_ERR_EQ(a.rc, E_OWNER_MISMATCH);
        CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
        CHECK_I64_EQ(initialized, 1); /* 被拒的 detach 不得改变状态 */
    }
    /* 门 3：错误 rt 值 -> E_STALE_HANDLE */
    CHECK_ERR_EQ(g_ops->detach((void *)(uintptr_t)0xDEADu), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);

    /* 门 4：语言侧自持引用（bind，不经 ops.retain）同样挡住 detach。
     * 这是桥协议层按 (lang,handle) 记账看不到的那本账（G72）——真桥自己拒绝。 */
    CHECK_ERR_EQ(lv_pybridge__exec("self_held = lv_mps.bind(81, 82, 83, 84)", errbuf, sizeof errbuf),
                 LV_OK);
    CHECK_ERR_EQ(g_ops->detach(g_rt), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__exec("del self_held", errbuf, sizeof errbuf), LV_OK);
    CHECK_ERR_EQ(g_ops->detach(g_rt), LV_OK);
    g_rt = NULL;
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 0);
}

/* ============================ 10. 与协议层集成：真桥当 lv_bridge 的语言侧 ============================ */

static void test_bridge_integration(void)
{
    lv_arena *a;
    lv_bridge *b;
    lv_handle h;
    size_t used_before;
    size_t used_after;
    int initialized = -1;
    int gil_held = -1;
    char errbuf[256];

    make_handle(&h, 91u, 92u, 93u, 94u);
    a = lv_arena_create(64u * 1024u);
    if (a == NULL) {
        CHECK_TRUE(false);
        return;
    }
    b = lv_bridge_create(a, 4u);
    CHECK_TRUE(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_ERR_EQ(lv_bridge_register(b, g_ops), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);
    CHECK_STR_EQ(lv_bridge_lang_at(b, 0u), "python");

    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);
    CHECK_I64_EQ(gil_held, 0);

    /* C3 见证：协议层的 arena 不被真桥消耗（语言侧状态在 CPython 分配器里）。
     * 这里只做一次搬运（记账表已有 16 项容量），因此 used 必须逐字节不变。 */
    used_before = lv_arena_used(a);
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 1u); /* 桥搬运成功 = 语言侧 +1 */
    used_after = lv_arena_used(a);
    CHECK_TRUE(used_after == used_before);

    /* 桥层记账未归零：detach 在协议层就被拒（真桥的 ops.detach 不会被调用） */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);

    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h), LV_OK);
    CHECK_U32_EQ(g_ops->refcount(&h), 0u); /* 搬出成功 = 语言侧 -1 */

    /* 真桥补强：桥层账已平，但语言侧自持一份引用（Python bind）-> detach 由
     * ops.detach 自己拒绝。桩桥看不到这本账，这是真桥与桩桥的行为差异之一。 */
    CHECK_ERR_EQ(lv_pybridge__exec("held_by_python = lv_mps.bind(91, 92, 93, 94)", errbuf,
                                   sizeof errbuf),
                 LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);
    CHECK_ERR_EQ(lv_pybridge__exec("del held_by_python", errbuf, sizeof errbuf), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 0);

    used_after = lv_arena_used(a);
    CHECK_TRUE(used_after == used_before);
    lv_arena_destroy(a);
}

/* ============================ 11. 跨实例同一语言（G71 在真桥侧被收紧） ============================ */

static void test_cross_instance_attach(void)
{
    lv_arena *a;
    lv_bridge *b1;
    lv_bridge *b2;

    a = lv_arena_create(64u * 1024u);
    if (a == NULL) {
        CHECK_TRUE(false);
        return;
    }
    b1 = lv_bridge_create(a, 2u);
    b2 = lv_bridge_create(a, 2u);
    CHECK_TRUE(b1 != NULL && b2 != NULL);
    if (b1 == NULL || b2 == NULL) {
        lv_arena_destroy(a);
        return;
    }
    /* 协议层允许两个实例各自注册 python（G71 只在单实例内强制） */
    CHECK_ERR_EQ(lv_bridge_register(b1, g_ops), LV_OK);
    CHECK_ERR_EQ(lv_bridge_register(b2, g_ops), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b1, "python"), LV_OK);
    /* 真桥语言侧是解释器单例：第二个实例 attach 同一个语言被拒（收紧，不是放宽） */
    CHECK_ERR_EQ(lv_bridge_attach(b2, "python"), E_NOT_READY);
    CHECK_ERR_EQ(lv_bridge_detach(b1, "python"), LV_OK);
    /* 第一个实例释放解释器后，第二个实例可以 attach */
    CHECK_ERR_EQ(lv_bridge_attach(b2, "python"), LV_OK);
    CHECK_ERR_EQ(lv_bridge_detach(b2, "python"), LV_OK);
    lv_arena_destroy(a);
}

/* ============================ 12. 判据 1 的反面：attach 自检 ============================ */

static void test_attach_self_check(void)
{
    int initialized = -1;
    int gil_held = -1;

    /* attach 自检把「已初始化」与「可执行 Python」绑在一起：attach 成功即 1+1 可算。
     * 这不是额外 API，而是 lv_py_runtime_init 的 smoke test 对调用方可见的推论。 */
    if (!fixture_attach()) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR_EQ(lv_pybridge__py_state(&initialized, &gil_held), LV_OK);
    CHECK_I64_EQ(initialized, 1);
    {
        long long value = 0;
        CHECK_ERR_EQ(lv_pybridge__eval_int("2 ** 10", &value), LV_OK);
        CHECK_I64_EQ(value, 1024);
    }
    fixture_detach();
    CHECK_ERR_EQ(g_ops->retain(&(lv_handle){ 1u, 1u, 1u, 0u }), E_NOT_READY);
}

int main(void)
{
    g_ops = lv_bridge_python_ops();

    test_ops_table();
    test_attach_detach_inverse();
    test_execute_python();
    test_gil_discipline();
    test_handle_roundtrip();
    test_refcount_semantics();
    test_python_del_triggers_release();
    test_gil_concurrent();
    test_detach_gates();
    test_bridge_integration();
    test_cross_instance_attach();
    test_attach_self_check();

    (void)printf("unit test_python_bridge: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}