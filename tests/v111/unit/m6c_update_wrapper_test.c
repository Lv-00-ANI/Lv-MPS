/* M6c.A wrapper unit test: kplug_boot_update.so exports its descriptor and
 * lvmps_boot_update_ops_v1; before init/after fini the symbol fails closed
 * (NULL), and init publishes the real host provider ops table. */
#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/update.h>
#include "internal/update/update_internal.h"
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef const lv_kernel_plugin_desc *(*desc_fn)(void);
typedef const lv_update_ops *(*ops_fn)(void);

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { g_fail++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, m); } } while (0)

int main(void)
{
    void *h; desc_fn df; ops_fn of; const lv_kernel_plugin_desc *desc;
    lv_kernel_plugin_env env; void *state = NULL; const lv_update_ops *ops; lv_err err;
    h = dlopen(LVMPS_V111_KPLUG_DIR "/kplug_boot_update.so", RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
    df = (desc_fn)dlsym(h, "lvmps_kernel_plugin_v1");
    of = (ops_fn)dlsym(h, "lvmps_boot_update_ops_v1");
    CHECK(df != NULL, "lvmps_kernel_plugin_v1 symbol");
    CHECK(of != NULL, "lvmps_boot_update_ops_v1 symbol");
    if (df == NULL || of == NULL) return 2;
    CHECK(of() == NULL, "ops NULL before init (fail closed)");
    desc = df();
    CHECK(desc != NULL, "descriptor");
    if (desc == NULL) return 2;
    CHECK(desc->api_version == LVMPS_KERNEL_PLUGIN_API_VERSION, "descriptor api");
    CHECK(desc->plugin_id != NULL && strcmp(desc->plugin_id, "kplug.boot_update") == 0, "plugin id");
    CHECK(desc->plugin_id_hash == UINT64_C(0xf51a7e6b47903168), "plugin id hash");
    CHECK(desc->version == 1u && desc->abi_major == LVMPS_ABI_MAJOR &&
          desc->abi_minor == LVMPS_ABI_MINOR, "descriptor version/abi");
    CHECK(desc->dependencies != NULL && desc->dependency_count == 3u &&
          strcmp(desc->dependencies[0], "kplug.kernel_auth") == 0 &&
          strcmp(desc->dependencies[1], "kplug.type_system") == 0 &&
          strcmp(desc->dependencies[2], "kplug.constraint") == 0, "descriptor deps");
    CHECK(desc->init != NULL && desc->fini != NULL, "init/fini callbacks");
    memset(&env, 0, sizeof(env));
    err = desc->init(&env, &state);
    CHECK(err == LV_OK && state != NULL, "init publishes instance");
    ops = of();
    CHECK(ops != NULL, "ops available after init");
    if (ops != NULL) {
        CHECK(ops->api_version == LVMPS_UPDATE_API_VERSION &&
              ops->struct_size == (uint32_t)sizeof(lv_update_ops), "ops header");
        CHECK(ops->open != NULL && ops->close != NULL && ops->stage != NULL &&
              ops->check_a0 != NULL && ops->check_a1 != NULL && ops->check_a2 != NULL &&
              ops->check_a3 != NULL && ops->check_compat != NULL && ops->commit != NULL &&
              ops->abort != NULL && ops->rollback != NULL && ops->release_old != NULL &&
              ops->status != NULL && ops->list_generations != NULL &&
              ops->get_active_generation != NULL && ops->get_evidence != NULL,
              "ops all populated");
        CHECK(ops == lvmps_update_service_ops_v1(), "wrapper publishes host provider table");
    }
    CHECK(of() == ops, "ops stable while initialized");
    CHECK(desc->fini(state) == LV_OK, "fini");
    CHECK(of() == NULL, "ops NULL after fini (fail closed)");
    dlclose(h);
    if (g_fail != 0) { fprintf(stderr, "M6C UPDATE WRAPPER TEST: FAIL\n"); return 1; }
    printf("M6C UPDATE WRAPPER TEST: PASS\n");
    return 0;
}
