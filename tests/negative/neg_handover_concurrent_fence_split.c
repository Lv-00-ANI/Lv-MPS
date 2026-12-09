/* tests/negative/neg_handover_concurrent_fence_split.c -- 必须失败样例
 * （规格 §14.3 I-D 的并发版本 / T4 派单第 1 条 / T3 报告 §8.1-8.2）
 *
 * 被禁止的行为：把 fence 的「服务者转移」实现成两条独立的赋值/store（而不是
 *   I-D 单字的**一条**原子转移）。并发观察者可以在两次 store 之间读到
 *   serving=0（取后未放）或 serving=1 但相位/归属不一致；abort 的逆同样可能
 *   被读到 serving=2（两标志同时为 1）。
 *
 * 样例结构 = 对照组 + 变异体（只写恒假断言会永远绿；两段结构使实现退化时
 *   对照组转红、样例失去判别力）：
 *   对照组：真库。8 个 fence 线程 gate 同时起跑 -> 恰 1 个成功；4 个读者线程用
 *           lv_ho_serving_pair（单次 64 位 load）观察 -> 只能读到 (1,0)/(0,1)。
 *   变异体：两字段 plain store + 确定性窗口（读者停在两次 store 之间）-> 必须
 *           展示出 (0,0)（serving=0）与 (1,1)（serving=2）两个中间态。
 *
 * 判据（与项目 tests/negative 约定一致）：
 *   exit 1 = 对照组真库契约成立，且变异体展示了违规（样例如期失败，make 判 OK）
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

#define SLOT "slot.neg.fence.split"

#define FENCE_THREADS 8u
#define READERS       4u
#define SPIN_BUDGET   200000000u

/* T4 内部诊断点：I-D 的无锁单次读（非公共 ABI 面，与单测同源）。 */
extern void lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out,
                               uint32_t *new_out);

static bool pair_legal(uint32_t old_s, uint32_t new_s)
{
    return (old_s == 1u && new_s == 0u) || (old_s == 0u && new_s == 1u);
}

static void spin_until(const lv_atomic_u32 *p, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        if (lv_a32_load(p) == want) {
            return;
        }
    }
}

/* ---------------- 对照组：真库的 I-D 转移必须是单字原子 ---------------- */

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *go;
    lv_err         rc;
} fence_arg;

static void *fence_worker(void *v)
{
    fence_arg *a = (fence_arg *)v;

    spin_until(a->go, 1u);
    a->rc = lv_ho_fence(a->h);
    return NULL;
}

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *go;
    lv_atomic_u32 *started;
    lv_atomic_u32 *stop;
    lv_atomic_u32 *bad;
} read_arg;

static void *read_worker(void *v)
{
    read_arg *a = (read_arg *)v;
    uint32_t  i;

    spin_until(a->go, 1u);
    (void)lv_a32_add(a->started, 1u);
    for (i = 0u; i < SPIN_BUDGET; ++i) {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        lv_ho_serving_pair(a->h, &old_s, &new_s);
        if (!pair_legal(old_s, new_s)) {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    return NULL;
}

static bool control_holds(void)
{
    lv_arena      *a = lv_arena_create(8192u);
    lv_ho         *h = NULL;
    pthread_t      fth[FENCE_THREADS];
    pthread_t      rth[READERS];
    fence_arg      fa[FENCE_THREADS];
    read_arg       ra[READERS];
    lv_atomic_u32  fgo;
    lv_atomic_u32  rgo;
    lv_atomic_u32  started;
    lv_atomic_u32  stop;
    lv_atomic_u32  bad;
    uint32_t       win = 0u;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return false;
    }
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL
        || lv_ho_drain(h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: handover\n");
        lv_arena_destroy(a);
        return false;
    }

    lv_a32_init(&fgo, 0u);
    lv_a32_init(&rgo, 0u);
    lv_a32_init(&started, 0u);
    lv_a32_init(&stop, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(fa, 0, sizeof fa);
    (void)memset(ra, 0, sizeof ra);

    /* 读者先起：在 fence 前后各观察一段 */
    for (i = 0u; i < READERS; ++i) {
        ra[i].h = h;
        ra[i].go = &rgo;
        ra[i].started = &started;
        ra[i].stop = &stop;
        ra[i].bad = &bad;
    }
    for (i = 0u; i < READERS; ++i) {
        if (pthread_create(&rth[i], NULL, read_worker, &ra[i]) == 0) {
            made += 1u;
        }
    }
    if (made != READERS) {
        (void)fprintf(stderr, "SETUP FAILED: readers\n");
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_store(&rgo, 1u);
    spin_until(&started, READERS);

    for (i = 0u; i < FENCE_THREADS; ++i) {
        fa[i].h = h;
        fa[i].go = &fgo;
    }
    made = 0u;
    for (i = 0u; i < FENCE_THREADS; ++i) {
        if (pthread_create(&fth[i], NULL, fence_worker, &fa[i]) == 0) {
            made += 1u;
        }
    }
    if (made != FENCE_THREADS) {
        (void)fprintf(stderr, "SETUP FAILED: fencers\n");
        lv_a32_store(&stop, 1u);
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_store(&fgo, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(fth[i], NULL);
    }
    for (i = 0u; i < FENCE_THREADS; ++i) {
        if (fa[i].rc == LV_OK) {
            win += 1u;
        }
    }
    {
        volatile uint32_t k;

        for (k = 0u; k < 2000000u; ++k) {
            /* 让读者在 fence 之后再多观察一会 */
        }
    }
    lv_a32_store(&stop, 1u);
    for (i = 0u; i < READERS; ++i) {
        (void)pthread_join(rth[i], NULL);
    }

    {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;
        bool     ok;

        lv_ho_serving_pair(h, &old_s, &new_s);
        ok = (win == 1u)
             && (lv_a32_load(&bad) == 0u)
             && (lv_ho_serving(h) == 1u)
             && (lv_ho_phase_of(h) == HO_PHASE_FENCED)
             && (old_s == 0u && new_s == 1u);
        if (!ok) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（真库的 I-D 转移不是单字原子/恰一个 fence）："
                          "win=%u bad=%u serving=%u pair=(%u,%u)\n",
                          (unsigned)win, (unsigned)lv_a32_load(&bad),
                          (unsigned)lv_ho_serving(h), (unsigned)old_s,
                          (unsigned)new_s);
        }
        lv_arena_destroy(a);
        return ok;
    }
}

/* ---------------- 变异体：两条 plain store 的确定性窗口 ---------------- */

typedef struct {
    uint32_t       old_s;
    uint32_t       new_s;
    lv_atomic_u32 *sig;   /* store1 已发生的信号 */
    lv_atomic_u32 *rel;   /* 允许写 store2 的放行信号 */
} mut_state;

static void *mut_fence_worker(void *v)
{
    mut_state *m = (mut_state *)v;

    m->old_s = 0u;                       /* store1：只取不放的窗口起点 */
    (void)lv_a32_store(m->sig, 1u);
    spin_until(m->rel, 1u);
    m->new_s = 1u;                       /* store2：另一个时刻 */
    return NULL;
}

static void *mut_abort_worker(void *v)
{
    mut_state *m = (mut_state *)v;

    m->old_s = 1u;                       /* 逆的第一条赋值（从 (0,1) 出发） */
    (void)lv_a32_store(m->sig, 1u);
    spin_until(m->rel, 1u);
    m->new_s = 0u;                       /* 第二条赋值：另一个时刻 */
    return NULL;
}

static bool mutant_shows_split(void)
{
    bool ok_a = false;
    bool ok_b = false;

    /* 场景 A：fence 的 (1,0)->(0,1) 被拆成两条 store，两次之间读 (0,0) */
    {
        mut_state      m;
        lv_atomic_u32  sig;
        lv_atomic_u32  rel;
        pthread_t      th;

        m.old_s = 1u;
        m.new_s = 0u;
        lv_a32_init(&sig, 0u);
        lv_a32_init(&rel, 0u);
        m.sig = &sig;
        m.rel = &rel;
        if (pthread_create(&th, NULL, mut_fence_worker, &m) != 0) {
            return false;
        }
        spin_until(&sig, 1u);
        (void)printf("MUTANT A: fence 两条 store 之间 -> serving=%u（I-D 要求恰为 1）\n",
                     (unsigned)(m.old_s + m.new_s));
        if (m.old_s + m.new_s == 0u) {
            ok_a = true;
        }
        lv_a32_store(&rel, 1u);
        (void)pthread_join(th, NULL);
    }

    /* 场景 B：abort 的逆 (0,1)->(1,0) 被拆成两条赋值，两次之间读 (1,1) */
    {
        mut_state      m;
        lv_atomic_u32  sig;
        lv_atomic_u32  rel;
        pthread_t      th;

        m.old_s = 0u;
        m.new_s = 1u;
        lv_a32_init(&sig, 0u);
        lv_a32_init(&rel, 0u);
        m.sig = &sig;
        m.rel = &rel;
        if (pthread_create(&th, NULL, mut_abort_worker, &m) != 0) {
            return false;
        }
        spin_until(&sig, 1u);
        (void)printf("MUTANT B: abort 两条赋值之间 -> serving=%u（I-D 要求恰为 1）\n",
                     (unsigned)(m.old_s + m.new_s));
        if (m.old_s + m.new_s == 2u) {
            ok_b = true;
        }
        lv_a32_store(&rel, 1u);
        (void)pthread_join(th, NULL);
    }

    return ok_a && ok_b;
}

int main(void)
{
    bool control;
    bool mutant;

    control = control_holds();
    if (!control) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN: 真库未满足 I-D 的并发版本，样例失去判别力。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    mutant = mutant_shows_split();
    if (!mutant) {
        (void)fprintf(stderr,
                      "MUTANT MISSED: 两条 store 的确定性窗口未展示出中间态。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    (void)fprintf(stderr,
                  "neg_handover_concurrent_fence_split: 真库的 I-D 转移是单字原子"
                  "（读者只看到两端、恰一个 fence 成功）；两条 store 的变异体"
                  "展示了 serving=0/2 中间态。契约成立，本样例如期失败。\n");
    return EXIT_FAILURE; /* 1 = failed as expected */
}
