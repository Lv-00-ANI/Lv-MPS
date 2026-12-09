/* tests/unit/test_slots.c -- B11 任务 B：槽位表（交接 x 宿主绑定）单元测试
 *
 * 判据来源：audit/spec-gaps.md G80（交接与宿主无跨层绑定载体）+
 *           派单表五条判据（一槽一绑定 / fence 原子换绑 / call 校验绑定 /
 *           abort 恢复绑定 / 并发安全）。
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）。
 *
 * 覆盖（src/meta/slots.h 的每一个入口）：
 *   create / bind / unbind / begin / fence / abort / call / current /
 *   bound_count / handover + 内部诊断观测点 lv_slots__observe。
 *
 * 分组：
 *   A. 参数与边界：非法入参、容量、身份校验、未绑定/不存在槽位。
 *   B. 判据 1：一个槽位同一时刻只绑定一个实例（bind 排他；重复 bind 拒绝）。
 *   C. 判据 2：fence 时原子换绑（槽位锁临界区 + 单条 CAS；观察者只看到两端）。
 *   D. 判据 3：call 必须校验绑定（非当前绑定者 E_NOT_READY 且不触达回调）。
 *   E. 判据 4：abort 后绑定恢复（fence 前/后两条路径）。
 *   F. 判据 5：并发安全（16 线程 bind 恰一赢家、8 线程同槽并发分发、16 线程
 *      unbind 恰一赢家、8 线程 fence 恰一赢家、30 轮换绑观察、call 与 fence
 *      竞争下旧/新两侧回调零重叠、4 槽 bind/call/unbind churn）。
 *   G. 与 handover 的记账联动：在途 call 进 handover 的安全点账（fence 被拒）；
 *      abort 时已准入的新实例 call 允许完成（与 handover 的在途语义一致）。
 *   H. G80 的跨层演示：真实 lv_host 作为槽位实例 —— 经槽位表的分发在 FENCED
 *      后旧宿主 E_NOT_READY、新宿主 LV_OK；直接 lv_host_call 绕过槽位表仍两个
 *      都成功（内核强制点的精确边界，报告 §B.4）。
 *
 * 内部诊断面（非公共头；与 test_handover 的 lv_ho_serving_pair 同法 extern）：
 *   lv_slots__observe —— 一条 64 位 load 读绑定字（判据 1/2/5 的无锁观察点）。
 */
#include "lv_mps.h"
#include "meta/slots.h"
#include "meta/handover.h"
#include "plugin/plugin.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern void lv_slots__observe(const lv_slots *t, const char *slot,
                              uint32_t *gen_out, uint32_t *role_out);

/* ------------------------------------------------------------------ 记账 */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                         \
    do {                                                                         \
        ++g_checks;                                                             \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_ERR_EQ(actual, expected)                                           \
    do {                                                                         \
        lv_err a_ = (actual);                                                    \
        lv_err x_ = (expected);                                                  \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                          \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",          \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),          \
                          lv_err_name(x_));                                      \
        }                                                                        \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                           \
    do {                                                                         \
        uint32_t a_ = (uint32_t)(actual);                                        \
        uint32_t x_ = (uint32_t)(expected);                                      \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                          \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",          \
                          __FILE__, __LINE__, #actual, (unsigned)a_,             \
                          (unsigned)x_);                                         \
        }                                                                        \
    } while (0)

#define CHECK_U64_EQ(actual, expected)                                           \
    do {                                                                         \
        uint64_t a_ = (uint64_t)(actual);                                        \
        uint64_t x_ = (uint64_t)(expected);                                      \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                          \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %llu, expected %llu\n",      \
                          __FILE__, __LINE__, #actual,                           \
                          (unsigned long long)a_, (unsigned long long)x_);       \
        }                                                                        \
    } while (0)

#define CHECK_PHASE_EQ(actual, expected)                                         \
    do {                                                                         \
        lv_ho_phase a_ = (actual);                                               \
        lv_ho_phase x_ = (expected);                                             \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                          \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",          \
                          __FILE__, __LINE__, #actual, lv_ho_phase_name(a_),     \
                          lv_ho_phase_name(x_));                                 \
        }                                                                        \
    } while (0)

#define CHECK_STR_EQ(actual, expected)                                           \
    do {                                                                         \
        const char *a_ = (actual);                                               \
        const char *x_ = (expected);                                             \
        ++g_checks;                                                             \
        if (a_ == NULL || x_ == NULL || strcmp(a_, x_) != 0) {                   \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = \"%s\", expected \"%s\"\n",   \
                          __FILE__, __LINE__, #actual,                           \
                          (a_ == NULL) ? "(null)" : a_,                          \
                          (x_ == NULL) ? "(null)" : x_);                         \
        }                                                                        \
    } while (0)

#define CHECK_TRI_EQ(actual, expected)                                           \
    do {                                                                         \
        lv_tri a_ = (actual);                                                    \
        lv_tri x_ = (expected);                                                  \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                          \
            ++g_failures;                                                        \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",          \
                          __FILE__, __LINE__, #actual, lv_tri_name(a_),          \
                          lv_tri_name(x_));                                      \
        }                                                                        \
    } while (0)

/* ------------------------------------------------------------------ 常量 */

#define SLOT_CAP          64u
#define SLOT_ARENA_BYTES  ((size_t)1024u * 1024u)
#define HO_ARENA_BYTES    ((size_t)512u * 1024u)
#define HOST_ARENA_BYTES  ((size_t)512u * 1024u)
#define SPIN_BUDGET       40000000u
#define CONC_THREADS      16u
#define CALL_LOOP         300u

/* ------------------------------------------------------------------ 实例夹具 */

typedef struct inst_fx {
    lv_atomic_u32 calls;
    lv_atomic_u32 in_call;
    lv_atomic_u32 max_in_call;
    lv_atomic_u32 peer_overlap;   /* 进入时 peer 也在回调里：>0 = 两实例同时在服务 */
    lv_atomic_u32 entered;
    lv_atomic_u32 want_enter;     /* >0：回调自旋等到 entered >= 它（并发探针） */
    lv_atomic_u32 block;          /* >0：回调自旋等 released（阻塞服务） */
    lv_atomic_u32 released;
    lv_atomic_u64 last_op;
    lv_atomic_u64 last_arg;
    const lv_atomic_u32 *peer_in_call;
    lv_err rc;
} inst_fx;

static void fx_init(inst_fx *f)
{
    (void)memset(f, 0, sizeof *f);
    lv_a32_init(&f->calls, 0u);
    lv_a32_init(&f->in_call, 0u);
    lv_a32_init(&f->max_in_call, 0u);
    lv_a32_init(&f->peer_overlap, 0u);
    lv_a32_init(&f->entered, 0u);
    lv_a32_init(&f->want_enter, 0u);
    lv_a32_init(&f->block, 0u);
    lv_a32_init(&f->released, 0u);
    lv_a64_init(&f->last_op, 0u);
    lv_a64_init(&f->last_arg, 0u);
    f->peer_in_call = NULL;
    f->rc = LV_OK;
}

static void fx_link_peer(inst_fx *a, inst_fx *b)
{
    a->peer_in_call = &b->in_call;
    b->peer_in_call = &a->in_call;
}

static lv_err fx_call(void *self, uint64_t op, uint64_t arg)
{
    inst_fx *f = (inst_fx *)self;
    uint32_t cur;
    uint32_t spin;

    (void)lv_a32_add(&f->calls, 1u);
    lv_a64_store(&f->last_op, op);
    lv_a64_store(&f->last_arg, arg);
    cur = lv_a32_add(&f->in_call, 1u);
    {
        uint32_t m = lv_a32_load(&f->max_in_call);

        if (cur > m) {
            lv_a32_store(&f->max_in_call, cur);
        }
    }
    if (f->peer_in_call != NULL && lv_a32_load(f->peer_in_call) != 0u) {
        (void)lv_a32_add(&f->peer_overlap, 1u);
    }
    (void)lv_a32_add(&f->entered, 1u);
    if (lv_a32_load(&f->want_enter) != 0u) {
        for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
            if (lv_a32_load(&f->entered) >= lv_a32_load(&f->want_enter)) {
                break;
            }
        }
    }
    if (lv_a32_load(&f->block) != 0u) {
        for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
            if (lv_a32_load(&f->released) != 0u) {
                break;
            }
        }
    }
    (void)lv_a32_sub(&f->in_call, 1u);
    return f->rc;
}

static lv_slot_inst make_inst(const char *id, inst_fx *fx)
{
    lv_slot_inst s;

    s.id = id;
    s.call = fx_call;
    s.self = fx;
    return s;
}

/* ------------------------------------------------------------------ 小工具 */

static void spin_until(const lv_atomic_u32 *p, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        if (lv_a32_load(p) >= want) {
            return;
        }
    }
}

static void spin_wait_zero(const lv_atomic_u32 *p)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; ++i) {
        if (lv_a32_load(p) == 0u) {
            return;
        }
    }
}

static void busy(uint32_t n)
{
    volatile uint32_t i;

    for (i = 0u; i < n; ++i) {
        /* 空转：拉宽并发窗口 */
    }
}

static void observe(const lv_slots *t, const char *slot, uint32_t *gen, uint32_t *role)
{
    lv_slots__observe(t, slot, gen, role);
}

/* ------------------------------------------------------------------ rig */

typedef struct rig {
    lv_arena   *a_slots;
    lv_arena   *a_ho;
    lv_slots   *t;
    lv_ho      *ho;
    inst_fx     old_fx;
    inst_fx     new_fx;
    lv_slot_inst old_inst;
    lv_slot_inst new_inst;
} rig;

static bool rig_make(rig *r, const char *slot)
{
    lv_err e;

    (void)memset(r, 0, sizeof *r);
    r->a_slots = lv_arena_create(SLOT_ARENA_BYTES);
    r->a_ho = lv_arena_create(HO_ARENA_BYTES);
    if (r->a_slots == NULL || r->a_ho == NULL) {
        return false;
    }
    r->t = lv_slots_create(r->a_slots, SLOT_CAP);
    if (r->t == NULL) {
        return false;
    }
    fx_init(&r->old_fx);
    fx_init(&r->new_fx);
    r->old_inst = make_inst("old", &r->old_fx);
    r->new_inst = make_inst("new", &r->new_fx);
    e = lv_slots_begin(r->t, r->a_ho, slot, HO_SERIALIZABLE, &r->old_inst,
                       &r->new_inst, &r->ho);
    return e == LV_OK && r->ho != NULL;
}

static void rig_free(rig *r)
{
    lv_arena_destroy(r->a_slots);
    lv_arena_destroy(r->a_ho);
    (void)memset(r, 0, sizeof *r);
}

static bool drain_to_drained(lv_ho *h)
{
    if (lv_ho_drain(h) != LV_OK) {
        return false;
    }
    return lv_ho_phase_of(h) == HO_PHASE_DRAINED;
}

/* ================================================================
 * A. 参数与边界
 * ================================================================ */

static void test_create_and_validation(void)
{
    lv_arena   *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots   *t;
    inst_fx     fx;
    lv_slot_inst inst;
    char        id[LV_SLOT_ID_CAP];

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK_TRUE(lv_slots_create(NULL, 4u) == NULL);
    CHECK_TRUE(lv_slots_create(a, 0u) == NULL);

    t = lv_slots_create(a, 4u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fx);
    inst = make_inst("a", &fx);

    CHECK_TRUE(lv_slots_handover(NULL, "s") == NULL);
    CHECK_TRUE(lv_slots_handover(t, NULL) == NULL);
    CHECK_TRUE(lv_slots_handover(t, "nope") == NULL);
    CHECK_U32_EQ(lv_slots_bound_count(t, "nope"), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(NULL, "s"), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(t, NULL), 0u);

    (void)memset(id, 0, sizeof id);
    CHECK_ERR_EQ(lv_slots_current(t, "nope", id), E_STALE_HANDLE);
    CHECK_STR_EQ(id, "");
    CHECK_ERR_EQ(lv_slots_current(t, NULL, id), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_current(t, "s", NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_current(NULL, "s", id), E_INTERNAL);

    CHECK_ERR_EQ(lv_slots_bind(NULL, "s", &inst), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_bind(t, NULL, &inst), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_bind(t, "", &inst), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_bind(t, "s", NULL), E_INTERNAL);
    {
        lv_slot_inst bad = inst;
        char         long_id[LV_SLOT_ID_CAP + 1u];

        bad.id = NULL;
        CHECK_ERR_EQ(lv_slots_bind(t, "s", &bad), E_INTERNAL);
        bad.id = "";
        CHECK_ERR_EQ(lv_slots_bind(t, "s", &bad), E_INTERNAL);
        bad.id = "a/b";
        CHECK_ERR_EQ(lv_slots_bind(t, "s", &bad), E_INTERNAL);
        bad.id = "a";
        bad.call = NULL;
        CHECK_ERR_EQ(lv_slots_bind(t, "s", &bad), E_INTERNAL);
        (void)memset(long_id, 'x', sizeof long_id);
        long_id[LV_SLOT_ID_CAP] = '\0'; /* 64 字符：超过 63 上限 */
        bad.id = long_id;
        bad.call = fx_call;
        CHECK_ERR_EQ(lv_slots_bind(t, "s", &bad), E_INTERNAL);
    }
    /* 空槽位名 / 超长槽位名 */
    {
        char long_slot[LV_SLOT_NAME_CAP + 2u];

        CHECK_ERR_EQ(lv_slots_bind(t, "", &inst), E_INTERNAL);
        (void)memset(long_slot, 's', sizeof long_slot);
        long_slot[LV_SLOT_NAME_CAP] = '\0';
        CHECK_ERR_EQ(lv_slots_bind(t, long_slot, &inst), E_INTERNAL);
    }

    CHECK_ERR_EQ(lv_slots_call(t, "nope", "a", 0u, 0u), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_slots_call(t, NULL, "a", 0u, 0u), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_call(t, "s", NULL, 0u, 0u), E_INTERNAL);

    CHECK_ERR_EQ(lv_slots_unbind(t, "nope", "a"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_slots_unbind(t, NULL, "a"), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_unbind(t, "s", NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_fence(t, "nope"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_slots_abort(t, "nope"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_slots_fence(t, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_slots_abort(t, NULL), E_INTERNAL);

    {
        lv_ho *h = (lv_ho *)0x1;

        CHECK_ERR_EQ(lv_slots_begin(NULL, a, "s", HO_STATELESS, &inst, &inst, &h),
                     E_INTERNAL);
        CHECK_TRUE(h == NULL);
        CHECK_ERR_EQ(lv_slots_begin(t, NULL, "s", HO_STATELESS, &inst, &inst, &h),
                     E_INTERNAL);
        CHECK_ERR_EQ(lv_slots_begin(t, a, "s", HO_STATELESS, NULL, &inst, &h),
                     E_INTERNAL);
        CHECK_ERR_EQ(lv_slots_begin(t, a, "s", HO_STATELESS, &inst, NULL, &h),
                     E_INTERNAL);
        CHECK_ERR_EQ(lv_slots_begin(t, a, "s", HO_STATELESS, &inst, &inst, NULL),
                     E_INTERNAL);
        /* 同一实例 id 不能同时是 old 与 new */
        CHECK_ERR_EQ(lv_slots_begin(t, a, "s", HO_STATELESS, &inst, &inst, &h),
                     E_INTERNAL);
        CHECK_TRUE(h == NULL);
    }
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 0u);
    CHECK_TRUE(lv_slots_handover(t, "s") == NULL);

    lv_arena_destroy(a);
}

/* ================================================================
 * B. 判据 1：一个槽位同一时刻只绑定一个实例
 * ================================================================ */

static void test_plain_bind_exclusive(void)
{
    lv_arena   *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots   *t;
    inst_fx     fa;
    inst_fx     fb;
    lv_slot_inst ia;
    lv_slot_inst ib;
    char        id[LV_SLOT_ID_CAP];

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, 4u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fa);
    fx_init(&fb);
    ia = make_inst("A", &fa);
    ib = make_inst("B", &fb);

    CHECK_ERR_EQ(lv_slots_bind(t, "s", &ia), LV_OK);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 1u);
    CHECK_ERR_EQ(lv_slots_current(t, "s", id), LV_OK);
    CHECK_STR_EQ(id, "A");
    CHECK_ERR_EQ(lv_slots_call(t, "s", "A", 1u, 10u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&fa.calls), 1u);
    CHECK_U64_EQ(lv_a64_load(&fa.last_op), 1u);
    CHECK_U64_EQ(lv_a64_load(&fa.last_arg), 10u);

    /* 已有绑定：再 bind 一律拒绝（同 id / 不同 id 都拒绝） */
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &ia), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &ib), E_NOT_READY);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 1u);
    CHECK_ERR_EQ(lv_slots_current(t, "s", id), LV_OK);
    CHECK_STR_EQ(id, "A");
    CHECK_ERR_EQ(lv_slots_call(t, "s", "B", 0u, 0u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_call(t, "s", "nobody", 0u, 0u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&fb.calls), 0u);

    /* 解绑只能由当前绑定者发起 */
    CHECK_ERR_EQ(lv_slots_unbind(t, "s", "B"), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_unbind(t, "s", "A"), LV_OK);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 0u);
    CHECK_ERR_EQ(lv_slots_current(t, "s", id), LV_OK);
    CHECK_STR_EQ(id, "");
    CHECK_ERR_EQ(lv_slots_call(t, "s", "A", 0u, 0u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_unbind(t, "s", "A"), E_NOT_READY);

    /* 解绑后可重新绑定另一个实例 */
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &ib), LV_OK);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 1u);
    CHECK_ERR_EQ(lv_slots_call(t, "s", "B", 2u, 20u), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(t, "s", "A", 0u, 0u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&fa.calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&fb.calls), 1u);
    CHECK_ERR_EQ(lv_slots_unbind(t, "s", "B"), LV_OK);

    lv_arena_destroy(a);
}

/* ================================================================
 * C. 判据 2：fence 时原子换绑
 * ================================================================ */

static void test_begin_initial(void)
{
    rig      r;
    char     id[LV_SLOT_ID_CAP];
    uint32_t gen = 99u;
    uint32_t role = 99u;

    CHECK_TRUE(rig_make(&r, "s.begin"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_INIT);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.begin"), 1u);
    CHECK_ERR_EQ(lv_slots_current(r.t, "s.begin", id), LV_OK);
    CHECK_STR_EQ(id, "old");
    observe(r.t, "s.begin", &gen, &role);
    CHECK_U32_EQ(role, 1u);
    CHECK_U32_EQ(gen, 1u);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    CHECK_TRUE(lv_slots_handover(r.t, "s.begin") == r.ho);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.begin", "old", 3u, 30u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.calls), 1u);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.begin", "new", 4u, 40u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.new_fx.calls), 0u);

    /* 交接槽位不接受普通 bind / 第二次 begin */
    {
        inst_fx      fx;
        lv_slot_inst inst;
        lv_ho       *h = (lv_ho *)0x1;

        fx_init(&fx);
        inst = make_inst("other", &fx);
        CHECK_ERR_EQ(lv_slots_bind(r.t, "s.begin", &inst), E_NOT_READY);
        CHECK_ERR_EQ(lv_slots_begin(r.t, r.a_ho, "s.begin", HO_STATELESS,
                                    &r.old_inst, &r.new_inst, &h),
                     E_NOT_READY);
        CHECK_TRUE(h == NULL);
    }
    /* INIT 相位：fence 前不允许（handover 的相位门） */
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.begin"), E_NOT_READY);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.begin"), 1u);
    CHECK_ERR_EQ(lv_slots_current(r.t, "s.begin", id), LV_OK);
    CHECK_STR_EQ(id, "old");
    /* INIT 相位不允许解绑（交接进行中，绑定归交接所有） */
    CHECK_ERR_EQ(lv_slots_unbind(r.t, "s.begin", "old"), E_NOT_READY);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.begin"), 1u);

    rig_free(&r);
}

static void test_drain_fence_commit(void)
{
    rig      r;
    char     id[LV_SLOT_ID_CAP];
    uint32_t gen1 = 0u;
    uint32_t gen2 = 0u;
    uint32_t role = 0u;

    CHECK_TRUE(rig_make(&r, "s.fence"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    CHECK_TRUE(drain_to_drained(r.ho));
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_LEGAL);
    /* DRAINED 起旧实例不再接新请求（handover 的准入规则，不是槽位表发明的） */
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "old", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "new", 1u, 1u), E_NOT_READY);

    observe(r.t, "s.fence", &gen1, &role);
    CHECK_U32_EQ(role, 1u);
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.fence"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.fence"), 1u);
    CHECK_ERR_EQ(lv_slots_current(r.t, "s.fence", id), LV_OK);
    CHECK_STR_EQ(id, "new");
    observe(r.t, "s.fence", &gen2, &role);
    CHECK_U32_EQ(role, 2u);
    CHECK_U32_EQ(gen2, gen1 + 1u); /* 一次换绑恰好前进一代（证明是单条 CAS 而不是两条 store） */

    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "new", 2u, 2u), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "old", 3u, 3u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.new_fx.calls), 1u);

    /* 重复 fence 不再换绑（相位 + 绑定双重门） */
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.fence"), E_NOT_READY);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.fence"), 1u);
    CHECK_ERR_EQ(lv_slots_current(r.t, "s.fence", id), LV_OK);
    CHECK_STR_EQ(id, "new");

    /* 提交后：旧实例写权永久终止（handover 语义），新实例继续经槽位表服务 */
    CHECK_ERR_EQ(lv_ho_commit(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_COMMITTED);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "new", 4u, 4u), LV_OK);
    CHECK_ERR_EQ(lv_ho_destroy_old(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), E_DESTROYED);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "old", 5u, 5u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_abort(r.t, "s.fence"), E_NOT_READY); /* 已提交不可中止 */
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.fence"), 1u);

    /* COMMITTED 终态允许解绑当前绑定者（服务退休） */
    CHECK_ERR_EQ(lv_slots_unbind(r.t, "s.fence", "new"), LV_OK);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.fence"), 0u);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence", "new", 6u, 6u), E_NOT_READY);

    rig_free(&r);
}

/* ================================================================
 * E. 判据 4：abort 后绑定恢复
 * ================================================================ */

static void test_abort_paths(void)
{
    char     id[LV_SLOT_ID_CAP];
    uint32_t role = 0u;
    uint32_t gen = 0u;

    /* a) fence 之前 abort：绑定本来就是 old，abort 后仍是 old */
    {
        rig r;

        CHECK_TRUE(rig_make(&r, "s.abort.a"));
        if (r.t == NULL) {
            rig_free(&r);
            return;
        }
        CHECK_TRUE(drain_to_drained(r.ho));
        CHECK_ERR_EQ(lv_slots_abort(r.t, "s.abort.a"), LV_OK);
        CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
        CHECK_ERR_EQ(lv_slots_current(r.t, "s.abort.a", id), LV_OK);
        CHECK_STR_EQ(id, "old");
        observe(r.t, "s.abort.a", &gen, &role);
        CHECK_U32_EQ(role, 1u);
        CHECK_ERR_EQ(lv_slots_call(r.t, "s.abort.a", "old", 7u, 7u), LV_OK);
        CHECK_ERR_EQ(lv_slots_call(r.t, "s.abort.a", "new", 7u, 7u), E_NOT_READY);
        CHECK_ERR_EQ(lv_slots_fence(r.t, "s.abort.a"), E_NOT_READY);
        CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.abort.a"), 1u);
        CHECK_ERR_EQ(lv_slots_unbind(r.t, "s.abort.a", "old"), LV_OK);
        rig_free(&r);
    }

    /* b) fence 之后 abort：绑定从 new 用一条 CAS 恢复为 old */
    {
        rig      r;
        uint32_t g0 = 0u;
        uint32_t r0 = 0u;
        uint32_t g1 = 0u;
        uint32_t r1 = 0u;

        CHECK_TRUE(rig_make(&r, "s.abort.b"));
        if (r.t == NULL) {
            rig_free(&r);
            return;
        }
        CHECK_TRUE(drain_to_drained(r.ho));
        CHECK_ERR_EQ(lv_slots_fence(r.t, "s.abort.b"), LV_OK);
        CHECK_ERR_EQ(lv_slots_call(r.t, "s.abort.b", "new", 8u, 8u), LV_OK);
        observe(r.t, "s.abort.b", &g0, &r0);
        CHECK_U32_EQ(r0, 2u);
        CHECK_ERR_EQ(lv_slots_abort(r.t, "s.abort.b"), LV_OK);
        observe(r.t, "s.abort.b", &g1, &r1);
        CHECK_U32_EQ(r1, 1u); /* 绑定恢复 */
        CHECK_TRUE(g1 > g0);  /* 恢复也是一条 CAS，前进一代 */
        CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
        CHECK_ERR_EQ(lv_slots_current(r.t, "s.abort.b", id), LV_OK);
        CHECK_STR_EQ(id, "old");
        CHECK_ERR_EQ(lv_slots_call(r.t, "s.abort.b", "old", 9u, 9u), LV_OK);
        CHECK_ERR_EQ(lv_slots_call(r.t, "s.abort.b", "new", 9u, 9u), E_NOT_READY);
        CHECK_U32_EQ(lv_ho_serving(r.ho), 1u); /* I-D：服务者仍恰好 1 */
        rig_free(&r);
    }
}

/* ================================================================
 * D. 判据 3：call 必须校验绑定
 * ================================================================ */

static void test_call_admission(void)
{
    rig  r;
    char slot[] = "s.admit";

    CHECK_TRUE(rig_make(&r, slot));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    /* 在途旧任务（已绑定，DRAINING 期间可继续写；新请求不再接受） */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_PROBLEM);
    CHECK_ERR_EQ(lv_slots_call(r.t, slot, "old", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), LV_OK); /* 在途任务仍可写（D-014） */
    CHECK_ERR_EQ(lv_slots_call(r.t, slot, "new", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_ERR_EQ(lv_slots_call(r.t, slot, "old", 1u, 1u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.new_fx.calls), 0u);

    /* abort 后旧实例重新接请求；回调错误码原样返回，记账归零 */
    CHECK_ERR_EQ(lv_slots_abort(r.t, slot), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
    r.old_fx.rc = E_ARENA_FULL;
    CHECK_ERR_EQ(lv_slots_call(r.t, slot, "old", 0u, 0u), E_ARENA_FULL);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.calls), 1u);
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 0u);
    r.old_fx.rc = LV_OK;

    rig_free(&r);
}

/* ================================================================
 * G. 与 handover 记账联动
 * ================================================================ */

typedef struct {
    lv_slots      *t;
    const char    *slot;
    const char    *id;
    inst_fx       *fx;
    lv_err         rc;
    lv_atomic_u32 *go;
} call_arg;

static void *call_worker(void *v)
{
    call_arg *a = (call_arg *)v;

    if (a->go != NULL) {
        spin_until(a->go, 1u);
    }
    a->rc = lv_slots_call(a->t, a->slot, a->id, 42u, 4242u);
    return NULL;
}

static void test_call_records_inflight(void)
{
    rig      r;
    pthread_t th;
    call_arg  ca;
    lv_atomic_u32 go;

    CHECK_TRUE(rig_make(&r, "s.inflight"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_store(&r.old_fx.block, 1u);
    lv_a32_store(&r.old_fx.released, 0u);
    ca.t = r.t;
    ca.slot = "s.inflight";
    ca.id = "old";
    ca.fx = &r.old_fx;
    ca.rc = E_INTERNAL;
    ca.go = &go;
    CHECK_TRUE(pthread_create(&th, NULL, call_worker, &ca) == 0);
    lv_a32_store(&go, 1u);
    spin_until(&r.old_fx.entered, 1u);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.entered), 1u);
    /* 经槽位表分发的在途 call 进入 handover 的安全点记账 */
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 1u);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_PROBLEM);
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.inflight"), E_NOT_READY);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.inflight"), 1u);
    lv_a32_store(&r.old_fx.released, 1u);
    spin_wait_zero(&r.old_fx.in_call);
    (void)pthread_join(th, NULL);
    CHECK_ERR_EQ(ca.rc, LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 0u);
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.inflight"), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.inflight", "new", 1u, 1u), LV_OK);

    /* abort 时已准入的新实例 call：与 handover 的在途语义一致 —— 允许完成，
     * leave 在 ABORTED 相位仍被接受（handover 明确不清空在途记账）。 */
    lv_a32_store(&r.new_fx.block, 1u);
    lv_a32_store(&r.new_fx.released, 0u);
    ca.id = "new";
    ca.fx = &r.new_fx;
    ca.rc = E_INTERNAL;
    {
        uint32_t base = lv_a32_load(&r.new_fx.entered);

        CHECK_TRUE(pthread_create(&th, NULL, call_worker, &ca) == 0);
        spin_until(&r.new_fx.entered, base + 1u); /* 之前有一次同步 call，不能用绝对值 */
        CHECK_U32_EQ(lv_a32_load(&r.new_fx.in_call), 1u);
    }
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 1u);
    CHECK_ERR_EQ(lv_slots_abort(r.t, "s.inflight"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
    lv_a32_store(&r.new_fx.released, 1u);
    spin_wait_zero(&r.new_fx.in_call);
    (void)pthread_join(th, NULL);
    CHECK_ERR_EQ(ca.rc, LV_OK); /* 准入在 abort 之前：允许完成 */
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 0u);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.inflight", "new", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.inflight", "old", 1u, 1u), LV_OK);

    rig_free(&r);
}

static void test_direct_fence_fail_closed(void)
{
    rig  r;
    char id[LV_SLOT_ID_CAP];

    CHECK_TRUE(rig_make(&r, "s.bypass"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    CHECK_TRUE(drain_to_drained(r.ho));
    /* 绕过槽位表直接 fence：服务权已归 new，绑定仍归 old —— 失败关闭 */
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.bypass", "old", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.bypass", "new", 1u, 1u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.new_fx.calls), 0u);
    CHECK_ERR_EQ(lv_slots_current(r.t, "s.bypass", id), LV_OK);
    CHECK_STR_EQ(id, "old");
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.bypass"), E_NOT_READY);
    /* abort 恢复：绑定回到 old，服务恢复 */
    CHECK_ERR_EQ(lv_slots_abort(r.t, "s.bypass"), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.bypass", "old", 2u, 2u), LV_OK);
    rig_free(&r);
}

/* ================================================================
 * H. G80 跨层演示：真实 lv_host 作为槽位实例
 * ================================================================ */

static lv_atomic_u32 g_plugin_calls_old;
static lv_atomic_u32 g_plugin_calls_new;

static lv_err plugin_init(lv_plugin_ctx *ctx)
{
    (void)ctx;
    return LV_OK;
}

static lv_err plugin_fini(lv_plugin_ctx *ctx)
{
    (void)ctx;
    return LV_OK;
}

static lv_err plugin_call_old(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx;
    (void)op;
    (void)arg;
    (void)lv_a32_add(&g_plugin_calls_old, 1u);
    return LV_OK;
}

static lv_err plugin_call_new(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx;
    (void)op;
    (void)arg;
    (void)lv_a32_add(&g_plugin_calls_new, 1u);
    return LV_OK;
}

static const lv_plugin_vtable g_vt_old = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "inst",
    plugin_init, plugin_fini, plugin_call_old
};

static const lv_plugin_vtable g_vt_new = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "inst",
    plugin_init, plugin_fini, plugin_call_new
};

typedef struct {
    lv_host       *host;
    lv_atomic_u32  calls;
} host_fx;

static lv_err host_trampoline(void *self, uint64_t op, uint64_t arg)
{
    host_fx *h = (host_fx *)self;

    (void)lv_a32_add(&h->calls, 1u);
    return lv_host_call(h->host, "inst", op, arg);
}

static lv_host *make_plugin_host(lv_arena *a, const lv_plugin_vtable *vt)
{
    lv_host *h = lv_host_create(a, 4u);
    bool     found = false;

    CHECK_TRUE(h != NULL);
    if (h == NULL) {
        return NULL;
    }
    CHECK_ERR_EQ(lv_host_register(h, vt), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "inst"), LV_OK);
    CHECK_TRUE(lv_host_state(h, "inst", &found) == PLUGIN_READY);
    CHECK_TRUE(found);
    return h;
}

static void test_host_slot_binding_g80(void)
{
    lv_arena   *a_slots = lv_arena_create(SLOT_ARENA_BYTES);
    lv_arena   *a_host = lv_arena_create(HOST_ARENA_BYTES);
    lv_arena   *a_ho = lv_arena_create(HO_ARENA_BYTES);
    lv_slots   *t = NULL;
    lv_ho      *ho = NULL;
    lv_host    *h_old = NULL;
    lv_host    *h_new = NULL;
    host_fx     fx_old;
    host_fx     fx_new;
    lv_slot_inst old_inst;
    lv_slot_inst new_inst;
    char        slot[] = "s.host.g80";
    char        id[LV_SLOT_ID_CAP];

    CHECK_TRUE(a_slots != NULL && a_host != NULL && a_ho != NULL);
    if (a_slots == NULL || a_host == NULL || a_ho == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_host);
        lv_arena_destroy(a_ho);
        return;
    }
    lv_a32_init(&g_plugin_calls_old, 0u);
    lv_a32_init(&g_plugin_calls_new, 0u);
    t = lv_slots_create(a_slots, 4u);
    CHECK_TRUE(t != NULL);
    h_old = make_plugin_host(a_host, &g_vt_old);
    h_new = make_plugin_host(a_host, &g_vt_new);
    CHECK_TRUE(h_old != NULL && h_new != NULL);
    if (t == NULL || h_old == NULL || h_new == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_host);
        lv_arena_destroy(a_ho);
        return;
    }
    fx_old.host = h_old;
    fx_new.host = h_new;
    lv_a32_init(&fx_old.calls, 0u);
    lv_a32_init(&fx_new.calls, 0u);
    old_inst.id = "plugin.old";
    old_inst.call = host_trampoline;
    old_inst.self = &fx_old;
    new_inst.id = "plugin.new";
    new_inst.call = host_trampoline;
    new_inst.self = &fx_new;
    CHECK_ERR_EQ(lv_slots_begin(t, a_ho, slot, HO_SERIALIZABLE, &old_inst,
                                &new_inst, &ho),
                 LV_OK);
    CHECK_TRUE(ho != NULL);
    if (ho == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_host);
        lv_arena_destroy(a_ho);
        return;
    }

    /* 两个宿主都是 READY —— 「能服务」不等于「在服务」（G80 的起点）。 */
    {
        bool found = false;

        CHECK_TRUE(lv_host_state(h_old, "inst", &found) == PLUGIN_READY && found);
        CHECK_TRUE(lv_host_state(h_new, "inst", &found) == PLUGIN_READY && found);
    }
    /* 经内核槽位表：只有旧实例能被服务 */
    CHECK_ERR_EQ(lv_slots_call(t, slot, "plugin.old", 1u, 0u), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(t, slot, "plugin.new", 1u, 0u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&fx_old.calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&fx_new.calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_old), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_new), 0u);

    /* 直接 lv_host_call 绕过槽位表：两个宿主仍都成功 —— 这是内核强制点的
     * 精确边界（报告 §B.4）：内核不能阻止调用方不调用内核接口。 */
    CHECK_ERR_EQ(lv_host_call(h_old, "inst", 2u, 0u), LV_OK);
    CHECK_ERR_EQ(lv_host_call(h_new, "inst", 2u, 0u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_old), 2u);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_new), 1u);

    /* 交接：drain -> fence。fence 是服务权转移 + 绑定换到新实例的同一临界区。 */
    CHECK_TRUE(drain_to_drained(ho));
    CHECK_ERR_EQ(lv_slots_fence(t, slot), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(ho), HO_PHASE_FENCED);
    CHECK_ERR_EQ(lv_slots_current(t, slot, id), LV_OK);
    CHECK_STR_EQ(id, "plugin.new");

    /* FENCED 下经槽位表：旧宿主 E_NOT_READY、新宿主 LV_OK（G80 的反面） */
    CHECK_ERR_EQ(lv_slots_call(t, slot, "plugin.old", 3u, 0u), E_NOT_READY);
    CHECK_ERR_EQ(lv_slots_call(t, slot, "plugin.new", 3u, 0u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&fx_old.calls), 1u); /* 直接绕过的那次不经过 trampoline */
    CHECK_U32_EQ(lv_a32_load(&fx_new.calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_old), 2u);
    CHECK_U32_EQ(lv_a32_load(&g_plugin_calls_new), 2u);

    /* 两个宿主槽位仍都是 READY：宿主三态不随交接变化（G66/G80 的事实），
     * 因此唯一性必须由槽位表强制 —— 这正是本层的存在理由。 */
    {
        bool found = false;

        CHECK_TRUE(lv_host_state(h_old, "inst", &found) == PLUGIN_READY && found);
        CHECK_TRUE(lv_host_state(h_new, "inst", &found) == PLUGIN_READY && found);
    }
    CHECK_ERR_EQ(lv_ho_commit(ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_destroy_old(ho), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(t, slot, "plugin.new", 4u, 0u), LV_OK);

    lv_arena_destroy(a_slots);
    lv_arena_destroy(a_host);
    lv_arena_destroy(a_ho);
}

/* ================================================================
 * 容量 / 回调语义 / 观测字
 * ================================================================ */

static void test_capacity(void)
{
    lv_arena   *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_arena   *a_ho = lv_arena_create(HO_ARENA_BYTES);
    lv_arena   *a_small = lv_arena_create(SLOT_ARENA_BYTES);
    lv_arena   *a_ho2 = lv_arena_create(HO_ARENA_BYTES);
    lv_slots   *t;
    lv_slots   *t1;
    inst_fx     fx0;
    inst_fx     fx1;
    inst_fx     fx2;
    lv_slot_inst i0;
    lv_slot_inst i1;
    lv_slot_inst i2;
    lv_ho      *h = NULL;

    CHECK_TRUE(a != NULL && a_ho != NULL && a_small != NULL && a_ho2 != NULL);
    if (a == NULL || a_ho == NULL || a_small == NULL || a_ho2 == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a_ho);
        lv_arena_destroy(a_small);
        lv_arena_destroy(a_ho2);
        return;
    }
    fx_init(&fx0);
    fx_init(&fx1);
    fx_init(&fx2);
    i0 = make_inst("i0", &fx0);
    i1 = make_inst("i1", &fx1);
    i2 = make_inst("i2", &fx2);

    t = lv_slots_create(a, 2u);
    CHECK_TRUE(t != NULL);
    if (t != NULL) {
        CHECK_ERR_EQ(lv_slots_bind(t, "s0", &i0), LV_OK);
        CHECK_ERR_EQ(lv_slots_bind(t, "s1", &i1), LV_OK);
        CHECK_ERR_EQ(lv_slots_bind(t, "s2", &i2), E_ARENA_FULL);
        CHECK_ERR_EQ(lv_slots_begin(t, a_ho, "s2", HO_STATELESS, &i0, &i1, &h),
                     E_ARENA_FULL);
        CHECK_TRUE(h == NULL);
    }
    t1 = lv_slots_create(a_small, 1u);
    CHECK_TRUE(t1 != NULL);
    if (t1 != NULL) {
        CHECK_ERR_EQ(lv_slots_begin(t1, a_ho2, "only", HO_STATELESS, &i0, &i1, &h),
                     LV_OK);
        CHECK_TRUE(h != NULL);
        CHECK_U32_EQ(lv_slots_bound_count(t1, "only"), 1u);
    }
    lv_arena_destroy(a);
    lv_arena_destroy(a_ho);
    lv_arena_destroy(a_small);
    lv_arena_destroy(a_ho2);
}

static void test_callback_semantics(void)
{
    lv_arena   *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots   *t;
    inst_fx     fx;
    lv_slot_inst inst;

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, 4u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fx);
    inst = make_inst("cb", &fx);
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &inst), LV_OK);

    fx.rc = E_INTERNAL;
    CHECK_ERR_EQ(lv_slots_call(t, "s", "cb", 77u, 777u), E_INTERNAL);
    CHECK_U32_EQ(lv_a32_load(&fx.calls), 1u);
    CHECK_U64_EQ(lv_a64_load(&fx.last_op), 77u);
    CHECK_U64_EQ(lv_a64_load(&fx.last_arg), 777u);
    fx.rc = LV_OK;
    CHECK_ERR_EQ(lv_slots_call(t, "s", "cb", 78u, 778u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&fx.calls), 2u);

    /* 热路径零分配：bind 之后 call 不再消耗 arena */
    {
        size_t used = lv_arena_used(a);

        CHECK_ERR_EQ(lv_slots_call(t, "s", "cb", 1u, 1u), LV_OK);
        CHECK_U32_EQ(lv_arena_used(a), used);
    }
    lv_arena_destroy(a);
}

static void test_observe_word(void)
{
    rig      r;
    uint32_t gen0 = 0u;
    uint32_t gen1 = 0u;
    uint32_t gen2 = 0u;
    uint32_t gen3 = 0u;
    uint32_t role = 9u;

    CHECK_TRUE(rig_make(&r, "s.observe"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    observe(r.t, "s.observe", &gen0, &role);
    CHECK_U32_EQ(role, 1u);
    CHECK_TRUE(drain_to_drained(r.ho));
    CHECK_ERR_EQ(lv_slots_fence(r.t, "s.observe"), LV_OK);
    observe(r.t, "s.observe", &gen1, &role);
    CHECK_U32_EQ(role, 2u);
    CHECK_TRUE(gen1 > gen0);
    CHECK_ERR_EQ(lv_slots_abort(r.t, "s.observe"), LV_OK);
    observe(r.t, "s.observe", &gen2, &role);
    CHECK_U32_EQ(role, 1u);
    CHECK_TRUE(gen2 > gen1);
    CHECK_ERR_EQ(lv_slots_unbind(r.t, "s.observe", "old"), LV_OK);
    observe(r.t, "s.observe", &gen3, &role);
    CHECK_U32_EQ(role, 0u);
    CHECK_TRUE(gen3 > gen2);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.observe"), 0u);
    observe(r.t, "missing", &gen1, &role);
    CHECK_U32_EQ(role, 0u);
    CHECK_U32_EQ(gen1, 0u);
    rig_free(&r);
}

/* ================================================================
 * F. 并发安全
 * ================================================================ */

typedef struct {
    lv_slots      *t;
    const char    *slot;
    lv_slot_inst   inst;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *not_ready;
    lv_atomic_u32 *other;
} bind_arg;

static void *bind_worker(void *v)
{
    bind_arg *a = (bind_arg *)v;
    lv_err    e;

    spin_until(a->go, 1u);
    e = lv_slots_bind(a->t, a->slot, &a->inst);
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else if (e == E_NOT_READY) {
        (void)lv_a32_add(a->not_ready, 1u);
    } else {
        (void)lv_a32_add(a->other, 1u);
    }
    return NULL;
}

static void test_concurrent_bind_single_winner(void)
{
    lv_arena      *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots      *t;
    pthread_t      th[CONC_THREADS];
    bind_arg       args[CONC_THREADS];
    inst_fx        fx[CONC_THREADS];
    char           ids[CONC_THREADS][8];
    lv_atomic_u32  go;
    lv_atomic_u32  ok;
    lv_atomic_u32  nr;
    lv_atomic_u32  other;
    uint32_t       made = 0u;
    uint32_t       i;

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, CONC_THREADS);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&nr, 0u);
    lv_a32_init(&other, 0u);
    for (i = 0u; i < CONC_THREADS; ++i) {
        fx_init(&fx[i]);
        (void)snprintf(ids[i], sizeof ids[i], "i%u", (unsigned)i);
        args[i].t = t;
        args[i].slot = "s.race";
        args[i].inst = make_inst(ids[i], &fx[i]);
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].not_ready = &nr;
        args[i].other = &other;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&th[i], NULL, bind_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32_EQ(made, CONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    CHECK_U32_EQ(lv_a32_load(&ok), 1u); /* 恰一个赢家 */
    CHECK_U32_EQ(lv_a32_load(&nr), CONC_THREADS - 1u);
    CHECK_U32_EQ(lv_a32_load(&other), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s.race"), 1u);
    {
        char     cur[LV_SLOT_ID_CAP];
        uint32_t winner = 0u;

        CHECK_ERR_EQ(lv_slots_current(t, "s.race", cur), LV_OK);
        for (i = 0u; i < CONC_THREADS; ++i) {
            if (strcmp(cur, ids[i]) == 0) {
                winner = i + 1u;
            }
        }
        CHECK_TRUE(winner != 0u);
        CHECK_ERR_EQ(lv_slots_call(t, "s.race", cur, 0u, 0u), LV_OK);
    }
    lv_arena_destroy(a);
}

static void test_concurrent_call_parallel_dispatch(void)
{
    lv_arena      *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots      *t;
    pthread_t      th[8];
    call_arg       args[8];
    inst_fx        fx;
    lv_slot_inst   inst;
    lv_atomic_u32  go;
    uint32_t       made = 0u;
    uint32_t       i;

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, 4u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fx);
    lv_a32_store(&fx.want_enter, 8u); /* 回调内的屏障：8 个回调必须同时在途 */
    inst = make_inst("srv", &fx);
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &inst), LV_OK);
    lv_a32_init(&go, 0u);
    for (i = 0u; i < 8u; ++i) {
        args[i].t = t;
        args[i].slot = "s";
        args[i].id = "srv";
        args[i].fx = &fx;
        args[i].rc = E_INTERNAL;
        args[i].go = &go;
    }
    for (i = 0u; i < 8u; ++i) {
        if (pthread_create(&th[i], NULL, call_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32_EQ(made, 8u);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(th[i], NULL);
        CHECK_ERR_EQ(args[i].rc, LV_OK);
    }
    /* 8 个回调同时在途：槽位表不持锁执行回调（否则这里会是 1，且并发分发被串行化） */
    CHECK_U32_EQ(lv_a32_load(&fx.calls), 8u);
    CHECK_U32_EQ(lv_a32_load(&fx.max_in_call), 8u);
    CHECK_U32_EQ(lv_a32_load(&fx.in_call), 0u);
    lv_arena_destroy(a);
}

typedef struct {
    lv_slots      *t;
    const char    *slot;
    const char    *id;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *not_ready;
    lv_atomic_u32 *other;
} op_arg;

static void *unbind_worker(void *v)
{
    op_arg  *a = (op_arg *)v;
    lv_err   e;

    spin_until(a->go, 1u);
    e = lv_slots_unbind(a->t, a->slot, a->id);
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else if (e == E_NOT_READY) {
        (void)lv_a32_add(a->not_ready, 1u);
    } else {
        (void)lv_a32_add(a->other, 1u);
    }
    return NULL;
}

static void *fence_worker(void *v)
{
    op_arg  *a = (op_arg *)v;
    lv_err   e;

    spin_until(a->go, 1u);
    e = lv_slots_fence(a->t, a->slot);
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else if (e == E_NOT_READY) {
        (void)lv_a32_add(a->not_ready, 1u);
    } else {
        (void)lv_a32_add(a->other, 1u);
    }
    return NULL;
}

static void test_concurrent_unbind_single_winner(void)
{
    lv_arena      *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots      *t;
    inst_fx        fx;
    lv_slot_inst   inst;
    pthread_t      th[CONC_THREADS];
    op_arg         args[CONC_THREADS];
    lv_atomic_u32  go;
    lv_atomic_u32  ok;
    lv_atomic_u32  nr;
    lv_atomic_u32  other;
    uint32_t       made = 0u;
    uint32_t       i;

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, 4u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fx);
    inst = make_inst("srv", &fx);
    CHECK_ERR_EQ(lv_slots_bind(t, "s", &inst), LV_OK);
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&nr, 0u);
    lv_a32_init(&other, 0u);
    for (i = 0u; i < CONC_THREADS; ++i) {
        args[i].t = t;
        args[i].slot = "s";
        args[i].id = "srv";
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].not_ready = &nr;
        args[i].other = &other;
    }
    for (i = 0u; i < CONC_THREADS; ++i) {
        if (pthread_create(&th[i], NULL, unbind_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32_EQ(made, CONC_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    CHECK_U32_EQ(lv_a32_load(&ok), 1u);
    CHECK_U32_EQ(lv_a32_load(&nr), CONC_THREADS - 1u);
    CHECK_U32_EQ(lv_a32_load(&other), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(t, "s"), 0u);
    lv_arena_destroy(a);
}

static void test_concurrent_fence_single_winner(void)
{
    rig           r;
    pthread_t     th[8];
    op_arg        args[8];
    lv_atomic_u32 go;
    lv_atomic_u32 ok;
    lv_atomic_u32 nr;
    lv_atomic_u32 other;
    uint32_t      made = 0u;
    uint32_t      i;

    CHECK_TRUE(rig_make(&r, "s.fence.race"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    CHECK_TRUE(drain_to_drained(r.ho));
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&nr, 0u);
    lv_a32_init(&other, 0u);
    for (i = 0u; i < 8u; ++i) {
        args[i].t = r.t;
        args[i].slot = "s.fence.race";
        args[i].id = NULL;
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].not_ready = &nr;
        args[i].other = &other;
    }
    for (i = 0u; i < 8u; ++i) {
        if (pthread_create(&th[i], NULL, fence_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32_EQ(made, 8u);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    CHECK_U32_EQ(lv_a32_load(&ok), 1u);
    CHECK_U32_EQ(lv_a32_load(&nr), 7u);
    CHECK_U32_EQ(lv_a32_load(&other), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.fence.race"), 1u);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence.race", "new", 0u, 0u), LV_OK);
    CHECK_ERR_EQ(lv_slots_call(r.t, "s.fence.race", "old", 0u, 0u), E_NOT_READY);
    rig_free(&r);
}

typedef struct {
    const lv_slots *t;
    const char     *slot;
    lv_atomic_u32  *go;
    lv_atomic_u32  *stop;
    lv_atomic_u32  *bad;
    lv_atomic_u32  *zero_binding;
    lv_atomic_u32  *seen_old;
    lv_atomic_u32  *seen_new;
} obs_arg;

static void *obs_worker(void *v)
{
    obs_arg *a = (obs_arg *)v;
    uint32_t i;

    spin_until(a->go, 1u);
    for (i = 0u; i < 20000000u; ++i) {
        uint32_t gen = 0u;
        uint32_t role = 0u;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        observe(a->t, a->slot, &gen, &role);
        if (role != 1u && role != 2u) {
            (void)lv_a32_add(a->bad, 1u);
            continue;
        }
        if (lv_slots_bound_count(a->t, a->slot) != 1u) {
            (void)lv_a32_add(a->zero_binding, 1u);
        }
        if (role == 1u) {
            (void)lv_a32_add(a->seen_old, 1u);
        } else {
            (void)lv_a32_add(a->seen_new, 1u);
        }
    }
    return NULL;
}

static void test_concurrent_fence_observation(void)
{
    lv_arena      *a_slots = lv_arena_create(SLOT_ARENA_BYTES);
    lv_arena      *a_ho = lv_arena_create(HO_ARENA_BYTES);
    lv_slots      *t = NULL;
    inst_fx        fx[2];
    lv_slot_inst   inst[2];
    lv_atomic_u32  bad;
    lv_atomic_u32  zero_binding;
    lv_atomic_u32  seen_old;
    lv_atomic_u32  seen_new;
    uint32_t       round;

    CHECK_TRUE(a_slots != NULL && a_ho != NULL);
    if (a_slots == NULL || a_ho == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return;
    }
    t = lv_slots_create(a_slots, 160u); /* 120 轮 x 每轮一个新交接槽位 */
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return;
    }
    lv_a32_init(&bad, 0u);
    lv_a32_init(&zero_binding, 0u);
    lv_a32_init(&seen_old, 0u);
    lv_a32_init(&seen_new, 0u);

    for (round = 0u; round < 120u; ++round) {
        char           slot[32];
        pthread_t      th[3];
        obs_arg        oa[3];
        lv_atomic_u32  go;
        lv_atomic_u32  stop;
        lv_ho         *ho = NULL;
        uint32_t       made = 0u;
        uint32_t       i;

        (void)snprintf(slot, sizeof slot, "obs%u", (unsigned)round);
        fx_init(&fx[0]);
        fx_init(&fx[1]);
        inst[0].id = "old";
        inst[0].call = fx_call;
        inst[0].self = &fx[0];
        inst[1].id = "new";
        inst[1].call = fx_call;
        inst[1].self = &fx[1];
        CHECK_ERR_EQ(lv_slots_begin(t, a_ho, slot, HO_SERIALIZABLE, &inst[0],
                                    &inst[1], &ho),
                     LV_OK);
        CHECK_TRUE(ho != NULL);
        if (ho == NULL) {
            continue;
        }
        CHECK_TRUE(drain_to_drained(ho));
        {
            uint32_t gen0 = 0u;
            uint32_t role0 = 0u;

            observe(t, slot, &gen0, &role0);
            CHECK_U32_EQ(role0, 1u);
            CHECK_U32_EQ(gen0, 1u);
        }
        lv_a32_init(&go, 0u);
        lv_a32_init(&stop, 0u);
        for (i = 0u; i < 3u; ++i) {
            oa[i].t = t;
            oa[i].slot = slot;
            oa[i].go = &go;
            oa[i].stop = &stop;
            oa[i].bad = &bad;
            oa[i].zero_binding = &zero_binding;
            oa[i].seen_old = &seen_old;
            oa[i].seen_new = &seen_new;
            if (pthread_create(&th[i], NULL, obs_worker, &oa[i]) == 0) {
                made += 1u;
            }
        }
        CHECK_U32_EQ(made, 3u);
        lv_a32_store(&go, 1u);
        /* 等读者确实开始观察，再 fence；fence 后等读者看到新角色，再停。 */
        {
            uint32_t spin;

            for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
                if (lv_a32_load(&seen_old) > 0u) {
                    break;
                }
            }
        }
        CHECK_ERR_EQ(lv_slots_fence(t, slot), LV_OK);
        {
            uint32_t gen1 = 0u;
            uint32_t role1 = 0u;

            observe(t, slot, &gen1, &role1);
            CHECK_U32_EQ(role1, 2u);
            CHECK_U32_EQ(gen1, 2u); /* 一次换绑恰好一代：两条 store 的变异体在此显形 */
        }
        {
            uint32_t spin;

            for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
                if (lv_a32_load(&seen_new) > 0u) {
                    break;
                }
            }
        }
        lv_a32_store(&stop, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(th[i], NULL);
        }
    }
    /* 判据：30 轮换绑观察中，绑定字只出现过 role ∈ {1,2}（无 0 的中间窗口），
     * 且 bound_count 恒为 1；两端都被观察到（不是「只看到一端」的假绿）。 */
    CHECK_U32_EQ(lv_a32_load(&bad), 0u);
    CHECK_U32_EQ(lv_a32_load(&zero_binding), 0u);
    CHECK_TRUE(lv_a32_load(&seen_old) > 0u);
    CHECK_TRUE(lv_a32_load(&seen_new) > 0u);
    lv_arena_destroy(a_slots);
    lv_arena_destroy(a_ho);
}

/* call 与 fence 竞争：旧/新两侧回调零重叠；fence 后旧侧全部被拒。 */
typedef struct {
    lv_slots      *t;
    const char    *slot;
    const char    *id;
    lv_atomic_u32 *go;
    lv_atomic_u32 *stop;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *not_ready;
    lv_atomic_u32 *other;
    uint32_t       loops;
} loop_arg;

static void *call_loop_worker(void *v)
{
    loop_arg *a = (loop_arg *)v;
    uint32_t  i;

    spin_until(a->go, 1u);
    for (i = 0u; i < a->loops; ++i) {
        lv_err e;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        e = lv_slots_call(a->t, a->slot, a->id, (uint64_t)i, 0u);
        if (e == LV_OK) {
            (void)lv_a32_add(a->ok, 1u);
        } else if (e == E_NOT_READY) {
            (void)lv_a32_add(a->not_ready, 1u);
        } else {
            (void)lv_a32_add(a->other, 1u);
        }
        busy(30u); /* 拉宽「准入-返回」之间的空隙，给 fence 机会 */
    }
    return NULL;
}

static void test_concurrent_call_fence_no_overlap(void)
{
    rig           r;
    pthread_t     th_old[4];
    pthread_t     th_new[4];
    loop_arg      la_old[4];
    loop_arg      la_new[4];
    lv_atomic_u32 go;
    lv_atomic_u32 stop_old;
    lv_atomic_u32 stop_new;
    lv_atomic_u32 old_ok;
    lv_atomic_u32 old_nr;
    lv_atomic_u32 old_other;
    lv_atomic_u32 new_ok;
    lv_atomic_u32 new_nr;
    lv_atomic_u32 new_other;
    uint32_t      made = 0u;
    uint32_t      i;
    uint32_t      spin;

    CHECK_TRUE(rig_make(&r, "s.race.call"));
    if (r.t == NULL) {
        rig_free(&r);
        return;
    }
    fx_link_peer(&r.old_fx, &r.new_fx);
    lv_a32_init(&go, 0u);
    lv_a32_init(&stop_old, 0u);
    lv_a32_init(&stop_new, 0u);
    lv_a32_init(&old_ok, 0u);
    lv_a32_init(&old_nr, 0u);
    lv_a32_init(&old_other, 0u);
    lv_a32_init(&new_ok, 0u);
    lv_a32_init(&new_nr, 0u);
    lv_a32_init(&new_other, 0u);
    for (i = 0u; i < 4u; ++i) {
        la_old[i].t = r.t;
        la_old[i].slot = "s.race.call";
        la_old[i].id = "old";
        la_old[i].go = &go;
        la_old[i].stop = &stop_old;
        la_old[i].ok = &old_ok;
        la_old[i].not_ready = &old_nr;
        la_old[i].other = &old_other;
        la_old[i].loops = 200000u;
        la_new[i] = la_old[i];
        la_new[i].id = "new";
        la_new[i].stop = &stop_new;
        la_new[i].ok = &new_ok;
        la_new[i].not_ready = &new_nr;
        la_new[i].other = &new_other;
        if (pthread_create(&th_old[i], NULL, call_loop_worker, &la_old[i]) != 0) {
            break;
        }
        made += 1u;
    }
    CHECK_U32_EQ(made, 4u);
    lv_a32_store(&go, 1u);
    /* 先让旧实例在 INIT 相位服务一批（证明「不是一律拒绝」的假象） */
    for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
        if (lv_a32_load(&old_ok) >= 20u) {
            break;
        }
    }
    CHECK_TRUE(lv_a32_load(&old_ok) >= 20u);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    /* 此刻可能恰无在途请求：drain 直接进 DRAINED（两者都拒绝旧实例的新请求） */
    CHECK_TRUE(lv_ho_phase_of(r.ho) == HO_PHASE_DRAINING
               || lv_ho_phase_of(r.ho) == HO_PHASE_DRAINED);
    /* DRAINING 起旧实例的**新请求**被拒（在途的已在上面的循环里结算） */
    for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
        if (lv_a32_load(&old_nr) >= 20u) {
            break;
        }
    }
    CHECK_TRUE(lv_a32_load(&old_nr) >= 20u);

    for (i = 0u; i < 4u; ++i) {
        if (pthread_create(&th_new[i], NULL, call_loop_worker, &la_new[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32_EQ(made, 8u);
    /* 反复尝试 fence：在途请求归零的瞬间成功（与 handover 的安全点同一判据） */
    {
        lv_err fe = E_NOT_READY;

        for (spin = 0u; spin < 2000000u; ++spin) {
            fe = lv_slots_fence(r.t, "s.race.call");
            if (fe == LV_OK) {
                break;
            }
        }
        CHECK_ERR_EQ(fe, LV_OK);
    }
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    /* fence 后新实例开始被服务 */
    for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
        if (lv_a32_load(&new_ok) >= 20u) {
            break;
        }
    }
    CHECK_TRUE(lv_a32_load(&new_ok) >= 20u);
    lv_a32_store(&stop_old, 1u);
    lv_a32_store(&stop_new, 1u);
    for (i = 0u; i < 4u; ++i) {
        (void)pthread_join(th_old[i], NULL);
        (void)pthread_join(th_new[i], NULL);
    }
    CHECK_U32_EQ(lv_a32_load(&old_other), 0u);
    CHECK_U32_EQ(lv_a32_load(&new_other), 0u);
    CHECK_TRUE(lv_a32_load(&old_ok) >= 20u);
    CHECK_TRUE(lv_a32_load(&old_nr) >= 20u);
    CHECK_TRUE(lv_a32_load(&new_ok) >= 20u);
    /* 核心判据（G80 的并发形态）：旧/新两个实例的回调从未同时在途。 */
    CHECK_U32_EQ(lv_a32_load(&r.old_fx.peer_overlap), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.new_fx.peer_overlap), 0u);
    CHECK_U32_EQ(lv_slots_bound_count(r.t, "s.race.call"), 1u);
    rig_free(&r);
}

/* 4 槽 bind/call/unbind churn + 观察者：绑定数恒 ≤1，当前 id 恒在已知集合内。 */
typedef struct {
    lv_slots      *t;
    const char    *slot;
    const char    *id;
    inst_fx       *fx;
    lv_atomic_u32 *go;
    lv_atomic_u32 *bad;
    lv_atomic_u32 *stop;
    uint32_t       loops;
} churn_arg;

static void *churn_worker(void *v)
{
    churn_arg *a = (churn_arg *)v;
    uint32_t   i;

    spin_until(a->go, 1u);
    for (i = 0u; i < a->loops; ++i) {
        lv_err e;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        e = lv_slots_bind(a->t, a->slot, &(lv_slot_inst){a->id, fx_call, a->fx});
        if (e == LV_OK) {
            lv_err c = lv_slots_call(a->t, a->slot, a->id, 0u, 0u);

            if (c != LV_OK) {
                (void)lv_a32_add(a->bad, 1u);
            }
            if (lv_slots_unbind(a->t, a->slot, a->id) != LV_OK) {
                (void)lv_a32_add(a->bad, 1u);
            }
        } else if (e == E_NOT_READY) {
            (void)lv_slots_unbind(a->t, a->slot, a->id);
        } else {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    return NULL;
}

static void *churn_observer(void *v)
{
    churn_arg    *a = (churn_arg *)v;
    uint32_t      i;

    spin_until(a->go, 1u);
    for (i = 0u; i < 4000000u; ++i) {
        char     cur[LV_SLOT_ID_CAP];
        uint32_t n;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        n = lv_slots_bound_count(a->t, a->slot);
        if (n > 1u) {
            (void)lv_a32_add(a->bad, 1u);
        }
        if (lv_slots_current(a->t, a->slot, cur) != LV_OK) {
            (void)lv_a32_add(a->bad, 1u);
        } else if (cur[0] != '\0' && strcmp(cur, "x") != 0 && strcmp(cur, "y") != 0) {
            (void)lv_a32_add(a->bad, 1u);
        }
    }
    return NULL;
}

static void test_concurrent_churn(void)
{
    lv_arena      *a = lv_arena_create(SLOT_ARENA_BYTES);
    lv_slots      *t;
    inst_fx        fxx;
    inst_fx        fxy;
    lv_slot_inst   ix;
    lv_slot_inst   iy;
    pthread_t      th[10];
    churn_arg      args[10];
    lv_atomic_u32  go;
    lv_atomic_u32  bad;
    lv_atomic_u32  stop;
    char           slots[4][8];
    uint32_t       workers = 0u;
    uint32_t       observers = 0u;
    uint32_t       i;

    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    t = lv_slots_create(a, 8u);
    CHECK_TRUE(t != NULL);
    if (t == NULL) {
        lv_arena_destroy(a);
        return;
    }
    fx_init(&fxx);
    fx_init(&fxy);
    ix = make_inst("x", &fxx);
    iy = make_inst("y", &fxy);
    lv_a32_init(&go, 0u);
    lv_a32_init(&bad, 0u);
    lv_a32_init(&stop, 0u);
    for (i = 0u; i < 4u; ++i) {
        (void)snprintf(slots[i], sizeof slots[i], "c%u", (unsigned)i);
        /* 先建槽位并解绑，避免把「槽位创建」的竞争与 churn 混在一起 */
        if (i % 2u == 0u) {
            CHECK_ERR_EQ(lv_slots_bind(t, slots[i], &ix), LV_OK);
            CHECK_ERR_EQ(lv_slots_unbind(t, slots[i], "x"), LV_OK);
        } else {
            CHECK_ERR_EQ(lv_slots_bind(t, slots[i], &iy), LV_OK);
            CHECK_ERR_EQ(lv_slots_unbind(t, slots[i], "y"), LV_OK);
        }
    }
    for (i = 0u; i < 8u; ++i) {
        /* 每个槽位两个 worker（id 不同）：同 id 的两个 worker 会互相解绑，
         * 那是测试自身的身份混乱，不是绑定唯一性缺陷。 */
        args[i].t = t;
        args[i].slot = slots[i % 4u];
        args[i].id = (i < 4u) ? "x" : "y";
        args[i].fx = (i < 4u) ? &fxx : &fxy;
        args[i].go = &go;
        args[i].bad = &bad;
        args[i].stop = &stop;
        args[i].loops = 400u;
    }
    for (i = 0u; i < 8u; ++i) {
        if (pthread_create(&th[i], NULL, churn_worker, &args[i]) == 0) {
            workers += 1u;
        }
    }
    for (i = 0u; i < 2u; ++i) {
        args[8u + i] = args[i];
        args[8u + i].slot = slots[i];
        args[8u + i].id = "x";
        args[8u + i].fx = &fxx;
        if (pthread_create(&th[8u + i], NULL, churn_observer, &args[8u + i]) == 0) {
            observers += 1u;
        }
    }
    CHECK_U32_EQ(workers, 8u);
    CHECK_U32_EQ(observers, 2u);
    lv_a32_store(&go, 1u);
    /* 先 join worker（它们跑固定轮数），再置 stop：观察者随即退出，不必空转。 */
    for (i = 0u; i < workers; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    lv_a32_store(&stop, 1u);
    for (i = 0u; i < observers; ++i) {
        (void)pthread_join(th[8u + i], NULL);
    }
    CHECK_U32_EQ(lv_a32_load(&bad), 0u);
    /* 收尾：把每个槽位解回未绑定，验证没有卡死/泄漏 */
    for (i = 0u; i < 4u; ++i) {
        (void)lv_slots_unbind(t, slots[i], "x");
        (void)lv_slots_unbind(t, slots[i], "y");
        if (lv_slots_bound_count(t, slots[i]) != 0u) {
            /* churn 的最后一个动作可能是 bind：显式解绑两次即可归零；若仍非空说明
             * 解绑路径丢失（判为失败）。 */
            ++g_checks;
            ++g_failures;
            (void)fprintf(stderr, "FAIL churn slot %u not unbound\n", (unsigned)i);
        }
    }
    lv_arena_destroy(a);
}

/* ================================================================
 * main
 * ================================================================ */

int main(void)
{
    test_create_and_validation();
    test_plain_bind_exclusive();
    test_begin_initial();
    test_drain_fence_commit();
    test_abort_paths();
    test_call_admission();
    test_call_records_inflight();
    test_direct_fence_fail_closed();
    test_host_slot_binding_g80();
    test_capacity();
    test_callback_semantics();
    test_observe_word();
    test_concurrent_bind_single_winner();
    test_concurrent_call_parallel_dispatch();
    test_concurrent_unbind_single_winner();
    test_concurrent_fence_single_winner();
    test_concurrent_fence_observation();
    test_concurrent_call_fence_no_overlap();
    test_concurrent_churn();

    (void)printf("unit test_slots: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
