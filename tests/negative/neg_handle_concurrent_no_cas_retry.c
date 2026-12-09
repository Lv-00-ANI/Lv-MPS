/* neg_handle_concurrent_no_cas_retry.c -- T1-b 变异 M2 的负例：
 * 计数器用了原子 CAS，但**不重试**（CAS 失败后直接把读到的旧值当发放值）
 *
 * 被禁止的实现（变异 M2）：
 *   uint64_t seen = lv_a64_load(&next);           （读）
 *   (void)lv_a64_cas(&next, seen, seen + 1u);     （只试一次，失败也忽略）
 *   return seen;                                  （失败线程也发 seen）
 * 两个线程可能读到同一个 seen：CAS 只有一个成功，另一个的编号"被抢走"却仍然
 * 把 seen 发出去 —— 于是两张表拿到同一个 epoch。正确实现必须**重读后重试**：
 * CAS 失败返回的是"当时实际值"，不是本次可发放值。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程各建 100 张表，800 个自动 epoch 两两不同（精确断言）。
 *     若对照组失败，说明库的发号循环被破坏 -> exit 0（套件红）。
 *   B 变异体：原子 CAS 但只尝试一次、忽略失败。用 barrier 把所有线程的"读"
 *     对齐到同一个旧值（确定性窗口）：每轮必然只有一个 CAS 成功，其余 7 个
 *     线程发出重复 epoch。若变异体竟然精确，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 样例如期失败；exit 0 = 任一组不如期（make 判红）。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NTHREADS    8u
#define NTABLES     100u
#define SPIN_BUDGET 200000000u

/* 对照组重复轮数：单轮 800 次建表未必撞出非原子变异，多轮提高判别力（
 * 库实现正确时每轮都必然两两不同，多轮不改变正确性判据）。 */
#define CONTROL_ROUNDS 5u

static lv_atomic_u32 g_go;

static void gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(&g_go) != 0u) {
            return;
        }
    }
}

/* ---------- A 对照组：库的 epoch 发号必须精确 ---------- */
static uint64_t g_ctrl_epochs[NTHREADS][NTABLES];
static lv_atomic_u32 g_ctrl_failures;

typedef struct {
    uint32_t tid;
} worker_arg;

static void *ctrl_worker(void *p)
{
    worker_arg *arg = (worker_arg *)p;
    lv_arena *a = lv_arena_create(256u * 1024u);
    uint32_t i;

    if (a == NULL) {
        (void)lv_a32_add(&g_ctrl_failures, 1u);
        return NULL;
    }
    gate_wait();
    for (i = 0u; i < NTABLES; ++i) {
        lv_handletab *ht = lv_ht_create(a, 2u);

        if (ht == NULL) {
            (void)lv_a32_add(&g_ctrl_failures, 1u);
            break;
        }
        g_ctrl_epochs[arg->tid][i] = lv_ht_epoch(ht);
        if (g_ctrl_epochs[arg->tid][i] == 0u) {
            (void)lv_a32_add(&g_ctrl_failures, 1u);
        }
    }
    lv_arena_destroy(a);
    return NULL;
}

static int cmp_u64(const void *pa, const void *pb)
{
    uint64_t a = *(const uint64_t *)pa;
    uint64_t b = *(const uint64_t *)pb;

    if (a < b) {
        return -1;
    }
    if (a > b) {
        return 1;
    }
    return 0;
}

static int control_epochs_all_distinct(void)
{
    uint64_t flat[NTHREADS * NTABLES];
    uint32_t n = 0u;
    uint32_t t;
    uint32_t i;

    if (lv_a32_load(&g_ctrl_failures) != 0u) {
        return 0;
    }
    for (t = 0u; t < NTHREADS; ++t) {
        for (i = 0u; i < NTABLES; ++i) {
            flat[n] = g_ctrl_epochs[t][i];
            n += 1u;
        }
    }
    qsort(flat, n, sizeof(flat[0]), cmp_u64);
    for (i = 0u; i < n; ++i) {
        if (flat[i] == 0u) {
            return 0;
        }
        if (i > 0u && flat[i] <= flat[i - 1u]) {
            return 0;
        }
    }
    return 1;
}

/* ---------- B 变异体：原子 CAS，但只尝试一次、失败不重试 ---------- */
static lv_atomic_u64 g_mut_next;
static uint64_t g_mut_epochs[NTHREADS][NTABLES];
static pthread_barrier_t g_bar;

static uint64_t mutant_alloc(void)
{
    uint64_t seen = lv_a64_load(&g_mut_next); /* 读 */

    (void)pthread_barrier_wait(&g_bar); /* 窗口：8 线程读到同一个 seen */
    (void)lv_a64_cas(&g_mut_next, seen, seen + 1u); /* 只试一次：失败被忽略 */
    return seen; /* 失败线程也把 seen 当发放值（BUG） */
}

static void *cas_worker(void *p)
{
    worker_arg *arg = (worker_arg *)p;
    uint32_t r;

    for (r = 0u; r < NTABLES; ++r) {
        uint64_t e = mutant_alloc();

        g_mut_epochs[arg->tid][r] = e;
        (void)pthread_barrier_wait(&g_bar); /* 同步到下一轮 */
    }
    return NULL;
}

static int mutant_epoch_duplicate_pairs(void)
{
    uint64_t flat[NTHREADS * NTABLES];
    uint32_t n = 0u;
    uint32_t t;
    uint32_t i;
    int dup = 0;

    for (t = 0u; t < NTHREADS; ++t) {
        for (i = 0u; i < NTABLES; ++i) {
            flat[n] = g_mut_epochs[t][i];
            n += 1u;
        }
    }
    qsort(flat, n, sizeof(flat[0]), cmp_u64);
    for (i = 1u; i < n; ++i) {
        if (flat[i] == flat[i - 1u]) {
            dup += 1;
        }
    }
    return dup;
}

int main(void)
{
    pthread_t t[NTHREADS];
    worker_arg args[NTHREADS];
    uint32_t made = 0u;
    uint32_t i;
    uint32_t round;

    /* ---------- A 对照组（多轮提高判别力） ---------- */
    for (round = 0u; round < CONTROL_ROUNDS; ++round) {
        lv_a32_init(&g_go, 0u);
        lv_a32_init(&g_ctrl_failures, 0u);
        memset(g_ctrl_epochs, 0, sizeof(g_ctrl_epochs));
        made = 0u;
        for (i = 0u; i < NTHREADS; ++i) {
            args[i].tid = i;
            if (pthread_create(&t[i], NULL, ctrl_worker, &args[i]) != 0) {
                (void)fprintf(stderr, "spawn failed\n");
                return 0;
            }
            made += 1u;
        }
        lv_a32_store(&g_go, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(t[i], NULL);
        }
        if (!control_epochs_all_distinct()) {
            (void)fprintf(stderr,
                          "FAIL: 对照组第 %u 轮失败（库的自动 epoch 出现重复/0）；"
                          "CAS 重试循环已被破坏\n",
                          (unsigned)(round + 1u));
            return 0;
        }
    }

    /* ---------- B 变异体 ---------- */
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        (void)fprintf(stderr, "barrier init failed\n");
        return 0;
    }
    lv_a64_init(&g_mut_next, 1u);
    memset(g_mut_epochs, 0, sizeof(g_mut_epochs));
    made = 0u;
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, cas_worker, &args[i]) != 0) {
            (void)pthread_barrier_destroy(&g_bar);
            return 0;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_bar);

    {
        int dups = mutant_epoch_duplicate_pairs();

        if (dups <= 0) {
            (void)fprintf(stderr,
                          "FAIL: 变异体未被检出（不重试的 CAS 竟然没有撞值）\n");
            return 0;
        }
        (void)fprintf(stderr,
                      "VIOLATION: 不重试的 CAS 产生 %d 对重复 epoch"
                      "（每轮 8 线程必有多线程拿到被抢走的号）；样例如期失败。\n",
                      dups);
    }
    return 1;
}
