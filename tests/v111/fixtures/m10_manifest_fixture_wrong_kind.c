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

/* Test-only manifest identity mismatch: meta_loader id declared as decider. */
LF_PLUGIN("kplug.meta_loader", 1u, 1u, 0u, LV_KPLUG_KIND_DECIDER, 0u, 0u,
          fx_init, fx_fini, NULL, 0u)
