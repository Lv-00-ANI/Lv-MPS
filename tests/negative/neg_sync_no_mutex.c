/* neg_sync_no_mutex.c -- 变异体 M2 的负例：去掉互斥量
 *
 * 被禁止的实现（变异 M2）：lv_mutex_lock/unlock 变成空操作（或只保护了一半）。
 * 后果：临界区可被多个线程同时进入；若临界区里是不可分割的读改写/多字段更新，
 * 就变成数据竞争。这类错在单线程测试里永远绿，只有在并发形态下才露。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程各 1000 次经过 lv_mutex 的临界区，
 *     「同时在临界区内」的最大值必须恒为 1。
 *   B 变异体：同样的计数逻辑，但 lock/unlock 换成空操作，并加一个 barrier
 *     把 8 个线程确定性地都放进临界区。必须观察到最大值 > 1。
 *
 * 为什么对照组不把 barrier 放进临界区：真互斥量下那会死锁 ——
 * 会把"实现正确"表现成"测试挂死"。对照组用自然的 lock/spin/unlock 形态。
 *
 * EXIT-CODE 约定（与本项目 tests/negative 一致）：
 *   exit 1 = 库实现满足性质 且 变异体展示出被禁止的行为 ==> 样例如期失败，make 判 OK
 *   exit 0 = 任一组不如期 ==> make 判 "FAIL: unexpectedly passed"，要求修样例或实现
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#define NTHREADS 8u
#define CTRL_ITERS 1000u

static void short_spin(unsigned rounds)
{
    volatile unsigned sink = 0u;
    unsigned i;

    for (i = 0u; i < rounds; i++) {
        sink = i;
    }
    (void)sink;
}

static void record_max(lv_atomic_u64 *m, uint64_t v)
{
    uint64_t cur = lv_a64_load(m);

    while (cur < v) {
        uint64_t observed = lv_a64_cas(m, cur, v);

        if (observed == cur) {
            return;
        }
        cur = observed;
    }
}

/* ---------- A 对照组：真互斥量 ---------- */
static lv_mutex *g_m;
static lv_atomic_u32 g_inside;
static lv_atomic_u64 g_max_seen;

static void *mutex_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    for (i = 0u; i < CTRL_ITERS; i++) {
        lv_mutex_lock(g_m);
        record_max(&g_max_seen, (uint64_t)lv_a32_add(&g_inside, 1u));
        short_spin(16u);
        (void)lv_a32_sub(&g_inside, 1u);
        lv_mutex_unlock(g_m);
    }
    return NULL;
}

/* ---------- B 变异体：lock/unlock 是空操作 ---------- */
static pthread_barrier_t g_bar;
static lv_atomic_u32 g_bad_inside;
static lv_atomic_u64 g_bad_max;

static void *no_mutex_worker(void *arg)
{
    (void)arg;
    /* "lock" == 空操作 */
    record_max(&g_bad_max, (uint64_t)lv_a32_add(&g_bad_inside, 1u));
    (void)pthread_barrier_wait(&g_bar); /* 8 个线程确定性地同时"在内" */
    (void)lv_a32_sub(&g_bad_inside, 1u);
    /* "unlock" == 空操作 */
    return NULL;
}

int main(void)
{
    lv_arena *a;
    pthread_t t[NTHREADS];
    uint32_t made;
    uint32_t i;
    uint64_t ctrl_max;
    uint64_t bad_max;

    /* ---------- A ---------- */
    a = lv_arena_create(1u << 12);
    if (a == NULL) {
        return 0;
    }
    g_m = lv_mutex_create(a);
    if (g_m == NULL) {
        (void)fprintf(stderr, "FAIL: mutex create failed\n");
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_inside, 0u);
    lv_a64_init(&g_max_seen, 0u);

    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, mutex_worker, NULL) != 0) {
            lv_arena_destroy(a);
            return 0;
        }
        made++;
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }
    ctrl_max = lv_a64_load(&g_max_seen);

    /* ---------- B ---------- */
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_bad_inside, 0u);
    lv_a64_init(&g_bad_max, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, no_mutex_worker, NULL) != 0) {
            lv_arena_destroy(a);
            return 0;
        }
        made++;
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }
    bad_max = lv_a64_load(&g_bad_max);
    (void)pthread_barrier_destroy(&g_bar);
    lv_arena_destroy(a);

    /* ---------- 判定 ---------- */
    if (ctrl_max != 1u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（互斥量没做到互斥）：max_inside=%llu\n",
                      (unsigned long long)ctrl_max);
        return 0;
    }
    if (bad_max <= 1u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（空互斥量竟没并发进入）：max=%llu\n",
                      (unsigned long long)bad_max);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 无互斥量时临界区并发进入 max_inside=%llu > 1 "
                  "(control=%llu); 样例如期失败。\n",
                  (unsigned long long)bad_max, (unsigned long long)ctrl_max);
    return 1;
}
