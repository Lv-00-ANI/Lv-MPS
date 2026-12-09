/* tests/negative/neg_slots_noncurrent_call.c -- 必须失败样例（B11 任务 B）
 *
 * 被禁止的行为：**FENCED 下两个实例都能被 call 成功** —— 这正是 G80 记录的
 * 原缺口（「绕过分发门直接 call 旧/新两个宿主，都返回 LV_OK」）。
 * 内核没有把「谁在服务」绑定到「谁能接 call」时，调用方只能自己写分发门；
 * 槽位表把这件事变成内核强制：非当前绑定者的 call 一律 E_NOT_READY 且不触达
 * 实例回调。
 *
 * 规格依据：§14.3 I-D + §8.2（fence 后旧实例只读、新实例服务）+ G80 + 派单判据 3。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。逐相位（INIT / FENCED / ABORTED）只允许一侧 call 成功，
 *           另一侧必须 E_NOT_READY 且回调计数不变；未知 id 一律拒绝。
 *   变异体：朴素分发门 —— 只看「handover 说有服务者」就直接调目标侧回调，
 *           不校验绑定（G80 里调用方门写漏时的形态）。FENCED 下旧、新两侧都
 *           成功，展示被禁止行为可达。
 *
 * 判据：exit 1 = 对照组成立且变异体展示违规（如期失败）；exit 0 = 任一段不如期。
 */
#include "lv_mps.h"
#include "meta/slots.h"
#include "meta/handover.h"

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
    lv_arena    *a_slots = lv_arena_create(1024u * 1024u);
    lv_arena    *a_ho = lv_arena_create(256u * 1024u);
    lv_slots    *t = NULL;
    lv_ho       *ho = NULL;
    lv_slot_inst i_old = {"old", old_call, NULL};
    lv_slot_inst i_new = {"new", new_call, NULL};
    int          ok = 1;

    if (a_slots == NULL || a_ho == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    t = lv_slots_create(a_slots, 4u);
    if (t == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    g_old_calls = 0u;
    g_new_calls = 0u;
    if (lv_slots_begin(t, a_ho, "s", HO_SERIALIZABLE, &i_old, &i_new, &ho)
        != LV_OK || ho == NULL) {
        note_control("setup begin failed");
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }

    /* INIT：只有旧实例能接 call（I-D 的前端） */
    if (lv_slots_call(t, "s", "old", 1u, 1u) != LV_OK) {
        note_control("INIT 相位旧实例的 call 未被服务");
        ok = 0;
    }
    if (lv_slots_call(t, "s", "new", 1u, 1u) != E_NOT_READY) {
        note_control("INIT 相位新实例的 call 未被拒绝");
        ok = 0;
    }
    if (g_new_calls != 0u) {
        note_control("INIT 相位被拒绝的 call 触达了新实例");
        ok = 0;
    }
    if (lv_slots_call(t, "s", "nobody", 1u, 1u) != E_NOT_READY) {
        note_control("未知实例 id 的 call 未被拒绝");
        ok = 0;
    }

    /* fence：服务权与绑定一起换到新实例 */
    if (lv_ho_drain(ho) != LV_OK) {
        note_control("setup drain failed");
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    if (lv_slots_fence(t, "s") != LV_OK) {
        note_control("setup fence failed");
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    {
        unsigned old_before = g_old_calls;

        /* FENCED：G80 的反面 —— 旧实例必须 E_NOT_READY，新实例服务 */
        if (lv_slots_call(t, "s", "old", 2u, 2u) != E_NOT_READY) {
            note_control("FENCED 相位旧实例的 call 未被拒绝（G80 缺口）");
            ok = 0;
        }
        if (g_old_calls != old_before) {
            note_control("FENCED 相位被拒绝的 call 触达了旧实例回调");
            ok = 0;
        }
        if (lv_slots_call(t, "s", "new", 2u, 2u) != LV_OK) {
            note_control("FENCED 相位新实例的 call 未被服务");
            ok = 0;
        }
    }

    /* abort：绑定恢复，旧实例重新服务 */
    if (lv_slots_abort(t, "s") != LV_OK) {
        note_control("setup abort failed");
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    if (lv_slots_call(t, "s", "old", 3u, 3u) != LV_OK) {
        note_control("ABORTED 相位旧实例的 call 未被服务");
        ok = 0;
    }
    if (lv_slots_call(t, "s", "new", 3u, 3u) != E_NOT_READY) {
        note_control("ABORTED 相位新实例的 call 未被拒绝");
        ok = 0;
    }

    lv_arena_destroy(a_slots);
    lv_arena_destroy(a_ho);
    return ok;
}

/* ---------------- 变异体：只看「有服务者」、不校验绑定的朴素门 ---------------- */

typedef struct {
    int serving; /* 朴素门只知道「有人在服务」，不知道是谁 */
    unsigned old_calls;
    unsigned new_calls;
} naive_gate;

static int naive_serve(naive_gate *g, const char *side)
{
    if (g->serving == 0) {
        return 30; /* E_NOT_READY */
    }
    /* 不校验 side 是否为「当前绑定者」：请求谁就调谁（调用方义务的形态） */
    if (strcmp(side, "old") == 0) {
        g->old_calls += 1u;
        return 0;
    }
    g->new_calls += 1u;
    return 0;
}

static int mutant_shows_violation(void)
{
    naive_gate g;
    int        both_served;

    (void)memset(&g, 0, sizeof g);
    g.serving = 1; /* 已 fence：朴素门认为「有新服务者」 */
    (void)naive_serve(&g, "old");
    (void)naive_serve(&g, "new");
    both_served = (g.old_calls == 1u && g.new_calls == 1u) ? 1 : 0;

    if (both_served) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: gate without binding check): in "
                      "FENCED both old and new instances served a call (G80)\n");
    }
    return both_served;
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
                  "neg_slots_noncurrent_call: 对照组全绿（逐相位只有当前绑定者"
                  "能接 call）；变异体展示了「不校验绑定 -> FENCED 两侧都成功」"
                  "（G80）。契约成立，如期失败。\n");
    return 1;
}
