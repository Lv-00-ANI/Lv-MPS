/* adv_boot_fuzz.c -- B5-v 证伪攻击：自举六步 + 四判据的随机差分模型
 *
 * 被攻击主张（report-B5b 的 R1/R2/R5-R9 + boot.h 注释）：
 *   「六步只允许 +1 顺序推进（跳步/重复/回退 -> E_NOT_READY）；
 *     F 是登记点：提交后拒绝推进/证据写入/abort，证据冻结；
 *     A0 由 LOAD 步承载；A1/A2 的确定假 -> PROBLEM，证据不足 -> UNDECIDABLE；
 *     A3 缺 state_key/artifact/old_digest -> UNDECIDABLE，摘要逐字相同 -> PROBLEM（D-15）；
 *     abort 回到 begin 旧值（step 回 A 哨兵、证据全清）。」
 *
 * 主张者：h-boot（B5-b 实现包）。
 *
 * 攻击方向（实现者的单测是「按剧本走」；本用例换一套工具）：
 *   用确定性 PRNG 生成大量随机 API 序列（合法/非法步形、证据乱序写入、覆盖、
 *   提交后继续调用、反复 abort、超长串），用一个**独立影子模型**逐步推导
 *   期望的返回值/三态/步游标/证据值，与实际实现比较；并断言：
 *     - 被拒调用不得改变任何可观测量（无静默副作用）；
 *     - advance/check/abort/step_of/step_name 热路径零分配；
 *     - 提交后事务关闭：四判据证据冻结、推进/写入/abort 全部被拒；
 *     - abort 后证据与游标回到起点（幂等）。
 *   影子模型只由 boot.h 的公开契约与报告公开的三态规则推导，不复用单测辅助函数。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/boot.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

#define ADV_CHECK(cond, ...)                                                  \
    do {                                                                      \
        if (!(cond)) {                                                        \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__,         \
                          __LINE__);                                          \
            (void)fprintf(stderr, __VA_ARGS__);                               \
            (void)fputc('\n', stderr);                                        \
            g_bad++;                                                          \
        }                                                                     \
    } while (0)

static uint64_t g_rng = 0xD1B54A32D192ED03ull;

static uint32_t rnd_below(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)((g_rng >> 17) % (uint64_t)n);
}

/* ------------------------------------------------------------------ 影子模型 */

typedef struct {
    int32_t     step;        /* -1 = A 起点；0..4 = B..F 已完成 */
    const char *state_key;   /* NULL = 未记录 */
    bool        sc_set;
    bool        sc_ok;
    const char *artifact;    /* NULL = 未记录 */
    bool        conforms;
    const char *old_digest;  /* NULL = 未记录 */
} adv_model;

static const char *const KEYS[] = { "state.S", "state.S2", "state.other" };
static const char *const DIGS[] = { "dig-new", "dig-old", "dig-copy" };

static void model_clear_evidence(adv_model *m)
{
    m->state_key = NULL;
    m->sc_set = false;
    m->sc_ok = false;
    m->artifact = NULL;
    m->conforms = false;
    m->old_digest = NULL;
}

static void model_begin(adv_model *m)
{
    (void)memset(m, 0, sizeof *m);
    m->step = -1;
    model_clear_evidence(m);
}

static lv_tri model_a0(const adv_model *m)
{
    return m->step >= (int32_t)BOOT_STEP_LOAD ? TRI_LEGAL : TRI_UNDECIDABLE;
}

static lv_tri model_a1(const adv_model *m)
{
    if (!m->sc_set) {
        return TRI_UNDECIDABLE;
    }
    return m->sc_ok ? TRI_LEGAL : TRI_PROBLEM;
}

static lv_tri model_a2(const adv_model *m)
{
    if (m->artifact == NULL) {
        return TRI_UNDECIDABLE;
    }
    return m->conforms ? TRI_LEGAL : TRI_PROBLEM;
}

static lv_tri model_a3(const adv_model *m)
{
    /* D-15：确定的假（逐字复制）支配缺证据 */
    if (m->artifact != NULL && m->old_digest != NULL
        && strcmp(m->artifact, m->old_digest) == 0) {
        return TRI_PROBLEM;
    }
    if (m->state_key == NULL || m->artifact == NULL || m->old_digest == NULL) {
        return TRI_UNDECIDABLE;
    }
    return TRI_LEGAL;
}

/* 可观测量（用于「被拒调用无副作用」） */
typedef struct {
    lv_boot_step step;
    const char  *state_key; /* 拷贝到缓冲后置 NULL 标记 */
    char         key_copy[64];
    bool         has_key;
    lv_tri       a0;
    lv_tri       a1;
    lv_tri       a2;
    lv_tri       a3;
} adv_obs;

static void obs_take(const lv_boot *b, adv_obs *o)
{
    const char *k = lv_boot_state_key(b);

    (void)memset(o, 0, sizeof *o);
    o->step = lv_boot_step_of(b);
    o->has_key = (k != NULL);
    if (k != NULL) {
        size_t n = strlen(k);

        if (n >= sizeof o->key_copy) {
            n = sizeof o->key_copy - 1u;
        }
        (void)memcpy(o->key_copy, k, n);
        o->key_copy[n] = '\0';
    }
    o->a0 = lv_boot_check_a0(b);
    o->a1 = lv_boot_check_a1(b);
    o->a2 = lv_boot_check_a2(b);
    o->a3 = lv_boot_check_a3(b);
}

static int obs_same(const adv_obs *x, const adv_obs *y)
{
    return x->step == y->step && x->has_key == y->has_key
        && (!x->has_key || strcmp(x->key_copy, y->key_copy) == 0)
        && x->a0 == y->a0 && x->a1 == y->a1 && x->a2 == y->a2 && x->a3 == y->a3;
}

/* 对照判据：实际判据值 == 影子模型 */
static void check_criteria(const lv_boot *b, const adv_model *m, const char *where)
{
    ADV_CHECK(lv_boot_check_a0(b) == model_a0(m),
              "%s：A0=%s，模型=%s", where, lv_tri_name(lv_boot_check_a0(b)),
              lv_tri_name(model_a0(m)));
    ADV_CHECK(lv_boot_check_a1(b) == model_a1(m),
              "%s：A1=%s，模型=%s", where, lv_tri_name(lv_boot_check_a1(b)),
              lv_tri_name(model_a1(m)));
    ADV_CHECK(lv_boot_check_a2(b) == model_a2(m),
              "%s：A2=%s，模型=%s", where, lv_tri_name(lv_boot_check_a2(b)),
              lv_tri_name(model_a2(m)));
    ADV_CHECK(lv_boot_check_a3(b) == model_a3(m),
              "%s：A3=%s，模型=%s", where, lv_tri_name(lv_boot_check_a3(b)),
              lv_tri_name(model_a3(m)));

    /* 步游标 */
    if (m->step < 0) {
        ADV_CHECK(lv_boot_step_of(b) == BOOT__COUNT,
                  "%s：A 起点 step_of 不是 BOOT__COUNT 哨兵", where);
    } else {
        ADV_CHECK(lv_boot_step_of(b) == (lv_boot_step)m->step,
                  "%s：step_of=%s，模型=%s", where,
                  lv_boot_step_name(lv_boot_step_of(b)),
                  lv_boot_step_name((lv_boot_step)m->step));
    }

    /* 受治理状态 key */
    {
        const char *k = lv_boot_state_key(b);

        if (m->state_key == NULL) {
            ADV_CHECK(k == NULL, "%s：state_key 应为未记录（NULL），实际非 NULL", where);
        } else {
            ADV_CHECK(k != NULL && strcmp(k, m->state_key) == 0,
                      "%s：state_key 记录值与模型不符", where);
        }
    }
}

/* ------------------------------------------------------------------ 单条序列 */

enum {
    OP_ADVANCE_VALID = 0,
    OP_ADVANCE_INVALID,
    OP_ABORT,
    OP_NOTE_STATE,
    OP_NOTE_SELFCHECK,
    OP_NOTE_ARTIFACT,
    OP_NOTE_OLD_DIGEST,
    OP_CHECK,
    OP_NOTE_STATE_LONG,
    OP_NAMES,
    OP_COUNT
};

static lv_arena *g_arena;

static void run_one(uint32_t seq)
{
    lv_boot    *b;
    adv_model   m;
    uint32_t    step;
    char        where[96];
    static char long_key[300];

    (void)memset(long_key, 'k', sizeof long_key - 1u);
    long_key[sizeof long_key - 1u] = '\0';

    lv_arena_reset(g_arena);
    b = lv_boot_begin(g_arena, "0.9.0", "1.0.0");
    if (b == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: begin (seq %u)\n", (unsigned)seq);
        g_bad++;
        return;
    }
    model_begin(&m);
    check_criteria(b, &m, "begin");

    for (step = 0u; step < 40u; ++step) {
        adv_obs  before;
        adv_obs  after;
        size_t   used_before;
        lv_err   e = E_INTERNAL;
        int      alloc_expected = 0; /* 本次调用是否允许分配（仅成功写字符串证据） */
        uint32_t op = rnd_below((uint32_t)OP_COUNT);

        (void)snprintf(where, sizeof where, "seq=%u op=%u step=%u",
                       (unsigned)seq, (unsigned)op, (unsigned)step);
        obs_take(b, &before);
        used_before = lv_arena_used(g_arena);

        switch (op) {
        case OP_ADVANCE_VALID:
            {
                lv_boot_step to = (lv_boot_step)rnd_below(5u);

                e = lv_boot_advance(b, to);
                if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                    ADV_CHECK(e == E_NOT_READY,
                              "%s：提交后 advance(%s) 返回 %s，应 E_NOT_READY",
                              where, lv_boot_step_name(to), lv_err_name(e));
                    ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT,
                              "%s：提交后 advance 改动了游标", where);
                } else if ((int32_t)to == m.step + 1) {
                    ADV_CHECK(e == LV_OK, "%s：合法推进 %s 返回 %s",
                              where, lv_boot_step_name(to), lv_err_name(e));
                    m.step = (int32_t)to;
                } else {
                    ADV_CHECK(e == E_NOT_READY,
                              "%s：跳步/重复/回退 %s 返回 %s，应 E_NOT_READY",
                              where, lv_boot_step_name(to), lv_err_name(e));
                }
            }
            break;
        case OP_ADVANCE_INVALID:
            {
                static const int32_t bad[] = { 5, 6, 42, -1 };
                lv_boot_step to = (lv_boot_step)bad[rnd_below(4u)];

                e = lv_boot_advance(b, to);
                ADV_CHECK(e != LV_OK, "%s：非法步形 %d 被接受",
                          where, (int)bad[0]);
                ADV_CHECK(lv_boot_step_of(b) == before.step,
                          "%s：非法步形改变了游标", where);
            }
            break;
        case OP_ABORT:
            e = lv_boot_abort(b);
            if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                ADV_CHECK(e == E_NOT_READY,
                          "%s：提交后 abort 返回 %s，应 E_NOT_READY（不得假装可逆）",
                          where, lv_err_name(e));
                ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT,
                          "%s：被拒 abort 改动了已提交对象", where);
            } else {
                ADV_CHECK(e == LV_OK, "%s：未提交 abort 返回 %s", where, lv_err_name(e));
                m.step = -1;
                model_clear_evidence(&m);
                /* 幂等：再 abort 仍成功且状态不变 */
                ADV_CHECK(lv_boot_abort(b) == LV_OK,
                          "%s：重复 abort 不幂等（第二次被拒）", where);
                m.step = -1;
                model_clear_evidence(&m);
            }
            break;
        case OP_NOTE_STATE:
            {
                uint32_t pick = rnd_below(5u);

                if (pick == 3u || pick == 4u) {
                    const char *bad_key = (pick == 3u) ? NULL : "";

                    e = lv_boot_note_state(b, bad_key);
                    ADV_CHECK(e != LV_OK, "%s：非法 state key 被接受", where);
                } else {
                    const char *key = KEYS[pick];

                    e = lv_boot_note_state(b, key);
                    if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                        ADV_CHECK(e == E_NOT_READY,
                                  "%s：提交后 note_state 返回 %s，应 E_NOT_READY",
                                  where, lv_err_name(e));
                    } else {
                        ADV_CHECK(e == LV_OK, "%s：合法 note_state 返回 %s",
                                  where, lv_err_name(e));
                        m.state_key = key;
                        alloc_expected = 1;
                    }
                }
            }
            break;
        case OP_NOTE_STATE_LONG:
            e = lv_boot_note_state(b, long_key);
            if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                ADV_CHECK(e == E_NOT_READY,
                          "%s：提交后 note_state(长串) 返回 %s", where, lv_err_name(e));
            } else {
                ADV_CHECK(e == LV_OK, "%s：合法长 state key 被拒", where);
                m.state_key = long_key;
                alloc_expected = 1;
            }
            break;
        case OP_NOTE_SELFCHECK:
            {
                bool ok = (rnd_below(2u) == 0u);

                e = lv_boot_note_selfcheck_ok(b, ok);
                if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                    ADV_CHECK(e == E_NOT_READY,
                              "%s：提交后 note_selfcheck_ok 返回 %s",
                              where, lv_err_name(e));
                } else {
                    ADV_CHECK(e == LV_OK, "%s：合法 note_selfcheck_ok 返回 %s",
                              where, lv_err_name(e));
                    m.sc_set = true;
                    m.sc_ok = ok;
                }
            }
            break;
        case OP_NOTE_ARTIFACT:
            {
                uint32_t pick = rnd_below(5u);
                bool conforms = (rnd_below(2u) == 0u);

                if (pick == 3u || pick == 4u) {
                    const char *bad_dig = (pick == 3u) ? NULL : "";

                    e = lv_boot_note_artifact(b, bad_dig, conforms);
                    ADV_CHECK(e != LV_OK, "%s：非法 artifact 摘要被接受", where);
                } else {
                    const char *dig = DIGS[pick];

                    e = lv_boot_note_artifact(b, dig, conforms);
                    if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                        ADV_CHECK(e == E_NOT_READY,
                                  "%s：提交后 note_artifact 返回 %s",
                                  where, lv_err_name(e));
                    } else {
                        ADV_CHECK(e == LV_OK, "%s：合法 note_artifact 返回 %s",
                                  where, lv_err_name(e));
                        m.artifact = dig;
                        m.conforms = conforms;
                        alloc_expected = 1;
                    }
                }
            }
            break;
        case OP_NOTE_OLD_DIGEST:
            {
                uint32_t pick = rnd_below(5u);

                if (pick == 3u || pick == 4u) {
                    const char *bad_dig = (pick == 3u) ? NULL : "";

                    e = lv_boot_note_old_digest(b, bad_dig);
                    ADV_CHECK(e != LV_OK, "%s：非法旧摘要被接受", where);
                } else {
                    const char *dig = DIGS[pick];

                    e = lv_boot_note_old_digest(b, dig);
                    if (m.step == (int32_t)BOOT_STEP_COMMIT) {
                        ADV_CHECK(e == E_NOT_READY,
                                  "%s：提交后 note_old_digest 返回 %s",
                                  where, lv_err_name(e));
                    } else {
                        ADV_CHECK(e == LV_OK, "%s：合法 note_old_digest 返回 %s",
                                  where, lv_err_name(e));
                        m.old_digest = dig;
                        alloc_expected = 1;
                    }
                }
            }
            break;
        case OP_CHECK:
            e = LV_OK; /* 只读：判据由 check_criteria 对照 */
            break;
        case OP_NAMES:
            e = LV_OK;
            ADV_CHECK(lv_boot_step_name(BOOT__COUNT) != NULL, "%s：A 起点名称 NULL", where);
            ADV_CHECK(lv_boot_step_name((lv_boot_step)7) != NULL,
                      "%s：非法步形名称 NULL", where);
            break;
        default:
            e = E_INTERNAL;
            ADV_CHECK(0, "%s：内部：未知 op", where);
            break;
        }

        /* 被拒调用不得有任何可观测副作用 */
        if (e != LV_OK) {
            obs_take(b, &after);
            ADV_CHECK(obs_same(&before, &after),
                      "%s：调用被拒（err=%s）但仍改变了功能状态",
                      where, lv_err_name(e));
        }

        /* 热路径零分配：除「成功写入字符串证据」外一律不得分配 */
        if (!alloc_expected) {
            ADV_CHECK(lv_arena_used(g_arena) == used_before,
                      "%s：非字符串写入路径发生了 arena 分配（%zu -> %zu）",
                      where, used_before, lv_arena_used(g_arena));
        }

        check_criteria(b, &m, where);
        if (g_bad > 25) {
            return;
        }
    }
}

int main(void)
{
    uint32_t seq;
    uint32_t nseq = 2500u;

    g_arena = lv_arena_create(1u << 16);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return EXIT_FAILURE;
    }
    for (seq = 0u; seq < nseq; ++seq) {
        run_one(seq);
        if (g_bad > 25) {
            break;
        }
    }
    lv_arena_destroy(g_arena);

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: 六步/四判据随机差分找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: %u 条随机序列（每条 40 步）与独立影子模型一致，未找到反例\n",
                 (unsigned)nseq);
    return EXIT_SUCCESS;
}
