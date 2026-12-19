#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    lf_trace("init:UNEXPECTED-bad-flags");
    *state = LF_MAGIC;
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    (void)state;
    lf_trace("fini:UNEXPECTED-bad-flags");
    return LV_OK;
}

LF_PLUGIN("kplug.test.badflags", 1u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 1u, 0u,
          fx_init, fx_fini, NULL, 0u)
