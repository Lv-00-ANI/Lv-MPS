/* tests/negative/neg_handover_concurrent_inflight_lost.c -- 必须失败样例
 * （T3 报告 §8.4 第 1/2 行 / T4 派单第 2 条：三条记账改原子）
 *
 * 被禁止的行为：old_inflight 的「进入 +1 / 离开 -1」用普通整数读改写
 *   （tmp = old_inflight; tmp += 1; old_inflight = tmp;）。并发 enter/leave
 *   会丢更新：N 个并发 enter 之后计数小于 N，排空判定失真。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。8 线程 gate 同时 enter(old) -> inflight 恰 8；8 线程同时
 *           leave(old) -> inflight 0、DRAINED、fence 可成功。
 *   变异体：普通 uint32 读改写 + 两阶段 gate（所有线程先读同一个旧值，再一起
 *           写回）-> 必须展示「8 个进入只记成 1」的丢更新。
 *
 * 判据（项目 tests/negative 约定）：
 *   exit 1 = 对照组真库契约成立且变异体展示违规（样例如期失败，make 判 OK）
 *   exit 0 = 任一段不如期（实现退化或样例失去判别力，make 判红）
 */
#include "lv_mps.h"
#include "meta/handover.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT "slot.neg.inflight.lost"
#define THREADS 8u
#define SPIN_BUDGET 200000000u

static void spin_until(const lv_atomic_u32 *p, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        if (lv_a32_load(p) == want) {
            return;
        }
    }
}

typedef struct {
    lv_ho         *h;
    bool           is_leave;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *bad;
} req_arg;

static void *req_worker(void *v)
{
    req_arg *a = (req_arg *)v;
    lv_err   e;

    spin_until(a->go, 1u);
    e = a->is_leave ? lv_ho_leave(a->h, "old") : lv_ho_enter(a->h, "old");
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else {
        (void)lv_a32_add(a->bad, 1u);
    }
    return NULL;
}

/* ---------------- 对照组：真库的 enter/leave 记账不丢更新 ---------------- */

static bool control_holds(void)
{
    lv_arena      *a = lv_arena_create(8192u);
    lv_ho         *h = NULL;
    pthread_t      t[THREADS];
    req_arg        args[THREADS];
    lv_atomic_u32  go;
    lv_atomic_u32  ok;
    lv_atomic_u32  bad;
    uint32_t       made = 0u;
    uint32_t       i;
    bool           ok_all = true;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return false;
    }
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: handover\n");
        lv_arena_destroy(a);
        return false;
    }

    /* 波 1：8 线程同时 enter(old) */
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < THREADS; ++i) {
        args[i].h = h;
        args[i].is_leave = false;
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].bad = &bad;
    }
    for (i = 0u; i < THREADS; ++i) {
        if (pthread_create(&t[i], NULL, req_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    if (made != THREADS) {
        (void)fprintf(stderr, "SETUP FAILED: enter threads\n");
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    if (lv_a32_load(&bad) != 0u || lv_a32_load(&ok) != THREADS
        || lv_ho_inflight(h) != THREADS) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN（enter 记账丢更新/不精确）：ok=%u bad=%u inflight=%u\n",
                      (unsigned)lv_a32_load(&ok), (unsigned)lv_a32_load(&bad),
                      (unsigned)lv_ho_inflight(h));
        ok_all = false;
    }
    if (ok_all) {
        if (lv_ho_drain(h) != LV_OK
            || lv_ho_phase_of(h) != HO_PHASE_DRAINING
            || lv_ho_safe_point(h) != TRI_PROBLEM
            || lv_ho_fence(h) == LV_OK) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（有在途时排空/安全点/围栏判定错误）\n");
            ok_all = false;
        }
    }

    /* 波 2：8 线程同时 leave(old) -> 必须精确归零并推进 DRAINED */
    if (ok_all) {
        lv_a32_init(&go, 0u);
        lv_a32_init(&ok, 0u);
        lv_a32_init(&bad, 0u);
        for (i = 0u; i < THREADS; ++i) {
            args[i].is_leave = true;
        }
        made = 0u;
        for (i = 0u; i < THREADS; ++i) {
            if (pthread_create(&t[i], NULL, req_worker, &args[i]) == 0) {
                made += 1u;
            }
        }
        if (made != THREADS) {
            (void)fprintf(stderr, "SETUP FAILED: leave threads\n");
            ok_all = false;
        } else {
            lv_a32_store(&go, 1u);
            for (i = 0u; i < made; ++i) {
                (void)pthread_join(t[i], NULL);
            }
            if (lv_a32_load(&bad) != 0u || lv_a32_load(&ok) != THREADS
                || lv_ho_inflight(h) != 0u
                || lv_ho_phase_of(h) != HO_PHASE_DRAINED
                || lv_ho_safe_point(h) != TRI_LEGAL
                || lv_ho_fence(h) != LV_OK) {
                (void)fprintf(stderr,
                              "CONTROL BROKEN（leave 记账丢更新 -> 排空卡住）："
                              "inflight=%u phase=%s\n",
                              (unsigned)lv_ho_inflight(h),
                              lv_ho_phase_name(lv_ho_phase_of(h)));
                ok_all = false;
            }
        }
    }

    lv_arena_destroy(a);
    return ok_all;
}

/* ---------------- 变异体：普通整数的读改写 + 两阶段 gate ---------------- */

typedef struct {
    uint32_t       *counter;
    lv_atomic_u32 *go_read;
    lv_atomic_u32 *read_done;
    lv_atomic_u32 *go_write;
} mut_arg;

static void *mut_worker(void *v)
{
    mut_arg *a = (mut_arg *)v;
    uint32_t tmp;

    spin_until(a->go_read, 1u);
    tmp = *(a->counter);                 /* 普通读：所有线程读到同一个旧值 */
    (void)lv_a32_add(a->read_done, 1u);
    spin_until(a->go_write, 1u);
    *(a->counter) = tmp + 1u;            /* 普通写：互相覆盖 -> 丢更新 */
    return NULL;
}

static bool mutant_shows_lost_update(void)
{
    uint32_t       counter = 0u;
    pthread_t      t[THREADS];
    mut_arg        args[THREADS];
    lv_atomic_u32  go_read;
    lv_atomic_u32  read_done;
    lv_atomic_u32  go_write;
    uint32_t       made = 0u;
    uint32_t       i;

    lv_a32_init(&go_read, 0u);
    lv_a32_init(&read_done, 0u);
    lv_a32_init(&go_write, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < THREADS; ++i) {
        args[i].counter = &counter;
        args[i].go_read = &go_read;
        args[i].read_done = &read_done;
        args[i].go_write = &go_write;
    }
    for (i = 0u; i < THREADS; ++i) {
        if (pthread_create(&t[i], NULL, mut_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    if (made != THREADS) {
        (void)fprintf(stderr, "SETUP FAILED: mutant threads\n");
        return false;
    }
    lv_a32_store(&go_read, 1u);
    spin_until(&read_done, THREADS);
    lv_a32_store(&go_write, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    (void)printf("MUTANT: 8 个并发 enter 用普通读改写 -> inflight=%u（正确应为 %u）\n",
                 (unsigned)counter, (unsigned)THREADS);
    /* 丢更新必须显形：8 个进入只记成 1。 */
    return counter < THREADS;
}

int main(void)
{
    bool control;
    bool mutant;

    control = control_holds();
    if (!control) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN: 真库的 inflight 记账在并发下不精确，样例失去判别力。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    mutant = mutant_shows_lost_update();
    if (!mutant) {
        (void)fprintf(stderr, "MUTANT MISSED: 普通读改写未展示丢更新。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    (void)fprintf(stderr,
                  "neg_handover_concurrent_inflight_lost: 真库 8 并发 enter/leave 精确"
                  "（inflight 恰 8 -> 0，排空与 fence 判定正确）；普通读改写的变异体"
                  "丢掉了更新。契约成立，本样例如期失败。\n");
    return EXIT_FAILURE; /* 1 = failed as expected */
}
