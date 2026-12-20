#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    *state = LF_MAGIC;
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    (void)state;
    return LV_OK;
}

/* Test-only optional deployment plugin (verify_hooks identity). */
LF_PLUGIN("kplug.verify_hooks", 1u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 0u, 0u,
          fx_init, fx_fini, NULL, 0u)
