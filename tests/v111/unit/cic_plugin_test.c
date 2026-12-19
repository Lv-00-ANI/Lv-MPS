/* lv-MPS v1.11 unit test: kplug.decider_cic kernel plugin entry (init binds
 * the CIC decider to env->judge; fini unbinds; fail-closed when judge is
 * absent or binding is refused). */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/plugin.h>

#include "cic/cic.h"
#include "cic/cic_plugin.h"
#include "unit/cic_test_util.h"

/* The initial-material wrapper is built by v111-plugins into kplug_decider_cic.so
 * and is not part of liblvmps_v111.a. This unit test compiles the same wrapper
 * source into its own translation unit so init/fini/bind behaviour is covered
 * without depending on the plugin artifact or dlopen; the .so loading path is
 * covered by the initial-material group integration tests (M1.3/verifier). */
#include "../../../src/v111/plugins/initial/kplug_decider_cic.c"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char g_arena_mem[8192] __attribute__((aligned(64)));
static unsigned char g_arena2_mem[8192] __attribute__((aligned(64)));

static lv_err synthetic_decide(void *ctx, const lv_judge_request *request,
                               lv_verdict *out)
{
    (void)ctx;
    (void)request;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    return LV_E_INTERNAL;
}

int main(void)
{
    static lv_cic_model m;
    const lv_kernel_plugin_desc *desc;
    lv_kernel_plugin_env env;
    void *state = NULL;
    lv_arena *arena = NULL;
    lv_judge *judge = NULL;
    lv_arena *arena2 = NULL;
    lv_judge *judge2 = NULL;
    lv_diag diag;
    lv_err rc;
    const lv_decider *view;
    lv_judge_budget budget;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_judge_request req;
    lv_verdict v;

    CIC_CHECK(lvmps_arena_create(g_arena_mem, sizeof(g_arena_mem), &arena) == LV_OK);
    CIC_CHECK(lvmps_judge_create(arena, &judge) == LV_OK);

    desc = lvmps_kernel_plugin_v1();
    CIC_CHECK(desc != NULL);
    CIC_CHECK(desc->api_version == LVMPS_KERNEL_PLUGIN_API_VERSION);
    CIC_CHECK(desc->kind == (uint32_t)LV_KPLUG_KIND_DECIDER);
    CIC_CHECK(desc->version == LVCIC_PLUGIN_VERSION);
    CIC_CHECK(desc->flags == 0u);
    CIC_CHECK(desc->plugin_id != NULL &&
              strcmp(desc->plugin_id, "kplug.decider_cic") == 0);
    CIC_CHECK(desc->plugin_id_hash ==
              lvmps_fnv1a64(desc->plugin_id, strlen(desc->plugin_id)));
    CIC_CHECK(desc->plugin_id_hash == LVMPS_CIC_PLUGIN_ID_HASH);
    CIC_CHECK(desc->abi_major == LVMPS_ABI_MAJOR && desc->abi_minor == LVMPS_ABI_MINOR);
    CIC_CHECK(desc->required_mechanisms == 0u);
    CIC_CHECK(desc->dependency_count == 1u && desc->dependencies != NULL &&
              strcmp(desc->dependencies[0], "kplug.type_system") == 0);
    CIC_CHECK(desc->init != NULL && desc->fini != NULL);

    CIC_CHECK(lvmps_decider_cic_v1() == NULL);

    /* Judge absent: init fails closed and publishes no state/decider. */
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = arena;
    env.mechanisms = NULL;
    env.judge = NULL;
    rc = desc->init(&env, &state);
    CIC_CHECK(rc == LV_E_NOT_READY);
    CIC_CHECK(state == NULL);
    CIC_CHECK(lvmps_decider_cic_v1() == NULL);

    /* Normal init binds the CIC TYPE decider to the judge. */
    env.judge = judge;
    state = NULL;
    rc = desc->init(&env, &state);
    CIC_CHECK(rc == LV_OK);
    CIC_CHECK(state != NULL);
    view = lvmps_decider_cic_v1();
    CIC_CHECK(view != NULL);
    CIC_CHECK(view->api_version == LVMPS_DECIDER_API_VERSION);
    CIC_CHECK(view->judge_kind == (uint32_t)LV_JUDGE_TYPE);
    CIC_CHECK(view->version == LVCIC_DECIDER_VERSION);
    CIC_CHECK(view->id != NULL && strcmp(view->id, LVCIC_DECIDER_ID_TYPE) == 0);
    CIC_CHECK(view->id_hash == lvmps_fnv1a64(view->id, strlen(view->id)));
    CIC_CHECK(view->decide != NULL && view->ctx != NULL);

    /* Second init while bound fails closed (single kernel-material instance). */
    {
        void *state2 = NULL;
        CIC_CHECK(desc->init(&env, &state2) == LV_E_NOT_READY);
        CIC_CHECK(state2 == NULL);
    }

    /* The bound decider judges through the judge API. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    memset(&req, 0, sizeof(req));
    req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    req.view_codec = LVCIC_MODEL_CODEC_VERSION;
    req.view.ptr = bytes;
    req.view.len = len;
    req.facts_codec = LVCIC_FACTS_CODEC_VERSION;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    cic_test_budget(&budget);
    req.budget = budget;
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL);

    /* fini unbinds; judge then reports missing decider; fini is idempotent. */
    rc = desc->fini(state);
    CIC_CHECK(rc == LV_OK);
    CIC_CHECK(lvmps_decider_cic_v1() == NULL);
    rc = lvmps_judge_decide(judge, &req, &v, &diag);
    CIC_CHECK(rc == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE);
    CIC_CHECK(desc->fini(state) == LV_OK);
    CIC_CHECK(desc->fini(NULL) == LV_OK);

    /* Re-init after fini works. */
    state = NULL;
    CIC_CHECK(desc->init(&env, &state) == LV_OK);
    CIC_CHECK(lvmps_decider_cic_v1() != NULL);
    CIC_CHECK(desc->fini(state) == LV_OK);

    /* Binding refused (judge already holds a TYPE decider): init fails closed
     * and leaves no initialized decider behind. */
    CIC_CHECK(lvmps_arena_create(g_arena2_mem, sizeof(g_arena2_mem), &arena2) == LV_OK);
    CIC_CHECK(lvmps_judge_create(arena2, &judge2) == LV_OK);
    {
        static const lv_decider synth = {
            .api_version = LVMPS_DECIDER_API_VERSION,
            .judge_kind = (uint32_t)LV_JUDGE_TYPE,
            .version = 1u,
            .flags = 0u,
            .id = "test.synthetic",
            .id_hash = UINT64_C(0), /* filled at runtime below */
            .ctx = NULL,
            .decide = synthetic_decide
        };
        lv_decider s = synth;
        s.id_hash = lvmps_fnv1a64(s.id, strlen(s.id));
        CIC_CHECK(lvmps_judge_bind(judge2, &s, &diag) == LV_OK);
        env.judge = judge2;
        state = NULL;
        rc = desc->init(&env, &state);
        CIC_CHECK(rc == LV_E_TYPE_MISMATCH);
        CIC_CHECK(state == NULL);
        CIC_CHECK(lvmps_decider_cic_v1() == NULL);
        CIC_CHECK(lvmps_judge_unbind(judge2, (uint32_t)LV_JUDGE_TYPE, &diag) == LV_OK);
    }

    /* Now init on the second judge succeeds. */
    env.judge = judge2;
    state = NULL;
    CIC_CHECK(desc->init(&env, &state) == LV_OK);
    CIC_CHECK(desc->fini(state) == LV_OK);

    printf("PASS cic_plugin_test\n");
    return 0;
}
