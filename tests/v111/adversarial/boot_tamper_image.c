/* Adversarial: Stage-0 image/commit integrity under post-select mutation and
 * external unload. The boot attempt must revalidate borrowed image content at
 * verify_image time (no TOCTOU pass), must snapshot its own fields at select,
 * and must not commit an initial plugin that is no longer active. */
#include "unit/boot_env_util.h"

static char g_tmp[512];
static const char *g_trusted = "0123456789abcdef0123456789abcdef01234567";

static int stage_of(lv_boot *boot)
{
    lv_boot_attempt st;
    if (lvmps_boot_status(boot, &st) != LV_OK) {
        return -1;
    }
    return (int)st.stage;
}

static lv_err ready_env(t_env *e, lv_boot **boot, lv_program_image *img,
                        lv_artifact *art)
{
    lv_boot_config bc;
    lv_diag diag;
    lv_err err;

    memset(art, 0, sizeof(*art));
    art->name = "artifacts/kernel.so";
    t_digest_fill(&art->digest, 5u);
    t_image_default(img, g_trusted, art, 1u, NULL);
    memset(&bc, 0, sizeof(bc));
    bc.arena = e->arena;
    bc.cells = e->cells;
    bc.handles = e->handles;
    bc.loader = e->loader;
    bc.mechanisms = &e->mech;
    bc.trusted_commit = g_trusted;
    bc.issuance_domain = 1u;
    err = lvmps_boot_create(&bc, boot);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_boot_select(*boot, img, &diag);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_boot_verify_image(*boot, &diag);
}

static void test_select_snapshots_struct_fields(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;

    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, g_trusted, &art, 1u, NULL);
    {
        lv_boot_config bc;
        memset(&bc, 0, sizeof(bc));
        bc.arena = e.arena;
        bc.cells = e.cells;
        bc.handles = e.handles;
        bc.loader = e.loader;
        bc.mechanisms = &e.mech;
        bc.trusted_commit = g_trusted;
        bc.issuance_domain = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    }
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    /* Mutating the caller's image struct after select must not change the
     * snapshot taken by select (strings and arrays are borrowed, fields are
     * snapshotted). */
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    img.signature_ref = "sig:forged-after-select";
    img.image_format = 99u;
    img.abi_major = 9u;
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_STAGING);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_commit_string_tamper_after_select(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;
    char commit_buf[64];

    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    snprintf(commit_buf, sizeof(commit_buf), "%s", g_trusted);
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, commit_buf, &art, 1u, NULL);
    {
        lv_boot_config bc;
        memset(&bc, 0, sizeof(bc));
        bc.arena = e.arena;
        bc.cells = e.cells;
        bc.handles = e.handles;
        bc.loader = e.loader;
        bc.mechanisms = &e.mech;
        bc.trusted_commit = g_trusted;
        bc.issuance_domain = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    }
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_VERIFYING);
    /* Attacker rewrites the borrowed commit string after select. */
    snprintf(commit_buf, sizeof(commit_buf), "ffffffffffffffffffffffffffffffffffffffff");
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(st.last_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(st.checks_passed, 0u);
    T_CHECK(st.checks_failed == LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_artifact_tamper_after_select(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;

    /* Digest zeroed after select: verify must re-read the borrowed artifact
     * and reject the image as not loadable. */
    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, g_trusted, &art, 1u, NULL);
    {
        lv_boot_config bc;
        memset(&bc, 0, sizeof(bc));
        bc.arena = e.arena;
        bc.cells = e.cells;
        bc.handles = e.handles;
        bc.loader = e.loader;
        bc.mechanisms = &e.mech;
        bc.trusted_commit = g_trusted;
        bc.issuance_domain = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    }
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    memset(art.digest.bytes, 0, sizeof(art.digest.bytes));
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK(st.checks_failed == LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);

    /* Artifact name rewritten to escape the commit root after select. */
    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, g_trusted, &art, 1u, NULL);
    {
        lv_boot_config bc;
        memset(&bc, 0, sizeof(bc));
        bc.arena = e.arena;
        bc.cells = e.cells;
        bc.handles = e.handles;
        bc.loader = e.loader;
        bc.mechanisms = &e.mech;
        bc.trusted_commit = g_trusted;
        bc.issuance_domain = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    }
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    art.name = "../escape.so";
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_release_signature_tamper_after_select(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_boot_attempt st;
    char sig[32];

    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    snprintf(sig, sizeof(sig), "sig:release-ref");
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, g_trusted, &art, 1u, sig);
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    {
        lv_boot_config bc;
        memset(&bc, 0, sizeof(bc));
        bc.arena = e.arena;
        bc.cells = e.cells;
        bc.handles = e.handles;
        bc.loader = e.loader;
        bc.mechanisms = &e.mech;
        bc.trusted_commit = g_trusted;
        bc.issuance_domain = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    }
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    sig[0] = '\0';
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK(st.checks_failed == LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_trusted_commit_is_snapshotted(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_boot_config bc;
    lv_diag diag;
    lv_boot_attempt st;
    lv_program_image img;
    lv_artifact art;
    char trusted_buf[64];

    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    snprintf(trusted_buf, sizeof(trusted_buf), "%s", g_trusted);
    memset(&bc, 0, sizeof(bc));
    bc.arena = e.arena;
    bc.cells = e.cells;
    bc.handles = e.handles;
    bc.loader = e.loader;
    bc.mechanisms = &e.mech;
    bc.trusted_commit = trusted_buf;
    bc.issuance_domain = 1u;
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    /* Mutating the caller's trusted_commit buffer after create must not
     * change the trusted pin. */
    snprintf(trusted_buf, sizeof(trusted_buf), "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee");
    memset(&art, 0, sizeof(art));
    art.name = "artifacts/kernel.so";
    t_digest_fill(&art.digest, 5u);
    t_image_default(&img, g_trusted, &art, 1u, NULL);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    t_env_fini(&e);
}

static void test_external_unload_blocks_commit(void)
{
    t_env e;
    lv_boot *boot = NULL;
    lv_program_image img;
    lv_artifact art;
    lv_diag diag;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_boot_attempt st;
    char path[1024];

    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);
    T_CHECK_EQ_INT(ready_env(&e, &boot, &img, &art), LV_OK);
    T_CHECK(t_fixture_path(path, sizeof(path), "loader_ok.so") == 0);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(lvmps_boot_load_initial(boot, path, &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_FAILED);
    T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    t_env_fini(&e);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "adv-boot-tamper") == 0);
    T_CHECK(t_check_fixture_exists("loader_ok.so"));

    test_select_snapshots_struct_fields();
    test_commit_string_tamper_after_select();
    test_artifact_tamper_after_select();
    test_release_signature_tamper_after_select();
    test_trusted_commit_is_snapshotted();
    test_external_unload_blocks_commit();

    (void)t_rm_rf(g_tmp);
    return t_finish("adv_boot_tamper");
}