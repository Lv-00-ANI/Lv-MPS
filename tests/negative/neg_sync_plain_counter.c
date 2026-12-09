/* neg_sync_plain_counter.c -- 变异体 M1 的负例：用非原子普通变量顶替原子计数器
 *
 * 被禁止的实现（变异 M1）：把 lv_a32_add / lv_a64_add 改成「读 -> 改 -> 写」的
 * 非单步操作（即丢掉原子性），并发递增会丢失更新。这是并发改造里最底层、
 * 也最难事后发现的一类错：计数看起来"差不多对"，但精确断言会失败。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程 x 20000 次 lv_a32_add，结果必须精确等于 160000。
 *     若对照组失败，说明库实现已被破坏 -> exit 0（套件红）。
 *   B 变异体：同样的并发形态，但把读与写用 barrier 拉开成**确定的**交错窗口
 *     （每个线程读到同一个旧值再各自写回）。必须观察到丢失更新：
 *     最终值 < 8*R。若变异体竟然精确等于 8*R，说明本样例失去判别力 -> exit 0。
 *
 * 为什么用 barrier 而不靠"跑很多次碰运气"：丢失更新在 x86 上可能整场不发生
 * （编译器 -O2 也可能把读改写优化成一条指令），那样样例就是恒真的。
 * 确定性交错窗口让"非原子读改写"必然丢，不依赖运气。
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
#define CTRL_ITERS 20000u
#define MUT_ROUNDS 1000u

static lv_atomic_u32 g_go;
static lv_atomic_u32 g_ctr;

static void gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < 200000000u; i++) {
        if (lv_a32_load(&g_go) != 0u) {
            return;
        }
    }
}

static void *atomic_worker(void *arg)
{
    uint32_t i;

    (void)arg;
    gate_wait();
    for (i = 0u; i < CTRL_ITERS; i++) {
        (void)lv_a32_add(&g_ctr, 1u);
    }
    return NULL;
}

static lv_atomic_u32 g_plain; /* 变异体：非原子读改写的"变量" */
static pthread_barrier_t g_bar;

static void *plain_worker(void *arg)
{
    uint32_t r;

    (void)arg;
    for (r = 0u; r < MUT_ROUNDS; r++) {
        uint32_t seen = lv_a32_load(&g_plain); /* "读" */

        (void)pthread_barrier_wait(&g_bar);    /* 拉开窗口：所有线程读到同一旧值 */
        lv_a32_store(&g_plain, seen + 1u);     /* "写回"：后写者覆盖先写者 */
        (void)pthread_barrier_wait(&g_bar);    /* 同步到下一轮 */
    }
    return NULL;
}

int main(void)
{
    pthread_t t[NTHREADS];
    uint32_t made = 0u;
    uint32_t i;
    uint32_t ctrl_value;
    uint32_t mut_value;
    int ctrl_ok;
    int mutant_lost;

    /* ---------- A 对照组：库原子计数器必须精确 ---------- */
    lv_a32_init(&g_go, 0u);
    lv_a32_init(&g_ctr, 0u);
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, atomic_worker, NULL) != 0) {
            (void)fprintf(stderr, "spawn failed\n");
            return 0;
        }
        made++;
    }
    lv_a32_store(&g_go, 1u);
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }
    ctrl_value = lv_a32_load(&g_ctr);
    ctrl_ok = (ctrl_value == NTHREADS * CTRL_ITERS);

    /* ---------- B 变异体：非原子读改写必然丢更新 ---------- */
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        (void)fprintf(stderr, "barrier init failed\n");
        return 0;
    }
    lv_a32_init(&g_plain, 0u);
    made = 0u;
    for (i = 0u; i < NTHREADS; i++) {
        if (pthread_create(&t[i], NULL, plain_worker, NULL) != 0) {
            return 0;
        }
        made++;
    }
    for (i = 0u; i < made; i++) {
        (void)pthread_join(t[i], NULL);
    }
    mut_value = lv_a32_load(&g_plain);
    mutant_lost = (mut_value < NTHREADS * MUT_ROUNDS);

    /* ---------- 判定 ---------- */
    if (!ctrl_ok) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（库的原子计数器丢更新）：got=%u want=%u\n",
                      (unsigned)ctrl_value, (unsigned)(NTHREADS * CTRL_ITERS));
        return 0;
    }
    if (!mutant_lost) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（非原子读改写竟然精确）：got=%u\n",
                      (unsigned)mut_value);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 非原子读改写丢失更新 observed=%u expected=%u "
                  "(control=%u exact); 样例如期失败。\n",
                  (unsigned)mut_value, (unsigned)(NTHREADS * MUT_ROUNDS),
                  (unsigned)ctrl_value);
    return 1;
}
