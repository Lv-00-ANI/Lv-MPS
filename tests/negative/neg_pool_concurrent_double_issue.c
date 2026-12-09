/* neg_pool_concurrent_double_issue.c -- T2 负例④：
 * 池的槽位领取用非原子"读 -> 改 -> 写"，产生重复颁发（double issue）
 *
 * 被禁止的实现：把"取空闲槽"退化成普通整数的读改写：
 *   idx = used;  used = idx + 1;
 * 两个线程读到同一个 used，于是拿到**同一个 resource_id** —— 两个"资源"共享同一槽位：
 * 后一个 acquire 会覆盖前一个的槽位状态，in_use 计数也偏小；调用方拿到的两个句柄
 * 指向同一资源（池的句柄唯一性被破坏）。
 *
 * 本负例做两件事：
 *   A 对照组（库）：容量 400；8 线程各 acquire 50 次，必须 400 次全部成功、
 *     resource_id 恰好 1..400 各一次、in_use == 400。不成立 -> exit 0（套件红）。
 *   B 变异体：本地非原子槽位计数器 + barrier 把"读"对齐：
 *     每轮 8 个线程拿到同一个 rid —— 400 次 acquire 只得到 50 个不同 resource_id。
 *     若变异体竟然没有重复，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 对照组成立且变异体展示违规；exit 0 = 任一组不如期。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/pool.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NTHREADS    8u
/* 每人 500 次（原 50）：非原子槽位领取的"读-写"窗口只有两条指令宽，
 * 400 次领取撞不出来；4000 次后稳定撞出。 */
#define PER_THREAD  500u
#define TOTAL       (NTHREADS * PER_THREAD) /* 4000 */
#define SPIN_BUDGET 200000000u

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

/* ---------- A 对照组：库的 acquire 必须精确颁发 1..400 ---------- */

static lv_pool *g_pool;
static lv_atomic_u32 g_ctrl_ok;
static lv_atomic_u32 g_ctrl_failures;
static lv_handle g_ctrl_hs[NTHREADS][PER_THREAD];

static void *ctrl_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;

    gate_wait();
    for (i = 0u; i < PER_THREAD; ++i) {
        if (lv_pool_acquire(g_pool, tid + 1u, &g_ctrl_hs[tid][i]) == LV_OK) {
            (void)lv_a32_add(&g_ctrl_ok, 1u);
        } else {
            (void)lv_a32_add(&g_ctrl_failures, 1u);
        }
    }
    return NULL;
}

static int control_holds(void)
{
    pthread_t t[NTHREADS];
    lv_arena *a = lv_arena_create(1024u * 1024u);
    uint32_t made = 0u;
    uint32_t i;
    uint32_t j;
    uint8_t seen[TOTAL + 1u];
    uint32_t dup = 0u;
    uint32_t missing = 0u;

    if (a == NULL) {
        return 0;
    }
    g_pool = lv_pool_create(a, TOTAL, 0x544F4E32ull);
    if (g_pool == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (lv_pool_declare_type(g_pool, i + 1u, true, true, true) != LV_OK) {
            lv_arena_destroy(a);
            return 0;
        }
    }
    lv_a32_init(&g_go, 0u);
    lv_a32_init(&g_ctrl_ok, 0u);
    lv_a32_init(&g_ctrl_failures, 0u);
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, ctrl_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    lv_a32_store(&g_go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    (void)memset(seen, 0, sizeof seen);
    for (i = 0u; i < NTHREADS; ++i) {
        for (j = 0u; j < PER_THREAD; ++j) {
            uint64_t rid = g_ctrl_hs[i][j].resource_id;

            if (rid >= 1u && rid <= (uint64_t)TOTAL) {
                if (seen[rid] != 0u) {
                    dup += 1u;
                }
                seen[rid] = 1u;
            }
        }
    }
    for (i = 1u; i <= TOTAL; ++i) {
        if (seen[i] == 0u) {
            missing += 1u;
        }
    }
    if (made != NTHREADS || lv_a32_load(&g_ctrl_ok) != TOTAL ||
        lv_a32_load(&g_ctrl_failures) != 0u || dup != 0u || missing != 0u ||
        lv_pool_in_use(g_pool) != TOTAL) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立（made=%u ok=%u fail=%u dup=%u missing=%u in_use=%u）"
                      "——池的槽位颁发已被破坏\n",
                      (unsigned)made, (unsigned)lv_a32_load(&g_ctrl_ok),
                      (unsigned)lv_a32_load(&g_ctrl_failures), (unsigned)dup,
                      (unsigned)missing, (unsigned)lv_pool_in_use(g_pool));
        lv_arena_destroy(a);
        return 0;
    }
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：非原子槽位计数器的 double issue ---------- */

static uint32_t g_plain_used; /* 普通整型：裸 idx = used++ 的载体 */
static uint32_t g_mut_rid[NTHREADS][PER_THREAD];
static pthread_barrier_t g_bar;
/* 写只加锁、读不加锁 —— 这就是"读改写不原子"的退化形态：
 * 8 个线程都在临界区外读到同一 idx，加锁只保证"写回"互相覆盖的顺序。 */
static pthread_mutex_t g_write_lock = PTHREAD_MUTEX_INITIALIZER;

static void *mutant_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;

    for (i = 0u; i < PER_THREAD; ++i) {
        uint32_t seen = g_plain_used; /* "used++" 的读（不在临界区内） */

        (void)pthread_barrier_wait(&g_bar); /* 8 线程读到同一 idx */
        (void)pthread_mutex_lock(&g_write_lock);
        g_plain_used = seen + 1u;           /* 写回：互相覆盖 */
        g_mut_rid[tid][i] = seen + 1u;      /* 8 个线程拿到同一个 resource_id */
        (void)pthread_mutex_unlock(&g_write_lock);
        (void)pthread_barrier_wait(&g_bar); /* 对齐到下一轮 */
    }
    return NULL;
}

static int mutant_shows_violation(void)
{
    pthread_t t[NTHREADS];
    uint32_t made = 0u;
    uint32_t i;
    uint32_t j;
    uint32_t distinct = 0u;
    uint32_t seen[TOTAL + 1u];

    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    g_plain_used = 0u;
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mutant_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_bar);
    if (made != NTHREADS) {
        return 0;
    }
    (void)memset(seen, 0, sizeof seen);
    for (i = 0u; i < NTHREADS; ++i) {
        for (j = 0u; j < PER_THREAD; ++j) {
            uint32_t rid = g_mut_rid[i][j];

            if (rid >= 1u && rid <= TOTAL && seen[rid] == 0u) {
                seen[rid] = 1u;
                distinct += 1u;
            }
        }
    }
    if (distinct >= TOTAL) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（非原子槽位计数器竟然颁发了 %u 个不同 id）\n",
                      (unsigned)distinct);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 非原子槽位计数器让 %u 次 acquire 只得到 %u 个不同"
                  " resource_id（重复颁发 %u 次）；句柄唯一性被破坏。样例如期失败。\n",
                  (unsigned)TOTAL, (unsigned)distinct, (unsigned)(TOTAL - distinct));
    return 1;
}

int main(void)
{
    if (!control_holds()) {
        return 0;
    }
    if (!mutant_shows_violation()) {
        return 0;
    }
    return 1;
}
