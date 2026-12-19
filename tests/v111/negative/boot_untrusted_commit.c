/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: boot select rejects a ProgramImage pinned to a commit other than
 * the operator's trusted commit. No plugin is loaded, no Cell created, no
 * init/fini called; the attempt becomes REJECTED and cannot advance. */
#include "unit/boot_env_util.h"

int main(void)
{
    char tmp[512];
    char trace[600];
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_boot_config bc;
    lv_diag diag;
    lv_boot_attempt st;
    uint32_t count = 0u;
    const char *trusted = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char *untrusted = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    lv_err err;

    if (t_mkdtemp(tmp, sizeof(tmp), "neg-boot-untrusted") != 0) {
        return 2;
    }
    if (snprintf(trace, sizeof(trace), "%s/trace.txt", tmp) >=
        (int)sizeof(trace)) {
        return 2;
    }
    setenv("LVMPS_TEST_TRACE", trace, 1);
    if (t_env_init(&e, 4u, 2u * 1024u * 1024u, 1) != 0) {
        return 2;
    }
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 3u);
    t_image_default(&img, untrusted, &art, 1u, NULL);
    memset(&bc, 0, sizeof(bc));
    bc.arena = e.arena;
    bc.cells = e.cells;
    bc.handles = e.handles;
    bc.loader = e.loader;
    bc.mechanisms = &e.mech;
    bc.trusted_commit = trusted;
    bc.issuance_domain = 1u;
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);

    err = lvmps_boot_select(boot, &img, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(st.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.checks_passed, 0u);
    T_CHECK_EQ_INT(st.checks_failed, 0u);
    T_CHECK(st.image_commit == untrusted);
    /* No initial material was loaded and no Cell was created. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 0u);
    {
        lv_cell_id zero;
        size_t roots = 0u;
        memset(&zero, 0, sizeof(zero));
        (void)lvmps_cell_core_children(e.cells, &zero, NULL, 0u, &roots);
        T_CHECK_EQ_INT(roots, 0u);
    }
    T_CHECK_EQ_INT(t_trace_count(trace, "init:ok"), 0);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_ABORTED);

    t_env_fini(&e);
    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(tmp);
    if (g_t_fails != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}
