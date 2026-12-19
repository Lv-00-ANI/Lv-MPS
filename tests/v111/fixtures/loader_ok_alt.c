#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    lf_trace("init:alt");
    *state = LF_MAGIC;
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    lf_trace_state("fini:alt", state);
    return LV_OK;
}

LF_PLUGIN("kplug.test.alt", 2u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 0u, 0u,
          fx_init, fx_fini, NULL, 0u)
