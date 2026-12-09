/* tests/negative/neg_handover_concurrent_abort_fence.c -- 必须失败样例
 * （规格 §14.3 I-E / §8.9 E 步的逆 / T4 派单第 3 条）
 *
 * 被禁止的行为：abort 的逆（切回原服务者）与 fence 的转移都没有「检查-动作」
 *   原子性。两个并发的 abort/fence 各自「读相位、再写两条服务者标志」：
 *   - fence 的两次赋值之间可被读到 serving=0；
 *   - abort 的两次赋值之间可被读到 serving=2；
 *   - 且两个操作的效果会互相覆盖：abort 成功后 fence 仍可能把转移写进去，
 *     最终留下「相位=ABORTED 但新实例在服务」或「相位=FENCED 但旧实例在服务」
 *     这类 I-D/I-E 同时被破坏的状态。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。200 轮「fence 线程 vs abort 线程」gate 同时起跑 ->
 *           abort 恒 LV_OK；fence 只能是 LV_OK 或 E_NOT_READY；最终必落在
 *           ABORTED + 归 old（fence 若先成功，其转移必被 abort 的逆撤销）；
 *           受治理状态面规范字节回到 begin。
 *   变异体：plain 相位/服务者标志 + 确定性交错 -> 必须展示 (0,0) 与 (1,1)
 *           两个中间态，以及两个操作效果并存。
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

#define SLOT "slot.neg.abort.fence"
#define ROUNDS 200u
#define SPIN_BUDGET 200000000u

extern void lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out,
                               uint32_t *new_out);
extern size_t lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);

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

static void *fence_worker(void *v)
{
    op_arg *a = (op_arg *)v;

    spin_until(a->go, 1u);
    a->rc = lv_ho_fence(a->h);
    return NULL;
}

static void *abort_worker(void *v)
{
    op_arg *a = (op_arg *)v;

    spin_until(a->go, 1u);
    a->rc = lv_ho_abort(a->h);
    return NULL;
}

/* ---------------- 对照组：真库的 fence/abort 竞争必须线性化 ---------------- */

static bool control_holds(void)
{
    uint32_t round;

    for (round = 0u; round < ROUNDS; ++round) {
        lv_arena     *a = lv_arena_create(4096u);
        lv_ho        *h = NULL;
        unsigned char begin_state[12];
        unsigned char after_state[12];
        pthread_t     tf;
        pthread_t     ta;
        op_arg        af;
        op_arg        aa;
        lv_atomic_u32 go;
        uint32_t      old_s = 0u;
        uint32_t      new_s = 0u;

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
        (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
        lv_a32_init(&go, 0u);
        (void)memset(&af, 0, sizeof af);
        (void)memset(&aa, 0, sizeof aa);
        af.h = h;
        af.go = &go;
        aa.h = h;
        aa.go = &go;
        if (pthread_create(&tf, NULL, fence_worker, &af) != 0) {
            (void)fprintf(stderr, "SETUP FAILED: fence thread\n");
            lv_arena_destroy(a);
            return false;
        }
        if (pthread_create(&ta, NULL, abort_worker, &aa) != 0) {
            (void)pthread_join(tf, NULL);
            (void)fprintf(stderr, "SETUP FAILED: abort thread\n");
            lv_arena_destroy(a);
            return false;
        }
        lv_a32_store(&go, 1u);
        (void)pthread_join(tf, NULL);
        (void)pthread_join(ta, NULL);

        lv_ho_serving_pair(h, &old_s, &new_s);
        (void)lv_ho_state_bytes(h, after_state, sizeof after_state);

        /* 判据 1：abort 从 DRAINED 出发恒可线性化成功 */
        if (aa.rc != LV_OK) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（round %u）：abort rc=%s，应 LV_OK\n",
                          (unsigned)round, lv_err_name(aa.rc));
            lv_arena_destroy(a);
            return false;
        }
        /* 判据 2：fence 只能成功或被拒（不得出现其它错误码） */
        if (af.rc != LV_OK && af.rc != E_NOT_READY) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（round %u）：fence rc=%s\n",
                          (unsigned)round, lv_err_name(af.rc));
            lv_arena_destroy(a);
            return false;
        }
        /* 判据 3：最终端点只能是 abort 的端点 —— 两个操作的效果不得并存 */
        if (lv_ho_phase_of(h) != HO_PHASE_ABORTED || lv_ho_serving(h) != 1u
            || old_s != 1u || new_s != 0u
            || memcmp(after_state, begin_state, 12u) != 0) {
            (void)fprintf(stderr,
                          "CONTROL BROKEN（round %u）：fence=%s abort=%s 之后"
                          " phase=%s serving=%u pair=(%u,%u)\n",
                          (unsigned)round, lv_err_name(af.rc),
                          lv_err_name(aa.rc),
                          lv_ho_phase_name(lv_ho_phase_of(h)),
                          (unsigned)lv_ho_serving(h), (unsigned)old_s,
                          (unsigned)new_s);
            lv_arena_destroy(a);
            return false;
        }
        lv_arena_destroy(a);
    }
    return true;
}

/* ---------------- 变异体：plain 状态 + 确定性交错 ---------------- */

typedef struct {
    uint32_t       phase;      /* 0=DRAINED, 3=FENCED, 5=ABORTED */
    uint32_t       old_s;
    uint32_t       new_s;
    lv_atomic_u32 *go;
    lv_atomic_u32 *f1;
    lv_atomic_u32 *a1;
    lv_atomic_u32 *f2;
    lv_atomic_u32 *a2;
    lv_atomic_u32 *r1;
    lv_atomic_u32 *r2;
    lv_atomic_u32 *r3;
} mut_state;

static void *mut_fence(void *v)
{
    mut_state *m = (mut_state *)v;

    spin_until(m->go, 1u);
    m->old_s = 0u;                       /* fence store 1：取 old */
    (void)lv_a32_store(m->f1, 1u);
    spin_until(m->r1, 1u);
    spin_until(m->a1, 1u);
    m->new_s = 1u;                       /* fence store 2：放 new */
    (void)lv_a32_store(m->f2, 1u);
    spin_until(m->r3, 1u);
    m->phase = 3u;                       /* FENCED */
    return NULL;
}

static void *mut_abort(void *v)
{
    mut_state *m = (mut_state *)v;

    spin_until(m->go, 1u);
    spin_until(m->f1, 1u);
    spin_until(m->r1, 1u);
    m->new_s = 0u;                       /* abort 逆赋值 1 */
    (void)lv_a32_store(m->a1, 1u);
    spin_until(m->r2, 1u);
    m->old_s = 1u;                       /* abort 逆赋值 2 */
    (void)lv_a32_store(m->a2, 1u);
    m->phase = 5u;                       /* ABORTED */
    return NULL;
}

static bool mutant_shows_double_transition(void)
{
    mut_state      m;
    pthread_t      tf;
    pthread_t      ta;
    lv_atomic_u32  go;
    lv_atomic_u32  f1;
    lv_atomic_u32  a1;
    lv_atomic_u32  f2;
    lv_atomic_u32  a2;
    lv_atomic_u32  r1;
    lv_atomic_u32  r2;
    lv_atomic_u32  r3;
    bool           v1 = false;
    bool           v2 = false;
    bool           v3;
    uint32_t       old_s = 0u;
    uint32_t       new_s = 0u;

    (void)memset(&m, 0, sizeof m);
    lv_a32_init(&go, 0u);
    lv_a32_init(&f1, 0u);
    lv_a32_init(&a1, 0u);
    lv_a32_init(&f2, 0u);
    lv_a32_init(&a2, 0u);
    lv_a32_init(&r1, 0u);
    lv_a32_init(&r2, 0u);
    lv_a32_init(&r3, 0u);
    m.phase = 0u;   /* DRAINED */
    m.old_s = 1u;
    m.new_s = 0u;
    m.go = &go;
    m.f1 = &f1;
    m.a1 = &a1;
    m.f2 = &f2;
    m.a2 = &a2;
    m.r1 = &r1;
    m.r2 = &r2;
    m.r3 = &r3;

    if (pthread_create(&tf, NULL, mut_fence, &m) != 0) {
        return false;
    }
    if (pthread_create(&ta, NULL, mut_abort, &m) != 0) {
        (void)pthread_join(tf, NULL);
        return false;
    }
    lv_a32_store(&go, 1u);

    /* 窗口 1：fence 只写了 old=0，new 还是 0 -> serving=0 */
    spin_until(&f1, 1u);
    old_s = m.old_s;
    new_s = m.new_s;
    if (old_s + new_s == 0u) {
        v1 = true;
        (void)printf("MUTANT 窗口 1：fence 两条 store 之间 -> serving=0\n");
    }
    lv_a32_store(&r1, 1u);

    /* abort 先清 new（(0,0)），fence 再放 new（(0,1)）—— 都还是合法组合 */
    spin_until(&a1, 1u);
    spin_until(&f2, 1u);
    lv_a32_store(&r2, 1u);

    /* 窗口 2：abort 逆赋值 old=1 落在 new=1 之后 -> serving=2 */
    spin_until(&a2, 1u);
    old_s = m.old_s;
    new_s = m.new_s;
    if (old_s + new_s == 2u) {
        v2 = true;
        (void)printf("MUTANT 窗口 2：abort 两条赋值之间 -> serving=2\n");
    }
    lv_a32_store(&r3, 1u);
    (void)pthread_join(tf, NULL);
    (void)pthread_join(ta, NULL);

    /* 判据 3：两个操作的效果并存（相位被后写者覆盖，服务者组合仍非法） */
    v3 = (m.old_s == 1u && m.new_s == 1u);
    if (v3) {
        (void)printf("MUTANT 终态：两个操作效果并存 -> pair=(%u,%u) phase=%u\n",
                     (unsigned)m.old_s, (unsigned)m.new_s, (unsigned)m.phase);
    }
    return v1 && v2 && v3;
}

int main(void)
{
    bool control;
    bool mutant;

    control = control_holds();
    if (!control) {
        (void)fprintf(stderr,
                      "CONTROL BROKEN: 真库的 fence/abort 竞争未线性化，样例失去判别力。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    mutant = mutant_shows_double_transition();
    if (!mutant) {
        (void)fprintf(stderr,
                      "MUTANT MISSED: plain 状态的确定性交错未展示 0/2 中间态。\n");
        return EXIT_SUCCESS; /* 0 = 不如期 */
    }
    (void)fprintf(stderr,
                  "neg_handover_concurrent_abort_fence: 真库的 I-D 转移/逆是单条 CAS"
                  "（最终只能落在 abort 端点、效果不并存）；plain 状态的变异体展示了"
                  " serving=0/2 与效果并存。契约成立，本样例如期失败。\n");
    return EXIT_FAILURE; /* 1 = failed as expected */
}
