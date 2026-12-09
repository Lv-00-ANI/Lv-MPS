/* neg_sync_dec_to_zero_plain.c -- 变异体 M4 的负例：dec_to_zero 用非原子读改写
 *
 * 被禁止的实现（变异 M4）：把 lv_a32_dec_to_zero 实现成
 * 「load -> 减一 -> store，然后比较新值是否为 0」。这样两个线程会读到同一个
 * 旧值，然后都写回同一个数；"恰好一个线程返回 true" 的契约被破坏
 * （引用计数/租约计数会因此漏回收或重复回收）。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程各减一次、计数初值 8，重复 500 轮；
 *     每轮必须恰好 1 个 true，且最终值为 0。
 *   B 变异体：同样的竞争形态，用 win barrier 把"读"与"写"拉开成确定窗口；
 *     必须观察到 true 的个数 != 1（本构造下是 0 个：全都读到 8、写回 7）。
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

/* ---------- A 对照组：真 dec_to_zero ----------
 * 起跑线用自旋门而不是 pthread_barrier：条件变量唤醒会把线程逐个串行化，
 * 那会削弱"检测非原子读改写重叠窗口"的能力。 */
static pthread_barrier_t g_end;
static lv_atomic_u32 g_gate;
static lv_atomic_u32 g_ctr;
static lv_atomic_u32 g_trues;

static void *dec_worker(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < ROUNDS; r++) {
        uint64_t i;

        for (i = 0u; i < 200000000u; i++) {
            if (lv_a32_load(&g_gate) >= r + 1u) {
                break;
            }
        }
        if (lv_a32_dec_to_zero(&g_ctr)) {
            (void)lv_a32_add(&g_trues, 1u);
        }
        (void)pthread_barrier_wait(&g_end);
    }
    return NULL;
}

/* ---------- B 变异体：load -> sub -> store ---------- */
static pthread_barrier_t g_start;
static pthread_barrier_t g_win;
static lv_atomic_u32 g_plain;
static lv_atomic_u32 g_mut_trues;

static void *plain_dec_worker(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < MUT_ROUNDS; r++) {
        uint32_t seen;
        uint32_t next;

        (void)pthread_barrier_wait(&g_start);
        seen = lv_a32_load(&g_plain);       /* "读" */
        (void)pthread_barrier_wait(&g_win); /* 窗口：所有线程读到同一旧值 */
        next = seen - 1u;                   /* "减一" */
        lv_a32_store(&g_plain, next);       /* "写回" */
        if (next == 0u) {
            (void)lv_a32_add(&g_mut_trues, 1u);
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
    uint32_t ctrl_bad_rounds = 0u;   /* 真实现：不是恰好一个 true 的轮数（应为 0） */
    uint32_t mut_bad_rounds = 0u;    /* 变异体：不是恰好一个 true 的轮数（应 > 0） */

    if (pthread_barrier_init(&g_end, NULL, NTHREADS + 1u) != 0 ||
        pthread_barrier_init(&g_start, NULL, NTHREADS + 1u) != 0 ||
        pthread_barrier_init(&g_win, NULL, NTHREADS) != 0) {
        (void)fprintf(stderr, "FAIL: barrier init failed\n");
        return 0;
    }

    /* ---------- A 对照组 ---------- */
    lv_a32_init(&g_ctr, NTHREADS);
    lv_a32_init(&g_trues, 0u);
    lv_a32_init(&g_gate, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, dec_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    for (r = 0u; r < ROUNDS; r++) {
        lv_a32_store(&g_ctr, NTHREADS);
        lv_a32_store(&g_trues, 0u);
        lv_a32_store(&g_gate, r + 1u); /* 放行门：所有 worker 同时起跑 */
        (void)pthread_barrier_wait(&g_end);
        if (lv_a32_load(&g_trues) != 1u || lv_a32_load(&g_ctr) != 0u) {
            ctrl_bad_rounds++;
        }
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }

    /* ---------- B 变异体 ---------- */
    lv_a32_init(&g_plain, NTHREADS);
    lv_a32_init(&g_mut_trues, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, plain_dec_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    for (r = 0u; r < MUT_ROUNDS; r++) {
        lv_a32_store(&g_plain, NTHREADS);
        lv_a32_store(&g_mut_trues, 0u);
        (void)pthread_barrier_wait(&g_start);
        (void)pthread_barrier_wait(&g_end);
        if (lv_a32_load(&g_mut_trues) != 1u) {
            mut_bad_rounds++;
        }
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }

    (void)pthread_barrier_destroy(&g_start);
    (void)pthread_barrier_destroy(&g_end);
    (void)pthread_barrier_destroy(&g_win);

    /* ---------- 判定 ---------- */
    if (ctrl_bad_rounds != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（真 dec_to_zero 不是恰好一个 true）：bad_rounds=%u\n",
                      (unsigned)ctrl_bad_rounds);
        return 0;
    }
    if (mut_bad_rounds == 0u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（非原子减一竟始终恰好一个 true）\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 非原子减一丢失更新，%u/%u 轮 true 的个数 != 1；"
                  "对照组的真 dec_to_zero %u 轮全为恰好 1；样例如期失败。\n",
                  (unsigned)mut_bad_rounds, (unsigned)MUT_ROUNDS,
                  (unsigned)ROUNDS);
    return 1;
}
