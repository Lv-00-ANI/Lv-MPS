#include "loader_fixture_common.h"

static lv_err fx_init(const lv_kernel_plugin_env *env, void **state)
{
    (void)env;
    *state = LF_MAGIC;
    lf_touch("LVMPS_TEST_STARTED");
    if (!lf_wait_for("LVMPS_TEST_ACK", 4000)) {
        lf_trace("init:block-timeout");
        return LV_E_NOT_READY;
    }
    lf_trace("init:block-ok");
    return LV_OK;
}

static lv_err fx_fini(void *state)
{
    lf_trace_state("fini:block-init", state);
    return LV_OK;
}

LF_PLUGIN("kplug.test.blockinit", 1u, 1u, 0u, LV_KPLUG_KIND_GENERIC, 0u, 0u,
          fx_init, fx_fini, NULL, 0u)
