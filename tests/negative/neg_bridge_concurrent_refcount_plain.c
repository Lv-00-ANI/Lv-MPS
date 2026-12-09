/* neg_bridge_concurrent_refcount_plain.c -- T3 负例②：桥的 (lang,handle) 计数
 * 用普通 uint32 读改写（且记账表无锁）
 *
 * 被禁止的实现：outstanding 计数是普通整数，retain 是 count = count + 1（读改写），
 * release 是 count = count - 1；记账表插入/删除也没有互斥。
 * 后果（B8v U-3 / U-4 在并发下被破坏）：
 *   - 并发 retain 丢更新 -> 账面小于真实引用数；
 *   - 并发 release 把账面减到 0 而语言侧仍有未归还引用 -> **detach 看到 0 并成功**，
 *     真实引用被静默丢弃（桥最坏的失效形态：成功 + 泄漏 + 无痕迹）。
 *
 * 本负例做两件事：
 *   A 对照组（真库）：8 笔并发搬入 -> detach 必须被拒（账面精确为 8）；
 *     再 4 笔并发搬出 -> detach 仍被拒（账面精确为 4）；剩下 4 笔搬出 -> detach 成功。
 *     对照组不成立 -> exit 0。
 *   B 变异体（本地模型）：普通 uint32 计数 + barrier 对齐的读改写窗口。
 *     8 笔 retain 只记成 1 笔；4 笔 release 后账面归 0，而真实引用仍剩 4 笔
 *     -> detach 门判定"可 detach" = 静默丢弃。变异体若账面与真实一致 -> exit 0。
 *
 * EXIT-CODE 约定（与 tests/negative 一致）：
 *   exit 1 = 对照组成立 且 变异体展示违规 ==> 样例如期失败（make 判 OK）
 *   exit 0 = 任一不如期 ==> make 判 "FAIL: unexpectedly passed"
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "bridge/bridge.h"
#include "kernel/sync.h"
#include "lv_mps.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NTHREADS    8u
#define SPIN_BUDGET 200000000u

static lv_atomic_u32 g_go;
static pthread_barrier_t g_bar;

static void gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(&g_go) != 0u) {
            return;
        }
    }
}

/* ---------- A 对照组：真库的原子记账 ---------- */

typedef struct {
    lv_atomic_u32 attach_calls;
    lv_atomic_u32 detach_calls;
    lv_atomic_u32 retain_calls;
    lv_atomic_u32 release_calls;
    lv_atomic_u32 lang_refs; /* 语言侧真实引用（由 retain/release 回调维护） */
} ctrl_stub;

static ctrl_stub g_ctrl_stub;

static lv_err ctrl_attach(void **out_rt)
{
    (void)lv_a32_add(&g_ctrl_stub.attach_calls, 1u);
    if (out_rt != NULL) {
        *out_rt = (void *)&g_ctrl_stub;
    }
    return LV_OK;
}

static lv_err ctrl_detach(void *rt)
{
    if (rt != (void *)&g_ctrl_stub) {
        return E_INTERNAL;
    }
    (void)lv_a32_add(&g_ctrl_stub.detach_calls, 1u);
    return LV_OK;
}

static lv_err ctrl_retain(const lv_handle *h)
{
    (void)h;
    (void)lv_a32_add(&g_ctrl_stub.retain_calls, 1u);
    (void)lv_a32_add(&g_ctrl_stub.lang_refs, 1u);
    return LV_OK;
}

static lv_err ctrl_release(const lv_handle *h)
{
    (void)h;
    (void)lv_a32_add(&g_ctrl_stub.release_calls, 1u);
    (void)lv_a32_sub(&g_ctrl_stub.lang_refs, 1u);
    return LV_OK;
}

static const lv_bridge_ops g_ctrl_ops = { "conc", ctrl_attach, ctrl_detach, ctrl_retain,
                                          ctrl_release, NULL };

static lv_bridge *g_ctrl_b;
static lv_handle  g_ctrl_h;
static lv_atomic_u32 g_ctrl_ok;
static lv_atomic_u32 g_ctrl_bad;
static bool g_ctrl_is_in;

static void *ctrl_worker(void *arg)
{
    (void)arg;
    gate_wait();
    if (g_ctrl_is_in) {
        if (lv_bridge_transfer_in(g_ctrl_b, "conc", &g_ctrl_h) == LV_OK) {
            (void)lv_a32_add(&g_ctrl_ok, 1u);
        } else {
            (void)lv_a32_add(&g_ctrl_bad, 1u);
        }
    } else {
        if (lv_bridge_transfer_out(g_ctrl_b, "conc", &g_ctrl_h) == LV_OK) {
            (void)lv_a32_add(&g_ctrl_ok, 1u);
        } else {
            (void)lv_a32_add(&g_ctrl_bad, 1u);
        }
    }
    return NULL;
}

/* 并发跑 nthreads 次同向搬运；返回成功数。 */
static uint32_t ctrl_run(bool is_in, uint32_t nthreads)
{
    pthread_t t[NTHREADS];
    uint32_t  made = 0u;
    uint32_t  i;

    if (nthreads > NTHREADS) {
        return 0u;
    }
    g_ctrl_is_in = is_in;
    lv_a32_init(&g_go, 0u);
    lv_a32_init(&g_ctrl_ok, 0u);
    lv_a32_init(&g_ctrl_bad, 0u);
    for (i = 0u; i < nthreads; ++i) {
        if (pthread_create(&t[i], NULL, ctrl_worker, NULL) != 0) {
            break;
        }
        made += 1u;
    }
    lv_a32_store(&g_go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    if (made != nthreads) {
        return 0u;
    }
    if (lv_a32_load(&g_ctrl_bad) != 0u) {
        return 0u;
    }
    return lv_a32_load(&g_ctrl_ok);
}

static int control_holds(void)
{
    lv_arena  *a = lv_arena_create((size_t)1u << 20);
    lv_handletab *ht;
    uint32_t ok;

    if (a == NULL) {
        return 0;
    }
    ht = lv_ht_create(a, 16u);
    g_ctrl_b = lv_bridge_create(a, 2u);
    if (ht == NULL || g_ctrl_b == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_ctrl_stub.attach_calls, 0u);
    lv_a32_init(&g_ctrl_stub.detach_calls, 0u);
    lv_a32_init(&g_ctrl_stub.retain_calls, 0u);
    lv_a32_init(&g_ctrl_stub.release_calls, 0u);
    lv_a32_init(&g_ctrl_stub.lang_refs, 0u);

    if (lv_bridge_register(g_ctrl_b, &g_ctrl_ops) != LV_OK
        || lv_ht_insert(ht, KIND_READ, &g_ctrl_h) != LV_OK
        || lv_bridge_attach(g_ctrl_b, "conc") != LV_OK) {
        lv_arena_destroy(a);
        return 0;
    }

    /* 8 笔并发搬入：账面必须精确为 8 -> detach 被拒（少记一笔就会"成功"） */
    ok = ctrl_run(true, NTHREADS);
    if (ok != NTHREADS) {
        (void)fprintf(stderr, "FAIL: 对照组 8 笔并发搬入只成功 %u 笔\n", (unsigned)ok);
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_bridge_detach(g_ctrl_b, "conc") != E_NOT_READY) {
        (void)fprintf(stderr, "FAIL: 对照组账面非零却 detach 成功（U-3 被破坏）\n");
        lv_arena_destroy(a);
        return 0;
    }

    /* 再 4 笔并发搬出：账面必须精确剩 4 -> detach 仍被拒（这是变异体要展示的反面） */
    ok = ctrl_run(false, 4u);
    if (ok != 4u) {
        (void)fprintf(stderr, "FAIL: 对照组 4 笔并发搬出只成功 %u 笔\n", (unsigned)ok);
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_bridge_detach(g_ctrl_b, "conc") != E_NOT_READY) {
        (void)fprintf(stderr, "FAIL: 对照组尚余 4 笔引用却 detach 成功（静默丢弃）\n");
        lv_arena_destroy(a);
        return 0;
    }

    /* 剩下 4 笔搬出 -> 账面归零 -> detach 成功 */
    ok = ctrl_run(false, 4u);
    if (ok != 4u || lv_bridge_detach(g_ctrl_b, "conc") != LV_OK
        || lv_a32_load(&g_ctrl_stub.lang_refs) != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组收尾失败（out=%u lang_refs=%u）\n",
                      (unsigned)ok, (unsigned)lv_a32_load(&g_ctrl_stub.lang_refs));
        lv_arena_destroy(a);
        return 0;
    }
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：普通 uint32 计数（读改写无原子、无锁） ---------- */

static uint32_t g_mut_count;     /* 桥侧 outstanding：普通整数 */
static uint32_t g_mut_lang_refs; /* 语言侧真实引用：由"已成功完成的 retain/release"决定 */

/* 语言侧真实引用由主线程按「确实成功完成的搬运笔数」记账（确定性事实），
 * 这样变异体展示的差异只来自桥侧计数——即被禁止的实现本身。 */
static void *mut_retain_worker(void *arg)
{
    uint32_t local;

    (void)arg;
    local = g_mut_count;                 /* 读 */
    (void)pthread_barrier_wait(&g_bar); /* 窗口：所有人都读到同一个旧值 */
    g_mut_count = local + 1u;            /* 写：最后一次写入胜，丢 7 次 +1 */
    return NULL;
}

static void *mut_release_worker(void *arg)
{
    uint32_t local;

    (void)arg;
    local = g_mut_count;
    (void)pthread_barrier_wait(&g_bar);
    g_mut_count = local - 1u;            /* 写：所有人都写成 0 */
    return NULL;
}

static int mutant_shows_violation(void)
{
    pthread_t t[NTHREADS];
    uint32_t  made = 0u;
    uint32_t  i;

    /* 阶段 1：8 笔并发 retain -> 普通计数只记成 1 笔（真实 8 笔） */
    g_mut_count = 0u;      /* 桥侧账面 */
    g_mut_lang_refs = 0u;  /* 语言侧真实引用 */
    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mut_retain_worker, NULL) != 0) {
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
    g_mut_lang_refs = NTHREADS; /* 语言侧确实收到了 8 笔 retain（真实引用 8 笔） */
    if (g_mut_count >= NTHREADS) {
        (void)fprintf(stderr,
                      "FAIL: 变异体阶段 1 未被检出（账面 %u 笔，期望 <= 1 笔）\n",
                      (unsigned)g_mut_count);
        return 0;
    }

    /* 阶段 2：4 笔并发 release -> 普通计数被减到 0，而语言侧仍有 4 笔真实引用。
     * 此刻 detach 门（只看桥侧账面）判定"可 detach" = 静默丢弃。 */
    if (pthread_barrier_init(&g_bar, NULL, 4u) != 0) {
        return 0;
    }
    made = 0u;
    for (i = 0u; i < 4u; ++i) {
        if (pthread_create(&t[i], NULL, mut_release_worker, NULL) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_bar);
    if (made != 4u) {
        return 0;
    }
    g_mut_lang_refs = NTHREADS - 4u; /* 4 笔 release 已归还 -> 真实引用剩 4 笔 */

    if (g_mut_count != 0u || g_mut_lang_refs != 4u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体阶段 2 未被检出（账面=%u 真实引用=%u，期望 0/4）\n",
                      (unsigned)g_mut_count, (unsigned)g_mut_lang_refs);
        return 0;
    }

    (void)fprintf(stderr,
                  "VIOLATION: 普通整数计数下 8 笔并发 retain 只记成 1 笔；"
                  "4 笔并发 release 把账面减到 0，而语言侧仍有 %u 笔真实引用。\n",
                  (unsigned)g_mut_lang_refs);
    (void)fprintf(stderr,
                  "VIOLATION: detach 门只看桥侧账面（= 0）就会成功 —— "
                  "「成功 + 泄漏 + 无痕迹」，U-3 被破坏。样例如期失败。\n");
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
