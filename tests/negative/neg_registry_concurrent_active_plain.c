/* neg_registry_concurrent_active_plain.c -- T2 负例②：
 * 跨片聚合量 lv_reg_active_count 用普通（非原子）读改写维护
 *
 * 被禁止的实现：方案 A 的"每次状态变更原子加减"退化成正整数的
 *   active = active + 1;   （读 -> 改 -> 写三步不原子）
 * 后果：并发状态转移时丢更新，active_count 系统性偏小（不是"近似"，而是错）。
 * 本包选定方案 A 的判据是「并发变更结束后 active_count 与真实状态一致」；
 * 非原子计数器直接破坏这条判据。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程各 100 个 id 并发 insert -> LOADING -> READY；
 *     join 后 lv_reg_active_count 必须**精确等于 800**。不成立 -> exit 0（套件红）。
 *   B 变异体：本地非原子计数器 + barrier 把"读"对齐到同一旧值再各自写回；
 *     100 轮后计数必然只剩 100（每轮 8 个线程只贡献 1 次递增）。
 *     若变异体竟然是 800，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 对照组成立且变异体展示违规；exit 0 = 任一组不如期。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/registry.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NTHREADS    8u
/* 每人 300 个（原 100）：非原子计数的丢更新窗口只有几条指令宽，
 * 800 次"进入可服务态"只能 2/5 撞出错误；2400 次后稳定撞出。 */
#define PER_THREAD  300u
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

/* ---------- A 对照组：库的方案 A 计数必须精确 ---------- */

static lv_registry *g_reg;
static lv_atomic_u32 g_ctrl_failures;

static void *ctrl_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;

    gate_wait();
    for (i = 0u; i < PER_THREAD; ++i) {
        char id[32];

        (void)snprintf(id, sizeof id, "a%u-%u", (unsigned)tid, (unsigned)i);
        if (lv_reg_insert(g_reg, id, 1u) != LV_OK ||
            lv_reg_transition(g_reg, id, ST_LOADING) != LV_OK ||
            lv_reg_transition(g_reg, id, ST_READY) != LV_OK) {
            (void)lv_a32_add(&g_ctrl_failures, 1u);
        }
    }
    return NULL;
}

static int control_holds(void)
{
    pthread_t t[NTHREADS];
    lv_arena *a = lv_arena_create(512u * 1024u);
    uint32_t made = 0u;
    uint32_t i;
    uint32_t active;

    if (a == NULL) {
        return 0;
    }
    g_reg = lv_reg_create(a, NTHREADS * PER_THREAD);
    if (g_reg == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_go, 0u);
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
    active = lv_reg_active_count(g_reg);
    if (made != NTHREADS || lv_a32_load(&g_ctrl_failures) != 0u ||
        active != NTHREADS * PER_THREAD) {
    (void)fprintf(stderr,
                  "FAIL: 对照组不成立（made=%u failures=%u active=%u，期望 %u/0/%u）——"
                  "方案 A 的原子计数已被破坏\n",
                  (unsigned)made, (unsigned)lv_a32_load(&g_ctrl_failures),
                  (unsigned)active, (unsigned)NTHREADS,
                  (unsigned)(NTHREADS * PER_THREAD));
        lv_arena_destroy(a);
        return 0;
    }
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：非原子计数器的丢更新 ---------- */

static uint32_t g_plain_active; /* 普通整型：裸 +1 的载体（无原子性） */
static pthread_barrier_t g_bar;
/* 写只加锁、读不加锁 —— 这就是"读改写不原子"的退化形态：
 * 8 个线程都在临界区外读到同一旧值，加锁只保证"写回"互相覆盖的顺序。 */
static pthread_mutex_t g_write_lock = PTHREAD_MUTEX_INITIALIZER;

static void *mutant_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    for (i = 0u; i < PER_THREAD; ++i) {
        uint32_t seen = g_plain_active; /* "active = active + 1" 的读（不在临界区内） */

        (void)pthread_barrier_wait(&g_bar); /* 8 线程读到同一旧值 */
        (void)pthread_mutex_lock(&g_write_lock);
        g_plain_active = seen + 1u;         /* 写回：后写者覆盖先写者 */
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

    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    g_plain_active = 0u;
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mutant_worker, NULL) != 0) {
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
    if (g_plain_active >= NTHREADS * PER_THREAD) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（非原子计数竟然得到 %u）\n",
                      (unsigned)g_plain_active);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 非原子 active 计数在 %ux%u 次并发转移后只有 %u，"
                  "真实值应为 %u；丢更新 %u 次。样例如期失败。\n",
                  (unsigned)NTHREADS, (unsigned)PER_THREAD,
                  (unsigned)g_plain_active, (unsigned)(NTHREADS * PER_THREAD),
                  (unsigned)(NTHREADS * PER_THREAD - g_plain_active));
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