/* lv-MPS 并发原语实现 -- sync.h 的唯一实现点
 *
 * 纪律：类型只在 src/kernel/sync.h 声明一次（S15.9 定义权）；论域版本 DOMAIN-1。
 * 依据：audit/concurrency-model.md（裁定 D-025：分片所有权模型）。
 *
 * ---- 三个实现决策（逐条给出理由；完整证据见 audit/report-T1a.md）----
 *
 * 1) 原子：载体是冻结头里的 `volatile uint64_t / volatile uint32_t`，不是 C11 的
 *    `_Atomic` 类型，所以不能用 `atomic_load/_Atomic` 的 C11 字面接口（把非原子对象
 *    的地址转成 `_Atomic *` 再解引用是未定义行为）。本文件改用 GCC/Clang 的
 *    `__atomic_*` 内建：GCC 文档明确它们对任意正确对齐的对象有定义，是 C11 原子
 *    操作的泛化版本。**不是手写内联汇编**：本文件不出现 asm / __asm__。
 *    内存序统一 `__ATOMIC_SEQ_CST`：sync.h 不暴露内存序参数，于是「用哪种序」
 *    收敛成这一处被审查的决定。将来需要更弱序时扩接口，不在实现里偷偷放宽。
 *
 * 2) 互斥量与读写锁：本机 MSYS2 mingw-w64 GCC 16.1.0 **没有 `<threads.h>`**
 *    （实测：`fatal error: threads.h: No such file or directory`），C11 `mtx_t`
 *    不可用；pthread（winpthreads）可直接链接、无需 -pthread。C11 没有标准 rwlock，
 *    本机有 `pthread_rwlock_t`（实测 8 字节、就地实现），故直接采用。
 *    不用「互斥量 + 读计数」自造 rwlock：本接口的 `lv_rwlock_unlock()` 没有读/写
 *    角色参数，自造实现必须额外记「当前线程持的是哪种锁」，多一层状态就多一类
 *    难复现的错；自造的代价分析见报告「降级说明」。
 *
 * 3) 单写者断言：`lv_thread_id()` 取 `pthread_self()` 的位模式（活动线程间唯一）。
 *    `lv_owner_bind` 用 release 存、`lv_owner_check` 用 acquire 读，使
 *    「绑定 -> 跨线程发布 -> check」有明确定义的内存序。owner == 0 表示未绑定，
 *    check 恒为 false（fail-closed：宁可误报，不可漏报）。
 *
 * ---- 参数违反时行为（规格 S15.8 要求单列）----
 *    所有入口对 NULL 都不崩溃，取防御性无操作；返回值只保证「不崩溃 + 可判定」，
 *    不承载业务语义（例如 NULL 的 CAS 一定报告失败）。该选择逐条列在报告里。
 *
 * ---- 对象生命周期（sync.h 没有 destroy，这点必须写清）----
 *    lv_mutex / lv_rwlock 从调用方给的 arena 分配并就地初始化；生命周期 = 这块
 *    arena 内存的生命周期。arena reset/destroy 之前必须确保没有任何线程还在锁上
 *    或仍在临界区内，否则是悬空锁（这是调用方义务，本层没有代际机制可校验）。
 */
#include "kernel/sync.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

/* 没有 __atomic 内建就没有本实现；宁可在编译期响亮失败，也不静默退化成普通读写。 */
#if !defined(__GNUC__) && !defined(__clang__)
#error "lv-MPS sync.c requires GCC/Clang __atomic builtins (no <threads.h> on this toolchain)"
#endif

/* ---------- 布局自检：原子内建要求对象正确对齐，冻结头必须给它 ---------- */
_Static_assert(sizeof(lv_atomic_u64) == sizeof(uint64_t),
               "lv_atomic_u64 must be exactly one uint64_t");
_Static_assert(_Alignof(lv_atomic_u64) >= _Alignof(uint64_t),
               "lv_atomic_u64 must be at least uint64_t-aligned for __atomic builtins");
_Static_assert(sizeof(lv_atomic_u32) == sizeof(uint32_t),
               "lv_atomic_u32 must be exactly one uint32_t");
_Static_assert(_Alignof(lv_atomic_u32) >= _Alignof(uint32_t),
               "lv_atomic_u32 must be at least uint32_t-aligned for __atomic builtins");

/* ---------- 锁对象：就地存放，与 arena 的闭集对齐 {1,2,4,8,16} 对齐 ---------- */
struct lv_mutex {
    pthread_mutex_t m;
};

struct lv_rwlock {
    pthread_rwlock_t rw;
};

#define LV_ARENA_ALIGN_OK(x)     ((x) == (size_t)1u || (x) == (size_t)2u || (x) == (size_t)4u ||      (x) == (size_t)8u || (x) == (size_t)16u)

_Static_assert(LV_ARENA_ALIGN_OK(_Alignof(struct lv_mutex)),
               "arena only guarantees alignment closure {1,2,4,8,16}");
_Static_assert(LV_ARENA_ALIGN_OK(_Alignof(struct lv_rwlock)),
               "arena only guarantees alignment closure {1,2,4,8,16}");

/* ========================================================================
 * 原子 u64
 * ======================================================================== */

void lv_a64_init(lv_atomic_u64 *a, uint64_t v)
{
    if (a == NULL) {
        return; /* 无对象可写：无操作（不崩溃） */
    }
    /* init 也必须用原子写：它可能被用来「重置」已在线程间共享的计数器。 */
    __atomic_store_n(&a->v, v, __ATOMIC_SEQ_CST);
}

uint64_t lv_a64_load(const lv_atomic_u64 *a)
{
    if (a == NULL) {
        return 0u; /* 无对象：返回中性 0（不承载业务语义） */
    }
    return __atomic_load_n(&a->v, __ATOMIC_SEQ_CST);
}

void lv_a64_store(lv_atomic_u64 *a, uint64_t v)
{
    if (a == NULL) {
        return;
    }
    __atomic_store_n(&a->v, v, __ATOMIC_SEQ_CST);
}

uint64_t lv_a64_cas(lv_atomic_u64 *a, uint64_t expected, uint64_t desired)
{
    uint64_t observed;

    if (a == NULL) {
        /* 强制报告失败：返回一个必不等于 expected 的值，使调用方
         * 的「返回值 == expected 即成功」判据恒为假（fail-closed）。 */
        return expected ^ 1u;
    }

    /* 契约：返回旧值。成功时 old == expected；失败时 old == 当时的实际值。
     * 用单条 CAS 指令完成「比较 + 写」，线性化点是这一条指令本身。 */
    observed = expected;
    (void)__atomic_compare_exchange_n(&a->v, &observed, desired, false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return observed;
}

uint64_t lv_a64_add(lv_atomic_u64 *a, uint64_t delta)
{
    if (a == NULL) {
        return 0u;
    }
    /* 返回**加完之后的新值**（本实现的选择；接口注释未写，已上报协调者）。
     * 回绕是定义行为（无符号），不是错误。 */
    return __atomic_add_fetch(&a->v, delta, __ATOMIC_SEQ_CST);
}

/* ========================================================================
 * 原子 u32
 * ======================================================================== */

void lv_a32_init(lv_atomic_u32 *a, uint32_t v)
{
    if (a == NULL) {
        return;
    }
    __atomic_store_n(&a->v, v, __ATOMIC_SEQ_CST);
}

uint32_t lv_a32_load(const lv_atomic_u32 *a)
{
    if (a == NULL) {
        return 0u;
    }
    return __atomic_load_n(&a->v, __ATOMIC_SEQ_CST);
}

void lv_a32_store(lv_atomic_u32 *a, uint32_t v)
{
    if (a == NULL) {
        return;
    }
    __atomic_store_n(&a->v, v, __ATOMIC_SEQ_CST);
}

uint32_t lv_a32_add(lv_atomic_u32 *a, uint32_t delta)
{
    if (a == NULL) {
        return 0u;
    }
    /* 返回加完之后的新值（同 lv_a64_add 的选择） */
    return __atomic_add_fetch(&a->v, delta, __ATOMIC_SEQ_CST);
}

uint32_t lv_a32_sub(lv_atomic_u32 *a, uint32_t delta)
{
    if (a == NULL) {
        return 0u;
    }
    /* 返回减完之后的新值；0 减 1 回绕到 UINT32_MAX（定义行为） */
    return __atomic_sub_fetch(&a->v, delta, __ATOMIC_SEQ_CST);
}

bool lv_a32_dec_to_zero(lv_atomic_u32 *a)
{
    uint32_t previous;

    if (a == NULL) {
        return false; /* 没有「减到零」这回事 */
    }

    /* 恰好一个线程返回 true 的机制：单条 fetch_sub 返回「减之前」的值，
     * 只有把 1 减成 0 的那个线程看到 previous == 1。计数从 0 再减会回绕到
     * UINT32_MAX 且返回 false —— 调用方必须保证「每减一次对应一次发放」。 */
    previous = __atomic_fetch_sub(&a->v, 1u, __ATOMIC_SEQ_CST);
    return previous == 1u;
}

/* ========================================================================
 * 互斥量
 * ======================================================================== */

lv_mutex *lv_mutex_create(lv_arena *a)
{
    lv_mutex *m;

    if (a == NULL) {
        return NULL; /* 没有 arena 就无处安放锁对象 */
    }

    /* 对齐取 _Alignof(struct lv_mutex)：arena 只接受闭集 {1,2,4,8,16}，
     * 静态断言已保证该值在闭集内。 */
    m = (lv_mutex *)lv_arena_alloc(a, sizeof *m, _Alignof(struct lv_mutex));
    if (m == NULL) {
        return NULL; /* arena 满：显式失败，不静默截断 */
    }
    if (pthread_mutex_init(&m->m, NULL) != 0) {
        /* 初始化失败：arena 内存不可回收（bump 分配器），返回 NULL 由调用方
         * 整块 reset/destroy 回收。本机 winpthreads 的 init 是就地初始化、
         * 不分配堆内存（实测 1e6 次 init 堆增长 0 字节），故不会泄漏。 */
        return NULL;
    }
    return m;
}

void lv_mutex_lock(lv_mutex *m)
{
    if (m == NULL) {
        return;
    }
    /* 接口无错误通道（返回 void），pthread 的错误码只可能来自「未初始化/
     * 已损坏的锁对象」—— 那是调用方违约；不崩溃、不假装成功。 */
    (void)pthread_mutex_lock(&m->m);
}

void lv_mutex_unlock(lv_mutex *m)
{
    if (m == NULL) {
        return;
    }
    /* 调用方义务：同一线程 lock/unlock 配对。非递归锁，重复 lock 会死锁；
     * 这与「临界区中不得再取同一把锁」是同一条纪律的两种表现。 */
    (void)pthread_mutex_unlock(&m->m);
}

/* ========================================================================
 * 读写锁
 * ======================================================================== */

lv_rwlock *lv_rwlock_create(lv_arena *a)
{
    lv_rwlock *r;

    if (a == NULL) {
        return NULL;
    }

    r = (lv_rwlock *)lv_arena_alloc(a, sizeof *r, _Alignof(struct lv_rwlock));
    if (r == NULL) {
        return NULL;
    }
    if (pthread_rwlock_init(&r->rw, NULL) != 0) {
        return NULL;
    }
    return r;
}

void lv_rwlock_rdlock(lv_rwlock *r)
{
    if (r == NULL) {
        return;
    }
    (void)pthread_rwlock_rdlock(&r->rw);
}

void lv_rwlock_wrlock(lv_rwlock *r)
{
    if (r == NULL) {
        return;
    }
    (void)pthread_rwlock_wrlock(&r->rw);
}

void lv_rwlock_unlock(lv_rwlock *r)
{
    if (r == NULL) {
        return;
    }
    /* 接口没有读/写角色参数，正是因为有 pthread_rwlock_unlock：底层自己知道
     * 调用者持的是读锁还是写锁。调用方义务：由持有该锁的线程解锁。
     * 本层不承诺写者优先/读者优先，只承诺 POSIX 的基本互斥语义。 */
    (void)pthread_rwlock_unlock(&r->rw);
}

/* ========================================================================
 * 线程标识与单写者断言
 * ======================================================================== */

lv_tid lv_thread_id(void)
{
    uintptr_t self = (uintptr_t)pthread_self();

    /* 0 是「未绑定」的哨兵值，故任何真实线程都不能返回 0。
     * 本机 winpthreads 的 pthread_self() 是线程描述符指针，天然非 0；
     * 这里的映射只为把「平台恰好给 0」这个退化情形挡在哨兵之外。 */
    return (lv_tid)(self == 0u ? 1u : self);
}

void lv_owner_bind(lv_owner_guard *g)
{
    if (g == NULL) {
        return;
    }
    /* release：绑定之前该线程写下的状态，对后来 acquire 读到 owner 的线程可见。
     * 重新 bind 是合法的「所有权交接」，本函数是 owner 的唯一写点。 */
    __atomic_store_n(&g->owner, lv_thread_id(), __ATOMIC_RELEASE);
}

bool lv_owner_check(const lv_owner_guard *g)
{
    lv_tid owner;

    if (g == NULL) {
        return false;
    }

    /* acquire：与 bind 的 release 配对，读到 owner 即看到绑定线程的先行写。
     * 刻意不崩溃：check 失败只返回 false，处置权在调用方（接口注释见 sync.h）。
     * 未绑定的零值 guard（owner == 0）fail-closed。 */
    owner = __atomic_load_n(&g->owner, __ATOMIC_ACQUIRE);
    return owner != 0u && owner == lv_thread_id();
}
