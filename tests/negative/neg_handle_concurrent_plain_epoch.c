/* neg_handle_concurrent_plain_epoch.c -- T1-b 变异 M1 的负例：
 * 用裸 ++（非原子读改写）顶替 lv_atomic_u64 + CAS 计数器
 *
 * 被禁止的实现（变异 M1）：把 lv_ht_create 的进程级 epoch 计数器退化成
 *   static uint64_t next;  ...  epoch = next++;   （读 -> 改 -> 写，三步不原子）
 * 多线程下两个线程可能读到同一个旧值、各自写回同一个新值 —— 于是两张表拿到
 * **同一个 epoch**。句柄结构里没有"表身份"，同 epoch 的两张表在字段层面不可
 * 区分（契约把它定义为"同一个池的两个视图"），所以这不是"概率性小毛病"，而是
 * 直接破坏跨池隔离：一张表的句柄会被另一张表接受。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程各建 100 张表，800 个自动 epoch 必须**两两不同**。
 *     若对照组失败，说明库的原子发号已被破坏 -> exit 0（套件红）。
 *   B 变异体：普通 uint64_t 计数器 + 裸 ++ 语义的读改写。为了让"读与写之间
 *     的窗口"确定性出现（而不是靠调度碰运气），变异体每轮用 barrier 把
 *     8 个线程的"读"对齐到同一个旧值，再各自写回 —— 每轮必然产生 7 个重复。
 *     若变异体竟然精确（没有重复），说明本样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定（与本项目 tests/negative 一致）：
 *   exit 1 = 库实现满足性质 且 变异体展示出被禁止的行为 ==> 样例如期失败，make 判 OK
 *   exit 0 = 任一组不如期 ==> make 判 "FAIL: unexpectedly passed"，要求修样例或实现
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

/* ---------- 同时起跑的门（有上限自旋：不挂死） ---------- */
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
        g_ctrl_epochs[arg->tid][i] = lv_ht_epoch(ht); /* 同一 owner 线程内读取 */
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
            return 0; /* 重复 = 违反 */
        }
    }
    return 1;
}

/* ---------- B 变异体：普通计数器 + 裸 ++ 的读改写 ---------- */
static uint64_t g_plain_next = 1u; /* 普通变量：裸 ++ 的载体（无原子性） */
static uint64_t g_mut_epochs[NTHREADS][NTABLES];
static pthread_barrier_t g_bar;

static void *plain_worker(void *p)
{
    worker_arg *arg = (worker_arg *)p;
    uint32_t r;

    for (r = 0u; r < NTABLES; ++r) {
        uint64_t seen = g_plain_next; /* “++” 的读 */
        (void)pthread_barrier_wait(&g_bar); /* 窗口：8 线程读到同一旧值 */
        g_plain_next = seen + 1u; /* “++” 的写回：后写者覆盖先写者 */
        g_mut_epochs[arg->tid][r] = seen;
        (void)pthread_barrier_wait(&g_bar); /* 同步到下一轮 */
    }
    return NULL;
}

static int mutant_epochs_have_duplicates(void)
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

    /* ---------- A 对照组：库的 800 个 epoch 两两不同（多轮提高判别力） ---------- */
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
                          "原子发号已被破坏\n",
                          (unsigned)(round + 1u));
            return 0;
        }
    }

    /* ---------- B 变异体：非原子读改写必然丢更新 ---------- */
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        (void)fprintf(stderr, "barrier init failed\n");
        return 0;
    }
    g_plain_next = 1u;
    memset(g_mut_epochs, 0, sizeof(g_mut_epochs));
    made = 0u;
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, plain_worker, &args[i]) != 0) {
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
        int dups = mutant_epochs_have_duplicates();

        if (dups <= 0) {
            (void)fprintf(stderr,
                          "FAIL: 变异体未被检出（裸 ++ 竟然给出了两两不同的 epoch）\n");
            return 0;
        }
        (void)fprintf(stderr,
                      "VIOLATION: 裸 ++ 发号产生 %d 对重复 epoch（8 线程 × 100 张表，"
                      "期望两两不同）；样例如期失败。\n",
                      dups);
    }
    return 1;
}
