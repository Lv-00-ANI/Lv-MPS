/* tests/unit/test_integration_handover.c -- 收尾批次任务 B：handover x plugin/bridge 集成验证
 *
 * 判据来源：总验收判据 6「C 插件与 Python 插件都能装、能跑、能卸、能被交接」的后半 ——
 *           「能被交接」在 B1-B8 中从未被验证（handover 层与 plugin/bridge 层各自全绿，
 *           但从未一起运行；各自测试都假设了对方的某个契约）。
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）。
 *
 * 本测试**不改任何一层的实现**（收尾批次硬纪律）：它是跨层组合测试，只连接两个已验收
 * 部件的公共面孔；发现的跨层不兼容以「可执行断言 + 集成发现」方式登记（见 §场景 2/3 的
 * 边界用例与 audit/report-Closing.md），不在测试里改层。
 *
 * ------------------------------ 集成协议（调用方义务） ------------------------------
 *
 * 内核**没有**把 handover 与 plugin 宿主连接起来的适配层（这是本包实测到的事实，
 * 不是本测试的发明）：handover 只管「谁在服务」，host 只管「插件在宿主内的三态」，
 * 两者互不知道对方存在。因此本测试显式定义一个**分发门**作为集成协议：
 *
 *   serve(side, op, arg):
 *     1) s = lv_ho_serving_pair(ho)   —— 一次 64 位原子读（I-D 的单字观察点）
 *     2) s 不是 (1,0)/(0,1) -> E_INTERNAL（I-D 被破坏，拒绝分发）
 *     3) side 不在服务 -> E_NOT_READY
 *     4) 旧实例的**服务请求按潜在写处理**：先过 lv_ho_old_write（I-G 门）；
 *        DRAINED/FENCED -> E_DRAINING、COMMITTED -> E_DESTROYED，一律拒绝
 *     5) 通过后 lv_host_call(目标宿主, PLUGIN_ID, op, arg)
 *
 * 场景 2 的 B 段专门证明「不加分发门，两个实例会同时 call 成功」—— 分发门是**调用方
 * 义务**，不是内核保证；这条是判据 6 的残余缺口（上报协调者，不在本批改层）。
 *
 * ------------------------------ 「RUNNING」的口径 ------------------------------
 * 宿主三态里没有 RUNNING（G66 / G22 未定义宿主三态与八态生命周期的映射；G22 裁定
 * 「激活是服务栅栏，状态保持 READY，RUNNING 留给任务执行层」）。本测试不发明第四态：
 * 把「插件在 RUNNING」建模为 {宿主三态 = READY} ∧ {handover 相位 ∈ INIT/DRAINING 且
 * 旧实例在服务}。场景 1 显式断言这两个面同时成立。
 *
 * ------------------------------ 场景表（派单表逐条） ------------------------------
 * 1 插件在 RUNNING 时发起交接：交接期间（DRAINING）旧实例仍响应已绑定任务（含写）
 * 2 交接 fence 前后 call 只由一个实例服务：不出现两个实例同时 call 成功
 *   （A 确定性相位矩阵；B 无分发门的反例；C 并发压力：旧实例在服务时 fence）
 * 3 交接 abort 后插件状态与交接前一致：handover 规范字节 + 快照 + 摘要 + 版本逐字节
 *   等价，插件侧可观测状态不变；B 段钉住「I-E 只覆盖受治理状态面，不覆盖插件内部状态」
 * 4 桥（真实 CPython ops）在交接期间 retain/release：不泄漏、不重复释放
 * 5 交接完成后旧实例 unregister：未 fini 被拒、fini 后成功（abort 后新实例同理）
 *
 * 内部诊断面（lv_ho_serving_pair / state_bytes / snapshot_*）：见 src/meta/handover.c
 * 末尾；与 test_handover.c 同法以 extern 声明使用，不是 ABI 面。
 */
#include "lv_mps.h"
#include "meta/handover.h"
#include "plugin/plugin.h"
#include "bridge/bridge.h"
#include "bridge/python_internal.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- handover 内部诊断面（非公共头；P0 先例，测试以 extern 使用） ---------- */
extern void        lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out,
                                      uint32_t *new_out);
extern size_t      lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern size_t      lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern uint64_t    lv_ho_snapshot_digest(const lv_ho *h);
extern uint16_t    lv_ho_snapshot_ser_version(const lv_ho *h);
extern uint16_t    lv_ho_snapshot_digest_version(const lv_ho *h);

/* ---------- 记账 ---------- */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

#define CHECK_ERR_EQ(actual, expected)                                         \
    do {                                                                       \
        lv_err a_ = (actual);                                                  \
        lv_err x_ = (expected);                                                \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),        \
                          lv_err_name(x_));                                    \
        }                                                                      \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                         \
    do {                                                                       \
        uint32_t a_ = (uint32_t)(actual);                                      \
        uint32_t x_ = (uint32_t)(expected);                                    \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",        \
                          __FILE__, __LINE__, #actual, (unsigned)a_,           \
                          (unsigned)x_);                                       \
        }                                                                      \
    } while (0)

#define CHECK_STATE_EQ(actual, expected)                                       \
    do {                                                                       \
        lv_plugin_state a_ = (actual);                                         \
        lv_plugin_state x_ = (expected);                                       \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual,                         \
                          lv_plugin_state_name(a_),                            \
                          lv_plugin_state_name(x_));                           \
        }                                                                      \
    } while (0)

#define CHECK_TRI_EQ(actual, expected)                                         \
    do {                                                                       \
        lv_tri a_ = (actual);                                                  \
        lv_tri x_ = (expected);                                                \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_tri_name(a_),        \
                          lv_tri_name(x_));                                    \
        }                                                                      \
    } while (0)

#define CHECK_PHASE_EQ(actual, expected)                                       \
    do {                                                                       \
        lv_ho_phase a_ = (actual);                                             \
        lv_ho_phase x_ = (expected);                                           \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_ho_phase_name(a_),   \
                          lv_ho_phase_name(x_));                               \
        }                                                                      \
    } while (0)

#define CHECK_BYTES_EQ(actual, expected, len)                                  \
    do {                                                                       \
        size_t n_ = (size_t)(len);                                             \
        ++g_checks;                                                            \
        if (memcmp((actual), (expected), n_) != 0) {                           \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  bytes differ (%zu)\n",          \
                          __FILE__, __LINE__, n_);                             \
        }                                                                      \
    } while (0)

#define CHECK_BYTES_NE(actual, expected, len)                                  \
    do {                                                                       \
        size_t n_ = (size_t)(len);                                             \
        ++g_checks;                                                            \
        if (memcmp((actual), (expected), n_) == 0) {                           \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  bytes unexpectedly equal (%zu)\n", \
                          __FILE__, __LINE__, n_);                             \
        }                                                                      \
    } while (0)

/* ---------- 常量与夹具 ---------- */

#define SLOT          "slot.integration"
#define PLUGIN_ID     "inst"
#define HOST_CAP      4u
#define HO_ARENA_BYTES  ((size_t)128u * 1024u)
#define HOST_ARENA_BYTES ((size_t)512u * 1024u)
#define BRIDGE_ARENA_BYTES ((size_t)256u * 1024u)
#define SPIN_BUDGET   20000000u   /* 等待型自旋上界（约 0.1-0.3 s；正常路径微秒级退出） */

/* 插件 call 的 op 语义（集成契约由本测试定义，宿主与 handover 都不解释 op）：
 *   OP_READ  0  只读服务（不改变插件状态）
 *   OP_WRITE 1  写服务（写 kv = arg；若交接已进入 DRAINED，分发门必须先拒绝）
 *   OP_BLOCK 2  阻塞服务（仅场景 2-B 的同时在途演示用） */
#define OP_READ  0u
#define OP_WRITE 1u
#define OP_BLOCK 2u

typedef struct {
    lv_atomic_u32 init_calls;
    lv_atomic_u32 fini_calls;
    lv_atomic_u32 call_calls;   /* call 回调进入次数 */
    lv_atomic_u32 in_call;      /* 当前 call 回调在途数 */
    lv_atomic_u32 max_in_call;  /* 观测到的最大在途数 */
    lv_atomic_u32 ctx_bad;      /* ctx 形状不合契约的次数 */
    lv_atomic_u64 kv;           /* 插件内部「受治理状态」模型：只有 OP_WRITE 会改它 */
    lv_atomic_u64 last_op;
    lv_atomic_u64 last_arg;
    lv_err        init_rc;
    lv_err        fini_rc;
    lv_err        call_rc;
} inst_fx;

static inst_fx g_old_fx;
static inst_fx g_new_fx;

/* 跨实例同时在途计数：>0 = 两个实例的 call 回调在执行时间上重叠。 */
static lv_atomic_u32 g_cross_overlap;
static lv_atomic_u32 g_block_release;   /* OP_BLOCK 的放行旗标 */

static void fx_atomic_reset(inst_fx *f)
{
    lv_a32_init(&f->init_calls, 0u);
    lv_a32_init(&f->fini_calls, 0u);
    lv_a32_init(&f->call_calls, 0u);
    lv_a32_init(&f->in_call, 0u);
    lv_a32_init(&f->max_in_call, 0u);
    lv_a32_init(&f->ctx_bad, 0u);
    lv_a64_init(&f->kv, 0u);
    lv_a64_init(&f->last_op, 0u);
    lv_a64_init(&f->last_arg, 0u);
    f->init_rc = LV_OK;
    f->fini_rc = LV_OK;
    f->call_rc = LV_OK;
}

static void fx_reset(void)
{
    fx_atomic_reset(&g_old_fx);
    fx_atomic_reset(&g_new_fx);
    lv_a32_init(&g_cross_overlap, 0u);
    lv_a32_init(&g_block_release, 0u);
}

/* 插件回调的公共实现：只碰原子，不调 CHECK（CHECK 的计数器不是原子的，
 * 回调可能在并发线程上执行 —— 把断言留在主线程）。 */
static lv_err fx_call(inst_fx *self, inst_fx *peer, lv_plugin_ctx *ctx,
                      uint64_t op, uint64_t arg)
{
    uint32_t cur;
    uint32_t spin;

    if (ctx == NULL || ctx->host == NULL || ctx->arena == NULL
        || ctx->abi_major != LV_PLUGIN_ABI_MAJOR) {
        (void)lv_a32_add(&self->ctx_bad, 1u);
    }
    (void)lv_a32_add(&self->call_calls, 1u);
    lv_a64_store(&self->last_op, op);
    lv_a64_store(&self->last_arg, arg);

    cur = lv_a32_add(&self->in_call, 1u);
    if (cur > lv_a32_load(&self->max_in_call)) {
        lv_a32_store(&self->max_in_call, cur);
    }
    if (lv_a32_load(&peer->in_call) != 0u) {
        (void)lv_a32_add(&g_cross_overlap, 1u);
    }

    if (op == OP_WRITE) {
        lv_a64_store(&self->kv, arg);
    } else if (op == OP_BLOCK) {
        for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
            if (lv_a32_load(&g_block_release) != 0u) {
                break;
            }
        }
    }

    (void)lv_a32_sub(&self->in_call, 1u);
    return self->call_rc;
}

static lv_err old_init(lv_plugin_ctx *ctx)
{
    (void)ctx;
    (void)lv_a32_add(&g_old_fx.init_calls, 1u);
    return g_old_fx.init_rc;
}

static lv_err old_fini(lv_plugin_ctx *ctx)
{
    (void)ctx;
    (void)lv_a32_add(&g_old_fx.fini_calls, 1u);
    return g_old_fx.fini_rc;
}

static lv_err old_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    if (ctx == NULL || ctx->host == NULL) {
        (void)lv_a32_add(&g_old_fx.ctx_bad, 1u);
        return E_INTERNAL;
    }
    return fx_call(&g_old_fx, &g_new_fx, ctx, op, arg);
}

static lv_err new_init(lv_plugin_ctx *ctx)
{
    (void)ctx;
    (void)lv_a32_add(&g_new_fx.init_calls, 1u);
    return g_new_fx.init_rc;
}

static lv_err new_fini(lv_plugin_ctx *ctx)
{
    (void)ctx;
    (void)lv_a32_add(&g_new_fx.fini_calls, 1u);
    return g_new_fx.fini_rc;
}

static lv_err new_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    if (ctx == NULL || ctx->host == NULL) {
        (void)lv_a32_add(&g_new_fx.ctx_bad, 1u);
        return E_INTERNAL;
    }
    return fx_call(&g_new_fx, &g_old_fx, ctx, op, arg);
}

/* 两个实例同一 id、同一 ABI，但各自一份 vtable（不同宿主里同名插件是合法组合：
 * 一个插件 id 在一个宿主内唯一，跨宿主不共享身份）。 */
static const lv_plugin_vtable g_vt_old = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, PLUGIN_ID,
    old_init, old_fini, old_call
};
static const lv_plugin_vtable g_vt_new = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, PLUGIN_ID,
    new_init, new_fini, new_call
};

/* ---------- 分发门（集成协议，见文件头） ---------- */

typedef struct {
    lv_ho   *ho;
    lv_host *old_host;
    lv_host *new_host;
    /* 观测（并发 worker 也会累加；原子） */
    lv_atomic_u32 served_old;
    lv_atomic_u32 served_new;
    lv_atomic_u32 bad_pair;      /* 读到非法 serving 组合的次数（I-D 被破坏） */
    lv_atomic_u32 err_notready;  /* 非服务者被拒的次数 */
    lv_atomic_u32 err_draining;  /* 旧实例在 DRAINED/FENCED 被 I-G 拒绝的次数 */
    lv_atomic_u32 err_other;
} svc_ctx;

static void svc_init(svc_ctx *s, lv_ho *ho, lv_host *old_host, lv_host *new_host)
{
    s->ho = ho;
    s->old_host = old_host;
    s->new_host = new_host;
    lv_a32_init(&s->served_old, 0u);
    lv_a32_init(&s->served_new, 0u);
    lv_a32_init(&s->bad_pair, 0u);
    lv_a32_init(&s->err_notready, 0u);
    lv_a32_init(&s->err_draining, 0u);
    lv_a32_init(&s->err_other, 0u);
}

static void svc_note_err(svc_ctx *s, lv_err rc)
{
    if (rc == E_NOT_READY) {
        (void)lv_a32_add(&s->err_notready, 1u);
    } else if (rc == E_DRAINING) {
        (void)lv_a32_add(&s->err_draining, 1u);
    } else {
        (void)lv_a32_add(&s->err_other, 1u);
    }
}

/* 分发一次服务请求。返回码即「该请求是否被该实例服务」的判据：
 *   LV_OK = 被目标实例服务；其余 = 被分发门拒绝（不接触任何宿主）。 */
static lv_err svc_serve(svc_ctx *s, const char *side, uint64_t op, uint64_t arg)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;
    lv_err   rc;

    lv_ho_serving_pair(s->ho, &old_s, &new_s);
    if (old_s + new_s != 1u) {
        (void)lv_a32_add(&s->bad_pair, 1u);
        return E_INTERNAL;
    }

    if (strcmp(side, "old") == 0) {
        if (old_s != 1u) {
            (void)lv_a32_add(&s->err_notready, 1u);
            return E_NOT_READY;
        }
        /* 服务请求按潜在写处理：先过 I-G 门（DRAINING 期间允许，DRAINED 起拒绝）。 */
        rc = lv_ho_old_write(s->ho);
        if (rc != LV_OK) {
            svc_note_err(s, rc);
            return rc;
        }
        rc = lv_host_call(s->old_host, PLUGIN_ID, op, arg);
        if (rc == LV_OK) {
            (void)lv_a32_add(&s->served_old, 1u);
        }
        return rc;
    }

    if (strcmp(side, "new") != 0) {
        (void)lv_a32_add(&s->err_other, 1u);
        return E_INTERNAL;
    }
    if (new_s != 1u) {
        (void)lv_a32_add(&s->err_notready, 1u);
        return E_NOT_READY;
    }
    rc = lv_host_call(s->new_host, PLUGIN_ID, op, arg);
    if (rc == LV_OK) {
        (void)lv_a32_add(&s->served_new, 1u);
    }
    return rc;
}

/* ---------- 测试装置 ---------- */

typedef struct {
    lv_arena *a_ho;
    lv_arena *a_host;
    lv_ho    *ho;
    lv_host  *h_old;
    lv_host  *h_new;
    svc_ctx   svc;
} rig;

static lv_host *make_instance_host(lv_arena *a, const lv_plugin_vtable *vt)
{
    lv_host *h = lv_host_create(a, HOST_CAP);
    bool     found = false;

    CHECK_TRUE(h != NULL);
    if (h == NULL) {
        return NULL;
    }
    CHECK_ERR_EQ(lv_host_register(h, vt), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, PLUGIN_ID), LV_OK);
    CHECK_STATE_EQ(lv_host_state(h, PLUGIN_ID, &found), PLUGIN_READY);
    CHECK_TRUE(found);
    return h;
}

static bool rig_make(rig *r)
{
    (void)memset(r, 0, sizeof *r);
    fx_reset();

    r->a_ho = lv_arena_create(HO_ARENA_BYTES);
    r->a_host = lv_arena_create(HOST_ARENA_BYTES);
    CHECK_TRUE(r->a_ho != NULL);
    CHECK_TRUE(r->a_host != NULL);
    if (r->a_ho == NULL || r->a_host == NULL) {
        return false;
    }

    CHECK_ERR_EQ(lv_ho_begin(r->a_ho, SLOT, HO_SERIALIZABLE, &r->ho), LV_OK);
    CHECK_TRUE(r->ho != NULL);
    r->h_old = make_instance_host(r->a_host, &g_vt_old);
    r->h_new = make_instance_host(r->a_host, &g_vt_new);
    if (r->ho == NULL || r->h_old == NULL || r->h_new == NULL) {
        return false;
    }
    svc_init(&r->svc, r->ho, r->h_old, r->h_new);
    return true;
}

static void rig_free(rig *r)
{
    /* 调用方保证此刻没有线程在对象上（worker 全部 join 之后）。 */
    if (r->a_ho != NULL) {
        lv_arena_destroy(r->a_ho);
    }
    if (r->a_host != NULL) {
        lv_arena_destroy(r->a_host);
    }
    (void)memset(r, 0, sizeof *r);
}

static void expect_host_state(lv_host *h, lv_plugin_state want)
{
    bool found = false;

    CHECK_STATE_EQ(lv_host_state(h, PLUGIN_ID, &found), want);
    CHECK_TRUE(found);
}

static void expect_host_absent(lv_host *h)
{
    bool found = true;

    CHECK_TRUE(lv_host_state(h, PLUGIN_ID, &found) == PLUGIN__COUNT);
    CHECK_TRUE(!found);
}

/* ================================================================
 * 场景 1：插件在 RUNNING 时发起交接 —— 交接期间旧实例仍响应已绑定任务
 * ================================================================ */

static void test_plugin_serves_during_handover(void)
{
    rig  r;
    uint64_t kv;
    size_t used_before;
    size_t used_after;

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }

    /* 「RUNNING」的集成模型 = host READY + 旧实例服务（宿主无 RUNNING 态，G22/G66）。 */
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_INIT);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    expect_host_state(r.h_old, PLUGIN_READY);
    expect_host_state(r.h_new, PLUGIN_READY);
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(r.h_new), TRI_LEGAL);

    /* 一个已绑定给旧实例的任务在途（enter）+ 发起交接（drain 声明排空）。 */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 1u);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_PROBLEM); /* 在途非零：明确不安全 */

    /* DRAINING 期间：旧实例仍响应已绑定任务（服务请求 = 潜在写，D-014 允许写）。 */
    used_before = lv_arena_used(r.a_host);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 21u), LV_OK);
    used_after = lv_arena_used(r.a_host);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_old), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.call_calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.ctx_bad), 0u);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 21u);
    CHECK_U32_EQ(lv_arena_used(r.a_host), used_before); /* 热路径零分配（跨层） */
    CHECK_U32_EQ(used_after, used_before);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), LV_OK);

    /* 旧实例在 DRAINING 期间宿主状态不变（交接不接管宿主生命周期）。 */
    expect_host_state(r.h_old, PLUGIN_READY);

    /* I-D：fence 之前新实例不得服务 —— 宿主 READY 不等于「在服务」。 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 22u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.call_calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_new), 0u);

    /* 在途任务结算 -> 排空完成 -> I-G 生效。 */
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_U32_EQ(lv_ho_inflight(r.ho), 0u);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_LEGAL);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 23u), E_DRAINING);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), E_DRAINING);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 21u); /* 被拒的写没有触达插件 */

    /* fence：唯一转移点。之后新实例服务、旧实例只读（写被 I-G 拒）。 */
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;

        lv_ho_serving_pair(r.ho, &old_s, &new_s);
        CHECK_U32_EQ(old_s, 0u);
        CHECK_U32_EQ(new_s, 1u);
    }
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 24u), LV_OK);
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 24u);
    /* fence 之后旧实例已不是服务者：分发门在 side 判定处即拒绝（I-D 优先于 I-G）。 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 25u), E_NOT_READY);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), E_DRAINING); /* I-G 的独立判据：旧实例只读 */
    CHECK_ERR_EQ(lv_ho_commit(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_COMMITTED);

    /* 交叉自检：host 一致性仍 LEGAL，插件无 ctx 违约。 */
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(r.h_new), TRI_LEGAL);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.ctx_bad), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.bad_pair), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.err_other), 0u);

    kv = lv_a64_load(&g_old_fx.kv);
    CHECK_U32_EQ(kv, 21u);
    rig_free(&r);
}

/* ================================================================
 * 场景 2：fence 前后 call 只由一个实例服务
 * ================================================================ */

/* ---------- 2-B：同时执行演示（两个实例直接 call，不经分发门） ---------- */

typedef struct {
    lv_host *host;
    lv_err   rc;
} direct_call_arg;

static void *direct_block_worker(void *v)
{
    direct_call_arg *a = (direct_call_arg *)v;

    a->rc = lv_host_call(a->host, PLUGIN_ID, OP_BLOCK, 0u);
    return NULL;
}

/* ---------- 2-C：并发压力（旧实例在服务时 fence，全部经过分发门） ---------- */

typedef struct {
    svc_ctx        *svc;
    const char     *side;
    uint32_t        rounds;
    lv_atomic_u32  *go;
} gate_worker_arg;

static void *gate_worker(void *v)
{
    gate_worker_arg *a = (gate_worker_arg *)v;
    uint32_t         i;
    uint32_t         spin;

    for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
        if (lv_a32_load(a->go) != 0u) {
            break;
        }
    }
    for (i = 0u; i < a->rounds; ++i) {
        (void)svc_serve(a->svc, a->side, OP_READ, 0u);
    }
    return NULL;
}

static void test_concurrent_fence_under_plugin_service(void)
{
    rig            r;
    lv_atomic_u32  go_old;
    lv_atomic_u32  go_new;
    pthread_t      th[4];
    gate_worker_arg args[4];
    uint32_t       made_old = 0u;
    uint32_t       made_new = 0u;
    uint32_t       spin;
    uint32_t       i;

#define GATE_OLD_ROUNDS 400u
#define GATE_NEW_ROUNDS 300u

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }
    lv_a32_init(&go_old, 0u);
    lv_a32_init(&go_new, 1u); /* 先关住新实例线程（fence 之后才放行） */

    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK); /* 保证 DRAINING（不是立即 DRAINED） */
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);

    /* 2 个旧实例 worker：DRAINING 期间服务（每个服务先过分发门与 I-G 门）。 */
    for (i = 0u; i < 2u; ++i) {
        args[i].svc = &r.svc;
        args[i].side = "old";
        args[i].rounds = GATE_OLD_ROUNDS;
        args[i].go = &go_old;
        if (pthread_create(&th[i], NULL, gate_worker, &args[i]) == 0) {
            made_old += 1u;
        }
    }
    lv_a32_store(&go_old, 1u);
    CHECK_U32_EQ(made_old, 2u);

    /* 等旧实例确实服务过（证明「交接期间仍能响应已绑定任务」，不是一律拒绝的假象）。 */
    for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
        if (lv_a32_load(&r.svc.served_old) >= 40u) {
            break;
        }
    }
    CHECK_TRUE(lv_a32_load(&r.svc.served_old) >= 40u);

    /* 在途结算 -> DRAINED -> fence：此刻旧实例 worker 仍在跑（并发交接）。 */
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);

    /* 2 个新实例 worker：fence 之后才放行。 */
    for (i = 0u; i < 2u; ++i) {
        args[2u + i].svc = &r.svc;
        args[2u + i].side = "new";
        args[2u + i].rounds = GATE_NEW_ROUNDS;
        args[2u + i].go = &go_new;
        if (pthread_create(&th[2u + i], NULL, gate_worker, &args[2u + i]) == 0) {
            made_new += 1u;
        }
    }
    CHECK_U32_EQ(made_new, 2u);
    lv_a32_store(&go_new, 1u);

    /* 全部 worker join（先 join 新实例，再 join 旧实例）。 */
    for (i = 0u; i < made_new; ++i) {
        (void)pthread_join(th[2u + i], NULL);
    }
    for (i = 0u; i < made_old; ++i) {
        (void)pthread_join(th[i], NULL);
    }

    /* 判据：分发门唯一、服务者唯一、无非法组合、无「两个实例同时服务」。 */
    CHECK_U32_EQ(lv_a32_load(&r.svc.bad_pair), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.err_other), 0u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_new), 2u * GATE_NEW_ROUNDS);
    CHECK_TRUE(lv_a32_load(&r.svc.served_old) >= 40u);
    CHECK_TRUE(lv_a32_load(&r.svc.err_draining) >= 1u); /* DRAINED 后的旧服务必须被 I-G 拒 */
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.ctx_bad), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.ctx_bad), 0u);
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(r.h_new), TRI_LEGAL);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;

        lv_ho_serving_pair(r.ho, &old_s, &new_s);
        CHECK_U32_EQ(old_s, 0u);
        CHECK_U32_EQ(new_s, 1u);
    }
    CHECK_ERR_EQ(lv_ho_commit(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_destroy_old(r.ho), LV_OK);
    rig_free(&r);
}

static void test_fence_switches_single_server(void)
{
    rig            r;
    unsigned char  st_begin[12];
    unsigned char  st_mid[12];

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_begin, sizeof st_begin), 12u);

    /* --- A 确定性相位矩阵：每个相位恰好一侧能服务 --- */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_READ, 0u), LV_OK);       /* INIT */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_READ, 0u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_old), 1u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_new), 0u);

    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 31u), LV_OK);     /* DRAINING：在途可写 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 32u), E_NOT_READY);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_old), 2u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_new), 0u);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 31u);
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 0u);

    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 33u), E_DRAINING); /* I-G */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 34u), E_NOT_READY); /* 尚未 fence */
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 31u);
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 0u);

    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_mid, sizeof st_mid), 12u);
    CHECK_BYTES_NE(st_begin, st_mid, 12u); /* fence 改变了受治理状态面：旧 -> 新 */

    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 35u), LV_OK);       /* 新实例服务 */
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 35u);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 36u), E_NOT_READY); /* 旧实例已不在服务 */
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), E_DRAINING);                    /* I-G：旧实例只读 */
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 31u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_old), 2u);
    CHECK_U32_EQ(lv_a32_load(&r.svc.served_new), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.call_calls), 2u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.call_calls), 1u);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);

    /* --- B 无分发门的反例（同一 rig，仍处 FENCED） --- */
    CHECK_ERR_EQ(lv_host_call(r.h_old, PLUGIN_ID, OP_READ, 0u), LV_OK);
    CHECK_ERR_EQ(lv_host_call(r.h_new, PLUGIN_ID, OP_READ, 0u), LV_OK);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.call_calls), 3u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.call_calls), 2u);

    {
        direct_call_arg args[2];
        pthread_t      th[2];
        uint32_t       made = 0u;
        uint32_t       spin;
        uint32_t       i;

        lv_a32_store(&g_block_release, 0u);
        args[0].host = r.h_old;
        args[0].rc = E_INTERNAL;
        args[1].host = r.h_new;
        args[1].rc = E_INTERNAL;
        for (i = 0u; i < 2u; ++i) {
            if (pthread_create(&th[i], NULL, direct_block_worker, &args[i]) == 0) {
                made += 1u;
            }
        }
        CHECK_U32_EQ(made, 2u);
        if (made == 2u) {
            for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
                if (lv_a32_load(&g_old_fx.in_call) >= 1u
                    && lv_a32_load(&g_new_fx.in_call) >= 1u) {
                    break;
                }
            }
            CHECK_U32_EQ(lv_a32_load(&g_old_fx.in_call), 1u);
            CHECK_U32_EQ(lv_a32_load(&g_new_fx.in_call), 1u);
            lv_a32_store(&g_block_release, 1u);
            for (i = 0u; i < 2u; ++i) {
                (void)pthread_join(th[i], NULL);
            }
            CHECK_ERR_EQ(args[0].rc, LV_OK);
            CHECK_ERR_EQ(args[1].rc, LV_OK);
            CHECK_TRUE(lv_a32_load(&g_cross_overlap) >= 1u);
        } else {
            lv_a32_store(&g_block_release, 1u);
            for (i = 0u; i < made; ++i) {
                (void)pthread_join(th[i], NULL);
            }
        }
    }
    rig_free(&r);

    /* --- C 并发压力（独立 rig） --- */
    test_concurrent_fence_under_plugin_service();
}

/* ================================================================
 * 场景 3：abort 后插件状态与交接前一致（规范字节等价）
 * ================================================================ */

static void test_abort_restores_plugin_surface(void)
{
    rig           r;
    unsigned char st_begin[12];
    unsigned char st_fenced[12];
    unsigned char st_after[12];
    unsigned char snap_begin[12];
    unsigned char snap_after[12];
    uint64_t      digest_begin;
    uint64_t      digest_after;
    uint16_t      ser_begin;
    uint16_t      sdv_begin;

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }

    /* 交接前：规范字节 + 快照 + 版本 + 宿主/插件可观测状态，全部留档。 */
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_begin, sizeof st_begin), 12u);
    CHECK_U32_EQ(lv_ho_snapshot_bytes(r.ho, snap_begin, sizeof snap_begin), 12u);
    digest_begin = lv_ho_snapshot_digest(r.ho);
    ser_begin = lv_ho_snapshot_ser_version(r.ho);
    sdv_begin = lv_ho_snapshot_digest_version(r.ho);
    CHECK_U32_EQ(ser_begin, 1u);
    CHECK_U32_EQ(sdv_begin, 1u);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 0u);
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.init_calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.init_calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.fini_calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.fini_calls), 0u);
    CHECK_U32_EQ(lv_host_count(r.h_old), 1u);
    CHECK_U32_EQ(lv_host_count(r.h_new), 1u);
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(r.h_new), TRI_LEGAL);

    /* 一次完整的交接（含 fence），服务请求全部只读：插件内部状态不变。 */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_READ, 0u), LV_OK);
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_fenced, sizeof st_fenced), 12u);
    CHECK_BYTES_NE(st_begin, st_fenced, 12u); /* fence 的治理效果真实存在 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_READ, 0u), LV_OK);

    /* abort：I-E 的判据 = 受治理状态面（3 x u32 规范小端）与 begin 快照逐字节相等。 */
    CHECK_ERR_EQ(lv_ho_abort(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;

        lv_ho_serving_pair(r.ho, &old_s, &new_s);
        CHECK_U32_EQ(old_s, 1u); /* 服务权回到旧实例 */
        CHECK_U32_EQ(new_s, 0u);
    }
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_after, sizeof st_after), 12u);
    CHECK_BYTES_EQ(st_begin, st_after, 12u);
    CHECK_U32_EQ(lv_ho_snapshot_bytes(r.ho, snap_after, sizeof snap_after), 12u);
    CHECK_BYTES_EQ(snap_begin, snap_after, 12u); /* 快照不被回写（I-E 的真实性） */
    CHECK_BYTES_EQ(st_begin, snap_after, 12u);   /* 当前面 == begin 快照面 */
    digest_after = lv_ho_snapshot_digest(r.ho);
    CHECK_TRUE(digest_after == digest_begin);
    CHECK_U32_EQ(lv_ho_snapshot_ser_version(r.ho), ser_begin);
    CHECK_U32_EQ(lv_ho_snapshot_digest_version(r.ho), sdv_begin);
    CHECK_TRI_EQ(lv_ho_safe_point(r.ho), TRI_UNDECIDABLE); /* ABORTED 无安全点语义 */

    /* 插件侧可观测状态与交接前一致（只读服务不改变任何插件状态）。 */
    expect_host_state(r.h_old, PLUGIN_READY);
    expect_host_state(r.h_new, PLUGIN_READY);
    CHECK_U32_EQ(lv_host_count(r.h_old), 1u);
    CHECK_U32_EQ(lv_host_count(r.h_new), 1u);
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(r.h_new), TRI_LEGAL);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 0u);
    CHECK_U32_EQ(lv_a64_load(&g_new_fx.kv), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.init_calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.init_calls), 1u);
    CHECK_U32_EQ(lv_a32_load(&g_old_fx.fini_calls), 0u);
    CHECK_U32_EQ(lv_a32_load(&g_new_fx.fini_calls), 0u);

    /* abort 后旧实例重新服务（写权恢复），新实例被丢弃（I-D 仍恰好一个）。 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 41u), LV_OK);
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 42u), E_NOT_READY);
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 41u);

    /* 新实例按 §8.9 B 的逆「卸载 v1」：fini 后可注销（语义明确）。 */
    CHECK_ERR_EQ(lv_host_fini(r.h_new, PLUGIN_ID), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(r.h_new, PLUGIN_ID), LV_OK);
    expect_host_absent(r.h_new);
    rig_free(&r);
}

/* 场景 3-B：I-E 的边界 —— 它只覆盖 handover 的 12 字节受治理状态面，
 * 不覆盖插件内部状态。DRAINING 期间允许的写（D-014）在 abort 后仍然保留：
 * 那不是「回滚失败」，而是 I-E 的设计边界（真实工作不回滚；插件若要状态回滚
 * 必须自备逆，G34 的 handover_class 动作尚无入口）。 */
static void test_abort_does_not_rollback_plugin_state(void)
{
    rig           r;
    unsigned char st_begin[12];
    unsigned char st_after[12];

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_begin, sizeof st_begin), 12u);

    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 778u), LV_OK); /* 在途任务的真实写 */
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 778u);

    CHECK_ERR_EQ(lv_ho_abort(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
    CHECK_U32_EQ(lv_ho_state_bytes(r.ho, st_after, sizeof st_after), 12u);
    CHECK_BYTES_EQ(st_begin, st_after, 12u);     /* handover 侧：规范字节等价（I-E 成立） */
    CHECK_U32_EQ(lv_a64_load(&g_old_fx.kv), 778u); /* 插件侧：写效果保留（边界，不是缺陷） */

    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    rig_free(&r);
}

/* ================================================================
 * 场景 4：桥（真实 CPython ops）在交接期间 retain/release
 * ================================================================ */

static void test_bridge_refcounts_during_handover(void)
{
    rig               r;
    lv_arena         *a_br;
    lv_bridge        *b;
    const lv_bridge_ops *py;
    lv_handle         h1;
    lv_handle         h2;
    uint64_t          released_before = 0u;
    uint64_t          released_after = 0u;
    uint32_t          live = 999u;
    int               py_init = 1;
    int               gil = 1;

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }
    a_br = lv_arena_create(BRIDGE_ARENA_BYTES);
    CHECK_TRUE(a_br != NULL);
    if (a_br == NULL) {
        rig_free(&r);
        return;
    }

    py = lv_bridge_python_ops();
    CHECK_TRUE(py != NULL);
    b = lv_bridge_create(a_br, HOST_CAP);
    CHECK_TRUE(b != NULL);
    CHECK_ERR_EQ(lv_bridge_register(b, py), LV_OK);
    CHECK_ERR_EQ(lv_bridge_attach(b, "python"), LV_OK);
    CHECK_U32_EQ(lv_bridge_count(b), 1u);
    CHECK_TRUE(lv_bridge_lang_at(b, 0u) != NULL);
    CHECK_TRUE(strcmp(lv_bridge_lang_at(b, 0u), "python") == 0);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);

    CHECK_ERR_EQ(lv_pybridge__released_count(&released_before), LV_OK);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);

    h1.pool_epoch = 1u;
    h1.resource_id = 1u;
    h1.gen = 1u;
    h1.type = 0u;
    h2.pool_epoch = 1u;
    h2.resource_id = 2u;
    h2.gen = 1u;
    h2.type = 0u;

    /* 交接进行到 DRAINING：一个已绑定任务在途。 */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINING);

    /* 任务 A：retain -> 服务 -> release，全程在 DRAINING 内（桥与 handover 交错）。 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py->refcount(&h1), 1u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 1u);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 51u), LV_OK);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), LV_OK);
    CHECK_U32_EQ(py->refcount(&h1), 0u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released_after), LV_OK);
    CHECK_TRUE(released_after == released_before + 1u);

    /* 不重复释放：第二次 out 没有记账可还，桥拒绝且不触达语言侧。 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h1), E_NOT_READY);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released_after), LV_OK);
    CHECK_TRUE(released_after == released_before + 1u);

    /* 任务 B：DRAINING 内 retain，引用跨过 DRAINED -> FENCED -> abort 才归还。 */
    CHECK_ERR_EQ(lv_bridge_transfer_in(b, "python", &h2), LV_OK);
    CHECK_U32_EQ(py->refcount(&h2), 1u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 1u);

    /* 有未归还引用时 detach 必须被拒（不静默丢弃 / 不泄漏）。 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), E_NOT_READY);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL); /* 仍 attached 且载体完好 */

    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_DRAINED);
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_FENCED);
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_READ, 0u), LV_OK);

    /* abort 打断交接：桥记账与 handover 记账相互独立，不得因此泄漏。 */
    CHECK_ERR_EQ(lv_ho_abort(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);
    CHECK_U32_EQ(py->refcount(&h2), 1u);
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h2), LV_OK);
    CHECK_U32_EQ(py->refcount(&h2), 0u);
    CHECK_ERR_EQ(lv_pybridge__live_refs(&live), LV_OK);
    CHECK_U32_EQ(live, 0u);
    CHECK_ERR_EQ(lv_pybridge__released_count(&released_after), LV_OK);
    CHECK_TRUE(released_after == released_before + 2u); /* 两个句柄各归零一次 */

    /* 全部归还后 detach 成功：语言侧 detach 自己再验一次「引用归零」（G72 的补强）。 */
    CHECK_ERR_EQ(lv_bridge_detach(b, "python"), LV_OK);
    CHECK_TRI_EQ(lv_bridge_check_constraints(b, "python"), TRI_LEGAL);
    CHECK_ERR_EQ(lv_pybridge__py_state(&py_init, &gil), LV_OK);
    CHECK_U32_EQ((uint32_t)py_init, 0u); /* 解释器已收尾 */
    CHECK_ERR_EQ(lv_bridge_transfer_out(b, "python", &h2), E_NOT_READY); /* detach 后不再搬运 */

    /* handover 侧：abort 后旧实例重新服务，桥已正常收尾，两层都回到一致状态。 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_READ, 0u), LV_OK);
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    lv_arena_destroy(a_br);
    rig_free(&r);
}

/* ================================================================
 * 场景 5：交接完成后旧实例 unregister —— 被拒（未 fini）或成功（已 fini）
 * ================================================================ */

static void test_unregister_after_handover(void)
{
    rig r;

    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }

    /* 前段：提交前旧实例仍 READY，未 fini 就 unregister 一律被拒。 */
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_fence(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_commit(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_COMMITTED);

    CHECK_ERR_EQ(lv_host_unregister(r.h_old, PLUGIN_ID), E_NOT_READY); /* 未 fini */
    CHECK_U32_EQ(lv_host_count(r.h_old), 1u);
    expect_host_state(r.h_old, PLUGIN_READY);

    /* I-F：提交后销毁旧实例恰好一次。 */
    CHECK_ERR_EQ(lv_ho_destroy_old(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_destroy_old(r.ho), E_DESTROYED);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 61u), E_NOT_READY); /* 已不是服务者 */
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), E_DESTROYED);                  /* I-G：写权永久终止 */
    CHECK_ERR_EQ(svc_serve(&r.svc, "new", OP_WRITE, 62u), LV_OK);       /* 新实例继续服务 */

    /* fini 后 unregister 成功：旧槽位离开宿主（先 fini 是逆义务，不是可绕过项）。 */
    CHECK_ERR_EQ(lv_host_fini(r.h_old, PLUGIN_ID), LV_OK);
    expect_host_state(r.h_old, PLUGIN_REGISTERED);
    CHECK_ERR_EQ(lv_host_unregister(r.h_old, PLUGIN_ID), LV_OK);
    expect_host_absent(r.h_old);
    CHECK_U32_EQ(lv_host_count(r.h_old), 0u);
    CHECK_ERR_EQ(lv_host_call(r.h_old, PLUGIN_ID, OP_READ, 0u), E_STALE_HANDLE);
    CHECK_TRI_EQ(lv_host_consistency(r.h_old), TRI_LEGAL);

    /* 新实例按同一规则收尾（交接完成后宿主状态语义与普通宿主完全一致）。 */
    CHECK_ERR_EQ(lv_host_fini(r.h_new, PLUGIN_ID), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(r.h_new, PLUGIN_ID), LV_OK);
    expect_host_absent(r.h_new);
    CHECK_U32_EQ(lv_host_count(r.h_new), 0u);
    CHECK_ERR_EQ(lv_host_call(r.h_new, PLUGIN_ID, OP_READ, 0u), E_STALE_HANDLE);
    rig_free(&r);

    /* 后段：abort 之后新实例被丢弃，收尾同样「先 fini 再 unregister」。 */
    if (!rig_make(&r)) {
        rig_free(&r);
        return;
    }
    CHECK_ERR_EQ(lv_ho_enter(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_ho_drain(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_abort(r.ho), LV_OK);
    CHECK_PHASE_EQ(lv_ho_phase_of(r.ho), HO_PHASE_ABORTED);

    CHECK_ERR_EQ(lv_host_unregister(r.h_new, PLUGIN_ID), E_NOT_READY); /* 未 fini */
    CHECK_U32_EQ(lv_host_count(r.h_new), 1u);
    CHECK_ERR_EQ(lv_host_fini(r.h_new, PLUGIN_ID), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(r.h_new, PLUGIN_ID), LV_OK);
    expect_host_absent(r.h_new);

    /* 旧实例在 ABORTED 后重新服务，且仍是 READY（交接不改宿主生命周期）。 */
    CHECK_U32_EQ(lv_ho_serving(r.ho), 1u);
    expect_host_state(r.h_old, PLUGIN_READY);
    CHECK_ERR_EQ(svc_serve(&r.svc, "old", OP_WRITE, 63u), LV_OK);
    CHECK_ERR_EQ(lv_ho_old_write(r.ho), LV_OK);
    CHECK_ERR_EQ(lv_ho_leave(r.ho, "old"), LV_OK);
    CHECK_ERR_EQ(lv_host_fini(r.h_old, PLUGIN_ID), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(r.h_old, PLUGIN_ID), LV_OK);
    expect_host_absent(r.h_old);
    rig_free(&r);
}

/* ================================================================ main */

int main(void)
{
    /* 单线程场景在前；真实 CPython 桥的场景 4 放最后（解释器 attach/detach 是
     * 进程级单例，收尾干净后不再需要它）。 */
    test_plugin_serves_during_handover();
    test_fence_switches_single_server();
    test_abort_restores_plugin_surface();
    test_abort_does_not_rollback_plugin_state();
    test_unregister_after_handover();
    test_bridge_refcounts_during_handover();

    (void)printf("unit test_integration_handover: %u checks, %u failed\n",
                 g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
