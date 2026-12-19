#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    lf_trace("init:badcode");
    *state = LF_MAGIC;
    return (lv_err)77u; /* not in the closed error set */
}

static lv_err fx_fini(void *state)
{
    lf_trace_state("fini:badcode", state);
    return LV_OK;
}

LF_PLUGIN("kplug.test.badcode", 1u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 0u, 0u,
          fx_init, fx_fini, NULL, 0u)
