/* M1 initial material group loader unit tests (no real kplug .so needed).
 *
 * Covers boot-transaction preconditions, STAGING guards, plan-validation and
 * load failures that must mark the boot attempt FAILED with zeroed services,
 * reverse cleanup of any prior material, loader record accounting and
 * commit/abort semantics. Full seven-material happy-path/failure-injection
 * integration lives in m1_initial_group_real_test.c (requires v111-plugins).
 */
#include "boot_env_util.h"
#include "m1_initial_test_util.h"

#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/initial.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static lv_err boot_create(t_env *e, lv_boot **out)
{
    lv_boot_config bc;

    memset(&bc, 0, sizeof(bc));
    bc.arena = e->arena;
    bc.cells = e->cells;
    bc.handles = e->handles;
    bc.loader = e->loader;
    bc.faults = NULL;
    bc.mechanisms = &e->mech;
    bc.trusted_commit = M1I_COMMIT;
    bc.issuance_domain = 1u;
    bc.flags = 0u;
    return lvmps_boot_create(&bc, out);
}

static lv_err ready_boot(t_env *e, const m1i_fixture *fx, lv_boot **out,
                         lv_diag *diag)
{
    lv_err err;

    *out = NULL;
    err = boot_create(e, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_boot_select(*out, &fx->image, diag);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_boot_verify_image(*out, diag);
}

static int stage_of(lv_boot *boot)
{
    lv_boot_attempt st;

    memset(&st, 0, sizeof(st));
    if (lvmps_boot_status(boot, &st) != LV_OK) {
        return -1;
    }
    return (int)st.stage;
}

static uint32_t loader_count(t_env *e)
{
    uint32_t count = 0u;
    (void)lvmps_plugin_loader_count(e->loader, &count);
    return count;
}

static bool services_zeroed(const lv_initial_services *svc)
{
    return svc->api_version == 0u && svc->struct_size == 0u &&
           svc->meta_loader == NULL && svc->kernel_auth == NULL &&
           svc->type_system == NULL && svc->constraint == NULL &&
           svc->type_decider == NULL && svc->loaded_count == 0u &&
           svc->reserved == 0u;
}

static void test_preconditions(void)
{
    t_env e;
    m1i_fixture fx;
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 99u;
    lv_err err;

    T_CHECK(t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) == 0);
    m1i_fixture_init(&fx, NULL);
    T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);

    /* NULL boot: precondition error, no side effect, outputs zeroed. */
    memset(&svc, 0xAA, sizeof(svc));
    cnt = 99u;
    err = lvmps_boot_load_initial_group(NULL, &fx.plan, &svc, recs, 8u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
    T_CHECK(services_zeroed(&svc));
    T_CHECK_EQ_INT(cnt, 0u);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    /* NULL plan: precondition error, boot unchanged. */
    memset(&svc, 0xAA, sizeof(svc));
    cnt = 99u;
    err = lvmps_boot_load_initial_group(boot, NULL, &svc, recs, 8u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
    T_CHECK(services_zeroed(&svc));
    T_CHECK_EQ_INT(cnt, 0u);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    /* NULL out_services / out_count. */
    T_CHECK_EQ_INT(lvmps_boot_load_initial_group(boot, &fx.plan, NULL, recs, 8u,
                                                 &cnt, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u,
                                                 NULL, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);

    /* out_records NULL with non-zero capacity. */
    memset(&svc, 0xAA, sizeof(svc));
    cnt = 99u;
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, NULL, 1u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK(services_zeroed(&svc));
    T_CHECK_EQ_INT(cnt, 0u);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    /* out_records capacity smaller than entry_count. */
    memset(&svc, 0xAA, sizeof(svc));
    cnt = 99u;
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 6u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK(services_zeroed(&svc));
    T_CHECK_EQ_INT(cnt, 0u);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    t_env_fini(&e);
}

static void test_stage_guards(void)
{
    t_env e;
    m1i_fixture fx;
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 99u;
    lv_err err;

    T_CHECK(t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) == 0);
    m1i_fixture_init(&fx, NULL);
    T_CHECK_EQ_INT(boot_create(&e, &boot), LV_OK);

    /* SELECTED (before select): group refused, no state change. */
    memset(&svc, 0xAA, sizeof(svc));
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK(services_zeroed(&svc));
    T_CHECK_EQ_INT(cnt, 0u);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_SELECTED);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    /* VERIFYING (selected, not verified): refused, no state change. */
    T_CHECK_EQ_INT(lvmps_boot_select(boot, &fx.image, &diag), LV_OK);
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_VERIFYING);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    /* ABORTED: refused, no state change. */
    T_CHECK_EQ_INT(lvmps_boot_verify_image(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_STAGING);
    T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u, &cnt,
                                        &diag);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    T_CHECK_EQ_INT(loader_count(&e), 0u);

    t_env_fini(&e);
}

static void test_validation_failures(void)
{
    t_env e;
    m1i_fixture fx;
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 99u;
    lv_err err;

    T_CHECK(t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) == 0);
    m1i_fixture_init(&fx, NULL);

    /* Missing required entry: rejected, boot FAILED, nothing loaded. */
    {
        lv_initial_plan plan = fx.plan;
        plan.entry_count = 6u;
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        memset(&svc, 0xAA, sizeof(svc));
        cnt = 99u;
        err = lvmps_boot_load_initial_group(boot, &plan, &svc, recs, 8u, &cnt,
                                            &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
        T_CHECK(diag.detail != NULL &&
                strstr(diag.detail, "kplug.constraint") != NULL);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        {
            lv_boot_attempt st;
            T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
            T_CHECK_EQ_INT(st.last_error, LV_E_OUT_OF_SCOPE);
            T_CHECK_EQ_INT(st.reason, LV_REASON_MISSING_COVERAGE);
            T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
        }
        /* A failed attempt cannot be committed; group load is refused. */
        T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs,
                                                     8u, &cnt, &diag),
                       LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    }

    /* Malformed plan struct (E_INTERNAL from validation) fails the attempt. */
    {
        lv_initial_plan plan = fx.plan;
        plan.struct_size = 1u;
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        err = lvmps_boot_load_initial_group(boot, &plan, &svc, recs, 8u, &cnt,
                                            &diag);
        T_CHECK_EQ_INT(err, LV_E_INTERNAL);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* Artifact not in the ProgramImage. */
    {
        m1i_fixture bad;
        m1i_fixture_init(&bad, NULL);
        bad.entries[6].artifact = "kplug_not_in_image.so";
        T_CHECK_EQ_INT(ready_boot(&e, &bad, &boot, &diag), LV_OK);
        err = lvmps_boot_load_initial_group(boot, &bad.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* Dependency order violation: base_types before base_checkers. */
    {
        m1i_fixture bad;
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        m1i_fixture_init(&bad, NULL);
        memcpy(entries, bad.entries, sizeof(entries));
        entries[4] = bad.entries[5];
        entries[5] = bad.entries[4];
        bad.plan.entries = entries;
        T_CHECK_EQ_INT(ready_boot(&e, &bad, &boot, &diag), LV_OK);
        err = lvmps_boot_load_initial_group(boot, &bad.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(diag.detail != NULL &&
                strstr(diag.detail, "kplug.base_types") != NULL);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* Empty path: rejected before any load. */
    {
        m1i_fixture bad;
        m1i_fixture_init(&bad, NULL);
        bad.paths[0][0] = '\0';
        T_CHECK_EQ_INT(ready_boot(&e, &bad, &boot, &diag), LV_OK);
        err = lvmps_boot_load_initial_group(boot, &bad.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* out_records NULL with cap 0 is a valid precondition: validation failure
     * still reports count 0 and cannot be mistaken for a load. */
    {
        lv_initial_plan plan = fx.plan;
        plan.entry_count = 6u;
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        cnt = 99u;
        err = lvmps_boot_load_initial_group(boot, &plan, &svc, NULL, 0u, &cnt,
                                            &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), 0u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    t_env_fini(&e);
}

static void test_load_failures(void)
{
    t_env e;
    m1i_fixture fx;
    lv_boot *boot = NULL;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 99u;
    lv_err err;
    char tmp[512];
    char corrupt[600];
    uint32_t base;

    T_CHECK(t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) == 0);
    T_CHECK(t_mkdtemp(tmp, sizeof(tmp), "m1-init") == 0);
    if (snprintf(corrupt, sizeof(corrupt), "%s/corrupt_material.so", tmp) >=
        (int)sizeof(corrupt)) {
        T_CHECK(0);
        return;
    }

    /* 1. Missing .so at the first material. */
    {
        base = loader_count(&e);
        m1i_fixture_init(&fx, NULL);
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        memset(&svc, 0xAA, sizeof(svc));
        memset(recs, 0x5A, sizeof(recs));
        cnt = 99u;
        err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_NOT_READY);
        T_CHECK_EQ_INT(diag.status, LV_E_NOT_READY);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), base + 1u);
        {
            lv_boot_attempt st;
            T_CHECK_EQ_INT(lvmps_boot_status(boot, &st), LV_OK);
            T_CHECK_EQ_INT(st.stage, LV_BOOT_FAILED);
            T_CHECK_EQ_INT(st.last_error, LV_E_NOT_READY);
            T_CHECK_EQ_INT(st.reason, LV_REASON_NOT_READY);
        }
        T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_ABORTED);
    }

    /* 2. Corrupt .so (not an ELF shared object). */
    {
        static const char junk[] = "this is not an ELF shared object";
        base = loader_count(&e);
        T_CHECK_EQ_INT(t_write_file(corrupt, junk, sizeof(junk) - 1u), 0);
        m1i_fixture_init(&fx, NULL);
        (void)snprintf(fx.paths[0], sizeof(fx.paths[0]), "%s", corrupt);
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        memset(&svc, 0xAA, sizeof(svc));
        cnt = 99u;
        err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_NOT_READY);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), base + 1u);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    /* 3. Real plugin .so with the wrong identity for this material: the
     * loader rejects the expected-id mismatch, so nothing becomes ACTIVE. */
    {
        char fixture[1024];
        base = loader_count(&e);
        T_CHECK_EQ_INT(t_fixture_path(fixture, sizeof(fixture), "loader_ok.so"),
                       0);
        m1i_fixture_init(&fx, NULL);
        (void)snprintf(fx.paths[0], sizeof(fx.paths[0]), "%s", fixture);
        T_CHECK_EQ_INT(ready_boot(&e, &fx, &boot, &diag), LV_OK);
        memset(&svc, 0xAA, sizeof(svc));
        cnt = 99u;
        err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u,
                                            &cnt, &diag);
        T_CHECK_EQ_INT(err, LV_E_TYPE_MISMATCH);
        T_CHECK_EQ_INT(diag.status, LV_E_TYPE_MISMATCH);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_TYPE_MISMATCH);
        T_CHECK(services_zeroed(&svc));
        T_CHECK_EQ_INT(cnt, 0u);
        T_CHECK_EQ_INT(stage_of(boot), LV_BOOT_FAILED);
        T_CHECK_EQ_INT(loader_count(&e), base + 1u);
        T_CHECK_EQ_INT(lvmps_boot_commit(boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(lvmps_boot_abort(boot, &diag), LV_OK);
    }

    (void)t_rm_rf(tmp);
    t_env_fini(&e);
}

int main(void)
{
    test_preconditions();
    test_stage_guards();
    test_validation_failures();
    test_load_failures();
    return t_finish("m1_initial_group_test");
}
