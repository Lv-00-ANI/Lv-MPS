/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: a RELEASE_SIGNED image without a signature reference is rejected
 * by boot select; the presence/absence relation is checked without verifying
 * any signature, and the attempt becomes REJECTED with no plugin/Cell effect. */
#include "unit/boot_env_util.h"

int main(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_boot_config bc;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;
    uint32_t count = 0u;
    const char *trusted = "cccccccccccccccccccccccccccccccccccccccc";
    lv_err err;

    if (t_env_init(&e, 4u, 2u * 1024u * 1024u, 1) != 0) {
        return 2;
    }
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 4u);
    t_image_default(&img, trusted, &art, 1u, NULL);
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    img.signature_ref = NULL;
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
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(st.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.checks_passed, 0u);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 0u);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);

    t_env_fini(&e);
    if (g_t_fails != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}
