/* neg_sync_rwlock_no_exclusion.c -- 变异体 M5 的负例：读写锁没有写独占
 *
 * 被禁止的实现（变异 M5）：lv_rwlock_rdlock / lv_rwlock_wrlock / lv_rwlock_unlock
 * 退化成空操作（或写锁没有排斥读者）。后果：写者与读者同时在内 ——
 * 读到的可能是"写了一半"的状态；这类错不会崩溃，只会给出错误读数。
 *
 * 本负例做两件事：
 *   A 对照组（库）：6 读者 + 2 写者压 300 轮；任何时刻"写者在内"与
 *     "读者在内"不得同时成立；且读写两路都必须真的跑过（否则零违规可能
 *     只是没发生竞争）。
 *   B 变异体：同样的读写记账，但锁换成空操作，并用 barrier 把读者确定性地
 *     全部放进临界区后再让写者检查 —— 必须观察到重叠。
 *
 * 对照组与变异体的并发形态不同是刻意的：真写锁下把 barrier 塞进临界区会死锁，
 * 那会把"实现正确"表现成"测试挂死"。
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

#define NREADERS 6u
#define NWRITERS 2u
#define CTRL_ITERS 300u
#define MUT_ROUNDS 200u

static void short_spin(unsigned rounds)
{
    volatile unsigned sink = 0u;
    unsigned i;

    for (i = 0u; i < rounds; i++) {
        sink = i;
    }
    (void)sink;
}

/* ---------- A 对照组：真读写锁 ---------- */
static lv_rwlock *g_rw;
static lv_atomic_u32 g_readers_inside;
static lv_atomic_u32 g_writer_inside;
static lv_atomic_u32 g_violations;
static lv_atomic_u32 g_reader_runs;
static lv_atomic_u32 g_writer_runs;

static void *reader_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    for (i = 0u; i < CTRL_ITERS; i++) {
        lv_rwlock_rdlock(g_rw);
        if (lv_a32_load(&g_writer_inside) != 0u) {
            (void)lv_a32_add(&g_violations, 1u);
        }
        (void)lv_a32_add(&g_readers_inside, 1u);
        short_spin(8u);
        (void)lv_a32_sub(&g_readers_inside, 1u);
        (void)lv_a32_add(&g_reader_runs, 1u);
        lv_rwlock_unlock(g_rw);
    }
    return NULL;
}

static void *writer_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    for (i = 0u; i < CTRL_ITERS; i++) {
        lv_rwlock_wrlock(g_rw);
        if (lv_a32_load(&g_readers_inside) != 0u) {
            (void)lv_a32_add(&g_violations, 1u); /* 写时仍有读者 */
        }
        lv_a32_store(&g_writer_inside, 1u);
        short_spin(8u);
        lv_a32_store(&g_writer_inside, 0u);
        (void)lv_a32_add(&g_writer_runs, 1u);
        lv_rwlock_unlock(g_rw);
    }
    return NULL;
}

/* ---------- A2 对照组：写锁必须排斥读者（确定性部分） ----------
 * 压测的"零违规"只证明采样中没撞上；这里直接构造：主线程持写锁，
 * 另起线程尝试读锁。正确实现下读者在窗口期内不得进入；窗口结束后必须进入。
 * 变异 M5（写锁退化成读锁）会让读者在窗口期内就进去。
 */
typedef struct {
    lv_rwlock     *rw;
    lv_atomic_u32 *started;
    lv_atomic_u32 *entered;
} excl_probe;

static void *excl_reader_probe(void *arg)
{
    excl_probe *p = (excl_probe *)arg;

    lv_a32_store(p->started, 1u);
    lv_rwlock_rdlock(p->rw);
    lv_a32_store(p->entered, 1u);
    lv_rwlock_unlock(p->rw);
    return NULL;
}

/* ---------- B 变异体：锁是空操作 ---------- */
static pthread_barrier_t g_b1;
static pthread_barrier_t g_b2;
static lv_atomic_u32 g_bad_inside;
static lv_atomic_u32 g_bad_violations;

static void *no_lock_reader(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < MUT_ROUNDS; r++) {
        /* "rdlock" == 空操作 */
        (void)lv_a32_add(&g_bad_inside, 1u);
        (void)pthread_barrier_wait(&g_b1); /* 所有读者确定性地都已在内 */
        (void)pthread_barrier_wait(&g_b2);
        (void)lv_a32_sub(&g_bad_inside, 1u);
        /* "unlock" == 空操作 */
    }
    return NULL;
}

static void *no_lock_writer(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < MUT_ROUNDS; r++) {
        /* "wrlock" == 空操作 */
        (void)pthread_barrier_wait(&g_b1);
        if (lv_a32_load(&g_bad_inside) != 0u) {
            (void)lv_a32_add(&g_bad_violations, 1u); /* 写者与读者同时在内 */
        }
        (void)pthread_barrier_wait(&g_b2);
        /* "unlock" == 空操作 */
    }
    return NULL;
}

int main(void)
{
    lv_arena *a;
    pthread_t tr[NREADERS];
    pthread_t tw[NWRITERS];
    uint32_t made_r = 0u;
    uint32_t made_w = 0u;
    uint32_t i;
    uint32_t ctrl_violations;
    uint32_t ctrl_reader_runs;
    uint32_t ctrl_writer_runs;
    uint32_t mut_violations;

    /* ---------- A 对照组 ---------- */
    a = lv_arena_create(1u << 12);
    if (a == NULL) {
        return 0;
    }
    g_rw = lv_rwlock_create(a);
    if (g_rw == NULL) {
        (void)fprintf(stderr, "FAIL: rwlock create failed\n");
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_readers_inside, 0u);
    lv_a32_init(&g_writer_inside, 0u);
    lv_a32_init(&g_violations, 0u);
    lv_a32_init(&g_reader_runs, 0u);
    lv_a32_init(&g_writer_runs, 0u);

    for (i = 0u; i < NREADERS; i++) {
        if (pthread_create(&tr[i], NULL, reader_worker, NULL) != 0) {
            lv_arena_destroy(a);
            return 0;
        }
        made_r++;
    }
    for (i = 0u; i < NWRITERS; i++) {
        if (pthread_create(&tw[i], NULL, writer_worker, NULL) != 0) {
            lv_arena_destroy(a);
            return 0;
        }
        made_w++;
    }
    for (i = 0u; i < made_r; i++) {
        (void)pthread_join(tr[i], NULL);
    }
    for (i = 0u; i < made_w; i++) {
        (void)pthread_join(tw[i], NULL);
    }
    ctrl_violations = lv_a32_load(&g_violations);
    ctrl_reader_runs = lv_a32_load(&g_reader_runs);
    ctrl_writer_runs = lv_a32_load(&g_writer_runs);

    /* A2：写锁排斥读者的确定性检查（复用同一把 rwlock） */
    {
        lv_atomic_u32 started;
        lv_atomic_u32 entered;
        excl_probe p;
        pthread_t tp;
        uint32_t window;

        lv_a32_init(&started, 0u);
        lv_a32_init(&entered, 0u);
        p.rw = g_rw;
        p.started = &started;
        p.entered = &entered;

        lv_rwlock_wrlock(g_rw); /* 主线程持写锁 */
        if (pthread_create(&tp, NULL, excl_reader_probe, &p) != 0) {
            lv_rwlock_unlock(g_rw);
            lv_arena_destroy(a);
            return 0;
        }
        for (window = 0u; window < 200000000u; window++) {
            if (lv_a32_load(&started) != 0u) {
                break;
            }
        }
        short_spin(4000000u); /* 给读者足够的机会在窗口内抢锁（若可以的话） */
        if (lv_a32_load(&entered) != 0u) {
            ctrl_violations++; /* 写锁没排斥读者 */
        }
        lv_rwlock_unlock(g_rw);
        (void)pthread_join(tp, NULL);
        if (lv_a32_load(&entered) != 1u) {
            ctrl_violations++; /* 写锁释放后读者仍进不来：不是"独占"而是"饿死" */
        }
    }

    lv_arena_destroy(a);

    /* ---------- B 变异体 ---------- */
    if (pthread_barrier_init(&g_b1, NULL, NREADERS + 1u) != 0 ||
        pthread_barrier_init(&g_b2, NULL, NREADERS + 1u) != 0) {
        (void)fprintf(stderr, "FAIL: barrier init failed\n");
        return 0;
    }
    lv_a32_init(&g_bad_inside, 0u);
    lv_a32_init(&g_bad_violations, 0u);
    made_r = 0u;
    made_w = 0u;
    for (i = 0u; i < NREADERS; i++) {
        if (pthread_create(&tr[i], NULL, no_lock_reader, NULL) != 0) {
            return 0;
        }
        made_r++;
    }
    for (i = 0u; i < 1u; i++) { /* 变异体只需一个"写者" */
        if (pthread_create(&tw[i], NULL, no_lock_writer, NULL) != 0) {
            return 0;
        }
        made_w++;
    }
    for (i = 0u; i < made_r; i++) {
        (void)pthread_join(tr[i], NULL);
    }
    for (i = 0u; i < made_w; i++) {
        (void)pthread_join(tw[i], NULL);
    }
    mut_violations = lv_a32_load(&g_bad_violations);
    (void)pthread_barrier_destroy(&g_b1);
    (void)pthread_barrier_destroy(&g_b2);

    /* ---------- 判定 ---------- */
    if (ctrl_violations != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（写者与读者同时在内）：violations=%u\n",
                      (unsigned)ctrl_violations);
        return 0;
    }
    if (ctrl_reader_runs == 0u || ctrl_writer_runs == 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组采样无效（读写两路没都跑过）：r=%u w=%u\n",
                      (unsigned)ctrl_reader_runs, (unsigned)ctrl_writer_runs);
        return 0;
    }
    if (mut_violations == 0u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（空读写锁竟没有重叠）\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 无读写锁时写者与读者同时在内 %u/%u 轮 "
                  "(control violations=0, r=%u w=%u); 样例如期失败。\n",
                  (unsigned)mut_violations, (unsigned)MUT_ROUNDS,
                  (unsigned)ctrl_reader_runs, (unsigned)ctrl_writer_runs);
    return 1;
}
