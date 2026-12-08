/* tests/unit/test_boot.c -- B5-b 自举六步 / 统一流程 / A0-A3 四判据单元测试（必须 PASS）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 覆盖（src/meta/boot.h 全部 12 个函数）：
 *   六步     begin / advance / step_of / step_name   —— §8.9 顺序推进、F 是登记点
 *   状态 S   note_state / state_key                  —— §8.11 细节一（进受治理域）
 *   逆       abort                                   —— §8.11 细节二（回到旧值不是删除）
 *   四判据   check_a0 / a1 / a2 / a3                 —— §1.4 + 取证纪律（未验不得判通过）
 *   证据     note_selfcheck_ok / note_artifact / note_old_digest
 *
 * 三层：等价类（合法/非法/缺证据/缺 state_key）、边界（NULL/空串/超长 key/
 *       arena 恰好耗尽）、性质（三态不降格、确定的假支配不确定、A2 与 A3 不合流、
 *       abort 幂等、提交冻结、热路径零分配、不可变字符串对象）。
 */
#include "meta/boot.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(cond)) {                                                            \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                         \
    } while (0)

#define CHECK_ERR(actual, expected)                                               \
    do {                                                                          \
        lv_err a_ = (actual);                                                     \
        lv_err x_ = (expected);                                                   \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  err %s(%d) != %s(%d)\n",          \
                          __FILE__, __LINE__, lv_err_name(a_), (int)a_,            \
                          lv_err_name(x_), (int)x_);                              \
        }                                                                         \
    } while (0)

#define CHECK_OK(actual) CHECK_ERR((actual), LV_OK)

#define CHECK_TRI(actual, expected)                                               \
    do {                                                                          \
        lv_tri a_ = (actual);                                                     \
        lv_tri x_ = (expected);                                                   \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  tri %s(%d) != %s(%d)\n",          \
                          __FILE__, __LINE__, lv_tri_name(a_), (int)a_,            \
                          lv_tri_name(x_), (int)x_);                              \
        }                                                                         \
    } while (0)

#define CHECK_STR(actual, expected)                                               \
    do {                                                                          \
        const char *a_ = (actual);                                                \
        const char *x_ = (expected);                                              \
        ++g_checks;                                                               \
        if (a_ == NULL || x_ == NULL || strcmp(a_, x_) != 0) {                    \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  \"%s\" != \"%s\"\n",              \
                          __FILE__, __LINE__, a_ ? a_ : "(null)",                   \
                          x_ ? x_ : "(null)");                                    \
        }                                                                         \
    } while (0)

/* A0-A3 的「未验不得判通过」公共断言：证据不足时结果不得是 LEGAL */
#define CHECK_NOT_LEGAL(actual) CHECK_TRUE((actual) != TRI_LEGAL)

/* ------------------------------------------------------------------ 夹具 */

static const char DIG_OLD[] =
    "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a";
static const char DIG_NEW[] =
    "c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92";
static const char DIG_ALT[] =
    "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";

static lv_arena *make_arena(size_t bytes)
{
    lv_arena *a = lv_arena_create(bytes);

    CHECK_TRUE(a != NULL);
    return a;
}

static lv_boot *make_boot(lv_arena *a)
{
    lv_boot *b = lv_boot_begin(a, "0.9.0", "1.0.0");

    CHECK_TRUE(b != NULL);
    return b;
}

static void advance_upto(lv_boot *b, lv_boot_step last)
{
    lv_boot_step s;

    for (s = BOOT_STEP_LOAD; (int)s <= (int)last; s = (lv_boot_step)((int)s + 1)) {
        CHECK_OK(lv_boot_advance(b, s));
    }
}

static void note_all_evidence(lv_boot *b)
{
    CHECK_OK(lv_boot_note_state(b, "state.S"));
    CHECK_OK(lv_boot_note_selfcheck_ok(b, true));
    CHECK_OK(lv_boot_note_artifact(b, DIG_NEW, true));
    CHECK_OK(lv_boot_note_old_digest(b, DIG_OLD));
}

/* ------------------------------------------------------------------ 六步 */

static void test_begin_validation(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_arena *tiny = make_arena(8u);
    lv_boot *b;
    lv_boot *b2;

    CHECK_TRUE(lv_boot_begin(NULL, "0.9", "1.0") == NULL);
    CHECK_TRUE(lv_boot_begin(a, NULL, "1.0") == NULL);
    CHECK_TRUE(lv_boot_begin(a, "0.9", NULL) == NULL);
    CHECK_TRUE(lv_boot_begin(a, "", "1.0") == NULL);
    CHECK_TRUE(lv_boot_begin(a, "0.9", "") == NULL);
    /* arena 不足：返回 NULL，不崩溃、不静默截断 */
    CHECK_TRUE(lv_boot_begin(tiny, "0.9", "1.0") == NULL);

    b = lv_boot_begin(a, "0.9.0", "1.0.0");
    b2 = lv_boot_begin(a, "0.9.0", "1.0.0");
    CHECK_TRUE(b != NULL);
    CHECK_TRUE(b2 != NULL);
    CHECK_TRUE(b != b2);

    lv_arena_destroy(tiny);
    lv_arena_destroy(a);
}

static void test_initial_state(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    /* A 起点不在五步内：step_of 的哨兵是 BOOT__COUNT，名称稳定且不冒名五步 */
    CHECK_TRUE(lv_boot_step_of(b) == BOOT__COUNT);
    CHECK_STR(lv_boot_step_name(lv_boot_step_of(b)), "A_START");
    CHECK_TRUE(lv_boot_step_of(NULL) == BOOT__COUNT);

    /* 未记录任何证据：四判据一律 UNDECIDABLE（未验不得判通过） */
    CHECK_TRI(lv_boot_check_a0(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a1(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a2(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a0(NULL), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a1(NULL), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a2(NULL), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a3(NULL), TRI_UNDECIDABLE);

    /* 状态 S 未进受治理域 */
    CHECK_TRUE(lv_boot_state_key(b) == NULL);
    CHECK_TRUE(lv_boot_state_key(NULL) == NULL);

    lv_arena_destroy(a);
}

static void test_step_names(void)
{
    static const lv_boot_step steps[] = {
        BOOT_STEP_LOAD, BOOT_STEP_SERIALIZE, BOOT_STEP_TAKEOVER,
        BOOT_STEP_SERVE, BOOT_STEP_COMMIT
    };
    static const char *names[] = {
        "LOAD", "SERIALIZE", "TAKEOVER", "SERVE", "COMMIT"
    };
    size_t i;
    size_t j;

    for (i = 0u; i < sizeof steps / sizeof steps[0]; ++i) {
        CHECK_STR(lv_boot_step_name(steps[i]), names[i]);
    }
    CHECK_STR(lv_boot_step_name(BOOT__COUNT), "A_START");
    /* 非法造型：稳定哨兵，不返回 NULL，也不冒名五步之一 */
    CHECK_STR(lv_boot_step_name((lv_boot_step)42), "UNKNOWN_STEP");
    CHECK_STR(lv_boot_step_name((lv_boot_step)-7), "UNKNOWN_STEP");

    /* 七个名字两两不同（含哨兵）：名称表是单射，不允许两个状态同名 */
    for (i = 0u; i < sizeof steps / sizeof steps[0]; ++i) {
        for (j = i + 1u; j < sizeof steps / sizeof steps[0]; ++j) {
            CHECK_TRUE(strcmp(names[i], names[j]) != 0);
        }
        CHECK_TRUE(strcmp(names[i], "A_START") != 0);
        CHECK_TRUE(strcmp(names[i], "UNKNOWN_STEP") != 0);
    }
    CHECK_TRUE(strcmp("A_START", "UNKNOWN_STEP") != 0);
}

static void test_advance_sequence(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    CHECK_OK(lv_boot_advance(b, BOOT_STEP_LOAD));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_LOAD);
    CHECK_OK(lv_boot_advance(b, BOOT_STEP_SERIALIZE));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_SERIALIZE);
    CHECK_OK(lv_boot_advance(b, BOOT_STEP_TAKEOVER));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_TAKEOVER);
    CHECK_OK(lv_boot_advance(b, BOOT_STEP_SERVE));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_SERVE);
    CHECK_OK(lv_boot_advance(b, BOOT_STEP_COMMIT));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_COMMIT);

    /* F 之后没有下一步 */
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_COMMIT), E_NOT_READY);
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_COMMIT);

    lv_arena_destroy(a);
}

static void test_advance_rejects_skip_repeat_backwards(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    /* 从 A 直接跳：四个方向都非法，且状态零变更（A0 仍 UNDECIDABLE） */
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_SERIALIZE), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_TAKEOVER), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_SERVE), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_COMMIT), E_NOT_READY);
    CHECK_TRUE(lv_boot_step_of(b) == BOOT__COUNT);
    CHECK_TRI(lv_boot_check_a0(b), TRI_UNDECIDABLE);

    CHECK_OK(lv_boot_advance(b, BOOT_STEP_LOAD));
    /* 重复同一步 / 跳步 / 回退 */
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_LOAD), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_TAKEOVER), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_SERVE), E_NOT_READY);
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_COMMIT), E_NOT_READY);
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_LOAD);

    CHECK_OK(lv_boot_advance(b, BOOT_STEP_SERIALIZE));
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_LOAD), E_NOT_READY); /* 回退 */
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_SERIALIZE);

    /* 非法入参（不是六步之一）是 E_INTERNAL，不是 E_NOT_READY */
    CHECK_ERR(lv_boot_advance(b, BOOT__COUNT), E_INTERNAL);
    CHECK_ERR(lv_boot_advance(b, (lv_boot_step)99), E_INTERNAL);
    CHECK_ERR(lv_boot_advance(b, (lv_boot_step)-1), E_INTERNAL);
    CHECK_ERR(lv_boot_advance(NULL, BOOT_STEP_TAKEOVER), E_INTERNAL);
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_SERIALIZE);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 状态 S */

static void test_note_state_and_governed_domain(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);
    const char *first;
    char big[300];

    CHECK_ERR(lv_boot_note_state(NULL, "state.S"), E_INTERNAL);
    CHECK_ERR(lv_boot_note_state(b, NULL), E_INTERNAL);
    CHECK_ERR(lv_boot_note_state(b, ""), E_INTERNAL);
    CHECK_TRUE(lv_boot_state_key(b) == NULL);

    CHECK_OK(lv_boot_note_state(b, "state.S1"));
    CHECK_STR(lv_boot_state_key(b), "state.S1");

    /* 证据写入是「新字符串对象 + 指针替换」：旧串不被改写（不可变） */
    first = lv_boot_state_key(b);
    CHECK_OK(lv_boot_note_state(b, "state.S2"));
    CHECK_STR(lv_boot_state_key(b), "state.S2");
    CHECK_STR(first, "state.S1");
    CHECK_TRUE(first != lv_boot_state_key(b));

    /* 无任意长度上限（只受 arena 容量限制）：超长 key 合法记入 */
    (void)memset(big, 'k', sizeof big - 1u);
    big[sizeof big - 1u] = '\0';
    CHECK_OK(lv_boot_note_state(b, big));
    CHECK_TRUE(lv_boot_state_key(b) != NULL);
    CHECK_TRUE(strcmp(lv_boot_state_key(b), big) == 0);

    /* 未记录 key 时 A3 不得判 LEGAL（§8.11 细节一） */
    {
        lv_boot *c = make_boot(a);
        CHECK_OK(lv_boot_note_artifact(c, DIG_NEW, true));
        CHECK_OK(lv_boot_note_old_digest(c, DIG_OLD));
        CHECK_TRI(lv_boot_check_a3(c), TRI_UNDECIDABLE);
        CHECK_OK(lv_boot_note_state(c, "state.S"));
        CHECK_TRI(lv_boot_check_a3(c), TRI_LEGAL);
    }

    lv_arena_destroy(a);
}

/* arena 恰好耗尽：证据写入原子失败（状态零变更），不崩溃 */
static void test_evidence_atomic_on_arena_full(void)
{
    lv_arena *probe = make_arena(1u << 20);
    lv_boot *pb = make_boot(probe);
    size_t used = lv_arena_used(probe);
    lv_arena *exact;
    lv_boot *eb;

    CHECK_TRUE(pb != NULL);
    lv_arena_destroy(probe);

    exact = make_arena(used);
    eb = lv_boot_begin(exact, "0.9.0", "1.0.0");
    CHECK_TRUE(eb != NULL);
    CHECK_TRUE(lv_arena_used(exact) == used);

    /* 任何需要字符串副本的写入都失败：E_ARENA_FULL，且不写半成品 */
    CHECK_ERR(lv_boot_note_state(eb, "state.S"), E_ARENA_FULL);
    CHECK_TRUE(lv_boot_state_key(eb) == NULL);
    CHECK_ERR(lv_boot_note_artifact(eb, DIG_NEW, true), E_ARENA_FULL);
    CHECK_TRI(lv_boot_check_a2(eb), TRI_UNDECIDABLE);
    CHECK_ERR(lv_boot_note_old_digest(eb, DIG_OLD), E_ARENA_FULL);
    CHECK_TRI(lv_boot_check_a3(eb), TRI_UNDECIDABLE);

    /* 不分配的写入仍可用：自检证据与步推进与 arena 容量无关 */
    CHECK_OK(lv_boot_note_selfcheck_ok(eb, true));
    CHECK_TRI(lv_boot_check_a1(eb), TRI_LEGAL);
    CHECK_OK(lv_boot_advance(eb, BOOT_STEP_LOAD));
    CHECK_TRI(lv_boot_check_a0(eb), TRI_LEGAL);

    lv_arena_destroy(exact);
}

/* ------------------------------------------------------------------ A1 */

static void test_selfcheck_evidence_and_a1(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    CHECK_TRI(lv_boot_check_a1(b), TRI_UNDECIDABLE);
    CHECK_ERR(lv_boot_note_selfcheck_ok(NULL, true), E_INTERNAL);
    CHECK_ERR(lv_boot_note_selfcheck_ok(NULL, false), E_INTERNAL);

    /* 自检失败项非空 = 明确的假：判 PROBLEM，不降格成 UNDECIDABLE */
    CHECK_OK(lv_boot_note_selfcheck_ok(b, false));
    CHECK_TRI(lv_boot_check_a1(b), TRI_PROBLEM);

    /* 证据可更正（最后一次记录为准），但只在提交前 */
    CHECK_OK(lv_boot_note_selfcheck_ok(b, true));
    CHECK_TRI(lv_boot_check_a1(b), TRI_LEGAL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ A2 */

static void test_artifact_evidence_and_a2(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);
    lv_boot *c;
    lv_boot *d;

    CHECK_TRI(lv_boot_check_a2(b), TRI_UNDECIDABLE);
    CHECK_ERR(lv_boot_note_artifact(NULL, DIG_NEW, true), E_INTERNAL);
    CHECK_ERR(lv_boot_note_artifact(b, NULL, true), E_INTERNAL);
    CHECK_ERR(lv_boot_note_artifact(b, "", true), E_INTERNAL);

    CHECK_OK(lv_boot_note_artifact(b, DIG_NEW, true));
    CHECK_TRI(lv_boot_check_a2(b), TRI_LEGAL);
    CHECK_OK(lv_boot_note_artifact(b, DIG_NEW, false));
    CHECK_TRI(lv_boot_check_a2(b), TRI_PROBLEM);

    /* A2 只由外部输入 conforms_old_spec 承载，不依赖 state_key（取证纪律表） */
    c = make_boot(a);
    CHECK_OK(lv_boot_note_artifact(c, DIG_NEW, true));
    CHECK_TRUE(lv_boot_state_key(c) == NULL);
    CHECK_TRI(lv_boot_check_a2(c), TRI_LEGAL);

    /* A2 与 A3 不得合流 1：摘要相同（A3 是确定的假）但 conforms=true -> A2 LEGAL */
    CHECK_OK(lv_boot_note_old_digest(c, DIG_NEW));
    CHECK_OK(lv_boot_note_state(c, "state.S"));
    CHECK_TRI(lv_boot_check_a2(c), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a3(c), TRI_PROBLEM);

    /* A2 与 A3 不得合流 2：摘要不同（A3 合法）但 conforms=false -> A2 PROBLEM */
    d = make_boot(a);
    CHECK_OK(lv_boot_note_artifact(d, DIG_NEW, false));
    CHECK_OK(lv_boot_note_old_digest(d, DIG_OLD));
    CHECK_OK(lv_boot_note_state(d, "state.S"));
    CHECK_TRI(lv_boot_check_a2(d), TRI_PROBLEM);
    CHECK_TRI(lv_boot_check_a3(d), TRI_LEGAL);

    /* 本层不发明 digest 语法（不透明字符串，不校验十六进制） */
    {
        lv_boot *e = make_boot(a);
        CHECK_OK(lv_boot_note_artifact(e, "not-a-hex-digest", true));
        CHECK_TRI(lv_boot_check_a2(e), TRI_LEGAL);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ A3 */

static void test_old_digest_evidence_and_a3(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);
    lv_boot *c;
    lv_boot *d;

    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE);
    CHECK_ERR(lv_boot_note_old_digest(NULL, DIG_OLD), E_INTERNAL);
    CHECK_ERR(lv_boot_note_old_digest(b, NULL), E_INTERNAL);
    CHECK_ERR(lv_boot_note_old_digest(b, ""), E_INTERNAL);

    CHECK_OK(lv_boot_note_old_digest(b, DIG_OLD));
    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE); /* 缺 artifact */
    CHECK_OK(lv_boot_note_artifact(b, DIG_NEW, true));
    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE); /* 缺 state_key（细节一） */
    CHECK_OK(lv_boot_note_state(b, "state.S"));
    CHECK_TRI(lv_boot_check_a3(b), TRI_LEGAL);

    /* 摘要逐字相同 = 确定的假（复制）：PROBLEM */
    CHECK_OK(lv_boot_note_artifact(b, DIG_OLD, true));
    CHECK_TRI(lv_boot_check_a3(b), TRI_PROBLEM);

    /* 覆盖为不同摘要：回到 LEGAL（逆/更正在提交前允许） */
    CHECK_OK(lv_boot_note_artifact(b, DIG_ALT, true));
    CHECK_TRI(lv_boot_check_a3(b), TRI_LEGAL);

    /* D-15：摘要相同是确定的假，即使缺 state_key 也判 PROBLEM（不降格） */
    c = make_boot(a);
    CHECK_OK(lv_boot_note_artifact(c, DIG_OLD, true));
    CHECK_OK(lv_boot_note_old_digest(c, DIG_OLD));
    CHECK_TRUE(lv_boot_state_key(c) == NULL);
    CHECK_TRI(lv_boot_check_a3(c), TRI_PROBLEM);

    /* 缺 artifact 但 old_digest 在：UNDECIDABLE，不得判通过 */
    d = make_boot(a);
    CHECK_OK(lv_boot_note_state(d, "state.S"));
    CHECK_OK(lv_boot_note_old_digest(d, DIG_OLD));
    CHECK_TRI(lv_boot_check_a3(d), TRI_UNDECIDABLE);
    CHECK_NOT_LEGAL(lv_boot_check_a3(d));

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 统一流程 */

static void test_full_pipeline_and_commit_freeze(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    note_all_evidence(b);
    advance_upto(b, BOOT_STEP_COMMIT);

    CHECK_TRI(lv_boot_check_a0(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a1(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a2(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a3(b), TRI_LEGAL);

    /* F 是登记点：提交后 abort 不得假装可逆（§8.9 F 的逆不在上下文内） */
    CHECK_ERR(lv_boot_abort(b), E_NOT_READY);
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_COMMIT);

    /* 提交后不再接受推进与证据写入（事务关闭） */
    CHECK_ERR(lv_boot_advance(b, BOOT_STEP_COMMIT), E_NOT_READY);
    CHECK_ERR(lv_boot_note_state(b, "state.S2"), E_NOT_READY);
    CHECK_ERR(lv_boot_note_selfcheck_ok(b, false), E_NOT_READY);
    CHECK_ERR(lv_boot_note_artifact(b, DIG_ALT, false), E_NOT_READY);
    CHECK_ERR(lv_boot_note_old_digest(b, DIG_ALT), E_NOT_READY);

    /* 拒绝写入后证据不变（冻结） */
    CHECK_STR(lv_boot_state_key(b), "state.S");
    CHECK_TRI(lv_boot_check_a1(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a2(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a3(b), TRI_LEGAL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 逆 */

static void test_abort_restores_start_values(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);
    size_t used;

    /* 起点 abort 幂等：没有可撤的东西，成功且不动 */
    CHECK_OK(lv_boot_abort(b));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT__COUNT);
    CHECK_OK(lv_boot_abort(b));

    note_all_evidence(b);
    advance_upto(b, BOOT_STEP_SERVE);
    CHECK_TRI(lv_boot_check_a0(b), TRI_LEGAL);

    used = lv_arena_used(a);
    CHECK_OK(lv_boot_abort(b));
    CHECK_TRUE(lv_arena_used(a) == used); /* 逆不分配 */
    CHECK_TRUE(lv_boot_step_of(b) == BOOT__COUNT);
    CHECK_TRUE(lv_boot_state_key(b) == NULL);
    CHECK_TRI(lv_boot_check_a0(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a1(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a2(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE);

    /* 幂等：二次 abort 仍成功，状态仍是起点（不是「清空成别的」） */
    CHECK_OK(lv_boot_abort(b));
    CHECK_TRUE(lv_boot_step_of(b) == BOOT__COUNT);
    CHECK_TRI(lv_boot_check_a0(b), TRI_UNDECIDABLE);

    /* 回滚后可重跑：顺序推进仍然成立，旧证据不会残留 */
    CHECK_OK(lv_boot_advance(b, BOOT_STEP_LOAD));
    CHECK_TRI(lv_boot_check_a0(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a1(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a2(b), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a3(b), TRI_UNDECIDABLE);

    CHECK_ERR(lv_boot_abort(NULL), E_INTERNAL);

    lv_arena_destroy(a);
}

static void test_commit_is_irreversible(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);

    note_all_evidence(b);
    advance_upto(b, BOOT_STEP_COMMIT);
    CHECK_ERR(lv_boot_abort(b), E_NOT_READY);
    CHECK_ERR(lv_boot_abort(b), E_NOT_READY); /* 反复 abort 也不得把提交撤掉 */
    CHECK_TRUE(lv_boot_step_of(b) == BOOT_STEP_COMMIT);
    CHECK_TRI(lv_boot_check_a1(b), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a3(b), TRI_LEGAL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 性质 */

static void test_zero_alloc_hot_path(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b = make_boot(a);
    size_t used;
    unsigned i;

    note_all_evidence(b);
    used = lv_arena_used(a);

    /* 推进 / 判定 / 名称 / abort 全部不分配 */
    advance_upto(b, BOOT_STEP_COMMIT);
    CHECK_TRUE(lv_arena_used(a) == used);
    for (i = 0u; i < 4u; ++i) {
        (void)lv_boot_check_a0(b);
        (void)lv_boot_check_a1(b);
        (void)lv_boot_check_a2(b);
        (void)lv_boot_check_a3(b);
        (void)lv_boot_step_of(b);
        (void)lv_boot_step_name(BOOT_STEP_SERVE);
    }
    CHECK_TRUE(lv_arena_used(a) == used);

    /* 另起一个对象验证 abort 也不分配（上面那个已提交不能 abort） */
    {
        lv_boot *c = make_boot(a);
        size_t used2;

        note_all_evidence(c);
        advance_upto(c, BOOT_STEP_SERVE);
        used2 = lv_arena_used(a);
        CHECK_OK(lv_boot_abort(c));
        CHECK_TRUE(lv_arena_used(a) == used2);
    }

    lv_arena_destroy(a);
}

static void test_objects_are_independent(void)
{
    lv_arena *a = make_arena(1u << 16);
    lv_boot *b1 = lv_boot_begin(a, "0.9.0", "1.0.0");
    lv_boot *b2 = lv_boot_begin(a, "1.0.0", "1.1.0");

    CHECK_TRUE(b1 != NULL);
    CHECK_TRUE(b2 != NULL);

    CHECK_OK(lv_boot_note_state(b1, "state.one"));
    CHECK_OK(lv_boot_note_selfcheck_ok(b1, true));
    CHECK_OK(lv_boot_advance(b1, BOOT_STEP_LOAD));
    CHECK_TRI(lv_boot_check_a0(b1), TRI_LEGAL);
    CHECK_TRI(lv_boot_check_a1(b1), TRI_LEGAL);

    /* b2 完全不受 b1 影响 */
    CHECK_TRUE(lv_boot_step_of(b2) == BOOT__COUNT);
    CHECK_TRUE(lv_boot_state_key(b2) == NULL);
    CHECK_TRI(lv_boot_check_a0(b2), TRI_UNDECIDABLE);
    CHECK_TRI(lv_boot_check_a1(b2), TRI_UNDECIDABLE);

    CHECK_OK(lv_boot_abort(b1));
    CHECK_TRUE(lv_boot_step_of(b1) == BOOT__COUNT);
    CHECK_TRUE(lv_boot_step_of(b2) == BOOT__COUNT);

    lv_arena_destroy(a);
}

int main(void)
{
    test_begin_validation();
    test_initial_state();
    test_step_names();
    test_advance_sequence();
    test_advance_rejects_skip_repeat_backwards();
    test_note_state_and_governed_domain();
    test_evidence_atomic_on_arena_full();
    test_selfcheck_evidence_and_a1();
    test_artifact_evidence_and_a2();
    test_old_digest_evidence_and_a3();
    test_full_pipeline_and_commit_freeze();
    test_abort_restores_start_values();
    test_commit_is_irreversible();
    test_zero_alloc_hot_path();
    test_objects_are_independent();

    (void)fprintf(stderr, "test_boot: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "test_boot FAILED\n");
        return 1;
    }
    (void)printf("test_boot PASS (%u checks)\n", g_checks);
    return 0;
}
