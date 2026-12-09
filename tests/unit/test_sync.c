/* tests/unit/test_sync.c -- T1-a 并发原语单元测试（sync.h 全部接口）
 *
 * 三层覆盖（每层都落成可执行断言，不靠"看起来对"）：
 *
 *   等价性：init/load/store 语义；CAS 返回值与成功判据；add/sub 返回新值；
 *           dec_to_zero 的"恰一个 true"；mutex 互斥；rwlock 读并发/写独占；
 *           thread_id 的线程唯一性；owner bind/check 的绑定与交接。
 *   边界  ：u64/u32 回绕；dec_to_zero 在 1 与 0 上的行为；NULL 入参（不崩溃）；
 *           arena 不足时 create 返回 NULL；未绑定 guard 的 fail-closed；
 *           失败 CAS 必须返回当时实际值。
 *   性质  ：并发下的**精确**结果，不允"接近"：
 *           - 8 线程 x 10000 次递增 == 80000（u32 与 u64 各验）；
 *           - CAS 竞争 2000 轮，每轮赢家恰好 1 个（且失败返回必须等于 1）；
 *           - 临界区"同时在内"的最大值恒为 1；
 *           - 写者持锁时读者数恒为 0；读锁可被 8 个读者同时持有；
 *           - N 线程各 dec_to_zero 一次，恰好一个 true，最终值为 0；
 *           - store/load 的发布可见性（写 payload -> store flag -> 读者见 flag 后读 payload）。
 *
 * 反脆弱纪律：**每个等待都有迭代上限**。实现坏掉时测试报 FAIL，而不是挂死。
 * 为什么故意写"笨"：并发原语是整条改造链的地基，测试的判别力比简洁重要。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------- 线程数与轮数（改大只会更严，不影响正确性） ---------- */
#define NTHREADS          8u
#define ATOMIC_INCREMENTS 10000u
#define CAS_ROUNDS        2000u
#define DEC_ROUNDS        5000u
#define RW_ROUNDS         400u
#define MUTEX_ITERS       2000u
#define PUBLISH_ROUNDS    20000u

/* 自旋等待上限：约 0.1-0.3 秒级别（随机器不同）。超限 => 断言失败，不挂死。 */
#define SPIN_BUDGET 200000000u

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                          #cond);                                            \
        }                                                                    \
    } while (0)

#define CHECK_U64(got, want)                                                 \
    do {                                                                     \
        uint64_t g_ = (uint64_t)(got);                                       \
        uint64_t w_ = (uint64_t)(want);                                      \
        g_checks++;                                                          \
        if (g_ != w_) {                                                      \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s == %llu, want %llu\n",     \
                          __FILE__, __LINE__, #got,                          \
                          (unsigned long long)g_, (unsigned long long)w_);   \
        }                                                                    \
    } while (0)

#define CHECK_U32(got, want)                                                 \
    do {                                                                     \
        uint32_t g_ = (uint32_t)(got);                                       \
        uint32_t w_ = (uint32_t)(want);                                      \
        g_checks++;                                                          \
        if (g_ != w_) {                                                      \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s == %u, want %u\n",         \
                          __FILE__, __LINE__, #got,                          \
                          (unsigned)g_, (unsigned)w_);                       \
        }                                                                    \
    } while (0)

/* ---------- 线程脚手架 ---------- */

typedef void *(*lv_thread_fn)(void *);

/* 同时开跑的门：主线程 spawn 完所有 worker 后置 1。
 * 有上限的自旋等待：门不开时 worker 到上限后继续跑（随后断言会失败），不挂死。 */
static void gate_wait(const lv_atomic_u32 *go)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(go) != 0u) {
            return;
        }
    }
}

/* 有上限的自旋等待一个条件，返回是否在预算内满足 */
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

static uint32_t spawn_n(pthread_t *t, uint32_t n, lv_thread_fn fn, void *arg)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        if (pthread_create(&t[i], NULL, fn, arg) != 0) {
            return i; /* 返回成功创建的个数；调用方据此断言并只 join 这些 */
        }
    }
    return n;
}

static void join_n(pthread_t *t, uint32_t n)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        (void)pthread_join(t[i], NULL);
    }
}

/* 原子地记录最大值（用 CAS 循环 —— 顺便把 lv_a64_cas 用在真实竞争路径上） */
static void record_max(lv_atomic_u64 *m, uint64_t v)
{
    uint64_t cur = lv_a64_load(m);

    while (cur < v) {
        uint64_t observed = lv_a64_cas(m, cur, v);

        if (observed == cur) {
            return; /* CAS 成功：v 已写入 */
        }
        cur = observed; /* CAS 失败：用最新观察值重试 */
    }
}

/* 拉宽临界区窗口用的短自旋（不引入任何库调用） */
static void short_spin(unsigned rounds)
{
    volatile unsigned sink = 0u;
    unsigned i;

    for (i = 0u; i < rounds; i++) {
        sink = i;
    }
    (void)sink; /* 读一次：既是"使用"，也保证循环不被优化掉 */
}

/* ========================================================================
 * 1. 原子 u64：等价性
 * ======================================================================== */

static void test_a64_basic(void)
{
    lv_atomic_u64 a;
    uint64_t v;

    lv_a64_init(&a, 0u);
    CHECK_U64(lv_a64_load(&a), 0u);

    lv_a64_store(&a, 42u);
    CHECK_U64(lv_a64_load(&a), 42u);

    lv_a64_store(&a, UINT64_MAX);
    CHECK_U64(lv_a64_load(&a), UINT64_MAX);

    /* init 是重置：在线程间共享后再 init 也必须生效（原子写） */
    lv_a64_init(&a, 7u);
    CHECK_U64(lv_a64_load(&a), 7u);

    /* 同一存储上的 store/load 往返：不丢值、不串值 */
    for (v = 0u; v < 1000u; v++) {
        lv_a64_store(&a, v);
        if (lv_a64_load(&a) != v) {
            CHECK(false);
            return;
        }
    }
    CHECK(true);
}

static void test_a64_cas_contract(void)
{
    lv_atomic_u64 a;
    uint64_t cur;
    uint64_t ret;

    /* 成功：返回旧值 */
    lv_a64_init(&a, 5u);
    CHECK_U64(lv_a64_cas(&a, 5u, 9u), 5u);
    CHECK_U64(lv_a64_load(&a), 9u);

    /* 失败：返回当时实际值（不是 expected，也不是 desired） */
    CHECK_U64(lv_a64_cas(&a, 5u, 1u), 9u);
    CHECK_U64(lv_a64_load(&a), 9u);

    /* 契约判据：返回值 == expected  <=>  CAS 成功 */
    cur = lv_a64_load(&a);
    ret = lv_a64_cas(&a, cur, cur + 100u);
    CHECK(ret == cur);
    CHECK_U64(lv_a64_load(&a), cur + 100u);
    CHECK(lv_a64_cas(&a, cur, cur + 100u) != cur); /* 第二次同 expected 必失败 */

    /* expected == desired：等价于"确认当前值"，仍算成功 */
    cur = lv_a64_load(&a);
    CHECK_U64(lv_a64_cas(&a, cur, cur), cur);
    CHECK_U64(lv_a64_load(&a), cur);

    /* 边界：0 与 UINT64_MAX */
    lv_a64_store(&a, UINT64_MAX);
    CHECK_U64(lv_a64_cas(&a, UINT64_MAX, 0u), UINT64_MAX);
    CHECK_U64(lv_a64_load(&a), 0u);
    CHECK_U64(lv_a64_cas(&a, 1u, 2u), 0u);

    lv_a64_store(&a, 0u);
    CHECK_U64(lv_a64_cas(&a, 0u, UINT64_MAX), 0u);
    CHECK_U64(lv_a64_load(&a), UINT64_MAX);
}

static void test_a64_add(void)
{
    lv_atomic_u64 a;

    lv_a64_init(&a, 10u);
    CHECK_U64(lv_a64_add(&a, 5u), 15u);  /* 返回加完后新值 */
    CHECK_U64(lv_a64_load(&a), 15u);
    CHECK_U64(lv_a64_add(&a, 0u), 15u);  /* 加 0 是恒等 */
    CHECK_U64(lv_a64_load(&a), 15u);

    /* 回绕是定义行为，不是错误 */
    lv_a64_init(&a, UINT64_MAX);
    CHECK_U64(lv_a64_add(&a, 1u), 0u);
    CHECK_U64(lv_a64_load(&a), 0u);
    CHECK_U64(lv_a64_add(&a, UINT64_MAX), UINT64_MAX);
}

/* ========================================================================
 * 2. 原子 u32：等价性 + 边界
 * ======================================================================== */

static void test_a32_basic(void)
{
    lv_atomic_u32 a;

    lv_a32_init(&a, 0u);
    CHECK_U32(lv_a32_load(&a), 0u);
    lv_a32_store(&a, 1234u);
    CHECK_U32(lv_a32_load(&a), 1234u);
    lv_a32_init(&a, UINT32_MAX);
    CHECK_U32(lv_a32_load(&a), UINT32_MAX);
}

static void test_a32_add_sub_wrap(void)
{
    lv_atomic_u32 a;

    lv_a32_init(&a, 0u);
    CHECK_U32(lv_a32_add(&a, 1u), 1u);      /* 返回新值 */
    CHECK_U32(lv_a32_add(&a, 9u), 10u);
    CHECK_U32(lv_a32_load(&a), 10u);

    lv_a32_init(&a, UINT32_MAX);
    CHECK_U32(lv_a32_add(&a, 1u), 0u);      /* 加一溢出回绕 */
    CHECK_U32(lv_a32_load(&a), 0u);

    lv_a32_init(&a, 10u);
    CHECK_U32(lv_a32_sub(&a, 3u), 7u);      /* 返回新值 */
    CHECK_U32(lv_a32_load(&a), 7u);

    lv_a32_init(&a, 0u);
    CHECK_U32(lv_a32_sub(&a, 1u), UINT32_MAX); /* 减下溢回绕（定义行为） */
    CHECK_U32(lv_a32_load(&a), UINT32_MAX);
}

static void test_a32_dec_to_zero(void)
{
    lv_atomic_u32 a;

    /* 单线程：只有"把 1 减成 0"的那次返回 true */
    lv_a32_init(&a, 1u);
    CHECK(lv_a32_dec_to_zero(&a));
    CHECK_U32(lv_a32_load(&a), 0u);

    /* 边界：从 0 再减 => 回绕到 UINT32_MAX，且不报告"减到零" */
    CHECK(!lv_a32_dec_to_zero(&a));
    CHECK_U32(lv_a32_load(&a), UINT32_MAX);

    lv_a32_init(&a, 3u);
    CHECK(!lv_a32_dec_to_zero(&a));
    CHECK(!lv_a32_dec_to_zero(&a));
    CHECK(lv_a32_dec_to_zero(&a));
    CHECK_U32(lv_a32_load(&a), 0u);
}

/* ========================================================================
 * 3. NULL 入参（规格 S15.8：参数违反时行为必须写清）
 * ======================================================================== */

static void test_null_arguments(void)
{
    lv_arena *a = lv_arena_create(1024u);

    /* 全部入口对 NULL 不崩溃；返回值为"可判定"的中性值 */
    lv_a64_init(NULL, 1u);
    lv_a64_store(NULL, 1u);
    CHECK_U64(lv_a64_load(NULL), 0u);
    CHECK_U64(lv_a64_add(NULL, 5u), 0u);
    CHECK(lv_a64_cas(NULL, 42u, 7u) != 42u); /* 必须报告失败 */

    lv_a32_init(NULL, 1u);
    lv_a32_store(NULL, 1u);
    CHECK_U32(lv_a32_load(NULL), 0u);
    CHECK_U32(lv_a32_add(NULL, 5u), 0u);
    CHECK_U32(lv_a32_sub(NULL, 5u), 0u);
    CHECK(!lv_a32_dec_to_zero(NULL));

    lv_mutex_lock(NULL);
    lv_mutex_unlock(NULL);
    lv_rwlock_rdlock(NULL);
    lv_rwlock_wrlock(NULL);
    lv_rwlock_unlock(NULL);

    lv_owner_bind(NULL);
    CHECK(!lv_owner_check(NULL));

    CHECK(lv_mutex_create(NULL) == NULL);
    CHECK(lv_rwlock_create(NULL) == NULL);

    lv_arena_destroy(a);
}

/* ========================================================================
 * 4. 互斥量
 * ======================================================================== */

static void test_mutex_create_boundary(void)
{
    lv_arena *tiny = lv_arena_create(1u);
    lv_arena *a = lv_arena_create(1u << 12);
    lv_mutex *m1;
    lv_mutex *m2;
    size_t used_before;

    /* arena 不足：显式 NULL，不静默截断 */
    CHECK(lv_mutex_create(tiny) == NULL);
    CHECK(lv_rwlock_create(tiny) == NULL);

    used_before = lv_arena_used(a);
    m1 = lv_mutex_create(a);
    m2 = lv_mutex_create(a);
    CHECK(m1 != NULL);
    CHECK(m2 != NULL);
    CHECK(m1 != m2);                           /* 两个独立锁对象，不别名 */
    CHECK(lv_arena_used(a) > used_before);     /* 锁对象确实从 arena 分配 */

    /* 基本 lock/unlock 不阻塞、可重复使用 */
    lv_mutex_lock(m1);
    lv_mutex_unlock(m1);
    lv_mutex_lock(m1);
    lv_mutex_unlock(m1);

    lv_arena_destroy(tiny);
    lv_arena_destroy(a); /* 生命周期规则：arena 回收前不得有线程仍在锁上 */
}

typedef struct {
    lv_mutex      *m;
    lv_mutex      *other;      /* 独立性验证：持 m 时另一线程取 other 不得阻塞 */
    lv_atomic_u32 *inside;
    lv_atomic_u64 *max_seen;
    lv_atomic_u32 *go;
    lv_atomic_u32 *other_locked;
    uint32_t       iters;
} mutex_stress;

static void *mutex_worker(void *arg)
{
    mutex_stress *s = (mutex_stress *)arg;
    uint32_t i;

    gate_wait(s->go);
    for (i = 0u; i < s->iters; i++) {
        uint32_t now;

        lv_mutex_lock(s->m);
        now = lv_a32_add(s->inside, 1u); /* 新值 = 含自己在内的在内线程数 */
        record_max(s->max_seen, (uint64_t)now);
        short_spin(16u);
        lv_a32_sub(s->inside, 1u);
        lv_mutex_unlock(s->m);
    }

    /* 另一把锁必须独立：若与 s->m 别名，本线程会阻塞到主线程解锁为止 */
    lv_mutex_lock(s->other);
    lv_a32_store(s->other_locked, 1u);
    lv_mutex_unlock(s->other);
    return NULL;
}

static void test_mutex_mutual_exclusion(void)
{
    int round;

    /* 多轮重复：单调一次可能偶然通过，重复是廉价的判别力 */
    for (round = 0; round < 3; round++) {
        lv_arena *a = lv_arena_create(1u << 14);
        lv_mutex *m = lv_mutex_create(a);
        lv_mutex *other = lv_mutex_create(a);
        lv_atomic_u32 inside;
        lv_atomic_u32 go;
        lv_atomic_u32 other_locked;
        lv_atomic_u64 max_seen;
        mutex_stress s;
        pthread_t t[NTHREADS];
        uint32_t made;

        CHECK(m != NULL);
        CHECK(other != NULL);
        if (m == NULL || other == NULL) {
            lv_arena_destroy(a);
            continue;
        }

        lv_a32_init(&inside, 0u);
        lv_a32_init(&go, 0u);
        lv_a32_init(&other_locked, 0u);
        lv_a64_init(&max_seen, 0u);

        s.m = m;
        s.other = other;
        s.inside = &inside;
        s.max_seen = &max_seen;
        s.go = &go;
        s.other_locked = &other_locked;
        s.iters = MUTEX_ITERS;

        made = spawn_n(t, NTHREADS, mutex_worker, &s);
        CHECK_U32(made, NTHREADS);
        lv_a32_store(&go, 1u);
        join_n(t, made);

        /* 核心断言：同时在临界区内的线程数最大值恒为 1 */
        CHECK_U64(lv_a64_load(&max_seen), 1u);
        CHECK_U32(lv_a32_load(&inside), 0u);

        /* 独立性：主线程此刻不再持任何锁，worker 必须已完成另一把锁的获取 */
        CHECK(spin_until(&other_locked, 1u));

        lv_arena_destroy(a);
    }
}

typedef struct {
    lv_mutex      *m;
    uint64_t      *shared;   /* 普通变量：可见性由互斥量保证 */
    lv_atomic_u32 *go;
    uint32_t       iters;
} counter_ctx;

static void *mutex_counter_worker(void *arg)
{
    counter_ctx *c = (counter_ctx *)arg;
    uint32_t i;

    gate_wait(c->go);
    for (i = 0u; i < c->iters; i++) {
        lv_mutex_lock(c->m);
        (*c->shared) += 1u; /* 非原子读改写：靠互斥量保护 */
        lv_mutex_unlock(c->m);
    }
    return NULL;
}

static void test_mutex_protected_counter_exact(void)
{
    lv_arena *a = lv_arena_create(1u << 12);
    lv_mutex *m = lv_mutex_create(a);
    lv_atomic_u32 go;
    uint64_t shared = 0u;
    counter_ctx c;
    pthread_t t[NTHREADS];
    uint32_t made;

    CHECK(m != NULL);
    if (m == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&go, 0u);
    c.m = m;
    c.shared = &shared;
    c.go = &go;
    c.iters = ATOMIC_INCREMENTS;

    made = spawn_n(t, NTHREADS, mutex_counter_worker, &c);
    CHECK_U32(made, NTHREADS);
    lv_a32_store(&go, 1u);
    join_n(t, made);

    /* 精确值：40000，不是"接近" */
    CHECK_U64(shared, (uint64_t)NTHREADS * ATOMIC_INCREMENTS);
    lv_arena_destroy(a);
}

/* ========================================================================
 * 5. 读写锁
 * ======================================================================== */

/* 读者并发性的确定性证明：
 *   - inside  = 当前持读锁的线程数（进锁后加、解锁前减）；
 *   - arrived = 已到达过「持读锁」状态的线程数（只增不减，故不会错过窗口）。
 * 前 n-1 个读者必须停在 arrived 自旋里（此时 arrived < n），于是最后到达的那个
 * 读者把 inside 加到 n 时，其余 n-1 个必然都还在读锁内 —— 它记录到的最大值
 * 因此确定性地等于 n。读锁若被实现成互斥，这个最大值只能是 1。
 */
typedef struct {
    lv_rwlock     *rw;
    lv_atomic_u32 *inside;
    lv_atomic_u32 *arrived;
    lv_atomic_u64 *max_inside;
    uint32_t       n;
} readers_ctx;

static void *rw_reader_worker(void *arg)
{
    readers_ctx *c = (readers_ctx *)arg;
    uint32_t i;

    lv_rwlock_rdlock(c->rw);
    record_max(c->max_inside, (uint64_t)lv_a32_add(c->inside, 1u));

    /* 等所有读者都到达过（arrived 只增，永不回退，故等待不会错过窗口） */
    (void)lv_a32_add(c->arrived, 1u);
    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(c->arrived) == c->n) {
            break;
        }
    }

    lv_a32_sub(c->inside, 1u);
    lv_rwlock_unlock(c->rw);
    return NULL;
}

static void test_rwlock_readers_concurrent(void)
{
    lv_arena *a = lv_arena_create(1u << 12);
    lv_rwlock *rw = lv_rwlock_create(a);
    lv_atomic_u32 inside;
    lv_atomic_u32 arrived;
    lv_atomic_u64 max_inside;
    readers_ctx c;
    pthread_t t[NTHREADS];
    uint32_t made;

    CHECK(rw != NULL);
    if (rw == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&inside, 0u);
    lv_a32_init(&arrived, 0u);
    lv_a64_init(&max_inside, 0u);
    c.rw = rw;
    c.inside = &inside;
    c.arrived = &arrived;
    c.max_inside = &max_inside;
    c.n = NTHREADS;

    made = spawn_n(t, NTHREADS, rw_reader_worker, &c);
    CHECK_U32(made, NTHREADS);
    join_n(t, made);

    /* 核心断言：n 个读者曾同时在读（互斥实现下最大只能是 1） */
    CHECK_U64(lv_a64_load(&max_inside), NTHREADS);
    CHECK_U32(lv_a32_load(&arrived), NTHREADS);
    CHECK_U32(lv_a32_load(&inside), 0u);
    lv_arena_destroy(a);
}

typedef struct {
    lv_rwlock     *rw;
    lv_atomic_u32 *readers_inside;
    lv_atomic_u32 *writer_inside;
    lv_atomic_u32 *violations;
    lv_atomic_u32 *reader_runs;
    lv_atomic_u32 *writer_runs;
    uint32_t       iters;
} rw_stress;

static void *rw_reader_stress_worker(void *arg)
{
    rw_stress *s = (rw_stress *)arg;
    uint32_t i;

    for (i = 0u; i < s->iters; i++) {
        lv_rwlock_rdlock(s->rw);
        /* 持读锁期间：写者必须不在里面 */
        if (lv_a32_load(s->writer_inside) != 0u) {
            (void)lv_a32_add(s->violations, 1u);
        }
        (void)lv_a32_add(s->readers_inside, 1u);
        short_spin(8u);
        (void)lv_a32_sub(s->readers_inside, 1u);
        (void)lv_a32_add(s->reader_runs, 1u);
        lv_rwlock_unlock(s->rw);
    }
    return NULL;
}

static void *rw_writer_stress_worker(void *arg)
{
    rw_stress *s = (rw_stress *)arg;
    uint32_t i;

    for (i = 0u; i < s->iters; i++) {
        lv_rwlock_wrlock(s->rw);
        /* 持写锁期间：读者数必须为 0（写者独占） */
        if (lv_a32_load(s->readers_inside) != 0u) {
            (void)lv_a32_add(s->violations, 1u);
        }
        lv_a32_store(s->writer_inside, 1u);
        short_spin(8u);
        lv_a32_store(s->writer_inside, 0u);
        (void)lv_a32_add(s->writer_runs, 1u);
        lv_rwlock_unlock(s->rw);
    }
    return NULL;
}

static void test_rwlock_writer_exclusive(void)
{
    lv_arena *a = lv_arena_create(1u << 13);
    lv_rwlock *rw = lv_rwlock_create(a);
    lv_atomic_u32 readers_inside;
    lv_atomic_u32 writer_inside;
    lv_atomic_u32 violations;
    lv_atomic_u32 reader_runs;
    lv_atomic_u32 writer_runs;
    rw_stress s;
    pthread_t tr[NTHREADS];
    pthread_t tw[2];
    uint32_t made_r;
    uint32_t made_w;

    CHECK(rw != NULL);
    if (rw == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&readers_inside, 0u);
    lv_a32_init(&writer_inside, 0u);
    lv_a32_init(&violations, 0u);
    lv_a32_init(&reader_runs, 0u);
    lv_a32_init(&writer_runs, 0u);

    s.rw = rw;
    s.readers_inside = &readers_inside;
    s.writer_inside = &writer_inside;
    s.violations = &violations;
    s.reader_runs = &reader_runs;
    s.writer_runs = &writer_runs;
    s.iters = RW_ROUNDS;

    made_r = spawn_n(tr, NTHREADS, rw_reader_stress_worker, &s);
    made_w = spawn_n(tw, 2u, rw_writer_stress_worker, &s);
    CHECK_U32(made_r, NTHREADS);
    CHECK_U32(made_w, 2u);
    join_n(tr, made_r);
    join_n(tw, made_w);

    /* 核心断言：任何时刻都没有"写者与读者同时在内" */
    CHECK_U32(lv_a32_load(&violations), 0u);
    CHECK_U32(lv_a32_load(&readers_inside), 0u);
    CHECK_U32(lv_a32_load(&writer_inside), 0u);
    /* 采样有效性：读写两路都真的跑过（否则"零违规"可能只是没发生竞争） */
    CHECK(lv_a32_load(&writer_runs) > 0u);
    CHECK(lv_a32_load(&reader_runs) > 0u);

    lv_arena_destroy(a);
}

/* 写者必须等在读者之后：主线程持读锁，写线程的 wrlock 在窗口期内不得返回。 */
typedef struct {
    lv_rwlock     *rw;
    lv_atomic_u32 *started;   /* 写线程即将调用 wrlock */
    lv_atomic_u32 *entered;   /* 写线程已进入临界区 */
    lv_atomic_u32 *read_held; /* 主线程持有读锁期间读者数标志 */
} write_block_ctx;

static void *write_block_worker(void *arg)
{
    write_block_ctx *c = (write_block_ctx *)arg;

    lv_a32_store(c->started, 1u);
    lv_rwlock_wrlock(c->rw);
    /* 正确实现：写者拿到锁时，主线程的读锁已释放（read_held 已被清 0） */
    lv_a32_store(c->entered, 1u);
    lv_rwlock_unlock(c->rw);
    return NULL;
}

static void test_rwlock_write_blocked_while_read_held(void)
{
    lv_arena *a = lv_arena_create(1u << 12);
    lv_rwlock *rw = lv_rwlock_create(a);
    lv_atomic_u32 started;
    lv_atomic_u32 entered;
    lv_atomic_u32 read_held;
    write_block_ctx c;
    pthread_t t;
    uint32_t made;

    CHECK(rw != NULL);
    if (rw == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&started, 0u);
    lv_a32_init(&entered, 0u);
    lv_a32_init(&read_held, 0u);
    c.rw = rw;
    c.started = &started;
    c.entered = &entered;
    c.read_held = &read_held;

    lv_rwlock_rdlock(rw);
    lv_a32_store(&read_held, 1u);
    made = spawn_n(&t, 1u, write_block_worker, &c);
    CHECK_U32(made, 1u);
    if (made == 1u) {
        /* 等写线程真的开始抢锁，再给它一段有界窗口 */
        CHECK(spin_until(&started, 1u));
        short_spin(4000000u);
        /* 主线程仍持读锁：写者不得进入临界区 */
        CHECK_U32(lv_a32_load(&entered), 0u);
        lv_a32_store(&read_held, 0u);
        lv_rwlock_unlock(rw);
        join_n(&t, 1u);
        /* 读锁释放后写者必须能进入（否则不是"写者等待"，而是"写者饿死"） */
        CHECK(spin_until(&entered, 1u));
    }
    lv_arena_destroy(a);
}

/* ========================================================================
 * 6. 线程标识与单写者断言
 * ======================================================================== */

typedef struct {
    lv_tid         id;
    lv_tid         id_again;
    lv_atomic_u32 *go;
} tid_ctx;

static void *tid_worker(void *arg)
{
    tid_ctx *c = (tid_ctx *)arg;

    gate_wait(c->go);
    c->id = lv_thread_id();
    c->id_again = lv_thread_id(); /* 同一线程内必须稳定 */
    return NULL;
}

static void test_thread_id_unique_stable(void)
{
    lv_atomic_u32 go;
    tid_ctx c1;
    tid_ctx c2;
    pthread_t t1;
    pthread_t t2;
    lv_tid main_id;
    lv_tid main_id_again;
    uint32_t made;

    main_id = lv_thread_id();
    main_id_again = lv_thread_id();
    CHECK(main_id != 0u);
    CHECK(main_id == main_id_again);

    lv_a32_init(&go, 0u);
    c1.id = 0u;
    c1.id_again = 0u;
    c1.go = &go;
    c2.id = 0u;
    c2.id_again = 0u;
    c2.go = &go;

    made = spawn_n(&t1, 1u, tid_worker, &c1);
    CHECK_U32(made, 1u);
    made = spawn_n(&t2, 1u, tid_worker, &c2);
    CHECK_U32(made, 1u);
    lv_a32_store(&go, 1u);
    join_n(&t1, 1u);
    join_n(&t2, 1u);

    CHECK(c1.id != 0u);
    CHECK(c2.id != 0u);
    CHECK(c1.id == c1.id_again);
    CHECK(c2.id == c2.id_again);
    CHECK(c1.id != c2.id);          /* 不同活线程的标识不同 */
    CHECK(c1.id != main_id);
    CHECK(c2.id != main_id);
}

typedef struct {
    lv_owner_guard *g;
    bool            before_bind;  /* 主线程绑定的 guard：本线程 check 必须 false */
    bool            after_bind;   /* 本线程重新绑定后 check 必须 true */
    lv_atomic_u32  *bound;
} owner_ctx;

static void *owner_worker(void *arg)
{
    owner_ctx *c = (owner_ctx *)arg;

    c->before_bind = lv_owner_check(c->g);
    lv_owner_bind(c->g); /* 所有权交接（重新 bind 是唯一写点） */
    c->after_bind = lv_owner_check(c->g);
    lv_a32_store(c->bound, 1u);
    return NULL;
}

static void test_owner_guard(void)
{
    lv_owner_guard g;
    lv_owner_guard zero;
    lv_atomic_u32 bound;
    owner_ctx c;
    pthread_t t;
    uint32_t made;

    /* 未绑定（零值）：fail-closed，check 必须 false */
    zero.owner = 0u;
    CHECK(!lv_owner_check(&zero));

    /* 本线程绑定后 check 为 true，且可重复 check */
    g.owner = 0u;
    lv_owner_bind(&g);
    CHECK(lv_owner_check(&g));
    CHECK(lv_owner_check(&g));

    /* 跨线程：主线程是 owner 时，worker 的 check 必须 false */
    lv_a32_init(&bound, 0u);
    c.g = &g;
    c.before_bind = true; /* 若 worker 处仍为 true，说明 check 没看线程 id */
    c.after_bind = false;
    c.bound = &bound;

    made = spawn_n(&t, 1u, owner_worker, &c);
    CHECK_U32(made, 1u);
    lv_a32_store(&bound, 0u);
    join_n(&t, 1u);

    CHECK(!c.before_bind);          /* 非 owner 线程：false，且不崩溃 */
    CHECK(c.after_bind);            /* 交接后：新 owner 为 true */
    CHECK(!lv_owner_check(&g));     /* 主线程已不是 owner */

    /* 交回主线程 */
    lv_owner_bind(&g);
    CHECK(lv_owner_check(&g));
}

/* ========================================================================
 * 7. 并发性质：精确计数
 * ======================================================================== */

typedef struct {
    lv_atomic_u32 *c32;
    lv_atomic_u64 *c64;
    lv_atomic_u32 *go;
    uint32_t       iters;
} inc_ctx;

static void *inc_worker(void *arg)
{
    inc_ctx *c = (inc_ctx *)arg;
    uint32_t i;

    gate_wait(c->go);
    for (i = 0u; i < c->iters; i++) {
        (void)lv_a32_add(c->c32, 1u);
        (void)lv_a64_add(c->c64, 1u);
    }
    return NULL;
}

static void test_atomic_counter_exact(void)
{
    int round;

    for (round = 0; round < 3; round++) {
        lv_atomic_u32 c32;
        lv_atomic_u64 c64;
        lv_atomic_u32 go;
        inc_ctx c;
        pthread_t t[NTHREADS];
        uint32_t made;

        lv_a32_init(&c32, 0u);
        lv_a64_init(&c64, 0u);
        lv_a32_init(&go, 0u);
        c.c32 = &c32;
        c.c64 = &c64;
        c.go = &go;
        c.iters = ATOMIC_INCREMENTS;

        made = spawn_n(t, NTHREADS, inc_worker, &c);
        CHECK_U32(made, NTHREADS);
        lv_a32_store(&go, 1u);
        join_n(t, made);

        /* 精确等于 8*10000；丢一次更新就失败 */
        CHECK_U32(lv_a32_load(&c32), NTHREADS * ATOMIC_INCREMENTS);
        CHECK_U64(lv_a64_load(&c64), (uint64_t)NTHREADS * ATOMIC_INCREMENTS);
    }
}

/* CAS 自旋计数：用 lv_a64_cas 做「读到 -> CAS -> 失败重试」的递增。
 *
 * 这条与上面的 add 计数互补：add 测"单步原子增量"，本测试测"CAS 作为比较-交换
 * 原语"本身 —— 若 CAS 被实现成「先检查后写入」两步，两个线程可能都读到同一个
 * 旧值、都以为成功、都写回同一个数，于是丢更新：最终值 != 8*10000。
 * 这是 handle.c 用 CAS 分配唯一 epoch 的同一类依赖，必须钉死。
 */
typedef struct {
    lv_atomic_u64 *ctr;
    lv_atomic_u32 *go;
    uint32_t       iters;
} casloop_ctx;

static void *casloop_worker(void *arg)
{
    casloop_ctx *c = (casloop_ctx *)arg;
    uint32_t i;

    gate_wait(c->go);
    for (i = 0u; i < c->iters; i++) {
        uint64_t old = lv_a64_load(c->ctr);

        for (;;) {
            uint64_t ret = lv_a64_cas(c->ctr, old, old + 1u);

            if (ret == old) {
                break; /* 成功：old -> old+1 已生效 */
            }
            old = ret; /* 失败：返回的是当时实际值，用它重试 */
        }
    }
    return NULL;
}

static void test_cas_counter_exact(void)
{
    lv_atomic_u64 ctr;
    lv_atomic_u32 go;
    casloop_ctx c;
    pthread_t t[NTHREADS];
    uint32_t made;

    lv_a64_init(&ctr, 0u);
    lv_a32_init(&go, 0u);
    c.ctr = &ctr;
    c.go = &go;
    c.iters = ATOMIC_INCREMENTS;

    made = spawn_n(t, NTHREADS, casloop_worker, &c);
    CHECK_U32(made, NTHREADS);
    lv_a32_store(&go, 1u);
    join_n(t, made);

    /* 精确等于 8*10000；CAS 只要不是单步，就会丢更新 */
    CHECK_U64(lv_a64_load(&ctr), (uint64_t)NTHREADS * ATOMIC_INCREMENTS);
}

/* CAS 竞争：每轮只允许一个线程把 0 CAS 成 1 */
typedef struct {
    pthread_barrier_t start;
    pthread_barrier_t end;
    lv_atomic_u64    *ctr;
    lv_atomic_u32    *winners;
    lv_atomic_u32    *bad_observations;
    uint32_t          rounds;
} cas_race;

static void *cas_race_worker(void *arg)
{
    cas_race *c = (cas_race *)arg;
    uint32_t r;

    for (r = 0u; r < c->rounds; r++) {
        uint64_t old;

        (void)pthread_barrier_wait(&c->start);
        old = lv_a64_cas(c->ctr, 0u, 1u);
        if (old == 0u) {
            (void)lv_a32_add(c->winners, 1u);
        } else if (old != 1u) {
            /* 失败时返回的必须是当时实际值（此处只可能是 1） */
            (void)lv_a32_add(c->bad_observations, 1u);
        }
        (void)pthread_barrier_wait(&c->end);
    }
    return NULL;
}

static void test_cas_race_one_winner(void)
{
    cas_race c;
    lv_atomic_u64 ctr;
    lv_atomic_u32 winners;
    lv_atomic_u32 bad_observations;
    pthread_t t[NTHREADS];
    uint32_t made;
    uint32_t round_violations = 0u;
    uint32_t r;

    if (pthread_barrier_init(&c.start, NULL, NTHREADS + 1u) != 0 ||
        pthread_barrier_init(&c.end, NULL, NTHREADS + 1u) != 0) {
        CHECK(false); /* 环境没有 barrier：本测试不可判，报失败而不是挂死 */
        return;
    }

    c.ctr = &ctr;
    c.winners = &winners;
    c.bad_observations = &bad_observations;
    c.rounds = CAS_ROUNDS;
    lv_a64_init(&ctr, 0u);
    lv_a32_init(&winners, 0u);
    lv_a32_init(&bad_observations, 0u);

    made = spawn_n(t, NTHREADS, cas_race_worker, &c);
    CHECK_U32(made, NTHREADS);

    for (r = 0u; r < CAS_ROUNDS; r++) {
        /* 重置必须发生在 start barrier 之前：worker 此时全部阻塞在 start 上 */
        lv_a64_store(c.ctr, 0u);
        lv_a32_store(c.winners, 0u);
        (void)pthread_barrier_wait(&c.start);
        (void)pthread_barrier_wait(&c.end);
        if (lv_a32_load(c.winners) != 1u) {
            round_violations++;
        }
    }

    join_n(t, made);
    CHECK_U32(round_violations, 0u);
    CHECK_U32(lv_a32_load(c.bad_observations), 0u);
    (void)pthread_barrier_destroy(&c.start);
    (void)pthread_barrier_destroy(&c.end);
}

/* dec_to_zero：N 线程各减一次，恰好一个 true
 *
 * 本轮放行门：主线程置 gate = r+1，所有 worker 在那一刻同时放行。
 *
 * 为什么不用 pthread_barrier 当起跑线：winpthreads 的 barrier 是互斥量+条件变量
 * 实现，唤醒线程要逐个抢互斥量，起跑反而被串行化 —— 对"检测非原子读改写的
 * 重叠窗口"是致命削弱。忙等一个原子门，线程在门开的那一瞬真正同时执行。 */
typedef struct {
    pthread_barrier_t end;
    lv_atomic_u32    *gate;
    lv_atomic_u32    *ctr;
    lv_atomic_u32    *trues;
    uint32_t          rounds;
} dec_race2;

static void *dec_race2_worker(void *arg)
{
    dec_race2 *c = (dec_race2 *)arg;
    uint32_t r;

    for (r = 0u; r < c->rounds; r++) {
        uint64_t i;

        for (i = 0u; i < SPIN_BUDGET; i++) {
            if (lv_a32_load(c->gate) >= r + 1u) {
                break;
            }
        }
        if (lv_a32_dec_to_zero(c->ctr)) {
            (void)lv_a32_add(c->trues, 1u);
        }
        (void)pthread_barrier_wait(&c->end);
    }
    return NULL;
}

static void test_dec_to_zero_race_exactly_one(void)
{
    dec_race2 c;
    lv_atomic_u32 ctr;
    lv_atomic_u32 trues;
    lv_atomic_u32 gate;
    pthread_t t[NTHREADS];
    uint32_t made;
    uint32_t round_violations = 0u;
    uint32_t r;

    if (pthread_barrier_init(&c.end, NULL, NTHREADS + 1u) != 0) {
        CHECK(false);
        return;
    }

    c.gate = &gate;
    c.ctr = &ctr;
    c.trues = &trues;
    c.rounds = DEC_ROUNDS;
    lv_a32_init(&ctr, NTHREADS);
    lv_a32_init(&trues, 0u);
    lv_a32_init(&gate, 0u);

    made = spawn_n(t, NTHREADS, dec_race2_worker, &c);
    CHECK_U32(made, NTHREADS);

    for (r = 0u; r < DEC_ROUNDS; r++) {
        /* 重置必须在放行门之前：worker 此时全部阻塞在 gate 自旋上 */
        lv_a32_store(c.ctr, NTHREADS);
        lv_a32_store(c.trues, 0u);
        lv_a32_store(&gate, r + 1u);
        (void)pthread_barrier_wait(&c.end);
        if (lv_a32_load(c.trues) != 1u || lv_a32_load(c.ctr) != 0u) {
            round_violations++;
        }
    }

    join_n(t, made);
    CHECK_U32(round_violations, 0u);
    (void)pthread_barrier_destroy(&c.end);
}

/* ========================================================================
 * 8. store/load 的发布可见性
 * ======================================================================== */

typedef struct {
    lv_atomic_u64 *flag;
    lv_atomic_u64 *consumed;
    volatile uint64_t *payload;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *bad;
    uint32_t       rounds;
} publish_ctx;

static void *publish_writer(void *arg)
{
    publish_ctx *c = (publish_ctx *)arg;
    uint32_t r;

    for (r = 0u; r < c->rounds; r++) {
        uint64_t want = (uint64_t)r + 1u;
        uint64_t i;

        *c->payload = want;                 /* 先写数据 */
        lv_a64_store(c->flag, want);        /* 再发布标记（seq_cst） */
        for (i = 0u; i < SPIN_BUDGET; i++) { /* 等读者消费完，避免覆盖下一轮 */
            if (lv_a64_load(c->consumed) == want) {
                break;
            }
        }
    }
    return NULL;
}

static void *publish_reader(void *arg)
{
    publish_ctx *c = (publish_ctx *)arg;
    uint32_t r;

    for (r = 0u; r < c->rounds; r++) {
        uint64_t want = (uint64_t)r + 1u;
        uint64_t i;
        bool seen = false;

        for (i = 0u; i < SPIN_BUDGET; i++) {
            if (lv_a64_load(c->flag) == want) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            (void)lv_a32_add(c->bad, 1u);
            return NULL;
        }
        if (*c->payload == want) { /* 见到标记后必须看到它之前写的数据 */
            (void)lv_a32_add(c->ok, 1u);
        } else {
            (void)lv_a32_add(c->bad, 1u);
        }
        lv_a64_store(c->consumed, want);
    }
    return NULL;
}

static void test_store_load_publish(void)
{
    lv_atomic_u64 flag;
    lv_atomic_u64 consumed;
    lv_atomic_u32 ok;
    lv_atomic_u32 bad;
    volatile uint64_t payload = 0u;
    publish_ctx c;
    pthread_t tw;
    pthread_t tr;
    uint32_t made_w;
    uint32_t made_r;

    lv_a64_init(&flag, 0u);
    lv_a64_init(&consumed, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);

    c.flag = &flag;
    c.consumed = &consumed;
    c.payload = &payload;
    c.ok = &ok;
    c.bad = &bad;
    c.rounds = PUBLISH_ROUNDS;

    made_w = spawn_n(&tw, 1u, publish_writer, &c);
    made_r = spawn_n(&tr, 1u, publish_reader, &c);
    CHECK_U32(made_w, 1u);
    CHECK_U32(made_r, 1u);
    join_n(&tw, made_w);
    join_n(&tr, made_r);

    CHECK_U32(lv_a32_load(&bad), 0u);
    CHECK_U32(lv_a32_load(&ok), PUBLISH_ROUNDS);
}

/* ======================================================================== */

int main(void)
{
    test_a64_basic();
    test_a64_cas_contract();
    test_a64_add();
    test_a32_basic();
    test_a32_add_sub_wrap();
    test_a32_dec_to_zero();
    test_null_arguments();

    test_mutex_create_boundary();
    test_mutex_mutual_exclusion();
    test_mutex_protected_counter_exact();

    test_rwlock_readers_concurrent();
    test_rwlock_writer_exclusive();
    test_rwlock_write_blocked_while_read_held();

    test_thread_id_unique_stable();
    test_owner_guard();

    test_atomic_counter_exact();
    test_cas_counter_exact();
    test_cas_race_one_winner();
    test_dec_to_zero_race_exactly_one();
    test_store_load_publish();

    (void)printf("test_sync: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
