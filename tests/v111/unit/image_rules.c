/* ProgramImage and Stage-0 image-rule unit tests: trusted commit pinning,
 * dev-unsigned / release-signed reference consistency (without verifying any
 * signature), format/ABI/codec/type-schema checks, artifact/digest rules, and
 * boot stage guards on select/verify/abort. */
#include "boot_env_util.h"

static char g_tmp[512];

static lv_err make_boot(t_env *e, const char *trusted, lv_boot **out)
{
    lv_boot_config bc;
    memset(&bc, 0, sizeof(bc));
    bc.arena = e->arena;
    bc.cells = e->cells;
    bc.handles = e->handles;
    bc.loader = e->loader;
    bc.faults = NULL;
    bc.mechanisms = &e->mech;
    bc.trusted_commit = trusted;
    bc.issuance_domain = 1u;
    bc.flags = 0u;
    return lvmps_boot_create(&bc, out);
}

static int stage_of(lv_boot *boot)
{
    lv_boot_attempt st;
    if (lvmps_boot_status(boot, &st) != LV_OK) {
        return -1;
    }
    return (int)st.stage;
}

static void expect_select_reject(t_env *e, const char *trusted,
                                 const lv_program_image *img, lv_err want_err,
                                 lv_reason want_reason)
{
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_boot_attempt st;

    T_CHECK_EQ_INT(make_boot(e, trusted, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, img, &diag), want_err);
    T_CHECK_EQ_INT(diag.status, want_err);
    T_CHECK_EQ_INT(diag.reason, want_reason);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(st.last_error, want_err);
    T_CHECK_EQ_INT(st.reason, want_reason);
    T_CHECK_EQ_INT(st.checks_passed, 0);
    T_CHECK_EQ_INT(st.checks_failed, 0);
    T_CHECK_EQ_INT(st.image_commit == img->commit, 1);
    /* A rejected attempt cannot advance and can only be aborted. */
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
}

static void expect_verify_reject(t_env *e, const lv_program_image *img,
                                 lv_err want_err, lv_reason want_reason)
{
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_boot_attempt st;

    T_CHECK_EQ_INT(make_boot(e, img->commit, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, img, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_VERIFYING);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), want_err);
    T_CHECK_EQ_INT(diag.status, want_err);
    T_CHECK_EQ_INT(diag.reason, want_reason);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_REJECTED);
    T_CHECK_EQ_INT(st.last_error, want_err);
    T_CHECK_EQ_INT(st.reason, want_reason);
    T_CHECK_EQ_INT(st.checks_passed, 0);
    T_CHECK(st.checks_failed == LV_BOOT_CHECK_A0);
    T_CHECK((st.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
}

static void test_create_and_initial_status(t_env *e)
{
    lv_boot_config bc;
    lv_boot *boot = (lv_boot *)0x1;
    lv_boot_attempt st;
    lv_diag diag;
    lv_mechanism_table bad;
    const char *trusted = "0123456789abcdef0123456789abcdef01234567";

    memset(&bc, 0, sizeof(bc));
    bc.arena = e->arena;
    bc.cells = e->cells;
    bc.handles = e->handles;
    bc.loader = e->loader;
    bc.mechanisms = &e->mech;
    bc.trusted_commit = trusted;
    bc.issuance_domain = 1u;

    T_CHECK_EQ_INT(lvmps_boot_create(NULL, &boot), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, NULL), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_OK);
    T_CHECK(boot != NULL);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_SELECTED);
    T_CHECK_EQ_INT(st.last_error, LV_OK);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(st.checks_passed, 0);
    T_CHECK_EQ_INT(st.checks_failed, 0);
    T_CHECK_EQ_INT(st.flags, 0);
    T_CHECK(st.image_commit == NULL);
    T_CHECK(st.old_image_commit == NULL);
    T_CHECK(st.rules_ref == NULL);
    T_CHECK(st.kernel_auth_ref == NULL);
    T_CHECK(st.evidence.kind == LV_EVIDENCE_NONE);
    T_CHECK(st.started_at.boot_generation == lvmps_boot_generation());
    T_CHECK(st.started_at.ns > 0u);
    T_CHECK(st.updated_at.ns >= st.started_at.ns);
    T_CHECK_EQ_INT(lvmps_boot_status(NULL, &st), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, NULL), LV_E_INTERNAL);

    {
        lv_boot_config c = bc;
        c.arena = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.cells = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.handles = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.loader = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.mechanisms = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.trusted_commit = NULL;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.trusted_commit = "";
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.issuance_domain = 0u;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
        c = bc;
        c.flags = 1u;
        T_CHECK_EQ_INT(lvmps_boot_create(&c, &boot), LV_E_INTERNAL);
    }
    bad = e->mech;
    bad.api_version = 99u;
    bc.mechanisms = &bad;
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_E_TYPE_MISMATCH);
    bad = e->mech;
    bad.struct_size = 1u;
    T_CHECK_EQ_INT(lvmps_boot_create(&bc, &boot), LV_E_INTERNAL);

    /* Invalid arguments to select/verify/load/commit/abort. */
    T_CHECK_EQ_INT(lvmps_boot_select(NULL, NULL, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(NULL, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_load_initial(NULL, "x", NULL, NULL, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_commit(NULL, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_boot_abort(NULL, &diag), LV_E_INTERNAL);
}

static void test_positive_profiles(t_env *e)
{
    const char *trusted = "1111111111111111111111111111111111111111";
    lv_artifact arts[2];
    lv_program_image img;
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_boot_attempt st;
    char sig[64];

    memset(arts, 0, sizeof(arts));
    arts[0].name = "kernel/liblvmps.so";
    t_digest_fill(&arts[0].digest, 3u);
    arts[1].name = "a..b/with space/plugin.so";
    t_digest_fill(&arts[1].digest, 9u);

    /* Dev image: forced unsigned, no signature reference. A repository path
     * that does not exist proves no working tree is read. */
    t_image_default(&img, trusted, arts, 2u, NULL);
    img.repo = "/nonexistent/lvmps/repo";
    T_CHECK_EQ_INT(make_boot(e, trusted, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_VERIFYING);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.image_commit == trusted, 1);
    T_CHECK_EQ_INT(st.checks_passed, 0);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(st.checks_failed, 0);
    T_CHECK_EQ_INT(st.last_error, LV_OK);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NONE);
    T_CHECK((st.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_E_NOT_READY);

    /* Release image: signature reference must exist, but its content is NOT
     * verified. A nonsensical reference still passes A0. */
    snprintf(sig, sizeof(sig), "sig:definitely-not-a-real-signature");
    t_image_default(&img, trusted, arts, 2u, sig);
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    T_CHECK_EQ_INT(make_boot(e, trusted, &boot), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
}

static void test_base_rejections(t_env *e)
{
    const char *trusted = "2222222222222222222222222222222222222222";
    const char *other = "3333333333333333333333333333333333333333";
    lv_artifact arts[1];
    lv_program_image img;
    lv_program_image copy;
    char sig[32];

    memset(arts, 0, sizeof(arts));
    arts[0].name = "a.so";
    t_digest_fill(&arts[0].digest, 5u);
    snprintf(sig, sizeof(sig), "sig:release");

    /* Commit pinning. */
    t_image_default(&img, other, arts, 1u, NULL);
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, NULL, arts, 1u, NULL);
    expect_select_reject(e, trusted, &img, LV_E_INTERNAL, LV_REASON_INTERNAL);
    t_image_default(&img, "", arts, 1u, NULL);
    expect_select_reject(e, trusted, &img, LV_E_INTERNAL, LV_REASON_INTERNAL);

    /* Dev/release flag and signature reference rules. */
    t_image_default(&img, trusted, arts, 1u, sig);
    img.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, "");
    img.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, "");
    img.flags = LV_IMAGE_FLAG_RELEASE_SIGNED;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.flags = LV_IMAGE_FLAG_NONE;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, sig);
    img.flags = LV_IMAGE_FLAG_DEV_UNSIGNED | LV_IMAGE_FLAG_RELEASE_SIGNED;
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.flags = LV_IMAGE_FLAG_DEV_UNSIGNED | (1u << 2);
    expect_select_reject(e, trusted, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    /* Format / ABI / codec / type-schema versions. */
    t_image_default(&img, trusted, arts, 1u, NULL);
    img.image_format = 2u;
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.abi_major = 2u;
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.abi_minor = (uint32_t)(LVMPS_ABI_MINOR + 1u);
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.abi_major = 0u;
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.codec_version = 2u;
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH);

    t_image_default(&img, trusted, arts, 1u, NULL);
    img.type_schema_version = 2u;
    expect_select_reject(e, trusted, &img, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH);

    /* NULL image is a precondition violation: no side effect on the stage. */
    {
        lv_boot *boot = NULL;
        lv_diag diag;
        lv_boot_attempt st;
        T_CHECK_EQ_INT(make_boot(e, trusted, &boot), LV_OK);
        T_CHECK_EQ_INT(lvmps_boot_select(boot, NULL, &diag), LV_E_INTERNAL);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
        T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
        T_CHECK_EQ_INT(st.stage, LV_BOOT_SELECTED);
        T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_SELECTED);
        T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    }

    /* A structurally valid base image with broken artifacts passes select and
     * is rejected by verify_image when A0 fails. */
    t_image_default(&copy, trusted, NULL, 0u, NULL);
    expect_verify_reject(e, &copy, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE);
}

static void test_artifact_rules(t_env *e)
{
    const char *trusted = "4444444444444444444444444444444444444444";
    lv_artifact arts[2];
    lv_artifact good;
    lv_program_image img;

    memset(&good, 0, sizeof(good));
    good.name = "dir/file.so";
    t_digest_fill(&good.digest, 11u);

    memset(arts, 0, sizeof(arts));
    arts[0] = good;
    t_image_default(&img, trusted, arts, 0u, NULL);
    expect_verify_reject(e, &img, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE);

    t_image_default(&img, trusted, NULL, 0u, NULL);
    expect_verify_reject(e, &img, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE);

    t_image_default(&img, trusted, NULL, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE);

    /* Artifact names must be present, relative and free of "..". */
    arts[0] = good;
    arts[0].name = NULL;
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_INTERNAL, LV_REASON_INTERNAL);

    arts[0] = good;
    arts[0].name = "";
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_INTERNAL, LV_REASON_INTERNAL);

    arts[0] = good;
    arts[0].name = "/absolute/path.so";
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    arts[0] = good;
    arts[0].name = "a/../b.so";
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    arts[0] = good;
    arts[0].name = "..";
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    /* Digest rules. */
    arts[0] = good;
    arts[0].digest.algorithm = 2u;
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);

    arts[0] = good;
    arts[0].digest.reserved = 1u;
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);

    arts[0] = good;
    memset(arts[0].digest.bytes, 0, sizeof(arts[0].digest.bytes));
    t_image_default(&img, trusted, arts, 1u, NULL);
    expect_verify_reject(e, &img, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE);

    /* One bad entry in a non-empty list fails the whole image. */
    arts[0] = good;
    arts[1] = good;
    arts[1].name = "dir/../escape.so";
    t_image_default(&img, trusted, arts, 2u, NULL);
    expect_verify_reject(e, &img, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);

    /* A valid "a..b" component and spaces are ordinary names. */
    arts[0] = good;
    arts[1].name = "a..b/with space/file.so";
    t_digest_fill(&arts[1].digest, 13u);
    t_image_default(&img, trusted, arts, 2u, NULL);
    {
        lv_boot *boot = NULL;
        lv_diag diag;
        T_CHECK_EQ_INT(make_boot(e, trusted, &boot), LV_OK);
        T_CHECK_EQ_INT(lvmps_boot_select(boot, &img, &diag), LV_OK);
        T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }
}

int main(void)
{
    t_env e;

    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "image-rules") == 0);
    T_CHECK(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1) == 0);

    test_create_and_initial_status(&e);
    test_positive_profiles(&e);
    test_base_rejections(&e);
    test_artifact_rules(&e);

    t_env_fini(&e);
    (void)t_rm_rf(g_tmp);
    return t_finish("image_rules");
}