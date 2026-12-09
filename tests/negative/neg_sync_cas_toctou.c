/* neg_sync_cas_toctou.c -- 变异体 M3 的负例：CAS 用成"先检查后写入"（TOCTOU）
 *
 * 被禁止的实现（变异 M3）：把 lv_a64_cas 的原子比较-交换实现成
 * 「先 load 检查旧值，再 store 写入」两步。这不是 CAS：在检查与写入之间，
 * 别的线程也能通过检查，于是多个线程同时"成功"写入。CAS 的契约恰恰是
 * 「比较与写是同一条指令」：调用方用「返回值 == expected」判断成功，
 * 成功次数必须精确（这正是 handle.c 用它分配唯一 epoch 的前提）。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程同时 CAS 同一个 0 -> 1，重复 500 轮；
 *     每轮必须恰好 1 个成功者；失败时返回值必须等于实际值 1。
 *   B 变异体：同样的竞争形态，但把"检查"与"写"用 win barrier 拉开成确定窗口；
 *     必须观察到多赢家（每轮 8 个线程都"成功"）。
 *
 * 注意：这里检验的是 CAS 的**原子性语义**，不是内存序。内存序负例在本平台
 * （x86-64 TSO + 无 TSan）不可确定性构造，见 audit/report-T1a.md「未判定项」。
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
#define ROUNDS 500u
#define MUT_ROUNDS 200u

/* ---------- A 对照组：真 CAS ---------- */
static pthread_barrier_t g_start;
static pthread_barrier_t g_end;
static lv_atomic_u64 g_ctr;
static lv_atomic_u32 g_winners;
static lv_atomic_u32 g_bad_obs;

static void *cas_worker(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < ROUNDS; r++) {
        uint64_t old;

        (void)pthread_barrier_wait(&g_start);
        old = lv_a64_cas(&g_ctr, 0u, 1u);
        if (old == 0u) {
            (void)lv_a32_add(&g_winners, 1u);
        } else if (old != 1u) {
            (void)lv_a32_add(&g_bad_obs, 1u);
        }
        (void)pthread_barrier_wait(&g_end);
    }
    return NULL;
}

/* ---------- A2 对照组：CAS 自旋计数必须精确 ----------
 * 只验"每轮恰一个赢家"对「先检查后写」的 CAS 不够敏感：没有被强制的窗口时，
 * 两个线程往往仍然只有一个真正重叠。CAS 自旋计数（读到 -> CAS -> 失败重试）
 * 会在每一轮大量制造"读到同一个旧值"的机会，让非单步 CAS 丢更新。
 */
#define LOOP_ITERS 10000u
static lv_atomic_u64 g_loop_ctr;
static lv_atomic_u32 g_loop_go;

static void *casloop_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    while (lv_a32_load(&g_loop_go) == 0u) {
        /* 起跑门（有界自旋由主线程很快打开） */
    }
    for (i = 0u; i < LOOP_ITERS; i++) {
        uint64_t old = lv_a64_load(&g_loop_ctr);

        for (;;) {
            uint64_t ret = lv_a64_cas(&g_loop_ctr, old, old + 1u);

            if (ret == old) {
                break;
            }
            old = ret;
        }
    }
    return NULL;
}

/* ---------- B 变异体："检查"与"写"两步 ---------- */
static pthread_barrier_t g_win;
static lv_atomic_u32 g_plain;
static lv_atomic_u32 g_mut_winners;

static void *toctou_worker(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < MUT_ROUNDS; r++) {
        uint32_t seen;

        (void)pthread_barrier_wait(&g_start);
        seen = lv_a32_load(&g_plain);      /* "检查旧值 == expected" */
        (void)pthread_barrier_wait(&g_win); /* 窗口：所有线程都在检查之后、写入之前 */
        if (seen == 0u) {
            lv_a32_store(&g_plain, 1u);    /* "写入"：所有通过检查者都写 */
            (void)lv_a32_add(&g_mut_winners, 1u);
        }
        (void)pthread_barrier_wait(&g_end);
    }
    return NULL;
}

int main(void)
{
    pthread_t t[NTHREADS];
    uint32_t made;
    uint32_t i;
    uint32_t r;
    uint32_t ctrl_bad_rounds = 0u;   /* 真 CAS：赢家不是恰好 1 的轮数（应为 0） */
    uint32_t mut_multi_winner = 0u; /* 变异体：出现多赢家的轮数（应 > 0，即违规被检出） */

    if (pthread_barrier_init(&g_start, NULL, NTHREADS + 1u) != 0 ||
        pthread_barrier_init(&g_end, NULL, NTHREADS + 1u) != 0 ||
        pthread_barrier_init(&g_win, NULL, NTHREADS) != 0) {
        (void)fprintf(stderr, "FAIL: barrier init failed\n");
        return 0;
    }

    /* ---------- A 对照组 ---------- */
    lv_a64_init(&g_ctr, 0u);
    lv_a32_init(&g_winners, 0u);
    lv_a32_init(&g_bad_obs, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, cas_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    for (r = 0u; r < ROUNDS; r++) {
        lv_a64_store(&g_ctr, 0u);       /* 重置发生在 start barrier 之前 */
        lv_a32_store(&g_winners, 0u);
        (void)pthread_barrier_wait(&g_start);
        (void)pthread_barrier_wait(&g_end);
        if (lv_a32_load(&g_winners) != 1u) {
            ctrl_bad_rounds++;
        }
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }

    /* ---------- A2 对照组：CAS 自旋计数 ---------- */
    lv_a64_init(&g_loop_ctr, 0u);
    lv_a32_init(&g_loop_go, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, casloop_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    lv_a32_store(&g_loop_go, 1u);
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }
    if (lv_a64_load(&g_loop_ctr) != (uint64_t)NTHREADS * LOOP_ITERS) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（CAS 自旋计数丢更新）：got=%llu want=%llu\n",
                      (unsigned long long)lv_a64_load(&g_loop_ctr),
                      (unsigned long long)((uint64_t)NTHREADS * LOOP_ITERS));
        return 0;
    }

    /* ---------- B 变异体 ---------- */
    lv_a32_init(&g_plain, 0u);
    lv_a32_init(&g_mut_winners, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, toctou_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    for (r = 0u; r < MUT_ROUNDS; r++) {
        lv_a32_store(&g_plain, 0u);     /* 重置发生在 start barrier 之前 */
        lv_a32_store(&g_mut_winners, 0u);
        (void)pthread_barrier_wait(&g_start);
        (void)pthread_barrier_wait(&g_end);
        if (lv_a32_load(&g_mut_winners) != 1u) {
            mut_multi_winner++;
        }
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }

    (void)pthread_barrier_destroy(&g_start);
    (void)pthread_barrier_destroy(&g_end);
    (void)pthread_barrier_destroy(&g_win);

    /* ---------- 判定 ---------- */
    if (ctrl_bad_rounds != 0u || lv_a32_load(&g_bad_obs) != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（真 CAS 每轮赢家不是恰好 1）：bad_rounds=%u "
                      "bad_obs=%u\n",
                      (unsigned)ctrl_bad_rounds, (unsigned)lv_a32_load(&g_bad_obs));
        return 0;
    }
    if (mut_multi_winner == 0u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（检查-写入两步竟没出现多赢家）\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 非原子 CAS 出现多赢家 %u/%u 轮；"
                  "对照组的真 CAS %u 轮全为恰好 1；样例如期失败。\n",
                  (unsigned)mut_multi_winner, (unsigned)MUT_ROUNDS,
                  (unsigned)ROUNDS);
    return 1;
}
