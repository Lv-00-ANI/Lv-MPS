/* neg_plugin_concurrent_state_plain.c -- T3 负例③：插件三态用普通整数读改写
 * （check-then-act 没有互斥，也没有原子 CAS）
 *
 * 被禁止的实现：宿主用普通 uint8 存插件三态；init 的流程是
 *   「读态 -> 若 REGISTERED 就执行 init -> 写 READY」，
 * 读态与写态之间没有任何互斥/原子性。
 * 后果：N 个线程可以**同时**通过同一格判定，各自执行一次 init 回调 ——
 * 逆义务被重复建立（插件被初始化多次，fini 只能撤销最后一次），
 * 三态转移不是原子的（同一格出现多个赢家）。
 * 这正是派单「状态机是 4 操作 x 3 态，转移动必须原子（不能出现半转移）」禁止的形态。
 *
 * 本负例做两件事：
 *   A 对照组（真库）：16 线程并发 init 同一插件 -> **恰 1 个成功**、其余 E_NOT_READY、
 *     init 回调恰好执行一次、状态恰为 READY。对照组不成立 -> exit 0。
 *   B 变异体（本地模型）：16 线程先都读到 REGISTERED，barrier 对齐到「已判定、未写态」
 *     的窗口，再各自执行 init 并写 READY -> 16 个赢家。
 *     变异体若只有 1 个赢家 -> exit 0。
 *
 * EXIT-CODE 约定（与 tests/negative 一致）：
 *   exit 1 = 对照组成立 且 变异体展示违规 ==> 样例如期失败（make 判 OK）
 *   exit 0 = 任一不如期 ==> make 判 "FAIL: unexpectedly passed"
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "kernel/sync.h"
#include "lv_mps.h"
#include "plugin/plugin.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define NTHREADS    16u
#define SPIN_BUDGET 200000000u

static lv_atomic_u32 g_started;
static lv_atomic_u32 g_init_calls;

static void spin_until(const lv_atomic_u32 *a, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        if (lv_a32_load(a) >= want) {
            return;
        }
    }
}

/* 并发 init 的夹具：把窗口撑到最大（等到 16 个线程都已在 init 调用内）。 */
static lv_err ctrl_init(lv_plugin_ctx *ctx)
{
    (void)ctx;
    (void)lv_a32_add(&g_init_calls, 1u);
    spin_until(&g_started, NTHREADS);
    return LV_OK;
}

static lv_err ctrl_fini(lv_plugin_ctx *ctx)
{
    (void)ctx;
    return LV_OK;
}

static lv_err ctrl_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx;
    (void)op;
    (void)arg;
    return LV_OK;
}

static const lv_plugin_vtable g_vt_conc = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "conc",
    ctrl_init, ctrl_fini, ctrl_call
};

/* ---------- A 对照组：真库的每插件锁 ---------- */

typedef struct {
    lv_host *h;
    lv_err   rc;
} ctrl_arg;

static void *ctrl_worker(void *v)
{
    ctrl_arg *a = (ctrl_arg *)v;

    (void)lv_a32_add(&g_started, 1u); /* 先就位，再调用 */
    a->rc = lv_host_init(a->h, "conc");
    return NULL;
}

static int control_holds(void)
{
    lv_arena *arena = lv_arena_create((size_t)4u * 1024u * 1024u);
    lv_host  *h;
    pthread_t t[NTHREADS];
    ctrl_arg  args[NTHREADS];
    uint32_t  made = 0u;
    uint32_t  ok = 0u;
    uint32_t  notready = 0u;
    uint32_t  other = 0u;
    uint32_t  i;
    bool      found = false;

    if (arena == NULL) {
        return 0;
    }
    h = lv_host_create(arena, 8u);
    if (h == NULL) {
        lv_arena_destroy(arena);
        return 0;
    }
    lv_a32_init(&g_started, 0u);
    lv_a32_init(&g_init_calls, 0u);
    if (lv_host_register(h, &g_vt_conc) != LV_OK) {
        lv_arena_destroy(arena);
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        args[i].h = h;
        args[i].rc = E_INTERNAL;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, ctrl_worker, &args[i]) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    if (made != NTHREADS) {
        lv_arena_destroy(arena);
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (args[i].rc == LV_OK) {
            ok += 1u;
        } else if (args[i].rc == E_NOT_READY) {
            notready += 1u;
        } else {
            other += 1u;
        }
    }
    if (ok != 1u || notready != NTHREADS - 1u || other != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立（ok=%u notready=%u other=%u，期望 1/%u/0）——"
                      "并发 init 出现多个赢家或非法码\n",
                      (unsigned)ok, (unsigned)notready, (unsigned)other,
                      (unsigned)(NTHREADS - 1u));
        lv_arena_destroy(arena);
        return 0;
    }
    if (lv_a32_load(&g_init_calls) != 1u) {
        (void)fprintf(stderr, "FAIL: 对照组 init 回调执行了 %u 次，期望恰 1 次\n",
                      (unsigned)lv_a32_load(&g_init_calls));
        lv_arena_destroy(arena);
        return 0;
    }
    if (lv_host_state(h, "conc", &found) != PLUGIN_READY || !found) {
        (void)fprintf(stderr, "FAIL: 对照组并发 init 后状态不是 READY\n");
        lv_arena_destroy(arena);
        return 0;
    }
    /* 收尾：逆仍然可达（fini + unregister） */
    if (lv_host_fini(h, "conc") != LV_OK
        || lv_host_unregister(h, "conc") != LV_OK) {
        (void)fprintf(stderr, "FAIL: 对照组收尾失败（fini/unregister）\n");
        lv_arena_destroy(arena);
        return 0;
    }
    lv_arena_destroy(arena);
    return 1;
}

/* ---------- B 变异体：普通 uint8 三态 + check-then-act 窗口 ---------- */

#define MUT_REGISTERED 0u
#define MUT_READY      1u

static uint8_t  g_mut_state;   /* 普通 uint8：无原子、无锁 */
static uint32_t g_mut_winners; /* 普通 uint32：成功执行 init 的次数 */
static pthread_barrier_t g_bar;

static void *mut_worker(void *arg)
{
    uint32_t local;

    (void)arg;
    local = g_mut_state;                /* 读态（普通读） */
    (void)pthread_barrier_wait(&g_bar); /* 窗口：16 个线程都停在「已判定、未写态」 */
    if (local == MUT_REGISTERED) {
        /* 执行 init（此处省略，等价于"回调被调用一次"）并写回新态 */
        ++g_mut_winners;
        g_mut_state = MUT_READY;        /* 普通写：最后一次写入胜 */
    }
    return NULL;
}

static int mutant_shows_violation(void)
{
    pthread_t t[NTHREADS];
    uint32_t  made = 0u;
    uint32_t  i;

    g_mut_state = MUT_REGISTERED;
    g_mut_winners = 0u;
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mut_worker, NULL) != 0) {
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
    if (g_mut_winners <= 1u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（仅 %u 个赢家，期望 %u 个）\n",
                      (unsigned)g_mut_winners, (unsigned)NTHREADS);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 普通 uint8 三态 + check-then-act 下，%u 个线程同时把同一格"
                  "判成 REGISTERED 并各自执行 init —— 转移动不是原子的，逆义务被重复建立。"
                  "样例如期失败。\n",
                  (unsigned)g_mut_winners);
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
