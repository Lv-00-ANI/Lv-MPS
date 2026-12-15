/* tests/unit/test_handover.c -- B5-a 交接三阶段单元测试
 * （规格 §8.1-§8.5 / §8.9 / §8.11 / §14.3；裁定 D-013 / D-014）
 *
 * 覆盖：
 *   - 17 个接口函数逐一（begin/enter/leave/drain/old_write/safe_point/
 *     note_pending_write/note_background/fence/commit/abort/destroy_old/
 *     4 观测/2 名称）
 *   - 6 相位 x 操作矩阵（INIT/DRAINING/DRAINED/FENCED/COMMITTED/ABORTED）
 *   - 四条不变量判据：
 *       I-D serving 恒为 1 且永不 2；fence 外无服务者转移（enter new 被拒）
 *       I-E abort 后规范字节等价（begin 快照 vs abort 后状态）+ 快照覆盖 + 记账不清空
 *       I-F 提交前 destroy_old 一律 E_NOT_READY；提交后才允许
 *       I-G DRAINED 之后 old_write 一律 E_DRAINING；DRAINING 中仍可写（D-014）
 *   - 安全移交点三条载体：在途 / 待写缓冲 / 后台任务；任一条非零 -> PROBLEM
 *   - DRAINING -> DRAINED 的进入条件：三条记账全为 0（逐个归零触发）
 *   - 边界与错误码：NULL、非法 class、槽位名边界、非法 who、重复调用
 *   - 热路径零分配：begin 之后 arena 用量不变
 *
 * 内部诊断面（见 src/meta/handover.c 末尾；B1 先例：测试以 extern 声明使用，
 * 不是 ABI 面）。用它把 I-E 的「规范字节等价」变成可执行判据。
 * lv_ho_class_of 已在 handover.h 的观测面中（F7 裁定），不在此 extern 列表里。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include "kernel/sync.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* T4 新增内部诊断点：I-D 的无锁单次读（不是公共头的一部分，测试以 extern 使用）。 */
extern void        lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out,
                                      uint32_t *new_out);
extern size_t      lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern size_t      lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern uint64_t    lv_ho_snapshot_digest(const lv_ho *h);
extern uint16_t    lv_ho_snapshot_ser_version(const lv_ho *h);
extern uint16_t    lv_ho_snapshot_digest_version(const lv_ho *h);
extern uint32_t    lv_ho_pending_writes(const lv_ho *h);
extern uint32_t    lv_ho_background_tasks(const lv_ho *h);
extern const char *lv_ho_slot_name(const lv_ho *h);

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                          #cond);                                            \
        }                                                                    \
    } while (0)

#define CHECK_ERR(expr, want)                                                \
    do {                                                                     \
        lv_err got_ = (expr);                                                \
        g_checks++;                                                          \
        if (got_ != (want)) {                                                \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s -> %s, want %s\n",          \
                          __FILE__, __LINE__, #expr, lv_err_name(got_),       \
                          lv_err_name(want));                                 \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------------ 工具 */

static const char *const SLOT = "slot.demo";

/* 独立重算摘要（I-E 要求摘要算法版本化；用与实现同版本的 FNV-1a 64 复核，
 * 不是复用实现里的函数）。 */
static uint64_t fnv1a64(const unsigned char *data, size_t len)
{
    uint64_t h = 14695981039346656037ULL;
    size_t   i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static lv_arena *mk_arena(void)
{
    lv_arena *a = lv_arena_create(65536u);

    CHECK(a != NULL);
    return a;
}

static lv_ho *mk_ho(lv_arena *a, lv_ho_class cls)
{
    lv_ho *h = NULL;

    if (a == NULL) {
        CHECK(false);
        return NULL;
    }
    CHECK_ERR(lv_ho_begin(a, SLOT, cls, &h), LV_OK);
    CHECK(h != NULL);
    return h;
}

static lv_ho *mk_ho_slot(lv_arena *a, const char *slot, lv_ho_class cls)
{
    lv_ho *h = NULL;

    if (a == NULL) {
        CHECK(false);
        return NULL;
    }
    CHECK_ERR(lv_ho_begin(a, slot, cls, &h), LV_OK);
    CHECK(h != NULL);
    return h;
}

/* 声明排空；相位可能是 DRAINING（有未完成项）或 DRAINED（三条已归零） */
static bool goto_drain_declared(lv_ho *h)
{
    lv_err e = lv_ho_drain(h);

    CHECK(e == LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING
          || lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    return e == LV_OK;
}

/* 干净对象（三条记账全零）声明排空：立即 DRAINED */
static bool goto_drained(lv_ho *h)
{
    if (!goto_drain_declared(h)) {
        return false;
    }
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    return lv_ho_phase_of(h) == HO_PHASE_DRAINED;
}

/* 带一笔在途请求声明排空：DRAINING（在途归零后自动 DRAINED） */
static bool goto_draining_busy(lv_ho *h)
{
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    if (!goto_drain_declared(h)) {
        return false;
    }
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
    return lv_ho_phase_of(h) == HO_PHASE_DRAINING;
}

static bool goto_fenced(lv_ho *h)
{
    if (!goto_drain_declared(h)) {
        return false;
    }
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_FENCED);
    return lv_ho_phase_of(h) == HO_PHASE_FENCED;
}

static bool goto_committed(lv_ho *h)
{
    if (!goto_fenced(h)) {
        return false;
    }
    CHECK_ERR(lv_ho_commit(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_COMMITTED);
    return lv_ho_phase_of(h) == HO_PHASE_COMMITTED;
}

static bool goto_aborted(lv_ho *h)
{
    CHECK_ERR(lv_ho_abort(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
    return lv_ho_phase_of(h) == HO_PHASE_ABORTED;
}

/* 规范字节（I-E 状态面：old_serving / new_serving / old_alive，小端） */
static void expect_canon(unsigned char out[12], uint32_t old_s, uint32_t new_s,
                         uint32_t old_alive)
{
    uint32_t v[3];
    size_t   i;
    size_t   j;

    v[0] = old_s;
    v[1] = new_s;
    v[2] = old_alive;
    for (i = 0u; i < 3u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            out[i * 4u + j] = (unsigned char)((v[i] >> (8u * j)) & 0xFFu);
        }
    }
}

/* ------------------------------------------------------------------ 名称表 */

static void test_names(void)
{
    static const char *const phases[] = { "INIT", "DRAINING", "DRAINED",
                                          "FENCED", "COMMITTED", "ABORTED" };
    static const lv_ho_phase phase_vals[] = {
        HO_PHASE_INIT, HO_PHASE_DRAINING, HO_PHASE_DRAINED,
        HO_PHASE_FENCED, HO_PHASE_COMMITTED, HO_PHASE_ABORTED
    };
    static const char *const classes[] = { "STATELESS", "SERIALIZABLE", "REINIT_ONLY" };
    static const lv_ho_class class_vals[] = {
        HO_STATELESS, HO_SERIALIZABLE, HO_REINIT_ONLY
    };
    size_t i;

    for (i = 0u; i < 6u; ++i) {
        CHECK(strcmp(lv_ho_phase_name(phase_vals[i]), phases[i]) == 0);
    }
    CHECK(strcmp(lv_ho_phase_name(HO_PHASE__COUNT), "INVALID_PHASE") == 0);
    CHECK(strcmp(lv_ho_phase_name((lv_ho_phase)99), "INVALID_PHASE") == 0);

    for (i = 0u; i < 3u; ++i) {
        CHECK(strcmp(lv_ho_class_name(class_vals[i]), classes[i]) == 0);
    }
    CHECK(strcmp(lv_ho_class_name(HO_CLASS__COUNT), "INVALID_CLASS") == 0);
    CHECK(strcmp(lv_ho_class_name((lv_ho_class)99), "INVALID_CLASS") == 0);
}

/* ------------------------------------------------------------------ 阶段 1 */

static void test_begin_validation(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = (lv_ho *)(uintptr_t)1u;
    char      slot63[64];
    char      slot64[65];
    size_t    i;

    if (a == NULL) {
        return;
    }

    /* 入参非法：不崩溃、不写可用对象 */
    CHECK_ERR(lv_ho_begin(NULL, SLOT, HO_STATELESS, &h), E_INTERNAL);
    CHECK(h == NULL);
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(a, NULL, HO_STATELESS, &h), E_INTERNAL);
    CHECK(h == NULL);
    CHECK_ERR(lv_ho_begin(a, SLOT, HO_STATELESS, NULL), E_INTERNAL);

    /* class 闭集外 */
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(a, SLOT, (lv_ho_class)HO_CLASS__COUNT, &h), E_INTERNAL);
    CHECK(h == NULL);
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(a, SLOT, (lv_ho_class)99, &h), E_INTERNAL);
    CHECK(h == NULL);

    /* 槽位名：空串拒绝；63 字节可入；64 字节拒绝（定长缓冲上界；语法规格未定义） */
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(a, "", HO_STATELESS, &h), E_INTERNAL);
    CHECK(h == NULL);
    for (i = 0u; i < 63u; ++i) {
        slot63[i] = 'a';
    }
    slot63[63] = '\0';
    for (i = 0u; i < 64u; ++i) {
        slot64[i] = 'b';
    }
    slot64[64] = '\0';
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(a, slot64, HO_STATELESS, &h), E_INTERNAL);
    CHECK(h == NULL);
    h = NULL;
    CHECK_ERR(lv_ho_begin(a, slot63, HO_STATELESS, &h), LV_OK);
    CHECK(h != NULL);

    /* 不发明字符集约束：大小写/空格/标点都接受（规格未定义槽位名语法） */
    h = mk_ho_slot(a, "Slot With Space.v1", HO_STATELESS);
    CHECK(h != NULL);
    h = mk_ho_slot(a, "slot/with/slash", HO_REINIT_ONLY);
    CHECK(h != NULL);

    lv_arena_destroy(a);
}

static void test_begin_state_and_classes(void)
{
    lv_arena *a = mk_arena();
    static const lv_ho_class classes[] = {
        HO_STATELESS, HO_SERIALIZABLE, HO_REINIT_ONLY
    };
    size_t i;

    if (a == NULL) {
        return;
    }

    for (i = 0u; i < 3u; ++i) {
        lv_ho *h = mk_ho(a, classes[i]);

        CHECK(h != NULL);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_INIT);
        CHECK(lv_ho_serving(h) == 1u);   /* I-D：开始前旧实例是唯一服务者 */
        CHECK(lv_ho_inflight(h) == 0u);
        CHECK(lv_ho_pending_writes(h) == 0u);
        CHECK(lv_ho_background_tasks(h) == 0u);
        CHECK(lv_ho_class_of(h) == classes[i]); /* 运行时形态被记录 */
    }

    lv_arena_destroy(a);
}

static void test_begin_arena_exhausted(void)
{
    /* 容量不足以放下对象：E_ARENA_FULL，且不留下半初始化对象 */
    lv_arena *tiny = lv_arena_create(8u);
    lv_ho    *h;

    CHECK(tiny != NULL);
    if (tiny == NULL) {
        return;
    }
    h = (lv_ho *)(uintptr_t)1u;
    CHECK_ERR(lv_ho_begin(tiny, SLOT, HO_SERIALIZABLE, &h), E_ARENA_FULL);
    CHECK(h == NULL);
    lv_arena_destroy(tiny);
}

/* ------------------------------------------------------------------ 观测 */

static void test_null_object_observation(void)
{
    unsigned char buf[12];

    CHECK(lv_ho_serving(NULL) == 0u);
    CHECK(lv_ho_inflight(NULL) == 0u);
    CHECK(lv_ho_phase_of(NULL) == HO_PHASE__COUNT);
    CHECK(lv_ho_safe_point(NULL) == TRI_UNDECIDABLE);

    CHECK_ERR(lv_ho_enter(NULL, "old"), E_INTERNAL);
    CHECK_ERR(lv_ho_leave(NULL, "old"), E_INTERNAL);
    CHECK_ERR(lv_ho_drain(NULL), E_INTERNAL);
    CHECK_ERR(lv_ho_old_write(NULL), E_INTERNAL);
    CHECK_ERR(lv_ho_note_pending_write(NULL, 1u), E_INTERNAL);
    CHECK_ERR(lv_ho_note_background(NULL, 1u), E_INTERNAL);
    CHECK_ERR(lv_ho_fence(NULL), E_INTERNAL);
    CHECK_ERR(lv_ho_commit(NULL), E_INTERNAL);
    CHECK_ERR(lv_ho_abort(NULL), E_INTERNAL);
    CHECK_ERR(lv_ho_destroy_old(NULL), E_INTERNAL);

    /* 诊断面 */
    CHECK(lv_ho_state_bytes(NULL, buf, sizeof buf) == 0u);
    CHECK(lv_ho_snapshot_bytes(NULL, buf, sizeof buf) == 0u);
    CHECK(lv_ho_snapshot_digest(NULL) == 0u);
    CHECK(lv_ho_snapshot_ser_version(NULL) == 0u);
    CHECK(lv_ho_snapshot_digest_version(NULL) == 0u);
    CHECK(lv_ho_pending_writes(NULL) == 0u);
    CHECK(lv_ho_background_tasks(NULL) == 0u);
    CHECK(lv_ho_class_of(NULL) == HO_CLASS__COUNT);
}

/* ------------------------------------------------------------------ 请求记账矩阵 */

static void test_enter_leave_init(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* INIT：旧实例服务，可接请求；新实例还没有接过请求（fence 是唯一转移点） */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK(lv_ho_inflight(h) == 1u);
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK_ERR(lv_ho_leave(h, "new"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK_ERR(lv_ho_leave(h, "old"), E_NOT_READY); /* 不静默下溢 */

    lv_arena_destroy(a);
}

static void test_enter_leave_draining_drained(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 先有一笔在途，再声明排空：DRAINING 只允许把在途结算完，不接新请求；
     * 旧实例的在途任务仍可写（D-014：否则排空永远无法完成）。 */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK(goto_drain_declared(h));
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY);
    CHECK(lv_ho_inflight(h) == 1u);
    CHECK_ERR(lv_ho_old_write(h), LV_OK); /* DRAINING 中在途任务可写 */
    CHECK_ERR(lv_ho_leave(h, "new"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_inflight(h) == 0u);
    /* 最后一个在途归零 -> 自动进入 DRAINED */
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    CHECK_ERR(lv_ho_leave(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY);

    lv_arena_destroy(a);
}

static void test_enter_leave_fenced_committed(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);
    lv_ho    *c;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* FENCED：新实例服务，旧实例只读 */
    CHECK(goto_fenced(h));
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "new"), LV_OK);
    CHECK(lv_ho_inflight(h) == 1u);
    CHECK_ERR(lv_ho_leave(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "new"), LV_OK);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK_ERR(lv_ho_leave(h, "new"), E_NOT_READY);

    /* COMMITTED：仍是新实例服务 */
    c = mk_ho(a, HO_STATELESS);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_enter(c, "old"), E_NOT_READY);
        CHECK_ERR(lv_ho_enter(c, "new"), LV_OK);
        CHECK_ERR(lv_ho_leave(c, "new"), LV_OK);
        CHECK_ERR(lv_ho_leave(c, "old"), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

static void test_enter_leave_aborted(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);
    lv_ho    *settle;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* abort 后旧实例重新服务：旧实例可 enter/leave，新实例被丢弃 */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK(goto_drain_declared(h));
    CHECK(goto_aborted(h));
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_inflight(h) == 1u); /* abort 不清空在途记账 */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "new"), E_NOT_READY);

    /* abort 丢弃新实例但不清除其真实在途请求：调用方须结算到零 */
    settle = mk_ho(a, HO_REINIT_ONLY);
    CHECK(settle != NULL);
    if (settle != NULL) {
        CHECK(goto_fenced(settle));
        CHECK_ERR(lv_ho_enter(settle, "new"), LV_OK);
        CHECK_ERR(lv_ho_abort(settle), LV_OK);
        CHECK(lv_ho_inflight(settle) == 1u);
        CHECK_ERR(lv_ho_leave(settle, "new"), LV_OK);
        CHECK(lv_ho_inflight(settle) == 0u);
        CHECK_ERR(lv_ho_leave(settle, "new"), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

static void test_invalid_who(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 接口契约：非法 who（含空指针）-> E_NOT_READY；大小写敏感 */
    CHECK_ERR(lv_ho_enter(h, NULL), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, ""), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "OLD"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "Old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "new "), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "x"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, NULL), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, ""), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "OLD"), E_NOT_READY);
    CHECK_ERR(lv_ho_leave(h, "x"), E_NOT_READY);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK(lv_ho_serving(h) == 1u);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 阶段机 */

static void test_drain_matrix(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *f;
    lv_ho    *c;
    lv_ho    *ab;

    if (a == NULL) {
        return;
    }

    /* 干净对象：drain 立即 DRAINED（三条记账本已归零）；重复 drain 拒绝 */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_drain(h), E_NOT_READY);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    }

    /* 已有在途请求：DRAINING；归零后 DRAINED */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK(goto_draining_busy(h));
        CHECK(lv_ho_inflight(h) == 1u);
        CHECK(lv_ho_safe_point(h) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
    }

    /* 其他相位 drain 一律拒绝 */
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_drain(f), E_NOT_READY);
    }
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_drain(c), E_NOT_READY);
    }
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_drain(ab), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

/* DRAINING -> DRAINED 的进入条件：三条记账全为 0，逐个归零触发 */
static void test_drained_transition_triggers(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;

    if (a == NULL) {
        return;
    }

    /* 1) 声明时本已归零：立即 DRAINED */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    }

    /* 2) 在途归零触发 */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK(goto_draining_busy(h));
        CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    }

    /* 3) 待写缓冲归零触发 */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK_ERR(lv_ho_note_pending_write(h, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    }

    /* 4) 后台任务归零触发 */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK_ERR(lv_ho_note_background(h, 2u), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_background(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    }

    /* 5) 三条同时非零：必须全部归零才 DRAINED */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
        CHECK_ERR(lv_ho_note_pending_write(h, 1u), LV_OK);
        CHECK_ERR(lv_ho_note_background(h, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_background(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
    }

    lv_arena_destroy(a);
}

static void test_old_write_matrix(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *d;
    lv_ho    *dr;
    lv_ho    *f;
    lv_ho    *c;
    lv_ho    *cd;
    lv_ho    *ab;

    if (a == NULL) {
        return;
    }

    /* INIT：旧实例完整可写 */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_old_write(h), LV_OK);
    }

    /* DRAINING：在途任务仍可写（D-014 / §8.2）；归零进入 DRAINED 后拒写（I-G） */
    d = mk_ho(a, HO_SERIALIZABLE);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK(goto_draining_busy(d));
        CHECK_ERR(lv_ho_old_write(d), LV_OK);
        CHECK_ERR(lv_ho_leave(d, "old"), LV_OK);
        CHECK(lv_ho_phase_of(d) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_old_write(d), E_DRAINING);
    }

    /* DRAINED 直接（声明时已归零） */
    dr = mk_ho(a, HO_SERIALIZABLE);
    CHECK(dr != NULL);
    if (dr != NULL) {
        CHECK(goto_drained(dr));
        CHECK_ERR(lv_ho_old_write(dr), E_DRAINING);
    }

    /* FENCED：旧实例只读（§8.2 / A.6 #5） */
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_old_write(f), E_DRAINING);
    }

    /* COMMITTED 起：旧实例可销毁，写权终止 -> E_DESTROYED（含销毁前后） */
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_old_write(c), E_DESTROYED);
    }
    cd = mk_ho(a, HO_SERIALIZABLE);
    CHECK(cd != NULL);
    if (cd != NULL) {
        CHECK(goto_committed(cd));
        CHECK_ERR(lv_ho_destroy_old(cd), LV_OK);
        CHECK_ERR(lv_ho_old_write(cd), E_DESTROYED);
    }

    /* ABORTED：旧实例重新服务，写恢复 */
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_old_write(ab), LV_OK);
    }

    lv_arena_destroy(a);
}

static void test_note_pending_write(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);
    lv_ho    *dr;
    lv_ho    *f;
    lv_ho    *c;
    lv_ho    *cd;
    lv_ho    *ab;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 记账 = 当前值（绝对值），不是增量：否则「无待写缓冲」不可达 */
    CHECK_ERR(lv_ho_note_pending_write(h, 3u), LV_OK);
    CHECK(lv_ho_pending_writes(h) == 3u);
    CHECK_ERR(lv_ho_note_pending_write(h, 2u), LV_OK);
    CHECK(lv_ho_pending_writes(h) == 2u);
    CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
    CHECK(lv_ho_pending_writes(h) == 0u);

    /* DRAINING 可改；归零后 DRAINED；DRAINED 起拒绝（延迟写入陷阱） */
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK_ERR(lv_ho_note_pending_write(h, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_pending_write(h, 2u), LV_OK); /* DRAINING 中更新 */
        CHECK(lv_ho_pending_writes(h) == 2u);
        CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_note_pending_write(h, 1u), E_DRAINING);
        CHECK(lv_ho_pending_writes(h) == 0u);
    }

    /* 相位限制（DRAINED/FENCED -> E_DRAINING；COMMITTED 起 -> E_DESTROYED；ABORTED -> E_NOT_READY） */
    dr = mk_ho(a, HO_SERIALIZABLE);
    CHECK(dr != NULL);
    if (dr != NULL) {
        CHECK(goto_drained(dr));
        CHECK_ERR(lv_ho_note_pending_write(dr, 1u), E_DRAINING);
    }
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_note_pending_write(f, 1u), E_DRAINING);
    }
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_note_pending_write(c, 1u), E_DESTROYED);
    }
    cd = mk_ho(a, HO_SERIALIZABLE);
    CHECK(cd != NULL);
    if (cd != NULL) {
        CHECK(goto_committed(cd));
        CHECK_ERR(lv_ho_destroy_old(cd), LV_OK);
        CHECK_ERR(lv_ho_note_pending_write(cd, 1u), E_DESTROYED);
    }
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_note_pending_write(ab, 1u), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

static void test_note_background(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);
    lv_ho    *dr;
    lv_ho    *f;
    lv_ho    *c;
    lv_ho    *cd;
    lv_ho    *ab;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 与 pending 同形态：绝对值记账；与 pending 分账 */
    CHECK_ERR(lv_ho_note_background(h, 2u), LV_OK);
    CHECK(lv_ho_background_tasks(h) == 2u);
    CHECK(lv_ho_pending_writes(h) == 0u); /* 不串账 */
    CHECK_ERR(lv_ho_note_background(h, 1u), LV_OK);
    CHECK(lv_ho_background_tasks(h) == 1u);
    CHECK_ERR(lv_ho_note_background(h, 0u), LV_OK);
    CHECK(lv_ho_background_tasks(h) == 0u);

    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK_ERR(lv_ho_note_background(h, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_background(h, 0u), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_note_background(h, 1u), E_DRAINING);
        CHECK(lv_ho_background_tasks(h) == 0u);
    }

    dr = mk_ho(a, HO_SERIALIZABLE);
    CHECK(dr != NULL);
    if (dr != NULL) {
        CHECK(goto_drained(dr));
        CHECK_ERR(lv_ho_note_background(dr, 1u), E_DRAINING);
    }
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_note_background(f, 1u), E_DRAINING);
    }
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_note_background(c, 1u), E_DESTROYED);
    }
    cd = mk_ho(a, HO_SERIALIZABLE);
    CHECK(cd != NULL);
    if (cd != NULL) {
        CHECK(goto_committed(cd));
        CHECK_ERR(lv_ho_destroy_old(cd), LV_OK);
        CHECK_ERR(lv_ho_note_background(cd, 1u), E_DESTROYED);
    }
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_note_background(ab, 1u), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 安全移交点 / fence */

static void test_safe_point_matrix(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *i;
    lv_ho    *p;
    lv_ho    *g;
    lv_ho    *b;
    lv_ho    *f;
    lv_ho    *c;
    lv_ho    *ab;

    if (a == NULL) {
        return;
    }

    /* 还没排空：判不了（不是「安全」） */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK(lv_ho_safe_point(h) == TRI_UNDECIDABLE);
    }

    /* 排空完成（三条归零）：LEGAL */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK(goto_drained(h));
        CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
    }

    /* 有在途请求：PROBLEM */
    i = mk_ho(a, HO_SERIALIZABLE);
    CHECK(i != NULL);
    if (i != NULL) {
        CHECK(goto_draining_busy(i));
        CHECK(lv_ho_safe_point(i) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_leave(i, "old"), LV_OK);
        CHECK(lv_ho_phase_of(i) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(i) == TRI_LEGAL);
    }

    /* 在途归零但有【待写缓冲】：PROBLEM（「一段时间没写」不是判据，§8.5） */
    p = mk_ho(a, HO_SERIALIZABLE);
    CHECK(p != NULL);
    if (p != NULL) {
        CHECK_ERR(lv_ho_note_pending_write(p, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(p), LV_OK);
        CHECK(lv_ho_phase_of(p) == HO_PHASE_DRAINING);
        CHECK(lv_ho_inflight(p) == 0u);
        CHECK(lv_ho_safe_point(p) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_note_pending_write(p, 0u), LV_OK);
        CHECK(lv_ho_phase_of(p) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(p) == TRI_LEGAL);
    }

    /* 在途/缓冲都归零但有【后台任务】：PROBLEM（D-013 第三条） */
    g = mk_ho(a, HO_SERIALIZABLE);
    CHECK(g != NULL);
    if (g != NULL) {
        CHECK_ERR(lv_ho_note_background(g, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(g), LV_OK);
        CHECK(lv_ho_phase_of(g) == HO_PHASE_DRAINING);
        CHECK(lv_ho_inflight(g) == 0u);
        CHECK(lv_ho_pending_writes(g) == 0u);
        CHECK(lv_ho_safe_point(g) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_note_background(g, 0u), LV_OK);
        CHECK(lv_ho_phase_of(g) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(g) == TRI_LEGAL);
    }

    /* 三条同时非零：逐条清零，最后一条清零才 LEGAL */
    b = mk_ho(a, HO_SERIALIZABLE);
    CHECK(b != NULL);
    if (b != NULL) {
        CHECK_ERR(lv_ho_enter(b, "old"), LV_OK);
        CHECK_ERR(lv_ho_note_pending_write(b, 2u), LV_OK);
        CHECK_ERR(lv_ho_note_background(b, 3u), LV_OK);
        CHECK_ERR(lv_ho_drain(b), LV_OK);
        CHECK(lv_ho_phase_of(b) == HO_PHASE_DRAINING);
        CHECK(lv_ho_safe_point(b) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_note_background(b, 0u), LV_OK);
        CHECK(lv_ho_safe_point(b) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_note_pending_write(b, 0u), LV_OK);
        CHECK(lv_ho_safe_point(b) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_leave(b, "old"), LV_OK);
        CHECK(lv_ho_phase_of(b) == HO_PHASE_DRAINED);
        CHECK(lv_ho_safe_point(b) == TRI_LEGAL);
    }

    /* 相位不对：UNDECIDABLE（不是 PROBLEM —— 没有明确违反，只是问题不适用） */
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK(lv_ho_safe_point(f) == TRI_UNDECIDABLE);
    }
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK(lv_ho_safe_point(c) == TRI_UNDECIDABLE);
    }
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK(lv_ho_safe_point(ab) == TRI_UNDECIDABLE);
    }

    lv_arena_destroy(a);
}

static void test_fence_gates(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *i;
    lv_ho    *p;
    lv_ho    *g;
    lv_ho    *f;

    if (a == NULL) {
        return;
    }

    /* 没排空不能 fence */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_fence(h), E_NOT_READY);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_INIT);
    }

    /* 在途未归零不能 fence；归零后自动 DRAINED，可以 fence */
    i = mk_ho(a, HO_SERIALIZABLE);
    CHECK(i != NULL);
    if (i != NULL) {
        CHECK(goto_draining_busy(i));
        CHECK(lv_ho_safe_point(i) == TRI_PROBLEM);
        CHECK_ERR(lv_ho_fence(i), E_NOT_READY);
        CHECK(lv_ho_phase_of(i) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_leave(i, "old"), LV_OK);
        CHECK(lv_ho_phase_of(i) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_fence(i), LV_OK);
        CHECK(lv_ho_phase_of(i) == HO_PHASE_FENCED);
        CHECK(lv_ho_serving(i) == 1u);
    }

    /* 有待写缓冲不能 fence；清零后可以 */
    p = mk_ho(a, HO_SERIALIZABLE);
    CHECK(p != NULL);
    if (p != NULL) {
        CHECK_ERR(lv_ho_note_pending_write(p, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(p), LV_OK);
        CHECK_ERR(lv_ho_fence(p), E_NOT_READY);
        CHECK(lv_ho_phase_of(p) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_pending_write(p, 0u), LV_OK);
        CHECK(lv_ho_phase_of(p) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_fence(p), LV_OK);
    }

    /* 有后台任务不能 fence；清零后可以（D-013 的直接防线） */
    g = mk_ho(a, HO_SERIALIZABLE);
    CHECK(g != NULL);
    if (g != NULL) {
        CHECK_ERR(lv_ho_note_background(g, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(g), LV_OK);
        CHECK_ERR(lv_ho_fence(g), E_NOT_READY);
        CHECK(lv_ho_phase_of(g) == HO_PHASE_DRAINING);
        CHECK_ERR(lv_ho_note_background(g, 0u), LV_OK);
        CHECK(lv_ho_phase_of(g) == HO_PHASE_DRAINED);
        CHECK_ERR(lv_ho_fence(g), LV_OK);
    }

    /* 重复 fence / 其他相位 fence 一律拒绝 */
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_fence(f), E_NOT_READY);
        CHECK(lv_ho_phase_of(f) == HO_PHASE_FENCED);
    }
    h = mk_ho(a, HO_SERIALIZABLE);
    if (h != NULL) {
        CHECK(goto_committed(h));
        CHECK_ERR(lv_ho_fence(h), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

static void test_fence_transfers_service(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_STATELESS);

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* fence 前：只有 old 能接请求，new 被拒（fence 是唯一转移点） */
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_serving(h) == 1u);

    /* fence 后：只有 new 能接请求，old 被拒 */
    CHECK(goto_drained(h));
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    CHECK(lv_ho_serving(h) == 1u); /* 切换前后都恰有一个服务者 */
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);
    CHECK_ERR(lv_ho_enter(h, "new"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "new"), LV_OK);
    CHECK(lv_ho_serving(h) == 1u);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 阶段 3 */

static void test_commit_matrix(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *d;
    lv_ho    *f;
    lv_ho    *ab;

    if (a == NULL) {
        return;
    }

    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_commit(h), E_NOT_READY); /* INIT 不能直接提交 */
    }

    d = mk_ho(a, HO_SERIALIZABLE);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK(goto_drained(d));
        CHECK_ERR(lv_ho_commit(d), E_NOT_READY); /* 没 fence 不能提交 */
    }

    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_commit(f), LV_OK);
        CHECK(lv_ho_phase_of(f) == HO_PHASE_COMMITTED);
        CHECK_ERR(lv_ho_commit(f), E_NOT_READY); /* 重复提交拒绝 */
    }

    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_commit(ab), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

static void test_destroy_old_if(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *dv;
    lv_ho    *dr;
    lv_ho    *f;
    lv_ho    *ab;
    lv_ho    *c;

    if (a == NULL) {
        return;
    }

    /* I-F：提交前一律不可销毁（INIT/DRAINING/DRAINED/FENCED/ABORTED） */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK_ERR(lv_ho_destroy_old(h), E_NOT_READY);
    }
    dv = mk_ho(a, HO_SERIALIZABLE);
    CHECK(dv != NULL);
    if (dv != NULL) {
        CHECK(goto_draining_busy(dv));
        CHECK_ERR(lv_ho_destroy_old(dv), E_NOT_READY);
        CHECK_ERR(lv_ho_leave(dv, "old"), LV_OK);
        CHECK_ERR(lv_ho_destroy_old(dv), E_NOT_READY); /* DRAINED 仍不可销毁 */
    }
    dr = mk_ho(a, HO_SERIALIZABLE);
    CHECK(dr != NULL);
    if (dr != NULL) {
        CHECK(goto_drained(dr));
        CHECK_ERR(lv_ho_destroy_old(dr), E_NOT_READY);
    }
    f = mk_ho(a, HO_SERIALIZABLE);
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(goto_fenced(f));
        CHECK_ERR(lv_ho_destroy_old(f), E_NOT_READY);
    }
    ab = mk_ho(a, HO_SERIALIZABLE);
    CHECK(ab != NULL);
    if (ab != NULL) {
        CHECK(goto_drained(ab));
        CHECK(goto_aborted(ab));
        CHECK_ERR(lv_ho_destroy_old(ab), E_NOT_READY); /* 中止后旧实例重新服务 */
    }

    /* 提交后允许；再销毁返回 E_DESTROYED；服务者仍是 new */
    c = mk_ho(a, HO_SERIALIZABLE);
    CHECK(c != NULL);
    if (c != NULL) {
        CHECK(goto_committed(c));
        CHECK_ERR(lv_ho_destroy_old(c), LV_OK);
        CHECK_ERR(lv_ho_destroy_old(c), E_DESTROYED);
        CHECK(lv_ho_phase_of(c) == HO_PHASE_COMMITTED);
        CHECK(lv_ho_serving(c) == 1u);
        CHECK_ERR(lv_ho_enter(c, "new"), LV_OK);
        CHECK_ERR(lv_ho_leave(c, "new"), LV_OK);
        CHECK_ERR(lv_ho_enter(c, "old"), E_NOT_READY);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ I-E */

static void test_abort_ie_init(void)
{
    lv_arena     *a = mk_arena();
    lv_ho        *h = mk_ho(a, HO_SERIALIZABLE);
    unsigned char begin_state[12];
    unsigned char begin_snap[12];
    unsigned char after[12];
    unsigned char again[12];

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* begin 时：状态面 12 字节 = {old=1,new=0,alive=1}，且快照覆盖它 */
    CHECK(lv_ho_state_bytes(h, begin_state, sizeof begin_state) == 12u);
    CHECK(lv_ho_snapshot_bytes(h, begin_snap, sizeof begin_snap) == 12u);
    CHECK(memcmp(begin_state, begin_snap, 12u) == 0);
    CHECK(lv_ho_snapshot_digest(h) == fnv1a64(begin_state, 12u));
    CHECK(lv_ho_snapshot_ser_version(h) == 1u);
    CHECK(lv_ho_snapshot_digest_version(h) == 1u);
    {
        unsigned char want[12];

        expect_canon(want, 1u, 0u, 1u);
        CHECK(memcmp(begin_state, want, 12u) == 0);
    }

    /* INIT 直接 abort：回到开始前，旧实例仍是唯一服务者 */
    CHECK_ERR(lv_ho_abort(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_state_bytes(h, after, sizeof after) == 12u);
    CHECK(memcmp(after, begin_state, 12u) == 0); /* I-E：规范字节等价 */
    CHECK(lv_ho_snapshot_bytes(h, again, sizeof again) == 12u);
    CHECK(memcmp(again, begin_snap, 12u) == 0);  /* 快照不被 abort 改写 */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);     /* 旧实例重新服务 */
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);

    lv_arena_destroy(a);
}

static void test_abort_ie_draining_drained(void)
{
    lv_arena     *a = mk_arena();
    lv_ho        *h = mk_ho(a, HO_SERIALIZABLE);
    lv_ho        *d;
    unsigned char begin_state[12];
    unsigned char after[12];

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* DRAINED 中 abort */
    CHECK(lv_ho_state_bytes(h, begin_state, sizeof begin_state) == 12u);
    CHECK(goto_drained(h));
    CHECK_ERR(lv_ho_note_pending_write(h, 2u), E_DRAINING); /* 排空完成后记账被拒 */
    CHECK_ERR(lv_ho_abort(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_state_bytes(h, after, sizeof after) == 12u);
    CHECK(memcmp(after, begin_state, 12u) == 0);

    /* DRAINING（有未完成项）中 abort：记账是真实工作，不得被抹掉 */
    d = mk_ho(a, HO_SERIALIZABLE);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_ERR(lv_ho_enter(d, "old"), LV_OK);
        CHECK_ERR(lv_ho_note_pending_write(d, 2u), LV_OK);
        CHECK_ERR(lv_ho_note_background(d, 1u), LV_OK);
        CHECK_ERR(lv_ho_drain(d), LV_OK);
        CHECK(lv_ho_phase_of(d) == HO_PHASE_DRAINING);
        CHECK(lv_ho_state_bytes(d, begin_state, sizeof begin_state) == 12u);
        CHECK_ERR(lv_ho_abort(d), LV_OK);
        CHECK(lv_ho_state_bytes(d, after, sizeof after) == 12u);
        CHECK(memcmp(after, begin_state, 12u) == 0);
        CHECK(lv_ho_pending_writes(d) == 2u);
        CHECK(lv_ho_background_tasks(d) == 1u);
        CHECK(lv_ho_inflight(d) == 1u);
    }

    lv_arena_destroy(a);
}

static void test_abort_ie_fenced(void)
{
    lv_arena     *a = mk_arena();
    lv_ho        *h = mk_ho(a, HO_SERIALIZABLE);
    unsigned char begin_state[12];
    unsigned char after[12];
    unsigned char want[12];

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK(lv_ho_state_bytes(h, begin_state, sizeof begin_state) == 12u);
    CHECK(goto_fenced(h));
    /* fence 后状态面 = {old=0,new=1,alive=1}：转移确实发生了 */
    CHECK(lv_ho_state_bytes(h, after, sizeof after) == 12u);
    expect_canon(want, 0u, 1u, 1u);
    CHECK(memcmp(after, want, 12u) == 0);

    CHECK_ERR(lv_ho_abort(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_state_bytes(h, after, sizeof after) == 12u);
    CHECK(memcmp(after, begin_state, 12u) == 0); /* 切回原服务者 */
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_enter(h, "new"), E_NOT_READY); /* 新实例被丢弃 */

    lv_arena_destroy(a);
}

static void test_abort_ie_keeps_inflight(void)
{
    lv_arena     *a = mk_arena();
    lv_ho        *h = mk_ho(a, HO_SERIALIZABLE);
    unsigned char begin_state[12];
    unsigned char after[12];

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    CHECK(lv_ho_state_bytes(h, begin_state, sizeof begin_state) == 12u);
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK_ERR(lv_ho_drain(h), LV_OK);
    CHECK_ERR(lv_ho_abort(h), LV_OK);

    /* 在途请求是真实存在的：abort 不得把它清零（否则 leave 失配） */
    CHECK(lv_ho_inflight(h) == 1u);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK(lv_ho_state_bytes(h, after, sizeof after) == 12u);
    CHECK(memcmp(after, begin_state, 12u) == 0);

    lv_arena_destroy(a);
}

static void test_abort_all_classes(void)
{
    lv_arena *a = mk_arena();
    static const lv_ho_class classes[] = {
        HO_STATELESS, HO_SERIALIZABLE, HO_REINIT_ONLY
    };
    size_t i;

    if (a == NULL) {
        return;
    }

    for (i = 0u; i < 3u; ++i) {
        lv_ho  *h = mk_ho(a, classes[i]);
        size_t  begin_used;

        CHECK(h != NULL);
        if (h == NULL) {
            continue;
        }
        begin_used = lv_arena_used(a);
        CHECK(goto_fenced(h));
        CHECK_ERR(lv_ho_abort(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK(lv_arena_used(a) == begin_used); /* 回滚零分配 */
    }

    lv_arena_destroy(a);
}

static void test_abort_rules(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *c = mk_ho(a, HO_SERIALIZABLE);
    lv_ho    *h;

    if (a == NULL || c == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 提交后回滚点已过 */
    CHECK(goto_committed(c));
    CHECK_ERR(lv_ho_abort(c), E_NOT_READY);
    CHECK(lv_ho_phase_of(c) == HO_PHASE_COMMITTED);

    /* 已中止不重复执行逆 */
    h = mk_ho(a, HO_SERIALIZABLE);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK(goto_drained(h));
        CHECK_ERR(lv_ho_abort(h), LV_OK);
        CHECK_ERR(lv_ho_abort(h), E_NOT_READY);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
        CHECK(lv_ho_serving(h) == 1u);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ I-D 计数 */

static void test_serving_always_one(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;

    if (a == NULL) {
        return;
    }

    /* 正常路径的每一步都恰好一个服务者，且永不为 2/0 */
    h = mk_ho(a, HO_STATELESS);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK(lv_ho_serving(h) == 1u);
        CHECK(goto_drained(h));
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);
        CHECK_ERR(lv_ho_fence(h), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_enter(h, "new"), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_leave(h, "new"), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_commit(h), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_destroy_old(h), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK(lv_ho_serving(h) != 2u);
    }

    /* 中止路径的每一步也都恰好一个服务者 */
    h = mk_ho(a, HO_STATELESS);
    CHECK(h != NULL);
    if (h != NULL) {
        CHECK(goto_drained(h));
        CHECK_ERR(lv_ho_fence(h), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK_ERR(lv_ho_abort(h), LV_OK);
        CHECK(lv_ho_serving(h) == 1u);
        CHECK(lv_ho_serving(h) != 2u);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 零分配 */

static void test_hot_path_zero_alloc(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h;
    lv_ho    *h2;
    size_t    used;

    if (a == NULL) {
        return;
    }

    h = mk_ho(a, HO_SERIALIZABLE);
    if (h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    used = lv_arena_used(a);
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_arena_used(a) == used);
    /* 先记两笔未完成项，再声明排空：DRAINING；逐条归零进入 DRAINED */
    CHECK_ERR(lv_ho_note_pending_write(h, 3u), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_note_background(h, 1u), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_drain(h), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_note_background(h, 0u), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_enter(h, "new"), LV_OK);
    CHECK_ERR(lv_ho_leave(h, "new"), LV_OK);
    CHECK_ERR(lv_ho_commit(h), LV_OK);
    CHECK(lv_arena_used(a) == used);
    CHECK_ERR(lv_ho_destroy_old(h), LV_OK);
    CHECK(lv_arena_used(a) == used);

    /* 中止路径同样零分配 */
    h2 = mk_ho(a, HO_SERIALIZABLE);
    if (h2 != NULL) {
        used = lv_arena_used(a);
        CHECK_ERR(lv_ho_drain(h2), LV_OK);
        CHECK_ERR(lv_ho_abort(h2), LV_OK);
        CHECK_ERR(lv_ho_enter(h2, "old"), LV_OK);
        CHECK_ERR(lv_ho_leave(h2, "old"), LV_OK);
        CHECK(lv_arena_used(a) == used);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 内部诊断面 */

static void test_diagnostics(void)
{
    lv_arena     *a = mk_arena();
    lv_ho        *h = mk_ho(a, HO_SERIALIZABLE);
    unsigned char buf[16];
    unsigned char canon[12];
    unsigned char want[12];

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* 规范字节：12 字节，小端字段序 old_serving/new_serving/old_alive */
    CHECK(lv_ho_state_bytes(h, NULL, 0u) == 12u); /* 只查长度也允许 */
    CHECK(lv_ho_state_bytes(h, buf, 11u) == 12u); /* cap 不足：返回所需长度 */
    CHECK(lv_ho_state_bytes(h, buf, sizeof buf) == 12u);
    expect_canon(want, 1u, 0u, 1u);
    CHECK(memcmp(buf, want, 12u) == 0);

    /* 快照字节 = begin 时状态字节；摘要可独立重算 */
    CHECK(lv_ho_snapshot_bytes(h, canon, sizeof canon) == 12u);
    CHECK(memcmp(canon, want, 12u) == 0);
    CHECK(lv_ho_snapshot_digest(h) == fnv1a64(canon, 12u));

    /* 变更后快照不变（I-E 的比对基准是 begin，不是当前） */
    CHECK(goto_drained(h));
    CHECK(lv_ho_state_bytes(h, buf, sizeof buf) == 12u);
    CHECK(memcmp(buf, want, 12u) == 0); /* 排空不改服务者状态 */
    CHECK_ERR(lv_ho_abort(h), LV_OK);
    CHECK(lv_ho_snapshot_bytes(h, canon, sizeof canon) == 12u);
    CHECK(memcmp(canon, want, 12u) == 0);
    CHECK(lv_ho_state_bytes(h, buf, sizeof buf) == 12u);
    CHECK(memcmp(buf, want, 12u) == 0);

    CHECK(lv_ho_state_bytes(NULL, buf, sizeof buf) == 0u);

    /* 槽位名读点（2②：slot 此前只写不读，现提供内部诊断读点） */
    CHECK(lv_ho_slot_name(h) != NULL);
    CHECK(strcmp(lv_ho_slot_name(h), SLOT) == 0);
    CHECK(lv_ho_slot_name(NULL) == NULL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 作用域边界 */

static void test_cross_object_scope(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h1;
    lv_ho    *h2;

    if (a == NULL) {
        return;
    }

    /* 接口没有「槽位登记表」参数：跨交接对象的同槽位唯一性无法在本层强制
     * （调用方义务，同 G9 的「调用方须保证 epoch 唯一」）。本测试只钉住
     * 本层的作用域边界：两个对象各自维护自己的服务者计数，互不干扰。 */
    h1 = mk_ho_slot(a, "same.slot", HO_SERIALIZABLE);
    h2 = mk_ho_slot(a, "same.slot", HO_SERIALIZABLE);
    CHECK(h1 != NULL);
    CHECK(h2 != NULL);
    if (h1 != NULL && h2 != NULL) {
        CHECK(lv_ho_serving(h1) == 1u);
        CHECK(lv_ho_serving(h2) == 1u);
        CHECK(lv_ho_phase_of(h1) == HO_PHASE_INIT);
        CHECK(lv_ho_phase_of(h2) == HO_PHASE_INIT);
        CHECK_ERR(lv_ho_fence(h1), E_NOT_READY);
        CHECK_ERR(lv_ho_drain(h1), LV_OK);
        CHECK_ERR(lv_ho_fence(h1), LV_OK);
        CHECK(lv_ho_phase_of(h2) == HO_PHASE_INIT); /* 互不影响 */
    }

    lv_arena_destroy(a);
}

/* ======================================================================
 * T4 并发测试（D-025 多线程内核；规格 §14.3 的并发版本）
 *
 * 判据（派单「必须有的并发测试」四条）：
 *   1. fence 原子性：N 线程反复读 serving/serving-owner，只能读到
 *      PK(1,0) 与 PK(0,1) 两个合法组合（无 0/2 中间态）；用「读者线程 +
 *      单次 fence/abort」的压力方式和「多 fence 线程 gate 同时起跑，恰一个成功」
 *      的确定性方式各测一遍。
 *   2. 并发进/出请求下 inflight 精确：8 线程同时 enter -> inflight 恰 8；
 *      8 线程同时 leave -> DRAINED 且 inflight 0（丢更新会让对象卡在 DRAINING）。
 *   3. 并发 abort 与 fence 竞争：结果只能落在两个串行序上（abort 先 -> fence
 *      被拒；fence 先 -> abort 撤销之），最终不存在「fence 的转移 + abort 的相位」
 *      同时留下的状态，且服务者组合恒合法。
 *   4. I-F/I-G 并发：提交前 destroy_old 一律被拒、提交后恰一次成功；排空完成后
 *      old_write 一律 E_DRAINING（并发窗口内的判定由对象锁线性化）。
 *
 * 反脆弱纪律（沿用 test_journal / test_sync）：等待都有迭代上限，实现坏掉时报
 * FAIL 不挂死；测试主线程建/拆对象，工作线程只调 API；跨线程计数走 lv_atomic_u32，
 * join 之后再读。
 * ====================================================================== */

#define T4_THREADS      8u
#define T4_READERS      4u
#define T4_FENCERS      16u
#define T4_STRESS_ROUNDS 200u
#define T4_READ_BUDGET  20000000u
#define T4_RACE_ROUNDS  200u
#define T4_LOOP_ITERS   50u

static bool t4_pair_legal(uint32_t old_s, uint32_t new_s)
{
    return (old_s == 1u && new_s == 0u) || (old_s == 0u && new_s == 1u);
}

static void t4_wait_flag(const lv_atomic_u32 *p, uint32_t want)
{
    uint32_t i;

    for (i = 0u; i < T4_READ_BUDGET; ++i) {
        if (lv_a32_load(p) == want) {
            return;
        }
    }
}

static void t4_busy(uint32_t n)
{
    volatile uint32_t i;

    for (i = 0u; i < n; ++i) {
        /* 空转：只为了让读者线程在 fence/abort 之后多观察几次 */
    }
}

/* ---------- 请求记账 worker（enter / leave / enter+leave 循环） ---------- */

typedef struct {
    lv_ho         *h;
    const char    *who;
    bool           is_leave;
    bool           loop;
    lv_atomic_u32 *go;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *bad;
} t4_req_arg;

static void *t4_req_worker(void *v)
{
    t4_req_arg *a = (t4_req_arg *)v;
    lv_err      e;
    uint32_t    i;

    t4_wait_flag(a->go, 1u);
    if (a->loop) {
        for (i = 0u; i < T4_LOOP_ITERS; ++i) {
            e = lv_ho_enter(a->h, a->who);
            if (e != LV_OK) {
                (void)lv_a32_add(a->bad, 1u);
                continue;
            }
            (void)lv_a32_add(a->ok, 1u);
            e = lv_ho_leave(a->h, a->who);
            if (e != LV_OK) {
                (void)lv_a32_add(a->bad, 1u);
                continue;
            }
            (void)lv_a32_add(a->ok, 1u);
        }
        return NULL;
    }
    e = a->is_leave ? lv_ho_leave(a->h, a->who) : lv_ho_enter(a->h, a->who);
    if (e == LV_OK) {
        (void)lv_a32_add(a->ok, 1u);
    } else {
        (void)lv_a32_add(a->bad, 1u);
    }
    return NULL;
}

/* ---------- 单操作 worker（fence / abort / commit / destroy / note / leave） ---------- */

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *go;
    lv_err         rc;
} t4_op_arg;

static void *t4_fence_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_fence(a->h);
    return NULL;
}

static void *t4_abort_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_abort(a->h);
    return NULL;
}

static void *t4_commit_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_commit(a->h);
    return NULL;
}

static void *t4_destroy_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_destroy_old(a->h);
    return NULL;
}

static void *t4_note_one_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_note_pending_write(a->h, 1u);
    return NULL;
}

static void *t4_leave_old_worker(void *v)
{
    t4_op_arg *a = (t4_op_arg *)v;

    t4_wait_flag(a->go, 1u);
    a->rc = lv_ho_leave(a->h, "old");
    return NULL;
}

/* ---------- I-D 无锁读者：只调用 lv_ho_serving_pair（单次 64 位 load） ---------- */

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *go;
    lv_atomic_u32 *started;
    lv_atomic_u32 *stop;
    lv_atomic_u32 *bad;
    lv_atomic_u32 *seen_old;
    lv_atomic_u32 *seen_new;
} t4_reader_arg;

static void *t4_reader_worker(void *v)
{
    t4_reader_arg *a = (t4_reader_arg *)v;
    uint32_t       i;

    t4_wait_flag(a->go, 1u);
    (void)lv_a32_add(a->started, 1u);
    for (i = 0u; i < T4_READ_BUDGET; ++i) {
        uint32_t old_s = 0u;
        uint32_t new_s = 0u;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        lv_ho_serving_pair(a->h, &old_s, &new_s);
        if (!t4_pair_legal(old_s, new_s)) {
            (void)lv_a32_add(a->bad, 1u);
            continue;
        }
        if (old_s == 1u) {
            (void)lv_a32_add(a->seen_old, 1u);
        } else {
            (void)lv_a32_add(a->seen_new, 1u);
        }
    }
    return NULL;
}

/* ---------- I-G 写者：并发调用 old_write，直到主线程置 stop ---------- */

typedef struct {
    lv_ho         *h;
    lv_atomic_u32 *started;
    lv_atomic_u32 *stop;
    lv_atomic_u32 *ok;
    lv_atomic_u32 *drain;
    lv_atomic_u32 *other;
} t4_write_arg;

static void *t4_old_write_loop(void *v)
{
    t4_write_arg *a = (t4_write_arg *)v;
    uint32_t      i;
    bool          first = true;

    for (i = 0u; i < T4_READ_BUDGET; ++i) {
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

/* ---------- 1) 诊断点基本语义 ---------- */

static void test_serving_pair_diagnostic(void)
{
    lv_arena *a = mk_arena();
    lv_ho    *h = mk_ho(a, HO_SERIALIZABLE);
    uint32_t  old_s = 9u;
    uint32_t  new_s = 9u;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_ho_serving_pair(h, &old_s, &new_s);
    CHECK(old_s == 1u && new_s == 0u);
    CHECK(lv_ho_serving(h) == old_s + new_s);

    CHECK(goto_drained(h));
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    lv_ho_serving_pair(h, &old_s, &new_s);
    CHECK(old_s == 0u && new_s == 1u);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_FENCED);

    CHECK_ERR(lv_ho_abort(h), LV_OK);
    lv_ho_serving_pair(h, &old_s, &new_s);
    CHECK(old_s == 1u && new_s == 0u);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);

    old_s = 9u;
    new_s = 9u;
    lv_ho_serving_pair(NULL, &old_s, &new_s);
    CHECK(old_s == 0u && new_s == 0u);

    lv_arena_destroy(a);
}

/* ---------- 2) 并发进/出：inflight 精确（丢更新会显形） ---------- */

static void test_concurrent_inflight_exact(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      t[T4_THREADS];
    t4_req_arg     args[T4_THREADS];
    lv_atomic_u32  go;
    lv_atomic_u32  ok;
    lv_atomic_u32  bad;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < T4_THREADS; ++i) {
        args[i].h = h;
        args[i].who = "old";
        args[i].is_leave = false;
        args[i].loop = false;
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].bad = &bad;
    }
    for (i = 0u; i < T4_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, t4_req_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&ok) == T4_THREADS);
    CHECK(lv_ho_inflight(h) == T4_THREADS);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_INIT);

    CHECK_ERR(lv_ho_drain(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);
    CHECK(lv_ho_safe_point(h) == TRI_PROBLEM);
    CHECK_ERR(lv_ho_fence(h), E_NOT_READY);

    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    for (i = 0u; i < T4_THREADS; ++i) {
        args[i].is_leave = true;
    }
    made = 0u;
    for (i = 0u; i < T4_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, t4_req_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&ok) == T4_THREADS);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    CHECK(lv_ho_serving(h) == 1u);

    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    for (i = 0u; i < T4_THREADS; ++i) {
        args[i].who = "new";
        args[i].is_leave = false;
        args[i].loop = true;
    }
    made = 0u;
    for (i = 0u; i < T4_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, t4_req_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&ok) == 2u * T4_THREADS * T4_LOOP_ITERS);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);

    lv_arena_destroy(a);
}

/* ---------- 3) fence 线性化点：恰一个赢家 + 读者只看到两端 ---------- */

static void test_concurrent_fence_single_winner(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      readers[T4_READERS];
    pthread_t      fencers[T4_FENCERS];
    t4_reader_arg  rargs[T4_READERS];
    t4_op_arg      fargs[T4_FENCERS];
    lv_atomic_u32  rgo;
    lv_atomic_u32  started;
    lv_atomic_u32  stop;
    lv_atomic_u32  bad;
    lv_atomic_u32  seen_old;
    lv_atomic_u32  seen_new;
    lv_atomic_u32  fgo;
    uint32_t       win = 0u;
    uint32_t       lose = 0u;
    uint32_t       made, readers_made;
    uint32_t       i;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK(goto_drained(h));

    lv_a32_init(&rgo, 0u);
    lv_a32_init(&started, 0u);
    lv_a32_init(&stop, 0u);
    lv_a32_init(&bad, 0u);
    lv_a32_init(&seen_old, 0u);
    lv_a32_init(&seen_new, 0u);
    (void)memset(rargs, 0, sizeof rargs);
    for (i = 0u; i < T4_READERS; ++i) {
        rargs[i].h = h;
        rargs[i].go = &rgo;
        rargs[i].started = &started;
        rargs[i].stop = &stop;
        rargs[i].bad = &bad;
        rargs[i].seen_old = &seen_old;
        rargs[i].seen_new = &seen_new;
    }
    made = 0u;
    for (i = 0u; i < T4_READERS; ++i) {
        if (pthread_create(&readers[made], NULL, t4_reader_worker, &rargs[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_READERS);
    lv_a32_store(&rgo, 1u);
    readers_made = made;
 t4_wait_flag(&started, readers_made);

    lv_a32_init(&fgo, 0u);
    (void)memset(fargs, 0, sizeof fargs);
    for (i = 0u; i < T4_FENCERS; ++i) {
        fargs[i].h = h;
        fargs[i].go = &fgo;
    }
    made = 0u;
    for (i = 0u; i < T4_FENCERS; ++i) {
        if (pthread_create(&fencers[made], NULL, t4_fence_worker, &fargs[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_FENCERS);
    lv_a32_store(&fgo, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(fencers[i], NULL);
    }
    for (i = 0u; i < T4_FENCERS; ++i) {
        if (fargs[i].rc == LV_OK) {
            win += 1u;
        } else if (fargs[i].rc == E_NOT_READY) {
            lose += 1u;
        }
    }
    CHECK(win == 1u);
    CHECK(lose == T4_FENCERS - 1u);
    CHECK(win + lose == T4_FENCERS); /* 失败者只允许 E_NOT_READY，不得 E_INTERNAL */

    t4_busy(2000000u);
    lv_a32_store(&stop, 1u);
    for (i = 0u; i < readers_made; ++i) {
 (void)pthread_join(readers[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&seen_old) > 0u);
    CHECK(lv_a32_load(&seen_new) > 0u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_FENCED);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK_ERR(lv_ho_fence(h), E_NOT_READY);

    lv_arena_destroy(a);
}

/* ---------- 4) abort 的逆转移：读者只看到 (0,1) 或 (1,0)，无 (1,1) ---------- */

static void test_concurrent_serving_observation_abort(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      readers[T4_READERS];
    t4_reader_arg  rargs[T4_READERS];
    lv_atomic_u32  rgo;
    lv_atomic_u32  started;
    lv_atomic_u32  stop;
    lv_atomic_u32  bad;
    lv_atomic_u32  seen_old;
    lv_atomic_u32  seen_new;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK(goto_fenced(h));

    lv_a32_init(&rgo, 0u);
    lv_a32_init(&started, 0u);
    lv_a32_init(&stop, 0u);
    lv_a32_init(&bad, 0u);
    lv_a32_init(&seen_old, 0u);
    lv_a32_init(&seen_new, 0u);
    (void)memset(rargs, 0, sizeof rargs);
    for (i = 0u; i < T4_READERS; ++i) {
        rargs[i].h = h;
        rargs[i].go = &rgo;
        rargs[i].started = &started;
        rargs[i].stop = &stop;
        rargs[i].bad = &bad;
        rargs[i].seen_old = &seen_old;
        rargs[i].seen_new = &seen_new;
    }
    for (i = 0u; i < T4_READERS; ++i) {
        if (pthread_create(&readers[i], NULL, t4_reader_worker, &rargs[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_READERS);
    lv_a32_store(&rgo, 1u);
    t4_wait_flag(&started, T4_READERS);

    CHECK_ERR(lv_ho_abort(h), LV_OK);
    t4_busy(2000000u);
    lv_a32_store(&stop, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(readers[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&seen_new) > 0u);
    CHECK(lv_a32_load(&seen_old) > 0u);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);

    lv_arena_destroy(a);
}

/* ---------- 4b) 原子性压力：多轮 fence / abort 与读者交错 ----------
 *
 * 单轮 fence 只有一条转移指令，读者撞见中间态的窗口极窄（如果实现退化成两条
 * store）。把轮数放大到 200（每轮 4 个无锁读者 + 一次转移）后，任何「两条
 * store」的形态都会以接近必然的概率被读到（临时探针实测：两条 store 的变异体
 * 单轮命中率约 11%，200 轮≈1-(0.89)^200 ~= 1）。
 * 真库：200 轮里非法组合必须为 0。 */

static void test_concurrent_fence_atomicity_stress(void)
{
    uint32_t total_bad = 0u;
    uint32_t total_old = 0u;
    uint32_t total_new = 0u;
    uint32_t round;

    for (round = 0u; round < T4_STRESS_ROUNDS; ++round) {
        lv_arena      *a = lv_arena_create(4096u);
        lv_ho         *h = NULL;
        pthread_t      readers[T4_READERS];
        t4_reader_arg  rargs[T4_READERS];
        lv_atomic_u32  rgo;
        lv_atomic_u32  started;
        lv_atomic_u32  stop;
        lv_atomic_u32  bad;
        lv_atomic_u32  seen_old;
        lv_atomic_u32  seen_new;
        uint32_t       made = 0u;
        uint32_t       i;

        if (a == NULL) {
            CHECK(false);
            return;
        }
        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL
            || lv_ho_drain(h) != LV_OK) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        lv_a32_init(&rgo, 0u);
        lv_a32_init(&started, 0u);
        lv_a32_init(&stop, 0u);
        lv_a32_init(&bad, 0u);
        lv_a32_init(&seen_old, 0u);
        lv_a32_init(&seen_new, 0u);
        (void)memset(rargs, 0, sizeof rargs);
        for (i = 0u; i < T4_READERS; ++i) {
            rargs[i].h = h;
            rargs[i].go = &rgo;
            rargs[i].started = &started;
            rargs[i].stop = &stop;
            rargs[i].bad = &bad;
            rargs[i].seen_old = &seen_old;
            rargs[i].seen_new = &seen_new;
        }
        for (i = 0u; i < T4_READERS; ++i) {
            if (pthread_create(&readers[i], NULL, t4_reader_worker, &rargs[i]) == 0) {
                made += 1u;
            }
        }
        CHECK(made == T4_READERS);
        lv_a32_store(&rgo, 1u);
        t4_wait_flag(&started, T4_READERS);
        CHECK_ERR(lv_ho_fence(h), LV_OK);
        t4_busy(200000u);
        lv_a32_store(&stop, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(readers[i], NULL);
        }
        total_bad += lv_a32_load(&bad);
        total_old += lv_a32_load(&seen_old);
        total_new += lv_a32_load(&seen_new);
        lv_arena_destroy(a);
    }
    CHECK(total_bad == 0u);
    CHECK(total_old > 0u);
    CHECK(total_new > 0u);
}

static void test_concurrent_abort_atomicity_stress(void)
{
    uint32_t total_bad = 0u;
    uint32_t total_old = 0u;
    uint32_t total_new = 0u;
    uint32_t round;

    for (round = 0u; round < T4_STRESS_ROUNDS; ++round) {
        lv_arena      *a = lv_arena_create(4096u);
        lv_ho         *h = NULL;
        pthread_t      readers[T4_READERS];
        t4_reader_arg  rargs[T4_READERS];
        lv_atomic_u32  rgo;
        lv_atomic_u32  started;
        lv_atomic_u32  stop;
        lv_atomic_u32  bad;
        lv_atomic_u32  seen_old;
        lv_atomic_u32  seen_new;
        uint32_t       made = 0u;
        uint32_t       i;

        if (a == NULL) {
            CHECK(false);
            return;
        }
        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL
            || lv_ho_drain(h) != LV_OK || lv_ho_fence(h) != LV_OK) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        lv_a32_init(&rgo, 0u);
        lv_a32_init(&started, 0u);
        lv_a32_init(&stop, 0u);
        lv_a32_init(&bad, 0u);
        lv_a32_init(&seen_old, 0u);
        lv_a32_init(&seen_new, 0u);
        (void)memset(rargs, 0, sizeof rargs);
        for (i = 0u; i < T4_READERS; ++i) {
            rargs[i].h = h;
            rargs[i].go = &rgo;
            rargs[i].started = &started;
            rargs[i].stop = &stop;
            rargs[i].bad = &bad;
            rargs[i].seen_old = &seen_old;
            rargs[i].seen_new = &seen_new;
        }
        for (i = 0u; i < T4_READERS; ++i) {
            if (pthread_create(&readers[i], NULL, t4_reader_worker, &rargs[i]) == 0) {
                made += 1u;
            }
        }
        CHECK(made == T4_READERS);
        lv_a32_store(&rgo, 1u);
        t4_wait_flag(&started, T4_READERS);
        CHECK_ERR(lv_ho_abort(h), LV_OK);
        t4_busy(200000u);
        lv_a32_store(&stop, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(readers[i], NULL);
        }
        total_bad += lv_a32_load(&bad);
        total_old += lv_a32_load(&seen_old);
        total_new += lv_a32_load(&seen_new);
        lv_arena_destroy(a);
    }
    CHECK(total_bad == 0u);
    CHECK(total_old > 0u);
    CHECK(total_new > 0u);
}

/* ---------- 5) 并发 abort 与 fence：两个串行序，不得效果并存 ---------- */

static void test_concurrent_abort_fence_race(void)
{
    uint32_t round;

    for (round = 0u; round < T4_RACE_ROUNDS; ++round) {
        lv_arena     *a = lv_arena_create(4096u);
        lv_ho        *h = NULL;
        unsigned char begin_state[12];
        unsigned char after_state[12];
        pthread_t     tf;
        pthread_t     ta;
        t4_op_arg     af;
        t4_op_arg     aa;
        lv_atomic_u32 go;

        if (a == NULL) {
            CHECK(false);
            return;
        }
        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        CHECK(goto_drained(h));
        (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);

        lv_a32_init(&go, 0u);
        (void)memset(&af, 0, sizeof af);
        (void)memset(&aa, 0, sizeof aa);
        af.h = h;
        af.go = &go;
        aa.h = h;
        aa.go = &go;
        if (pthread_create(&tf, NULL, t4_fence_worker, &af) != 0) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        if (pthread_create(&ta, NULL, t4_abort_worker, &aa) != 0) {
            (void)pthread_join(tf, NULL);
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        lv_a32_store(&go, 1u);
        (void)pthread_join(tf, NULL);
        (void)pthread_join(ta, NULL);

        CHECK(aa.rc == LV_OK);
        CHECK(af.rc == LV_OK || af.rc == E_NOT_READY);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED);
        CHECK(lv_ho_serving(h) == 1u);
        {
            uint32_t old_s = 0u;
            uint32_t new_s = 0u;

            lv_ho_serving_pair(h, &old_s, &new_s);
            CHECK(old_s == 1u && new_s == 0u);
        }
        (void)lv_ho_state_bytes(h, after_state, sizeof after_state);
        CHECK(memcmp(after_state, begin_state, 12u) == 0);
        lv_arena_destroy(a);
    }
}

/* ---------- 6) I-F 并发：提交前 destroy 全拒、提交后恰一次成功 ---------- */

static void test_concurrent_commit_destroy_if(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      t[T4_THREADS];
    t4_op_arg      args[T4_THREADS];
    lv_atomic_u32  go;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK(goto_fenced(h));

    lv_a32_init(&go, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < T4_THREADS; ++i) {
        args[i].h = h;
        args[i].go = &go;
    }
    for (i = 0u; i < T4_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, t4_destroy_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    for (i = 0u; i < T4_THREADS; ++i) {
        CHECK(args[i].rc == E_NOT_READY);
    }

    CHECK_ERR(lv_ho_commit(h), LV_OK);
    CHECK_ERR(lv_ho_destroy_old(h), LV_OK);
    CHECK_ERR(lv_ho_destroy_old(h), E_DESTROYED);

    {
        lv_ho *g = mk_ho(a, HO_SERIALIZABLE);
        pthread_t tc;
        t4_op_arg ac;
        uint32_t ok2 = 0u;

        CHECK(g != NULL);
        if (g != NULL) {
            CHECK(goto_fenced(g));
            lv_a32_init(&go, 0u);
            (void)memset(args, 0, sizeof args);
            for (i = 0u; i < T4_THREADS; ++i) {
                args[i].h = g;
                args[i].go = &go;
            }
            (void)memset(&ac, 0, sizeof ac);
            ac.h = g;
            ac.go = &go;
            made = 0u;
            for (i = 0u; i < T4_THREADS; ++i) {
                if (pthread_create(&t[i], NULL, t4_destroy_worker, &args[i]) == 0) {
                    made += 1u;
                }
            }
            if (pthread_create(&tc, NULL, t4_commit_worker, &ac) != 0) {
                CHECK(false);
            }
            lv_a32_store(&go, 1u);
            (void)pthread_join(tc, NULL);
            for (i = 0u; i < made; ++i) {
                (void)pthread_join(t[i], NULL);
            }
            CHECK(ac.rc == LV_OK);
            for (i = 0u; i < T4_THREADS; ++i) {
                if (args[i].rc == LV_OK) {
                    ok2 += 1u;
                } else {
                    CHECK(args[i].rc == E_NOT_READY || args[i].rc == E_DESTROYED);
                }
            }
            CHECK(ok2 <= 1u);
            CHECK(lv_ho_phase_of(g) == HO_PHASE_COMMITTED);
            /* 若竞态中已成功销毁一次，第一次 destroy 必 E_DESTROYED；否则
             * 它成功、第二次才 E_DESTROYED。两条断言在各分支下都是恒定的两条，
             * 保证检查计数不随竞态结果变化。 */
            {
                lv_err want_first = (ok2 == 1u) ? E_DESTROYED : LV_OK;

                CHECK_ERR(lv_ho_destroy_old(g), want_first);
                CHECK_ERR(lv_ho_destroy_old(g), E_DESTROYED);
            }
        }
    }

    lv_arena_destroy(a);
}

/* ---------- 7) I-G 并发：排空完成后 old_write 一律 E_DRAINING ---------- */

static void test_concurrent_ig_old_write(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      tw;
    t4_write_arg   wa;
    lv_atomic_u32  started;
    lv_atomic_u32  stop;
    lv_atomic_u32  ok;
    lv_atomic_u32  drain;
    lv_atomic_u32  other;
    uint32_t       i;
    uint32_t       bad = 0u;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    lv_a32_init(&started, 0u);
    lv_a32_init(&stop, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&drain, 0u);
    lv_a32_init(&other, 0u);
    CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
    CHECK(goto_drain_declared(h));
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);

    (void)memset(&wa, 0, sizeof wa);
    wa.h = h;
    wa.started = &started;
    wa.stop = &stop;
    wa.ok = &ok;
    wa.drain = &drain;
    wa.other = &other;
    if (pthread_create(&tw, NULL, t4_old_write_loop, &wa) != 0) {
        CHECK(false);
        lv_arena_destroy(a);
        return;
    }
    t4_wait_flag(&started, 1u);
    CHECK_ERR(lv_ho_leave(h, "old"), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    lv_a32_store(&stop, 1u);
    (void)pthread_join(tw, NULL);

    CHECK(lv_a32_load(&ok) > 0u);
    CHECK(lv_a32_load(&other) == 0u);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    for (i = 0u; i < 1000u; ++i) {
        if (lv_ho_old_write(h) != E_DRAINING) {
            bad += 1u;
        }
    }
    CHECK(bad == 0u);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK_ERR(lv_ho_enter(h, "old"), E_NOT_READY);

    lv_arena_destroy(a);
}

/* ---------- 8) DRAINED 推进与记账 store 的互斥（混合读的判别面） ---------- */

static void test_concurrent_drain_transition_atomic(void)
{
    uint32_t round;

    for (round = 0u; round < T4_RACE_ROUNDS; ++round) {
        lv_arena      *a = lv_arena_create(4096u);
        lv_ho         *h = NULL;
        pthread_t      tl;
        pthread_t      tn;
        t4_op_arg      al;
        t4_op_arg      an;
        lv_atomic_u32  go;
        uint32_t       pending;
        lv_ho_phase    phase;

        if (a == NULL) {
            CHECK(false);
            return;
        }
        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        CHECK_ERR(lv_ho_enter(h, "old"), LV_OK);
        CHECK_ERR(lv_ho_drain(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINING);

        lv_a32_init(&go, 0u);
        (void)memset(&al, 0, sizeof al);
        (void)memset(&an, 0, sizeof an);
        al.h = h;
        al.go = &go;
        an.h = h;
        an.go = &go;
        if (pthread_create(&tl, NULL, t4_leave_old_worker, &al) != 0) {
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        if (pthread_create(&tn, NULL, t4_note_one_worker, &an) != 0) {
            (void)pthread_join(tl, NULL);
            CHECK(false);
            lv_arena_destroy(a);
            return;
        }
        lv_a32_store(&go, 1u);
        (void)pthread_join(tl, NULL);
        (void)pthread_join(tn, NULL);

        CHECK(al.rc == LV_OK);
        CHECK(an.rc == LV_OK || an.rc == E_DRAINING);
        pending = lv_ho_pending_writes(h);
        phase = lv_ho_phase_of(h);
        if (pending != 0u) {
            CHECK(pending == 1u);
            CHECK(phase == HO_PHASE_DRAINING);
            CHECK(lv_ho_safe_point(h) == TRI_PROBLEM);
            CHECK_ERR(lv_ho_fence(h), E_NOT_READY);
            CHECK_ERR(lv_ho_note_pending_write(h, 0u), LV_OK);
            CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
        } else {
            CHECK(phase == HO_PHASE_DRAINED);
            CHECK(lv_ho_safe_point(h) == TRI_LEGAL);
            CHECK(an.rc == E_DRAINING);
        }
        CHECK_ERR(lv_ho_fence(h), LV_OK);
        CHECK(lv_ho_phase_of(h) == HO_PHASE_FENCED);
        lv_arena_destroy(a);
    }
}

/* ---------- 9) enter/leave 压力下 I-D 字保持恒 1（记账不改服务者） ---------- */

static void test_concurrent_serving_word_under_requests(void)
{
    lv_arena      *a = mk_arena();
    lv_ho         *h = mk_ho(a, HO_SERIALIZABLE);
    pthread_t      t[T4_THREADS];
    t4_req_arg     args[T4_THREADS];
    lv_atomic_u32  go;
    lv_atomic_u32  ok;
    lv_atomic_u32  bad;
    uint32_t       made = 0u;
    uint32_t       i;

    if (a == NULL || h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    lv_a32_init(&go, 0u);
    lv_a32_init(&ok, 0u);
    lv_a32_init(&bad, 0u);
    (void)memset(args, 0, sizeof args);
    for (i = 0u; i < T4_THREADS; ++i) {
        args[i].h = h;
        args[i].who = "old";
        args[i].is_leave = false;
        args[i].loop = true;
        args[i].go = &go;
        args[i].ok = &ok;
        args[i].bad = &bad;
    }
    for (i = 0u; i < T4_THREADS; ++i) {
        if (pthread_create(&t[i], NULL, t4_req_worker, &args[i]) == 0) {
            made += 1u;
        }
    }
    CHECK(made == T4_THREADS);
    lv_a32_store(&go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    CHECK(lv_a32_load(&bad) == 0u);
    CHECK(lv_a32_load(&ok) == 2u * T4_THREADS * T4_LOOP_ITERS);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK(lv_ho_serving(h) == 1u);
    CHECK(lv_ho_safe_point(h) == TRI_UNDECIDABLE);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    test_names();

    test_begin_validation();
    test_begin_state_and_classes();
    test_begin_arena_exhausted();
    test_null_object_observation();

    test_enter_leave_init();
    test_enter_leave_draining_drained();
    test_enter_leave_fenced_committed();
    test_enter_leave_aborted();
    test_invalid_who();

    test_drain_matrix();
    test_drained_transition_triggers();
    test_old_write_matrix();
    test_note_pending_write();
    test_note_background();
    test_safe_point_matrix();
    test_fence_gates();
    test_fence_transfers_service();

    test_commit_matrix();
    test_destroy_old_if();

    test_abort_ie_init();
    test_abort_ie_draining_drained();
    test_abort_ie_fenced();
    test_abort_ie_keeps_inflight();
    test_abort_all_classes();
    test_abort_rules();

    test_serving_pair_diagnostic();
    test_concurrent_inflight_exact();
    test_concurrent_fence_single_winner();
    test_concurrent_fence_atomicity_stress();
    test_concurrent_serving_observation_abort();
    test_concurrent_abort_atomicity_stress();
    test_concurrent_abort_fence_race();
    test_concurrent_commit_destroy_if();
    test_concurrent_ig_old_write();
    test_concurrent_drain_transition_atomic();
    test_concurrent_serving_word_under_requests();

    test_serving_always_one();
    test_hot_path_zero_alloc();
    test_diagnostics();
    test_cross_object_scope();

    (void)printf("test_handover: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
