#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    lv_mono_time now;
    lv_err err;
    *state = LF_MAGIC;
    err = env->mechanisms->clock_mono(&now);
    if (err != LV_OK || now.boot_generation == 0u) {
        lf_trace("init:mech-bad");
        return LV_E_NOT_READY;
    }
    lf_trace("init:mech-ok");
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    lf_trace_state("fini:mech", state);
    return LV_OK;
}

LF_PLUGIN("kplug.test.mech", 1u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 0u,
          LV_MECH_CLOCK_MONO, fx_init, fx_fini, NULL, 0u)
