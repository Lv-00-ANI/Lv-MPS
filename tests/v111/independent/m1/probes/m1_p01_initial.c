/* M1-P01 initial materials: catalogue, plan validation, dependency-ordered
 * group load, failure fail-closed and cleanup. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_probe_common.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *k_expected_ids[7] = {
    "kplug.meta_loader", "kplug.kernel_auth", "kplug.type_system",
    "kplug.decider_cic", "kplug.base_checkers", "kplug.base_types",
    "kplug.constraint"};

static const uint32_t k_expected_enum[7] = {
    LV_INIT_META_LOADER, LV_INIT_KERNEL_AUTH, LV_INIT_TYPE_SYSTEM,
    LV_INIT_DECIDER_CIC, LV_INIT_BASE_CHECKERS, LV_INIT_BASE_TYPES,
    LV_INIT_CONSTRAINT};

/* The 7 required M1 initial-material artifacts. final4 builds kplug_*.so also
 * for later milestones (13 wrappers total); copying the whole kplug directory
 * is expected to yield a complete copy (source count == copied count), and the
 * 7 M1 artifacts below must all be present. */
static const char *k_required_so[7] = {
    "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_type_system.so",
    "kplug_decider_cic.so", "kplug_base_checkers.so", "kplug_base_types.so",
    "kplug_constraint.so"};

static const lv_initial_material_desc *find_desc(
    const lv_initial_material_desc *cat, uint32_t n, uint32_t id) {
    for (uint32_t i = 0; i < n; i++) {
        if (cat[i].id == id) return &cat[i];
    }
    return NULL;
}

static int has_dep(const lv_initial_material_desc *d, uint32_t id) {
    for (uint32_t i = 0; i < d->dependency_count; i++) {
        if (d->depends_on[i] == id) return 1;
    }
    return 0;
}

static int count_so_files(const char *dir) {
    char cmd[1200];
    FILE *p;
    char line[128];
    int n = 0;
    (void)snprintf(cmd, sizeof(cmd), "ls -1 '%s'/*.so 2>/dev/null | wc -l", dir);
    p = popen(cmd, "r");
    if (p == NULL) return -1;
    if (fgets(line, sizeof(line), p) != NULL) n = atoi(line);
    (void)pclose(p);
    return n;
}

static int path_exists(const char *path) {
    return access(path, R_OK) == 0;
}

static int required_so_present(const char *dir) {
    char path[M1_FX_PATH_MAX + 128];
    for (int i = 0; i < 7; i++) {
        (void)snprintf(path, sizeof(path), "%s/%s", dir, k_required_so[i]);
        if (!path_exists(path)) return 0;
    }
    return 1;
}

static void corrupt_file(const char *path) {
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        const char junk[] = "this is not an ELF shared object";
        (void)fwrite(junk, 1u, sizeof(junk) - 1u, f);
        (void)fclose(f);
    }
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    m1_init(&tc, "M1-P01", "real-abi");
    lv_diag diag;
    lv_err err;

    /* --- catalogue: 7 required M1 materials in dependency order ---------- */
    const lv_initial_material_desc *cat = NULL;
    uint32_t n = 0u;
    err = lvmps_initial_catalog(&cat, &n);
    m1_check(&tc, "cat_available", err == LV_OK && cat != NULL && n >= 8u,
             "err=%s count=%u", lvmps_err_name(err), n);

    int cat_ok = 1;
    uint32_t required_avail = 0u;
    for (uint32_t i = 0; i < 7u; i++) {
        const lv_initial_material_desc *d = find_desc(cat, n, k_expected_enum[i]);
        if (d == NULL || !d->required || !d->available ||
            strcmp(d->plugin_id, k_expected_ids[i]) != 0 || d->expected_version == 0u) {
            cat_ok = 0;
            continue;
        }
        required_avail++;
        if (i > 0u && !has_dep(d, k_expected_enum[i - 1u])) cat_ok = 0;
    }
    m1_check(&tc, "cat_required_seven_in_order", cat_ok && required_avail == 7u,
             "required_available=%u", required_avail);
    const lv_initial_material_desc *bu = find_desc(cat, n, LV_INIT_BOOT_UPDATE);
    m1_check(&tc, "cat_boot_update_reserved_m6c",
             bu != NULL && bu->available == 0u,
             "boot_update=%s available=%u", bu ? bu->plugin_id : "missing",
             bu ? bu->available : 0u);
    int dep_constraint_ok = 0;
    {
        const lv_initial_material_desc *c = find_desc(cat, n, LV_INIT_CONSTRAINT);
        dep_constraint_ok = c != NULL && has_dep(c, LV_INIT_BASE_TYPES) &&
                            has_dep(c, LV_INIT_KERNEL_AUTH);
    }
    m1_check(&tc, "cat_constraint_depends_on_base_types_and_auth", dep_constraint_ok,
             "constraint deps include BASE_TYPES and KERNEL_AUTH");

    /* --- prepare canonical plan/image and validate ----------------------- */
    const char *pdir = m1_plugin_dir();
    err = m1_fx_prepare(&fx, pdir, &diag);
    m1_check(&tc, "prepare_fixture", err == LV_OK && fx.plan_count == 7u,
             "err=%s plan_count=%u dir=%s", lvmps_err_name(err), fx.plan_count, pdir);
    if (err != LV_OK || fx.plan_count != 7u) {
        return m1_finish(&tc);
    }
    err = lvmps_initial_plan_validate(&fx.plan, &fx.image, &diag);
    m1_check(&tc, "plan_canonical_valid", err == LV_OK,
             "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    err = lvmps_initial_plan_validate(&fx.plan, NULL, &diag);
    m1_check(&tc, "plan_valid_without_image", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* missing required entry */
    {
        lv_initial_plan p = fx.plan;
        p.entry_count = 6u;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_missing_required_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    }
    /* dependency order violation: swap base_checkers and base_types */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        lv_initial_material_entry t = e[4];
        e[4] = e[5];
        e[5] = t;
        lv_initial_plan p = fx.plan;
        p.entries = e;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_dependency_order_violation_rejected",
                 err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
    }
    /* duplicate / missing entry */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        e[6] = e[5];
        lv_initial_plan p = fx.plan;
        p.entries = e;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_duplicate_entry_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    /* reserved boot_update in an M1 plan */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        e[7].id = LV_INIT_BOOT_UPDATE;
        e[7].flags = 0u;
        e[7].artifact = "kplug_boot_update.so";
        e[7].path = "/nonexistent/kplug_boot_update.so";
        lv_initial_plan p = fx.plan;
        p.entries = e;
        p.entry_count = 8u;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_boot_update_reserved_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    /* unknown id */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        e[6].id = 99u;
        lv_initial_plan p = fx.plan;
        p.entries = e;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_unknown_entry_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    /* artifact not listed in image */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        e[6].artifact = "kplug_not_in_image.so";
        lv_initial_plan p = fx.plan;
        p.entries = e;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_artifact_not_in_image_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    /* empty artifact */
    {
        lv_initial_material_entry e[8];
        memcpy(e, fx.plan_entries, sizeof(e));
        e[6].artifact = "";
        lv_initial_plan p = fx.plan;
        p.entries = e;
        err = lvmps_initial_plan_validate(&p, &fx.image, &diag);
        m1_check(&tc, "plan_empty_artifact_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    /* invalid arguments */
    {
        err = lvmps_initial_plan_validate(NULL, &fx.image, &diag);
        lv_initial_plan bad = fx.plan;
        bad.struct_size = 1u;
        lv_err err2 = lvmps_initial_plan_validate(&bad, &fx.image, &diag);
        m1_check(&tc, "plan_bad_arguments_internal",
                 err == LV_E_INTERNAL && err2 == LV_E_INTERNAL,
                 "null=%s bad_size=%s", lvmps_err_name(err), lvmps_err_name(err2));
    }

    /* --- happy path: select/verify -> group load -> commit ---------------- */
    err = m1_fx_boot_create(&fx, &diag);
    m1_check(&tc, "boot_create", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m1_fx_select_verify(&fx, &diag);
    lv_boot_attempt attempt;
    memset(&attempt, 0, sizeof(attempt));
    lv_err st_err = lvmps_boot_status(fx.boot, &attempt);
    m1_check(&tc, "select_verify_staging_a0_only",
             err == LV_OK && st_err == LV_OK && attempt.stage == LV_BOOT_STAGING &&
             (attempt.checks_passed & LV_BOOT_CHECK_A0) != 0u &&
             (attempt.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0u,
             "err=%s stage=%u checks=0x%x", lvmps_err_name(err), attempt.stage,
             attempt.checks_passed);

    err = m1_fx_load_group(&fx, &diag);
    int order_ok = (err == LV_OK && fx.initial_count == 7u);
    for (uint32_t i = 0; order_ok && i < 7u; i++) {
        if (fx.initial_records[i].plugin_id == NULL ||
            strcmp(fx.initial_records[i].plugin_id, k_expected_ids[i]) != 0 ||
            fx.initial_records[i].state != LV_PLUGIN_ACTIVE) {
            order_ok = 0;
        }
    }
    m1_check(&tc, "load_group_order_and_active",
             order_ok, "err=%s count=%u first=%s", lvmps_err_name(err),
             fx.initial_count,
             fx.initial_count > 0u && fx.initial_records[0].plugin_id
                 ? fx.initial_records[0].plugin_id : "?");
    m1_check(&tc, "services_opened",
             fx.services.meta_loader != NULL && fx.services.kernel_auth != NULL &&
             fx.services.type_system != NULL && fx.services.constraint != NULL &&
             fx.services.type_decider != NULL && fx.services.loaded_count == 7u,
             "loaded_count=%u", fx.services.loaded_count);

    lv_boot_attempt st2;
    memset(&st2, 0, sizeof(st2));
    (void)lvmps_boot_status(fx.boot, &st2);
    uint32_t lcount = 0u;
    (void)lvmps_plugin_loader_count(fx.loader, &lcount);
    m1_check(&tc, "boot_staging_seven_active",
             st2.stage == LV_BOOT_STAGING && lcount == 7u,
             "stage=%u loader_records=%u", st2.stage, lcount);

    err = m1_fx_commit(&fx, &diag);
    lv_boot_attempt st3;
    memset(&st3, 0, sizeof(st3));
    (void)lvmps_boot_status(fx.boot, &st3);
    lv_type_system_stats ts;
    memset(&ts, 0, sizeof(ts));
    ts.struct_size = (uint32_t)sizeof(ts);
    lv_err ts_err = fx.services.type_system->stats(fx.services.type_system->ctx, &ts, &diag);
    m1_check(&tc, "commit_active_and_services_usable",
             err == LV_OK && st3.stage == LV_BOOT_ACTIVE && ts_err == LV_OK &&
             ts.sealed == 1u && ts.base_type_count >= 4u && ts.base_checker_count >= 1u,
             "err=%s stage=%u sealed=%u base_types=%u base_checkers=%u",
             lvmps_err_name(err), st3.stage, ts.sealed, ts.base_type_count,
             ts.base_checker_count);

    /* loading the group after commit must be refused and must not alter state */
    {
        lv_initial_services svc;
        lv_plugin_load_record recs[8];
        uint32_t cnt = 99u;
        memset(&svc, 0, sizeof(svc));
        err = lvmps_boot_load_initial_group(fx.boot, &fx.plan, &svc, recs,
                                            M1_FX_MAX_INITIAL, &cnt, &diag);
        uint32_t lcount2 = 0u;
        (void)lvmps_plugin_loader_count(fx.loader, &lcount2);
        lv_boot_attempt st4;
        memset(&st4, 0, sizeof(st4));
        (void)lvmps_boot_status(fx.boot, &st4);
        m1_check(&tc, "load_group_after_commit_rejected",
                 err != LV_OK && svc.type_system == NULL && lcount2 == 7u &&
                 st4.stage == LV_BOOT_ACTIVE,
                 "err=%s loader_records=%u stage=%u", lvmps_err_name(err), lcount2,
                 st4.stage);
    }

    /* --- failure injection A: corrupt a later initial material .so -------- */
    {
        char tmpdir[M1_FX_PATH_MAX];
        m1_fixture fx2;
        lv_diag d2;
        lv_err e2;
        memset(&fx2, 0, sizeof(fx2));
        lvmps_diag_clear(&d2);
        int cpy = m1_fx_copy_plugin_dir(pdir, tmpdir, sizeof(tmpdir));
        int src_so = count_so_files(pdir);
        int copied_so = cpy == 0 ? count_so_files(tmpdir) : -1;
        int req_ok = cpy == 0 && required_so_present(tmpdir);
        m1_check(&tc, "fault_copy_plugin_dir",
                 cpy == 0 && tmpdir[0] != '\0' && src_so >= 7 &&
                 copied_so == src_so && req_ok,
                 "copy=%d dir=%s src_so=%d so_files=%d required7=%d",
                 cpy, tmpdir, src_so, copied_so, req_ok);
        if (cpy != 0 || copied_so != src_so || src_so < 7 || !req_ok) return m1_finish(&tc);
        char target[1024];
        (void)snprintf(target, sizeof(target), "%s/kplug_base_checkers.so", tmpdir);
        int existed = path_exists(target);
        corrupt_file(target);
        m1_check(&tc, "fault_corrupt_target_written",
                 existed && path_exists(target), "target=%s existed=%d", target, existed);
        e2 = m1_fx_prepare(&fx2, tmpdir, &d2);
        if (e2 == LV_OK) e2 = m1_fx_boot_create(&fx2, &d2);
        if (e2 == LV_OK) e2 = m1_fx_select_verify(&fx2, &d2);
        m1_check(&tc, "fault_corrupt_verify_still_passes",
                 e2 == LV_OK, "err=%s", lvmps_err_name(e2));
        if (e2 == LV_OK) e2 = m1_fx_load_group(&fx2, &d2);
        lv_boot_attempt a2;
        memset(&a2, 0, sizeof(a2));
        (void)lvmps_boot_status(fx2.boot, &a2);
        uint32_t lc2 = 0u;
        (void)lvmps_plugin_loader_count(fx2.loader, &lc2);
        int prior_ok = (fx2.initial_count == 4u);
        for (uint32_t i = 0; prior_ok && i < fx2.initial_count; i++) {
            if (fx2.initial_records[i].plugin_id == NULL ||
                strcmp(fx2.initial_records[i].plugin_id, k_expected_ids[i]) != 0 ||
                fx2.initial_records[i].state == LV_PLUGIN_ACTIVE) {
                prior_ok = 0;
            }
        }
        m1_check(&tc, "fault_corrupt_group_fails_and_cleans_prior",
                 e2 != LV_OK && fx2.initial_count == 4u && prior_ok &&
                 a2.stage == LV_BOOT_FAILED && fx2.services.type_system == NULL &&
                 fx2.services.meta_loader == NULL && lc2 >= 5u,
                 "err=%s loaded_before=%u stage=%u loader_records=%u",
                 lvmps_err_name(e2), fx2.initial_count, a2.stage, lc2);
        lv_err c2 = lvmps_boot_commit(fx2.boot, &d2);
        m1_check(&tc, "fault_commit_after_failed_load_rejected", c2 != LV_OK,
                 "commit_err=%s", lvmps_err_name(c2));
    }

    /* --- failure injection B: missing later initial material .so ---------- */
    {
        char tmpdir[M1_FX_PATH_MAX];
        m1_fixture fx3;
        lv_diag d3;
        lv_err e3;
        memset(&fx3, 0, sizeof(fx3));
        lvmps_diag_clear(&d3);
        int cpy = m1_fx_copy_plugin_dir(pdir, tmpdir, sizeof(tmpdir));
        int src_so = count_so_files(pdir);
        int copied_so = cpy == 0 ? count_so_files(tmpdir) : -1;
        int req_ok = cpy == 0 && required_so_present(tmpdir);
        if (cpy != 0 || src_so < 7 || copied_so != src_so || !req_ok) {
            m1_check(&tc, "fault_missing_artifact_setup", 0,
                     "copy failed (src=%d copied=%d required7=%d)",
                     src_so, copied_so, req_ok);
            return m1_finish(&tc);
        }
        char target[M1_FX_PATH_MAX + 64];
        (void)snprintf(target, sizeof(target), "%s/kplug_base_types.so", tmpdir);
        int existed = path_exists(target);
        (void)unlink(target);
        m1_check(&tc, "fault_missing_target_removed",
                 existed && !path_exists(target), "target=%s existed=%d", target, existed);
        e3 = m1_fx_prepare(&fx3, tmpdir, &d3);
        if (e3 == LV_OK) e3 = m1_fx_boot_create(&fx3, &d3);
        if (e3 == LV_OK) e3 = m1_fx_select_verify(&fx3, &d3);
        if (e3 == LV_OK) e3 = m1_fx_load_group(&fx3, &d3);
        lv_boot_attempt a3;
        memset(&a3, 0, sizeof(a3));
        (void)lvmps_boot_status(fx3.boot, &a3);
        int prior_ok = (fx3.initial_count == 5u);
        for (uint32_t i = 0; prior_ok && i < fx3.initial_count; i++) {
            if (fx3.initial_records[i].state == LV_PLUGIN_ACTIVE) prior_ok = 0;
        }
        m1_check(&tc, "fault_missing_artifact_group_fails_and_cleans_prior",
                 e3 != LV_OK && fx3.initial_count == 5u && prior_ok &&
                 a3.stage == LV_BOOT_FAILED && fx3.services.type_system == NULL,
                 "err=%s loaded_before=%u stage=%u", lvmps_err_name(e3),
                 fx3.initial_count, a3.stage);
    }

    return m1_finish(&tc);
}