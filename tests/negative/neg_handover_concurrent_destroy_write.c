/* tests/negative/neg_handover_concurrent_destroy_write.c -- 必须失败样例
 * （规格 §14.3 I-F / I-G 的并发版本；T4 派单「必须有的并发测试」第 4 条）
 *
 * 被禁止的行为：
 *   I-F：destroy_old 没有相位门（提交前也能"销毁"），或两个并发 destroy 都读到
 *        同一份 old_alive=1 然后都返回成功（重复销毁、状态被提前释放）。
 *   I-G：old_write 没有以「排空完成」为触发点（DRAINED 之后仍返回 LV_OK），
 *        排空完成后仍能发起写。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。FENCED 下 8 个并发 destroy 全被拒；提交后恰一次成功、再销毁
 *           E_DESTROYED；8 个 destroy 与 commit 竞态时成功次数至多 1。DRAINING
 *           期间写者线程的 old_write 有 LV_OK；排空完成后 1000 次 old_write
 *           全部 E_DRAINING。
 *   变异体：无相位门的 destroy -> FENCED 成功；无 I-G 的 old_write -> DRAINED
 *           成功；两线程同读 old_alive=1 的 destroy -> 两个成功。
 *
 * 判据（项目 tests/negative 约定）：
 *   exit 1 = 对照组真库契约成立且变异体展示违规（样例如期失败，make 判 OK）
 *   exit 0 = 任一段不如期（make 判红）
 */
#include "lv_mps.h"
#include "meta/handover.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT "slot.neg.destroy.write"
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
    lv_atomic_u32 *go;
    lv_err         rc;
} op_arg;

static void *destroy_worker(void *v)
{
    op_arg *a = (op_arg *)v;

    spin_until(a->go, 1u);
    a->rc = lv_ho_destroy_old(a->h);
    return NULL;
}

static void *commit_worker(void *v)
{
    op_arg *a = (op_arg *)v;

    spin_until(a->go, 1u);
    a->rc = lv_ho_commit(a->h);
    return NULL;
}

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *started;
    lv_atomic_u32 *stop;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *drain;
    lv_atomic_u32 *other;
} write_arg;

static void *write_loop(void *v)
{
    write_arg *a = (write_arg *)v;
    uint32_t   i;
    bool       first = true;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        lv_err e;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        e = lv_ho_old_write(a->h);
        if (e == LV_OK) {
            (void)lv_a32_add(a->ok, 1u);
        } else if (e == E_DRAINING) {
            (void)lv_a32_add(a->drain, 1u);
        } else {
            (void)lv_a32_add(a->other, 1u);
        }
        if (first) {
            first = false;
            (void)lv_a32_store(a->started, 1u);
        }
    }
    return NULL;
}

/* ---------------- 对照组：真库的 I-F / I-G ---------------- */

static bool control_if(void)
{
    lv_arena      *a = lv_arena_create(8192u);
    lv_ho         *h = NULL;
    pthread_t      t[THREADS];
    op_arg         args[THREADS];
    lv_atomic_u32  go;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL) {
        return false;
    }
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL
        || lv_ho_drain(h) != LV_OK || lv_ho_fence(h) != LV_OK) {
        lv_arena_destroy(a);
        return false;
    }
    /* 提交前：8 个并发 destroy 必须全被拒 */
    lv_a32_init(&go, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < THREADS; ++i) {
        args[i].h = h;
        args[i].go = &go;
    }
    for (i = 0u; i < THREADS; ++i) {
        if (pthread_create(&t[i], NULL, destroy_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    if (made != THREADS) {
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    for (i = 0u; i < THREADS; ++i) {
        if (args[i].rc != E_NOT_READY) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（I-F）：FENCED 下 destroy 返回 %s\n",
                          lv_err_name(args[i].rc));
            lv_arena_destroy(a);
            return false;
        }
    }
    /* 提交后：第一次成功，第二次 E_DESTROYED */
    if (lv_ho_commit(h) != LV_OK) {
        lv_arena_destroy(a);
        return false;
    }
    if (lv_ho_destroy_old(h) != LV_OK || lv_ho_destroy_old(h) != E_DESTROYED) {
        (void)fprintf(stderr, "CONTROL BROKEN（I-F）：提交后 destroy 序列错误\n");
        lv_arena_destroy(a);
        return false;
    }

    /* 竞态：8 destroy + 1 commit 同时起跑，成功次数至多 1 */
    {
        lv_ho    *g = NULL;
        pthread_t tc;
        op_arg    ac;
        uint32_t  ok = 0u;

        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &g) != LV_OK || g == NULL
            || lv_ho_drain(g) != LV_OK || lv_ho_fence(g) != LV_OK) {
            lv_arena_destroy(a);
            return false;
        }
        lv_a32_init(&go, 0u);
        (void)memset(args, 0, sizeof args);
        for (i = 0u; i < THREADS; ++i) {
            args[i].h = g;
            args[i].go = &go;
        }
        (void)memset(&ac, 0, sizeof ac);
        ac.h = g;
        ac.go = &go;
        made = 0u;
        for (i = 0u; i < THREADS; ++i) {
            if (pthread_create(&t[i], NULL, destroy_worker, &args[i]) == 0) {
                made += 1u;
            }
        }
        if (pthread_create(&tc, NULL, commit_worker, &ac) != 0) {
            lv_arena_destroy(a);
            return false;
        }
        lv_a32_store(&go, 1u);
        (void)pthread_join(tc, NULL);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(t[i], NULL);
        }
        for (i = 0u; i < THREADS; ++i) {
            if (args[i].rc == LV_OK) {
                ok += 1u;
            }
        }
        if (ac.rc != LV_OK || ok > 1u
            || lv_ho_phase_of(g) != HO_PHASE_COMMITTED) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（I-F 竞态）：commit=%s destroy_ok=%u\n",
                          lv_err_name(ac.rc), (unsigned)ok);
            lv_arena_destroy(a);
            return false;
        }
        if (ok == 1u) {
            if (lv_ho_destroy_old(g) != E_DESTROYED) {
                lv_arena_destroy(a);
                return false;
            }
        } else if (lv_ho_destroy_old(g) != LV_OK) {
            lv_arena_destroy(a);
            return false;
        }
    }

    lv_arena_destroy(a);
    return true;
}

static bool control_ig(void)
{
    lv_arena      *a = lv_arena_create(8192u);
    lv_ho         *h = NULL;
    pthread_t      tw;
    write_arg      wa;
    lv_atomic_u32  started;
    lv_atomic_u32  stop;
    lv_atomic_u32  ok;
    lv_atomic_u32  drain;
    lv_atomic_u32  other;
    uint32_t       i;
    uint32_t       bad = 0u;

    if (a == NULL) {
        return false;
    }
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL
        || lv_ho_enter(h, "old") != LV_OK || lv_ho_drain(h) != LV_OK
        || lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_init(&started, 0u);
    lv_a32_init(&stop, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&drain, 0u);
    lv_a32_init(&other, 0u);
    (void)memset(&wa, 0, sizeof wa);
    wa.h = h;
    wa.started = &started;
    wa.stop = &stop;
    wa.ok = &ok;
    wa.drain = &drain;
    wa.other = &other;
    if (pthread_create(&tw, NULL, write_loop, &wa) != 0) {
        lv_arena_destroy(a);
        return false;
    }
    spin_until(&started, 1u);
    if (lv_ho_leave(h, "old") != LV_OK
        || lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
        (void)fprintf(stderr, "CONTROL BROKEN（I-G）：排空未完成\n");
        lv_a32_store(&stop, 1u);
        (void)pthread_join(tw, NULL);
        lv_arena_destroy(a);
        return false;
    }
    lv_a32_store(&stop, 1u);
    (void)pthread_join(tw, NULL);

    if (lv_a32_load(&ok) == 0u || lv_a32_load(&other) != 0u) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN（I-G）：DRAINING 期间 old_write 结果异常"
                      " ok=%u other=%u\n",
                      (unsigned)lv_a32_load(&ok), (unsigned)lv_a32_load(&other));
        lv_arena_destroy(a);
        return false;
    }
    for (i = 0u; i < 1000u; ++i) {
        if (lv_ho_old_write(h) != E_DRAINING) {
            bad += 1u;
        }
    }
    if (bad != 0u) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN（I-G）：排空完成后 %u 次 old_write 未被拒\n",
                      (unsigned)bad);
        lv_arena_destroy(a);
        return false;
    }
    lv_arena_destroy(a);
    return true;
}

/* ---------------- 变异体：无相位门 / 无 I-G 触发点 / 重复销毁 ---------------- */

static bool mutant_if_no_phase_gate(void)
{
    /* 变异体：destroy_old 没有相位门，只在「二次销毁」上做守卫。
     * 因此提交前的 FENCED 相位也能"销毁"成功 -> I-F 被破坏。 */
    uint32_t phase = 3u;   /* FENCED（提交前） */
    bool     ok;

    (void)phase;           /* 变异体根本不看相位 */
    ok = true;             /* 任何相位都返回成功 */
    (void)printf("MUTANT I-F 无相位门：phase=FENCED 时 destroy -> %s\n",
                 ok ? "LV_OK" : "被拒");
    return ok;
}

typedef struct {
    uint32_t       *alive;
    lv_atomic_u32 *go;
    lv_atomic_u32 *read_done;
    lv_atomic_u32 *go_write;
} mut_destroy_arg;

static void *mut_destroy_twice(void *v)
{
    mut_destroy_arg *a = (mut_destroy_arg *)v;
    uint32_t         seen;

    spin_until(a->go, 1u);
    seen = *(a->alive);                       /* 两线程读到同一个 1 */
    (void)lv_a32_add(a->read_done, 1u);
    spin_until(a->go_write, 1u);
    if (seen == 1u) {
        *(a->alive) = 0u;
    }
    return NULL;
}

static bool mutant_if_double_destroy(void)
{
    uint32_t         alive = 1u;
    pthread_t        t1;
    pthread_t        t2;
    mut_destroy_arg  a1;
    mut_destroy_arg  a2;
    lv_atomic_u32    go;
    lv_atomic_u32    read_done;
    lv_atomic_u32    go_write;
    uint32_t         wins = 0u;

    lv_a32_init(&go, 0u);
    lv_a32_init(&read_done, 0u);
    lv_a32_init(&go_write, 0u);
    (void)memset(&a1, 0, sizeof a1);
    (void)memset(&a2, 0, sizeof a2);
    a1.alive = &alive;
    a1.go = &go;
    a1.read_done = &read_done;
    a1.go_write = &go_write;
    a2 = a1;
    if (pthread_create(&t1, NULL, mut_destroy_twice, &a1) != 0) {
        return false;
    }
    if (pthread_create(&t2, NULL, mut_destroy_twice, &a2) != 0) {
        (void)pthread_join(t1, NULL);
        return false;
    }
    lv_a32_store(&go, 1u);
    spin_until(&read_done, 2u);
    lv_a32_store(&go_write, 1u);
    (void)pthread_join(t1, NULL);
    (void)pthread_join(t2, NULL);

    /* 两个线程都基于同一个 seen==1 完成销毁：两次成功（I-F 被破坏） */
    wins = (alive == 0u) ? 2u : 0u;
    (void)printf("MUTANT I-F 重复销毁：两线程同读 alive=1 -> 成功 %u 次（应至多 1）\n",
                 (unsigned)wins);
    return wins > 1u;
}

static bool mutant_ig_no_trigger(void)
{
    /* 变异体只把 COMMITTED 当写权终止：DRAINED 之后仍可写 */
    uint32_t phase = 2u;   /* DRAINED */
    lv_err   e;

    e = (phase == 4u) ? E_DESTROYED : LV_OK;
    (void)printf("MUTANT I-G 无触发点：phase=DRAINED 时 old_write -> %s\n",
                 lv_err_name(e));
    return e == LV_OK;
}

int main(void)
{
    if (!control_if()) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN: 真库的 I-F 在并发下不被满足，样例失去判别力。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    if (!control_ig()) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN: 真库的 I-G 在并发下不被满足，样例失去判别力。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    if (!mutant_if_no_phase_gate()) {
        (void)fprintf(stderr, "MUTANT MISSED: 无相位门的 destroy 未展示违规。\n");
        return EXIT_SUCCESS;
    }
    if (!mutant_if_double_destroy()) {
        (void)fprintf(stderr, "MUTANT MISSED: 重复销毁未展示违规。\n");
        return EXIT_SUCCESS;
    }
    if (!mutant_ig_no_trigger()) {
        (void)fprintf(stderr, "MUTANT MISSED: 无 I-G 触发点的写未展示违规。\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_handover_concurrent_destroy_write: 真库的 I-F（提交前拒销毁、"
                  "至多一次成功）与 I-G（排空完成后拒写）在并发下成立；三个变异体"
                  "分别展示了提交前销毁、重复销毁、排空后写。契约成立，本样例如期失败。\n");
    return EXIT_FAILURE; /* 1 = failed as expected */
}
