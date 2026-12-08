/* tests/unit/test_handover_corrupt.c -- 白盒：内部状态闭集自检（v-b5 F1）
 *
 * 公开 API 无法构造「内部状态损坏」的对象，因此本测试直接包含实现翻译单元，
 * 拿到 struct lv_ho 后注入损坏状态。这不是给生产代码加测试后门：实现里没有
 * 任何注入入口，白盒包含只是测试侧手段。
 *
 * 被验证的契约（handover.h 末尾「统一前置约定」）：
 *   内部状态若落在闭集之外（内存被破坏），**每个修改入口都必须在做任何事之
 *   前返回 E_INTERNAL，且不改变对象任何字节**；不得把损坏当成合法相位、更
 *   不得静默改写损坏证据。
 * 这是 v-b5 F1 的回归测试：原实现 abort 的 switch 缺 default，phase=99 时
 * 会返回 LV_OK 并把对象改写成 ABORTED（假回滚 + 抹掉证据）。
 *
 * 编译说明：本 TU 定义全部 lv_ho_* 符号；链接静态库时 handover.o 不会被拉入
 * （所有 lv_ho_* 符号已解析），arena/errors 仍来自库。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include "../../src/meta/handover.c"

#include <stdio.h>
#include <string.h>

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

#define SLOT_NAME "slot.corrupt"

/* ---------------------------------------------------------------- 注入器 */

typedef void (*corrupt_fn)(lv_ho *h);

static uint32_t g_bad_phase;

static void corrupt_phase(lv_ho *h)   { h->phase = g_bad_phase; }
static void corrupt_cls(lv_ho *h)     { h->cls = (uint32_t)HO_CLASS__COUNT; }
static void corrupt_serving2(lv_ho *h){ h->old_serving = 1u; h->new_serving = 1u; }
static void corrupt_serving0(lv_ho *h){ h->old_serving = 0u; h->new_serving = 0u; }
static void corrupt_inv(lv_ho *h)     { h->inv_valid = 2u; }
static void corrupt_snap(lv_ho *h)    { h->snap_len = 0u; }
static void corrupt_magic(lv_ho *h)   { h->magic = 0xDEADBEEFu; }

/* ---------------------------------------------------------------- 断言 */

/* 12 个修改入口：对损坏对象必须全部 E_INTERNAL，且每一步都不改变任何字节。 */
static void mutators_must_refuse(lv_ho *h, const unsigned char *damaged, size_t n)
{
#define TRY(expr)                                                            \
    do {                                                                     \
        CHECK_ERR((expr), E_INTERNAL);                                       \
        CHECK(memcmp(h, damaged, n) == 0);                                   \
    } while (0)

    TRY(lv_ho_enter(h, "old"));
    TRY(lv_ho_enter(h, "new"));
    TRY(lv_ho_leave(h, "old"));
    TRY(lv_ho_leave(h, "new"));
    TRY(lv_ho_drain(h));
    TRY(lv_ho_old_write(h));
    TRY(lv_ho_note_pending_write(h, 1u));
    TRY(lv_ho_note_background(h, 1u));
    TRY(lv_ho_fence(h));
    TRY(lv_ho_commit(h));
    TRY(lv_ho_abort(h));
    TRY(lv_ho_destroy_old(h));

#undef TRY
}

/* 观测面在损坏对象上不得伪造「合法」结论；恢复后对象必须仍可用。 */
static void run_case(const char *name, corrupt_fn corrupt, lv_ho_phase exp_phase,
                     uint32_t exp_serving, lv_tri exp_safe, bool exp_class_valid)
{
    lv_arena     *a = lv_arena_create(4096u);
    lv_ho        *h = NULL;
    unsigned char clean[sizeof(struct lv_ho)];
    unsigned char damaged[sizeof(struct lv_ho)];
    size_t        n = sizeof(struct lv_ho);

    if (a == NULL) {
        CHECK(false);
        return;
    }
    CHECK_ERR(lv_ho_begin(a, SLOT_NAME, HO_SERIALIZABLE, &h), LV_OK);
    if (h == NULL) {
        lv_arena_destroy(a);
        return;
    }

    (void)memcpy(clean, h, n);
    corrupt(h);
    (void)memcpy(damaged, h, n);

    mutators_must_refuse(h, damaged, n);

    CHECK(lv_ho_phase_of(h) == exp_phase);
    CHECK(lv_ho_serving(h) == exp_serving);      /* 不夹逼：2/0 如实暴露 */
    CHECK(lv_ho_safe_point(h) == exp_safe);
    if (exp_class_valid) {
        CHECK(lv_ho_class_of(h) == HO_SERIALIZABLE);
    } else {
        CHECK(lv_ho_class_of(h) == HO_CLASS__COUNT);
    }
    CHECK(memcmp(h, damaged, n) == 0);          /* 观测面也零改写 */

    /* 对照：把干净镜像写回后，对象必须恢复可用（证明损坏测试没留下副作用） */
    (void)memcpy(h, clean, n);
    CHECK_ERR(lv_ho_drain(h), LV_OK);
    CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED);
    CHECK_ERR(lv_ho_fence(h), LV_OK);
    CHECK_ERR(lv_ho_commit(h), LV_OK);
    CHECK_ERR(lv_ho_destroy_old(h), LV_OK);

    (void)name;
    lv_arena_destroy(a);
}

/* ---------------------------------------------------------------- 用例 */

static void test_closed_set_phase(void)
{
    static const uint32_t bad[] = {
        (uint32_t)HO_PHASE__COUNT, 7u, 99u, 0xFFFFFFFFu
    };
    char label[64];
    size_t i;

    for (i = 0u; i < sizeof bad / sizeof bad[0]; ++i) {
        g_bad_phase = bad[i];
        (void)snprintf(label, sizeof label, "phase=%u", (unsigned)bad[i]);
        run_case(label, corrupt_phase, HO_PHASE__COUNT, 1u, TRI_PROBLEM, true);
    }
}

static void test_closed_set_other_fields(void)
{
    run_case("cls=COUNT", corrupt_cls, HO_PHASE_INIT, 1u, TRI_PROBLEM, false);
    run_case("serving=2", corrupt_serving2, HO_PHASE_INIT, 2u, TRI_PROBLEM, true);
    run_case("serving=0", corrupt_serving0, HO_PHASE_INIT, 0u, TRI_PROBLEM, true);
    run_case("inv_valid=2", corrupt_inv, HO_PHASE_INIT, 1u, TRI_PROBLEM, true);
    run_case("snap_len=0", corrupt_snap, HO_PHASE_INIT, 1u, TRI_PROBLEM, true);
}

static void test_corrupt_magic(void)
{
    lv_arena     *a = lv_arena_create(4096u);
    lv_ho        *h = NULL;
    unsigned char clean[sizeof(struct lv_ho)];
    unsigned char damaged[sizeof(struct lv_ho)];
    size_t        n = sizeof(struct lv_ho);

    if (a == NULL) {
        CHECK(false);
        return;
    }
    CHECK_ERR(lv_ho_begin(a, SLOT_NAME, HO_SERIALIZABLE, &h), LV_OK);
    if (h == NULL) {
        lv_arena_destroy(a);
        return;
    }
    (void)memcpy(clean, h, n);
    corrupt_magic(h);
    (void)memcpy(damaged, h, n);

    mutators_must_refuse(h, damaged, n);
    /* ho_valid 失败：观测面返回安全哨兵，不崩溃 */
    CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT);
    CHECK(lv_ho_serving(h) == 0u);
    CHECK(lv_ho_inflight(h) == 0u);
    CHECK(lv_ho_safe_point(h) == TRI_UNDECIDABLE);
    CHECK(lv_ho_class_of(h) == HO_CLASS__COUNT);
    CHECK(lv_ho_slot_name(h) == NULL);
    CHECK(memcmp(h, damaged, n) == 0);

    (void)memcpy(h, clean, n);
    CHECK_ERR(lv_ho_drain(h), LV_OK);

    lv_arena_destroy(a);
}

/* ---------------------------------------------------------------- main */

int main(void)
{
    test_closed_set_phase();
    test_closed_set_other_fields();
    test_corrupt_magic();

    (void)printf("test_handover_corrupt: %d checks, %d failures\n", g_checks,
                 g_failures);
    return g_failures == 0 ? 0 : 1;
}
