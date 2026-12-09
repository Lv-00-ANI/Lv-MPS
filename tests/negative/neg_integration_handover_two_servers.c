/* tests/negative/neg_integration_handover_two_servers.c -- 必须失败样例
 * （收尾批次任务 B，判据 6 后半：「能被交接」/ 规格 §14.3 I-D 的跨层形态）
 *
 * 被禁止的行为：**交接期间两个实例同时 call 成功**（服务者不唯一）。
 * 判据 6 要求旧实例与新实例能通过交接切换服务权；I-D 要求任一服务点上恰有一个
 * 实例在服务。两层各自全绿不蕴含这一点（handover 与 plugin 宿主互不知道对方，
 * 内核没有适配层），所以本样例把集成协议（分发门）写成可执行判据：
 *   分发门 = lv_ho_serving_pair 的单次读决定目标实例；旧实例服务请求先过
 *            lv_ho_old_write（I-G）；只有服务者那一侧能到达 lv_host_call。
 *
 * 样例结构 = 对照组 + 变异体（只写恒假断言会永远绿；两段结构使实现退化时
 *   对照组转红、样例失去判别力）：
 *   对照组：真库 + 分发门。逐相位（INIT/DRAINING/DRAINED/FENCED/ABORTED）
 *           同时尝试旧、新两侧，断言**任何相位都不会两侧都 call 成功**。
 *   变异体：跳过分发门直接 call 两个宿主（FENCED 相位）。两个宿主槽位都仍是
 *           READY，因此两个实例都会 call 成功 —— 展示「被禁止的行为」在缺少
 *           调用方集成协议时确实可达（这是判据 6 的残余缺口，登记在
 *           audit/report-Closing.md，不在本批改层）。
 *
 * 判据（与项目 tests/negative 约定一致）：
 *   exit 1 = 对照组契约成立，且变异体展示了违规（样例如期失败，make 判 OK）
 *   exit 0 = 任一段不如期（实现退化或样例失去判别力，make 判红）
 */
#include "lv_mps.h"
#include "meta/handover.h"
#include "plugin/plugin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT      "slot.neg.integration"
#define PLUGIN_ID "inst"
#define HOST_CAP  4u

/* handover 内部诊断点（非公共 ABI 面，与单测同源）：I-D 的无锁单次读。 */
extern void lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out,
                               uint32_t *new_out);

/* ---------------- 极简插件：只记录 call 是否被调用过 ---------------- */

static unsigned g_call_calls;
static int      g_mutant_shown; /* 变异体是否展示了「两侧同时 call 成功」 */

static lv_err fx_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err fx_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err fx_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx;
    (void)op;
    (void)arg;
    g_call_calls += 1u;
    return LV_OK;
}

static const lv_plugin_vtable VT = {
    LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, PLUGIN_ID, fx_init, fx_fini, fx_call
};

/* ---------------- 分发门（集成协议；与 test_integration_handover.c 同口径） ---------------- */

typedef struct {
    lv_ho   *ho;
    lv_host *old_host;
    lv_host *new_host;
} gate;

static lv_err gate_serve(gate *g, const char *side, int *served_old, int *served_new)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;
    lv_err   rc;

    lv_ho_serving_pair(g->ho, &old_s, &new_s);
    if (old_s + new_s != 1u) {
        return E_INTERNAL; /* I-D 被破坏：不分发给任何实例 */
    }
    if (strcmp(side, "old") == 0) {
        if (old_s != 1u) {
            return E_NOT_READY;
        }
        rc = lv_ho_old_write(g->ho); /* 服务请求按潜在写处理：I-G 门 */
        if (rc != LV_OK) {
            return rc;
        }
        rc = lv_host_call(g->old_host, PLUGIN_ID, 0u, 0u);
        if (rc == LV_OK && served_old != NULL) {
            *served_old += 1;
        }
        return rc;
    }
    if (new_s != 1u) {
        return E_NOT_READY;
    }
    rc = lv_host_call(g->new_host, PLUGIN_ID, 0u, 0u);
    if (rc == LV_OK && served_new != NULL) {
        *served_new += 1;
    }
    return rc;
}

/* 每个相位都必须满足「不出现两侧同时 call 成功」。返回 false = 找到违规。 */
static int phase_exclusive(gate *g, const char *phase, int *total_old, int *total_new)
{
    int old_hits = 0;
    int new_hits = 0;

    (void)gate_serve(g, "old", &old_hits, NULL);
    (void)gate_serve(g, "new", NULL, &new_hits);
    if (total_old != NULL) {
        *total_old += old_hits;
    }
    if (total_new != NULL) {
        *total_new += new_hits;
    }
    if (old_hits > 0 && new_hits > 0) {
        (void)fprintf(stderr,
                      "VIOLATION: phase %s served by BOTH instances "
                      "(old_hits=%d new_hits=%d)\n",
                      phase, old_hits, new_hits);
        return 0;
    }
    return 1;
}

/* ---------------- 对照组：真库 + 分发门 ---------------- */

static int control_holds(void)
{
    lv_arena *a_ho = lv_arena_create(65536u);
    lv_arena *a_host = lv_arena_create(524288u);
    lv_ho    *h = NULL;
    lv_host  *h_old = NULL;
    lv_host  *h_new = NULL;
    gate      g;
    bool      found = false;
    int       total_old = 0;
    int       total_new = 0;
    int       ok = 1;

    if (a_ho == NULL || a_host == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return 0;
    }
    if (lv_ho_begin(a_ho, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: handover\n");
        return 0;
    }
    h_old = lv_host_create(a_host, HOST_CAP);
    h_new = lv_host_create(a_host, HOST_CAP);
    if (h_old == NULL || h_new == NULL
        || lv_host_register(h_old, &VT) != LV_OK
        || lv_host_register(h_new, &VT) != LV_OK
        || lv_host_init(h_old, PLUGIN_ID) != LV_OK
        || lv_host_init(h_new, PLUGIN_ID) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: plugin host\n");
        return 0;
    }
    /* 交接前：两个宿主槽位都是 READY —— 「能服务」与「在服务」是两件事。 */
    if (lv_host_state(h_old, PLUGIN_ID, &found) != PLUGIN_READY || !found
        || lv_host_state(h_new, PLUGIN_ID, &found) != PLUGIN_READY || !found) {
        (void)fprintf(stderr, "SETUP FAILED: host state\n");
        return 0;
    }
    g.ho = h;
    g.old_host = h_old;
    g.new_host = h_new;

    ok = ok && phase_exclusive(&g, "INIT", &total_old, &total_new);

    if (lv_ho_enter(h, "old") != LV_OK || lv_ho_drain(h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: drain\n");
        return 0;
    }
    ok = ok && phase_exclusive(&g, "DRAINING", &total_old, &total_new);

    if (lv_ho_leave(h, "old") != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: leave\n");
        return 0;
    }
    ok = ok && phase_exclusive(&g, "DRAINED", &total_old, &total_new);

    if (lv_ho_phase_of(h) != HO_PHASE_DRAINED || lv_ho_fence(h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: fence\n");
        return 0;
    }
    ok = ok && phase_exclusive(&g, "FENCED", &total_old, &total_new);

    /* 变异体：跳过分发门，直接 call 两个宿主（两个实例都 READY，都会成功）。 */
    {
        int mutant_old = 0;
        int mutant_new = 0;

        if (lv_host_call(h_old, PLUGIN_ID, 0u, 0u) == LV_OK) {
            mutant_old = 1;
        }
        if (lv_host_call(h_new, PLUGIN_ID, 0u, 0u) == LV_OK) {
            mutant_new = 1;
        }
        if (mutant_old == 1 && mutant_new == 1) {
            (void)fprintf(stderr,
                          "VIOLATION DEMO (mutant: no dispatch gate): at FENCED "
                          "both instances served a call (old + new)\n");
            g_mutant_shown = 1;
        }
    }

    if (lv_ho_abort(h) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED: abort\n");
        return 0;
    }
    ok = ok && phase_exclusive(&g, "ABORTED", &total_old, &total_new);

    /* 分发门下的服务者分布必须与相位语义一致（不是「一律拒绝」的假象）。 */
    if (total_old != 3 || total_new != 1) {
        (void)fprintf(stderr,
                      "CONTRACT BROKEN: served distribution old=%d new=%d "
                      "(expected 3/1 across INIT/DRAINING/FENCED/ABORTED)\n",
                      total_old, total_new);
        ok = 0;
    }
    /* 宿主回调总数 = 分发门放行的服务次数 + 变异体直接 call 的 2 次。
     * 若分发门放行了未记账的调用（或漏记），这个等式会破。 */
    if (g_call_calls != (unsigned)(total_old + total_new + 2)) {
        (void)fprintf(stderr,
                      "CONTRACT BROKEN: host callbacks=%u != gated successes=%d + mutant 2\n",
                      g_call_calls, total_old + total_new);
        ok = 0;
    }
    lv_arena_destroy(a_ho);
    lv_arena_destroy(a_host);
    return ok;
}

/* ---------------- main ---------------- */

int main(void)
{
    int control;

    g_call_calls = 0u;
    g_mutant_shown = 0;
    control = control_holds();

    if (control != 1) {
        /* 对照组已红：真库在集成协议下让两侧同时服务，或相位语义不在预期。
         * 这是「违规被找到」——按 negative 约定 exit 0（make 会报 unexpectedly passed）。 */
        (void)fprintf(stderr, "VIOLATION FOUND by control group\n");
        return EXIT_SUCCESS;
    }
    if (g_mutant_shown != 1) {
        /* 变异体没能展示违规：样例失去判别力，不能算如期失败。 */
        (void)fprintf(stderr, "SAMPLE LOST DISCRIMINATING POWER: mutant did not violate\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_integration_handover_two_servers: 分发门对照组全绿"
                  "（任何相位都没有两个实例同时 call 成功）；变异体展示了缺门时"
                  "的违规。契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}
