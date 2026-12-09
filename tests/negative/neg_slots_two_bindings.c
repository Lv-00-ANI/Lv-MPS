/* tests/negative/neg_slots_two_bindings.c -- 必须失败样例（B11 任务 B）
 *
 * 被禁止的行为：**一个槽位同时绑定两个实例** —— 第二次 bind 覆盖/并存，
 * 两个实例都能被 call 成功（I-D 的绑定面被破坏）。
 *
 * 规格依据：§14.3 I-D「切换前后，任一时刻恰有一个实例服务同一槽位」+
 * G80（内核不强制「一个槽位只有一个服务者」的原缺口）+ B11 派单判据 1。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。bind(old) 成功后 bind(new) 必须 E_NOT_READY；绑定数恒 1；
 *           call(new) 必须 E_NOT_READY 且不触达实例回调；call(old) 成功。
 *   变异体：朴素槽位表（两个布尔 bound 标志，bind 只置位不清位）：两个 bind
 *           都成功、两个 call 都成功 —— 展示「两个实例同时是当前绑定」可达。
 *
 * 判据：exit 1 = 对照组成立且变异体展示违规（如期失败）；exit 0 = 任一段不如期。
 */
#include "lv_mps.h"
#include "meta/slots.h"

#include <stdio.h>
#include <string.h>

static int g_control_broken;

static void note_control(const char *what)
{
    ++g_control_broken;
    (void)fprintf(stderr, "CONTRACT BROKEN: %s\n", what);
}

static unsigned g_old_calls;
static unsigned g_new_calls;

static lv_err old_call(void *self, uint64_t op, uint64_t arg)
{
    (void)self;
    (void)op;
    (void)arg;
    g_old_calls += 1u;
    return LV_OK;
}

static lv_err new_call(void *self, uint64_t op, uint64_t arg)
{
    (void)self;
    (void)op;
    (void)arg;
    g_new_calls += 1u;
    return LV_OK;
}

/* ---------------- 对照组 ---------------- */

static int control_holds(void)
{
    lv_arena    *a = lv_arena_create(1024u * 1024u);
    lv_slots    *t;
    lv_slot_inst i_old = {"old", old_call, NULL};
    lv_slot_inst i_new = {"new", new_call, NULL};
    char         cur[LV_SLOT_ID_CAP];
    int          ok = 1;

    if (a == NULL) {
        return 0;
    }
    t = lv_slots_create(a, 4u);
    if (t == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    g_old_calls = 0u;
    g_new_calls = 0u;

    if (lv_slots_bind(t, "s", &i_old) != LV_OK) {
        note_control("首次 bind(old) 失败");
        ok = 0;
    }
    /* 判据 1：已有绑定时第二次 bind 必须被拒（不论 id） */
    if (lv_slots_bind(t, "s", &i_new) != E_NOT_READY) {
        note_control("第二次 bind 未被拒绝（一个槽位被绑定两次）");
        ok = 0;
    }
    if (lv_slots_bind(t, "s", &i_old) != E_NOT_READY) {
        note_control("同 id 重复 bind 未被拒绝");
        ok = 0;
    }
    if (lv_slots_bound_count(t, "s") != 1u) {
        note_control("绑定数不是 1");
        ok = 0;
    }
    if (lv_slots_current(t, "s", cur) != LV_OK || strcmp(cur, "old") != 0) {
        note_control("当前绑定者不是 old");
        ok = 0;
    }
    /* 判据 3：非当前绑定者的 call 必须被拒且不触达回调 */
    if (lv_slots_call(t, "s", "new", 1u, 1u) != E_NOT_READY) {
        note_control("非当前绑定者的 call 未被拒绝");
        ok = 0;
    }
    if (g_new_calls != 0u) {
        note_control("被拒绝的 call 触达了新实例回调");
        ok = 0;
    }
    if (lv_slots_call(t, "s", "old", 1u, 1u) != LV_OK || g_old_calls != 1u) {
        note_control("当前绑定者的 call 未被服务");
        ok = 0;
    }
    lv_arena_destroy(a);
    return ok;
}

/* ---------------- 变异体：朴素槽位表（两个 bound 标志） ---------------- */

typedef struct {
    int old_bound;
    int new_bound;
    unsigned old_calls;
    unsigned new_calls;
} naive_slots;

static int naive_bind(naive_slots *n, int which)
{
    /* 朴素实现：只置位、不检查既有绑定 */
    if (which == 0) {
        n->old_bound = 1;
    } else {
        n->new_bound = 1;
    }
    return 0; /* LV_OK */
}

static int naive_call(naive_slots *n, int which)
{
    /* 朴素实现：谁被 bind 过谁就能 call，不看「当前绑定」 */
    if (which == 0 && n->old_bound) {
        n->old_calls += 1u;
        return 0;
    }
    if (which == 1 && n->new_bound) {
        n->new_calls += 1u;
        return 0;
    }
    return 30; /* E_NOT_READY */
}

static int mutant_shows_violation(void)
{
    naive_slots n;
    int         both_bound;
    int         both_served;

    (void)memset(&n, 0, sizeof n);
    (void)naive_bind(&n, 0);
    (void)naive_bind(&n, 1); /* 第二次 bind 不检查：两个都「绑定」 */
    both_bound = (n.old_bound && n.new_bound) ? 1 : 0;
    (void)naive_call(&n, 0);
    (void)naive_call(&n, 1); /* 两个都 call 成功 */
    both_served = (n.old_calls == 1u && n.new_calls == 1u) ? 1 : 0;

    if (both_bound) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive slot table): two instances "
                      "bound to one slot simultaneously\n");
    }
    if (both_served) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive slot table): both bound "
                      "instances served a call\n");
    }
    return (both_bound == 1 && both_served == 1) ? 1 : 0;
}

int main(void)
{
    int control = control_holds();
    int mutant = mutant_shows_violation();

    if (control != 1) {
        (void)fprintf(stderr, "VIOLATION FOUND by control group\n");
        return 0;
    }
    if (mutant != 1) {
        (void)fprintf(stderr, "SAMPLE LOST DISCRIMINATING POWER\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "neg_slots_two_bindings: 对照组全绿（bind 排他 + call 校验绑定）；"
                  "变异体展示了「一槽两绑定、两实例都服务」。契约成立，如期失败。\n");
    return 1;
}
