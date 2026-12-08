/* adv_handover_fuzz.c -- B5-v 证伪攻击：随机交错序列下的 I-D/I-E/I-F/I-G 不变量
 *
 * 被攻击主张（handover.h 文件头四条不变量 / report-B5a P1-P8）：
 *   I-D 任一时刻恰有一个服务者；I-E abort 后状态与开始前一致；
 *   I-F 提交前旧实例状态不可销毁；I-G 排空完成后不得再写。
 *   以及 D-014：DRAINING 期间在途任务可写；DRAINED 起拒写。
 *
 * 主张者：h-handover（B5-a 实现包）。
 *
 * 攻击方向（实现者的手写用例是「按设计路径走一遍」；本用例换一套工具）：
 *   用确定性 PRNG 生成大量**随机交错**的 API 调用序列（进入/离开/排空/
 *   旧写/两种记账/fence/提交/中止/销毁，含失败重试、乱序、终态后继续调用），
 *   每一步后用独立的不变量检查器断言：
 *     - 服务者计数恒为 1（I-D），绝不出现 0/2；
 *     - 被拒绝的调用不得改变任何可观测量（无静默副作用）；
 *     - 相位只在合法边（INIT->{DRAINING,DRAINED,ABORTED} 等）上变化；
 *     - 安全点 = 三本账（在途/待写/后台）全零才 LEGAL；
 *     - old_write 的相位语义（DRAINING 可写；DRAINED/FENCED 拒写 E_DRAINING；
 *       COMMITTED 起 E_DESTROYED —— 裁决 A：E_DESTROYED = 实例已终止、写权永久
 *       终止，不表示内存已释放，与 registry ST_DESTROYED 一致）；
 *     - abort 成功时规范字节回到 begin 快照；快照本身永不被改写；
 *     - destroy_old 只在 COMMITTED 后成功，旧实例被销毁后写路径为 E_DESTROYED；
 *     - 规范字节（old_serving/new_serving/old_alive）与相位一致。
 *   检查器只从公开头 + 文档化契约推导，不复用单测的辅助函数。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern size_t   lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern size_t   lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern uint32_t lv_ho_pending_writes(const lv_ho *h);
extern uint32_t lv_ho_background_tasks(const lv_ho *h);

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

/* ------------------------------------------------------------------ PRNG */

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint32_t rnd_below(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)((g_rng >> 17) % (uint64_t)n);
}

/* ------------------------------------------------------------------ 可观测量 */

typedef struct {
    uint32_t      phase;
    uint32_t      serving;
    uint32_t      inflight;
    uint32_t      pending;
    uint32_t      bg;
    unsigned char state[12];
} adv_obs;

static void obs_take(lv_ho *h, adv_obs *o)
{
    (void)memset(o, 0, sizeof *o);
    o->phase    = (uint32_t)lv_ho_phase_of(h);
    o->serving  = lv_ho_serving(h);
    o->inflight = lv_ho_inflight(h);
    o->pending  = lv_ho_pending_writes(h);
    o->bg       = lv_ho_background_tasks(h);
    (void)lv_ho_state_bytes(h, o->state, sizeof o->state);
}

static int obs_same(const adv_obs *a, const adv_obs *b)
{
    return a->phase == b->phase && a->serving == b->serving
        && a->inflight == b->inflight && a->pending == b->pending
        && a->bg == b->bg && memcmp(a->state, b->state, 12u) == 0;
}

static void canon_write(unsigned char out[12], uint32_t old_s, uint32_t new_s,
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

/* ------------------------------------------------------------------ 影子账本 */

typedef struct {
    uint32_t old_inf;
    uint32_t new_inf;
    uint32_t pending;
    uint32_t bg;
    int      destroyed;
} adv_model;

static int phase_in_closed_set(uint32_t p)
{
    return p <= (uint32_t)HO_PHASE_ABORTED;
}

/* 每步之后的独立不变量检查 */
static void check_state(lv_ho *h, const adv_model *m, const unsigned char begin_snap[12],
                        const unsigned char begin_state[12], const char *where)
{
    uint32_t p = (uint32_t)lv_ho_phase_of(h);
    uint32_t serving = lv_ho_serving(h);
    unsigned char state[12];
    unsigned char snap[12];
    uint32_t e_old;
    uint32_t e_new;
    uint32_t e_alive;

    /* I-D：合法对象任一时刻恰有一个服务者（不是 0 或 1，也不是 0 或 2） */
    ADV_CHECK(serving == 1u, "%s：serving=%u，I-D 要求合法对象恒为 1",
              where, (unsigned)serving);

    /* 相位闭集 */
    ADV_CHECK(phase_in_closed_set(p), "%s：phase=%u 不在闭集 0..5 内",
              where, (unsigned)p);
    if (!phase_in_closed_set(p)) {
        return;
    }

    /* 规范字节与相位一致（I-D 的状态面表示） */
    switch (p) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
    case HO_PHASE_DRAINED:
    case HO_PHASE_ABORTED:
        e_old = 1u; e_new = 0u;
        break;
    case HO_PHASE_FENCED:
    case HO_PHASE_COMMITTED:
        e_old = 0u; e_new = 1u;
        break;
    default:
        return;
    }
    e_alive = m->destroyed ? 0u : 1u;
    (void)lv_ho_state_bytes(h, state, sizeof state);
    {
        unsigned char want[12];

        canon_write(want, e_old, e_new, e_alive);
        ADV_CHECK(memcmp(state, want, 12u) == 0,
                  "%s：规范字节 {old=%u,new=%u,alive=%u} 与相位 %u 不一致",
                  where, (unsigned)e_old, (unsigned)e_new, (unsigned)e_alive,
                  (unsigned)p);
    }

    /* 影子账本与实际记账一致（绝对值为账，不是增量） */
    ADV_CHECK(lv_ho_inflight(h) == m->old_inf + m->new_inf,
              "%s：inflight=%u，影子账本 old=%u+new=%u",
              where, (unsigned)lv_ho_inflight(h), (unsigned)m->old_inf,
              (unsigned)m->new_inf);
    ADV_CHECK(lv_ho_pending_writes(h) == m->pending,
              "%s：pending_writes=%u，最后记录值=%u",
              where, (unsigned)lv_ho_pending_writes(h), (unsigned)m->pending);
    ADV_CHECK(lv_ho_background_tasks(h) == m->bg,
              "%s：background_tasks=%u，最后记录值=%u",
              where, (unsigned)lv_ho_background_tasks(h), (unsigned)m->bg);

    /* begin 快照永不被改写（I-E 的比对基准是 begin，不是当前状态） */
    (void)lv_ho_snapshot_bytes(h, snap, sizeof snap);
    ADV_CHECK(memcmp(snap, begin_snap, 12u) == 0, "%s：begin 快照被改写", where);
    ADV_CHECK(memcmp(begin_state, begin_snap, 12u) == 0,
              "SETUP：begin 状态与快照本应相等");

    /* 安全点：三本账全零才 LEGAL；相位不对判不了（不得判 LEGAL） */
    {
        lv_tri sp = lv_ho_safe_point(h);
        int    zero = (m->old_inf == 0u && m->new_inf == 0u
                    && m->pending == 0u && m->bg == 0u);

        if (p == (uint32_t)HO_PHASE_DRAINING || p == (uint32_t)HO_PHASE_DRAINED) {
            if (zero) {
                ADV_CHECK(sp == TRI_LEGAL, "%s：三本账全零时 safe_point 不是 LEGAL", where);
                ADV_CHECK(p == (uint32_t)HO_PHASE_DRAINED,
                          "%s：三本账全零却仍停在 DRAINING（排空完成未推进）", where);
            } else {
                ADV_CHECK(sp == TRI_PROBLEM,
                          "%s：仍有未完成项时 safe_point=%d，应判 PROBLEM",
                          where, (int)sp);
            }
        } else {
            ADV_CHECK(sp == TRI_UNDECIDABLE,
                      "%s：相位 %u 下 safe_point=%d，应为 UNDECIDABLE",
                      where, (unsigned)p, (int)sp);
        }
    }

    /* I-G：old_write 的相位语义（裁决 A 后的契约，handover.h 第 61-64 行）：
     *   INIT/DRAINING/ABORTED -> LV_OK
     *   DRAINED/FENCED        -> E_DRAINING
     *   COMMITTED 起           -> E_DESTROYED（实例已终止、写权永久终止；
     *                             不表示内存已释放，与 registry ST_DESTROYED 同义） */
    {
        lv_err ow = lv_ho_old_write(h);

        if (p == (uint32_t)HO_PHASE_COMMITTED) {
            ADV_CHECK(ow == E_DESTROYED,
                      "%s：COMMITTED 相位 old_write 返回 %s，应为 E_DESTROYED"
                      "（终止态写权永久终止，不表示内存已释放）",
                      where, lv_err_name(ow));
        } else if (p == (uint32_t)HO_PHASE_DRAINED
                   || p == (uint32_t)HO_PHASE_FENCED) {
            ADV_CHECK(ow == E_DRAINING,
                      "%s：排空完成后 old_write 返回 %s，应为 E_DRAINING",
                      where, lv_err_name(ow));
        } else {
            ADV_CHECK(ow == LV_OK,
                      "%s：相位 %u 下 old_write 返回 %s，应为 LV_OK",
                      where, (unsigned)p, lv_err_name(ow));
        }
    }

    /* I-F：提交前 destroy_old 必须被拒（不改状态，可直接调用） */
    if (p != (uint32_t)HO_PHASE_COMMITTED) {
        ADV_CHECK(lv_ho_destroy_old(h) == E_NOT_READY,
                  "%s：相位 %u 下 destroy_old 返回非 E_NOT_READY（I-F 违反）",
                  where, (unsigned)p);
    } else if (m->destroyed) {
        ADV_CHECK(lv_ho_destroy_old(h) == E_DESTROYED,
                  "%s：COMMITTED 且已销毁时 destroy_old 未返回 E_DESTROYED", where);
    }

    /* enter/leave 的相位门（只在「必定被拒」的条件下调用，避免改变影子账本） */
    if (p == (uint32_t)HO_PHASE_DRAINING || p == (uint32_t)HO_PHASE_DRAINED
        || p == (uint32_t)HO_PHASE_FENCED || p == (uint32_t)HO_PHASE_COMMITTED) {
        ADV_CHECK(lv_ho_enter(h, "old") == E_NOT_READY,
                  "%s：相位 %u 下 enter(old) 未被拒", where, (unsigned)p);
    }
    if (p == (uint32_t)HO_PHASE_INIT || p == (uint32_t)HO_PHASE_DRAINING
        || p == (uint32_t)HO_PHASE_DRAINED || p == (uint32_t)HO_PHASE_ABORTED) {
        ADV_CHECK(lv_ho_enter(h, "new") == E_NOT_READY,
                  "%s：相位 %u 下 enter(new) 未被拒", where, (unsigned)p);
    }
    if ((p == (uint32_t)HO_PHASE_INIT || p == (uint32_t)HO_PHASE_ABORTED
         || p == (uint32_t)HO_PHASE_DRAINING) && m->old_inf == 0u) {
        ADV_CHECK(lv_ho_leave(h, "old") == E_NOT_READY,
                  "%s：无在途时 leave(old) 未被拒（静默下溢）", where);
    }
    if ((p == (uint32_t)HO_PHASE_FENCED || p == (uint32_t)HO_PHASE_COMMITTED
         || p == (uint32_t)HO_PHASE_ABORTED) && m->new_inf == 0u) {
        ADV_CHECK(lv_ho_leave(h, "new") == E_NOT_READY,
                  "%s：无在途时 leave(new) 未被拒（静默下溢）", where);
    }
}

/* 相位变化只允许走合法边 */
static int transition_ok(uint32_t from, uint32_t to)
{
    if (from == to) {
        return 1;
    }
    switch (from) {
    case HO_PHASE_INIT:
        return to == (uint32_t)HO_PHASE_DRAINING
            || to == (uint32_t)HO_PHASE_DRAINED
            || to == (uint32_t)HO_PHASE_ABORTED;
    case HO_PHASE_DRAINING:
        return to == (uint32_t)HO_PHASE_DRAINED
            || to == (uint32_t)HO_PHASE_FENCED
            || to == (uint32_t)HO_PHASE_ABORTED;
    case HO_PHASE_DRAINED:
        return to == (uint32_t)HO_PHASE_FENCED
            || to == (uint32_t)HO_PHASE_ABORTED;
    case HO_PHASE_FENCED:
        return to == (uint32_t)HO_PHASE_COMMITTED
            || to == (uint32_t)HO_PHASE_ABORTED;
    case HO_PHASE_COMMITTED:
    case HO_PHASE_ABORTED:
        return 0; /* 终态 */
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ 单条序列 */

static lv_arena *g_arena;

enum {
    OP_ENTER_OLD = 0,
    OP_ENTER_NEW,
    OP_LEAVE_OLD,
    OP_LEAVE_NEW,
    OP_DRAIN,
    OP_OLD_WRITE,
    OP_NOTE_PW,
    OP_NOTE_BG,
    OP_FENCE,
    OP_COMMIT,
    OP_ABORT,
    OP_DESTROY,
    OP_OBSERVE,
    OP_COUNT
};

static void run_one(uint32_t seq)
{
    lv_ho         *h = NULL;
    adv_model      m;
    unsigned char  begin_state[12];
    unsigned char  begin_snap[12];
    lv_ho_class    cls = (lv_ho_class)(rnd_below(3u));
    uint32_t       step;
    char           where[96];

    (void)memset(&m, 0, sizeof m);
    lv_arena_reset(g_arena);
    if (lv_ho_begin(g_arena, "slot.fuzz", cls, &h) != LV_OK || h == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: begin (seq %u)\n", (unsigned)seq);
        g_bad++;
        return;
    }
    (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
    (void)lv_ho_snapshot_bytes(h, begin_snap, sizeof begin_snap);
    check_state(h, &m, begin_snap, begin_state, "begin");

    for (step = 0u; step < 48u; ++step) {
        adv_obs  before;
        adv_obs  after;
        uint32_t p_before;
        lv_tri   sp_before;
        lv_err   e;
        uint32_t op = rnd_below((uint32_t)OP_COUNT);

        (void)snprintf(where, sizeof where, "seq=%u op=%u step=%u",
                       (unsigned)seq, (unsigned)op, (unsigned)step);
        obs_take(h, &before);
        p_before = before.phase;
        sp_before = lv_ho_safe_point(h);

        switch (op) {
        case OP_ENTER_OLD:
            e = lv_ho_enter(h, "old");
            if (e == LV_OK) {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_INIT
                              || p_before == (uint32_t)HO_PHASE_ABORTED,
                          "%s：enter(old) 成功于相位 %u", where, (unsigned)p_before);
                m.old_inf++;
            }
            break;
        case OP_ENTER_NEW:
            e = lv_ho_enter(h, "new");
            if (e == LV_OK) {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_FENCED
                              || p_before == (uint32_t)HO_PHASE_COMMITTED,
                          "%s：enter(new) 成功于相位 %u（fence 前不得接请求）",
                          where, (unsigned)p_before);
                m.new_inf++;
            }
            break;
        case OP_LEAVE_OLD:
            e = lv_ho_leave(h, "old");
            if (e == LV_OK) {
                ADV_CHECK(m.old_inf > 0u, "%s：leave(old) 成功但影子账本为 0", where);
                if (m.old_inf > 0u) {
                    m.old_inf--;
                }
            }
            break;
        case OP_LEAVE_NEW:
            e = lv_ho_leave(h, "new");
            if (e == LV_OK) {
                ADV_CHECK(m.new_inf > 0u, "%s：leave(new) 成功但影子账本为 0", where);
                if (m.new_inf > 0u) {
                    m.new_inf--;
                }
            }
            break;
        case OP_DRAIN:
            e = lv_ho_drain(h);
            if (e == LV_OK) {
                uint32_t np = (uint32_t)lv_ho_phase_of(h);

                ADV_CHECK(p_before == (uint32_t)HO_PHASE_INIT,
                          "%s：drain 成功于相位 %u", where, (unsigned)p_before);
                ADV_CHECK(np == (uint32_t)HO_PHASE_DRAINING
                              || np == (uint32_t)HO_PHASE_DRAINED,
                          "%s：drain 成功但相位为 %u", where, (unsigned)np);
            }
            break;
        case OP_OLD_WRITE:
            e = lv_ho_old_write(h); /* 只读路径，check_state 已验相位语义 */
            break;
        case OP_NOTE_PW:
            {
                uint32_t n = rnd_below(4u);

                e = lv_ho_note_pending_write(h, n);
                if (e == LV_OK) {
                    ADV_CHECK(p_before == (uint32_t)HO_PHASE_INIT
                                  || p_before == (uint32_t)HO_PHASE_DRAINING,
                              "%s：note_pending_write 成功于相位 %u",
                              where, (unsigned)p_before);
                    ADV_CHECK(lv_ho_pending_writes(h) == n,
                              "%s：记账不是绝对值（写入 %u，读到 %u）",
                              where, (unsigned)n,
                              (unsigned)lv_ho_pending_writes(h));
                    m.pending = n;
                }
            }
            break;
        case OP_NOTE_BG:
            {
                uint32_t n = rnd_below(4u);

                e = lv_ho_note_background(h, n);
                if (e == LV_OK) {
                    ADV_CHECK(p_before == (uint32_t)HO_PHASE_INIT
                                  || p_before == (uint32_t)HO_PHASE_DRAINING,
                              "%s：note_background 成功于相位 %u",
                              where, (unsigned)p_before);
                    ADV_CHECK(lv_ho_background_tasks(h) == n,
                              "%s：后台记账不是绝对值（写入 %u，读到 %u）",
                              where, (unsigned)n,
                              (unsigned)lv_ho_background_tasks(h));
                    m.bg = n;
                }
            }
            break;
        case OP_FENCE:
            e = lv_ho_fence(h);
            if (e == LV_OK) {
                ADV_CHECK(sp_before == TRI_LEGAL,
                          "%s：fence 成功但调用前 safe_point=%d（未过安全点）",
                          where, (int)sp_before);
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_DRAINING
                              || p_before == (uint32_t)HO_PHASE_DRAINED,
                          "%s：fence 成功于相位 %u", where, (unsigned)p_before);
                ADV_CHECK((uint32_t)lv_ho_phase_of(h) == (uint32_t)HO_PHASE_FENCED,
                          "%s：fence 成功后相位不是 FENCED", where);
                ADV_CHECK(lv_ho_serving(h) == 1u, "%s：fence 后 serving 不是 1", where);
            }
            break;
        case OP_COMMIT:
            e = lv_ho_commit(h);
            if (e == LV_OK) {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_FENCED,
                          "%s：commit 成功于相位 %u（未 fence 不得提交）",
                          where, (unsigned)p_before);
                ADV_CHECK((uint32_t)lv_ho_phase_of(h) == (uint32_t)HO_PHASE_COMMITTED,
                          "%s：commit 成功后相位不是 COMMITTED", where);
            }
            break;
        case OP_ABORT:
            e = lv_ho_abort(h);
            if (e == LV_OK) {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_INIT
                              || p_before == (uint32_t)HO_PHASE_DRAINING
                              || p_before == (uint32_t)HO_PHASE_DRAINED
                              || p_before == (uint32_t)HO_PHASE_FENCED,
                          "%s：abort 成功于相位 %u（提交后不得假装可逆）",
                          where, (unsigned)p_before);
                ADV_CHECK((uint32_t)lv_ho_phase_of(h)
                              == (uint32_t)HO_PHASE_ABORTED,
                          "%s：abort 成功后相位不是 ABORTED", where);
                ADV_CHECK(m.destroyed == 0, "%s：abort 前已销毁旧实例", where);
                /* I-E：abort 成功必须回到 begin 规范字节 + 快照不变 */
                {
                    unsigned char st[12];

                    (void)lv_ho_state_bytes(h, st, sizeof st);
                    ADV_CHECK(memcmp(st, begin_state, 12u) == 0,
                              "%s：abort 成功后规范字节不等于 begin（I-E 违反）", where);
                }
            } else {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_COMMITTED
                              || p_before == (uint32_t)HO_PHASE_ABORTED,
                          "%s：abort 在相位 %u 被拒（应只有已提交/已中止两种）",
                          where, (unsigned)p_before);
            }
            break;
        case OP_DESTROY:
            e = lv_ho_destroy_old(h);
            if (e == LV_OK) {
                ADV_CHECK(p_before == (uint32_t)HO_PHASE_COMMITTED,
                          "%s：destroy_old 成功于相位 %u（I-F 违反）",
                          where, (unsigned)p_before);
                ADV_CHECK(m.destroyed == 0, "%s：重复 destroy_old 成功", where);
                m.destroyed = 1;
            } else {
                ADV_CHECK(!(p_before == (uint32_t)HO_PHASE_COMMITTED && m.destroyed == 0),
                          "%s：COMMITTED 且未销毁时 destroy_old 被拒（I-F 解除点错误）",
                          where);
            }
            break;
        case OP_OBSERVE:
            e = LV_OK;
            break;
        default:
            e = E_INTERNAL;
            ADV_CHECK(0, "%s：内部：未知 op", where);
            break;
        }

        /* 有效参数 + 合法对象上不得出现 E_INTERNAL（那是内部状态损坏信号） */
        ADV_CHECK(e != E_INTERNAL,
                  "%s：合法对象/合法参数下返回 E_INTERNAL（内部状态损坏）", where);

        /* 被拒调用不得有任何可观测副作用（相位/服务者/记账/规范字节） */
        if (e != LV_OK) {
            obs_take(h, &after);
            ADV_CHECK(obs_same(&before, &after),
                      "%s：调用被拒（err=%s）但仍改变了对象状态",
                      where, lv_err_name(e));
        }

        ADV_CHECK(transition_ok(p_before, (uint32_t)lv_ho_phase_of(h)),
                  "%s：非法相位转移 %u -> %u",
                  where, (unsigned)p_before,
                  (unsigned)lv_ho_phase_of(h));

        check_state(h, &m, begin_snap, begin_state, where);
        if (g_bad > 25) {
            return;
        }
    }
}

int main(void)
{
    uint32_t seq;
    uint32_t nseq = 2500u;

    g_arena = lv_arena_create(4096u);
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
                      "ADV FAIL: 随机交错序列下 I-D/I-E/I-F/I-G 找到 %d 处反例\n",
                      g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: %u 条随机交错序列（每条约 48 步）未找到 I-D/I-E/I-F/I-G 反例\n",
                 (unsigned)nseq);
    return EXIT_SUCCESS;
}
