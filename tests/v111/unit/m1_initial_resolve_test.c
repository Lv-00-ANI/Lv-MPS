/* L0-02 lvmps_plugin_loader_resolve unit tests.
 *
 * Covers the public loader symbol-resolution contract:
 *   - positive: resolve an exported symbol from an ACTIVE plugin and call it;
 *   - missing symbol -> LV_E_OUT_OF_SCOPE (out set NULL);
 *   - unknown load id -> LV_E_STALE_HANDLE;
 *   - non-ACTIVE record (unloaded / failed load) -> LV_E_NOT_READY;
 *   - invalid arguments (NULL loader/symbol/out, empty symbol) -> LV_E_INTERNAL
 *     with no side effect.
 */
#include "boot_env_util.h"

#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static lv_err load_fixture(t_env *e, const char *name, lv_plugin_load_record *rec,
                           lv_diag *diag)
{
    char path[1024];
    lv_plugin_load_spec spec;

    if (t_fixture_path(path, sizeof(path), name) != 0) {
        return LV_E_INTERNAL;
    }
    t_spec_default(&spec);
    memset(rec, 0, sizeof(*rec));
    return lvmps_plugin_loader_load(e->loader, path, &spec, rec, diag);
}

static void test_resolve_positive_and_negative(void)
{
    t_env e;
    lv_plugin_load_record rec;
    lv_plugin_load_record bad;
    lv_diag diag;
    void *sym = (void *)0x1;
    lv_err err;

    T_CHECK(t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) == 0);

    lvmps_diag_clear(&diag);
    T_CHECK_EQ_INT(load_fixture(&e, "loader_ok.so", &rec, &diag), LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK(rec.load_id != 0u);

    /* Positive: the exported kernel plugin entry resolves and is callable. */
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                      "lvmps_kernel_plugin_v1", &sym);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK(sym != NULL);
    if (sym != NULL) {
        const lv_kernel_plugin_desc *(*entry)(void) = NULL;
        const lv_kernel_plugin_desc *desc;
        memcpy(&entry, &sym, sizeof(entry));
        desc = entry();
        T_CHECK(desc != NULL);
        if (desc != NULL) {
            T_CHECK(desc->plugin_id != NULL &&
                    strcmp(desc->plugin_id, "kplug.test.ok") == 0);
        }
    }

    /* Missing symbol: E_OUT_OF_SCOPE and *out is cleared. */
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                      "lvmps_does_not_exist_v1", &sym);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK(sym == NULL);

    /* Empty symbol is an invalid argument, not a missing symbol. */
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, rec.load_id, "", &sym);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK(sym == NULL);

    /* Invalid arguments: no crash, no state change, *out cleared when given. */
    sym = (void *)0x1;
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(NULL, rec.load_id,
                                               "lvmps_kernel_plugin_v1", &sym),
                   LV_E_INTERNAL);
    T_CHECK(sym == NULL);
    sym = (void *)0x1;
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, rec.load_id, NULL,
                                               &sym),
                   LV_E_INTERNAL);
    T_CHECK(sym == NULL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                               "lvmps_kernel_plugin_v1", NULL),
                   LV_E_INTERNAL);
    /* The active plugin is untouched by the rejected calls. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                               "lvmps_kernel_plugin_v1", &sym),
                   LV_OK);
    T_CHECK(sym != NULL);

    /* Unknown load id: E_STALE_HANDLE. */
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, 999999u,
                                      "lvmps_kernel_plugin_v1", &sym);
    T_CHECK_EQ_INT(err, LV_E_STALE_HANDLE);
    T_CHECK(sym == NULL);
    sym = (void *)0x1;
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, 0u,
                                               "lvmps_kernel_plugin_v1", &sym),
                   LV_E_STALE_HANDLE);
    T_CHECK(sym == NULL);

    /* A failed-load record is not ACTIVE: E_NOT_READY. */
    T_CHECK_EQ_INT(load_fixture(&e, "loader_bad_abi.so", &bad, &diag),
                   LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(bad.state, LV_PLUGIN_FAILED);
    T_CHECK(bad.load_id != 0u);
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, bad.load_id,
                                      "lvmps_kernel_plugin_v1", &sym);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK(sym == NULL);

    /* Unloaded record: no longer ACTIVE -> E_NOT_READY. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_OK);
    sym = (void *)0x1;
    err = lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                      "lvmps_kernel_plugin_v1", &sym);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK(sym == NULL);

    /* A second plugin resolves independently after the first was unloaded. */
    T_CHECK_EQ_INT(load_fixture(&e, "loader_ok_alt.so", &rec, &diag), LV_OK);
    sym = NULL;
    T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                               "lvmps_kernel_plugin_v1", &sym),
                   LV_OK);
    T_CHECK(sym != NULL);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_OK);

    t_env_fini(&e);
}

int main(void)
{
    test_resolve_positive_and_negative();
    return t_finish("m1_initial_resolve_test");
}
