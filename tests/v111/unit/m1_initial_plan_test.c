/* M1 initial material catalogue and plan validation unit tests.
 *
 * Real public ABI only (lvmps_initial_catalog / lvmps_initial_plan_validate).
 * Covers: catalogue identity/hash/order/dependency/required-available fields,
 * canonical plan acceptance with and without an image, argument/precondition
 * rejection, missing/duplicate/unknown/reserved entries, empty artifact/path,
 * artifact membership in the ProgramImage, dependency-order violations and
 * per-entry diagnostic naming. No plugin .so is needed.
 */
#include "boot_test_util.h"
#include "m1_initial_test_util.h"

#include <lvmps/kernel/initial.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int has_dep(const lv_initial_material_desc *desc, uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < desc->dependency_count; ++i) {
        if (desc->depends_on[i] == id) {
            return 1;
        }
    }
    return 0;
}

static const lv_initial_material_desc *find_desc(
    const lv_initial_material_desc *cat, uint32_t n, uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (cat[i].id == id) {
            return &cat[i];
        }
    }
    return NULL;
}

static bool detail_contains(const char *detail, const char *needle)
{
    return detail != NULL && strstr(detail, needle) != NULL;
}

static void test_catalog(void)
{
    const lv_initial_material_desc *cat = NULL;
    uint32_t n = 0u;
    uint32_t i;

    T_CHECK_EQ_INT(lvmps_initial_catalog(NULL, &n), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_initial_catalog(&cat, NULL), LV_E_INTERNAL);
    cat = (const lv_initial_material_desc *)0x1;
    n = 99u;
    T_CHECK_EQ_INT(lvmps_initial_catalog(NULL, &n), LV_E_INTERNAL);
    T_CHECK_EQ_INT(n, 0u);
    cat = (const lv_initial_material_desc *)0x1;
    T_CHECK_EQ_INT(lvmps_initial_catalog(&cat, NULL), LV_E_INTERNAL);
    T_CHECK(cat == NULL);

    T_CHECK_EQ_INT(lvmps_initial_catalog(&cat, &n), LV_OK);
    T_CHECK(cat != NULL);
    T_CHECK_EQ_INT(n, M1I_MATERIAL_COUNT);

    for (i = 0u; i < M1I_MATERIAL_COUNT && i < n; ++i) {
        const lv_initial_material_desc *desc = &cat[i];

        T_CHECK_EQ_INT(desc->id, k_m1i_ids[i]);
        T_CHECK(desc->plugin_id != NULL);
        T_CHECK(desc->plugin_id != NULL &&
                strcmp(desc->plugin_id, k_m1i_plugin_ids[i]) == 0);
        T_CHECK(desc->plugin_id != NULL &&
                desc->plugin_id_hash ==
                    lvmps_fnv1a64(desc->plugin_id,
                                  strlen(desc->plugin_id)));
        T_CHECK_EQ_INT(desc->expected_version, 1u);
        T_CHECK_EQ_INT(desc->flags, 0u);
        if (i < M1I_REQUIRED_COUNT) {
            T_CHECK_EQ_INT(desc->required, 1u);
            T_CHECK_EQ_INT(desc->available, 1u);
            T_CHECK(desc->ops_symbol != NULL);
            T_CHECK(desc->ops_symbol != NULL &&
                    strcmp(desc->ops_symbol, k_m1i_ops_symbols[i]) == 0);
        } else {
            T_CHECK_EQ_INT(desc->required, 0u);
            T_CHECK_EQ_INT(desc->available, 0u);
            T_CHECK(desc->ops_symbol == NULL);
        }
        /* Every dependency is a known required material earlier in the
         * catalogue order. */
        {
            uint32_t d;
            for (d = 0u; d < desc->dependency_count; ++d) {
                const lv_initial_material_desc *dep =
                    find_desc(cat, n, desc->depends_on[d]);
                T_CHECK(dep != NULL);
                if (dep != NULL) {
                    T_CHECK(dep->id < desc->id);
                    T_CHECK_EQ_INT(dep->required, 1u);
                }
                if (i < M1I_REQUIRED_COUNT) {
                    T_CHECK(desc->depends_on[d] < desc->id);
                }
            }
        }
    }

    /* Exact dependency graph of the seven required M1 materials. */
    {
        const lv_initial_material_desc *d;
        d = find_desc(cat, n, LV_INIT_META_LOADER);
        T_CHECK(d != NULL && d->dependency_count == 0u);
        d = find_desc(cat, n, LV_INIT_KERNEL_AUTH);
        T_CHECK(d != NULL && d->dependency_count == 1u && has_dep(d, LV_INIT_META_LOADER));
        d = find_desc(cat, n, LV_INIT_TYPE_SYSTEM);
        T_CHECK(d != NULL && d->dependency_count == 1u && has_dep(d, LV_INIT_KERNEL_AUTH));
        d = find_desc(cat, n, LV_INIT_DECIDER_CIC);
        T_CHECK(d != NULL && d->dependency_count == 1u && has_dep(d, LV_INIT_TYPE_SYSTEM));
        d = find_desc(cat, n, LV_INIT_BASE_CHECKERS);
        T_CHECK(d != NULL && d->dependency_count == 1u && has_dep(d, LV_INIT_DECIDER_CIC));
        d = find_desc(cat, n, LV_INIT_BASE_TYPES);
        T_CHECK(d != NULL && d->dependency_count == 1u && has_dep(d, LV_INIT_BASE_CHECKERS));
        d = find_desc(cat, n, LV_INIT_CONSTRAINT);
        T_CHECK(d != NULL && d->dependency_count == 2u &&
                has_dep(d, LV_INIT_BASE_TYPES) && has_dep(d, LV_INIT_KERNEL_AUTH));
    }

    /* The returned catalogue is static: repeated calls agree. */
    {
        const lv_initial_material_desc *cat2 = NULL;
        uint32_t n2 = 0u;
        T_CHECK_EQ_INT(lvmps_initial_catalog(&cat2, &n2), LV_OK);
        T_CHECK(cat2 == cat);
        T_CHECK_EQ_INT(n2, n);
    }
}

static void test_valid_plans(void)
{
    m1i_fixture fx;
    lv_diag diag;
    lv_err err;

    m1i_fixture_init(&fx, NULL);
    lvmps_diag_clear(&diag);
    err = lvmps_initial_plan_validate(&fx.plan, &fx.image, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NONE);

    /* image may be NULL: ordering/completeness only. */
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, NULL, &diag), LV_OK);
    /* out_diag may be NULL. */
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &fx.image, NULL), LV_OK);

    /* Extra artifacts in the image are harmless. */
    {
        lv_artifact extra[9];
        lv_program_image img = fx.image;
        uint32_t i;
        for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
            extra[i] = fx.image_artifacts[i];
        }
        extra[7].name = "unrelated_extra.so";
        m1i_digest_fill(&extra[7].digest, 42u);
        extra[8].name = "another_extra.so";
        m1i_digest_fill(&extra[8].digest, 43u);
        img.artifacts = extra;
        img.artifact_count = 9u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &img, &diag), LV_OK);
    }

    /* The contract does not hard-code artifact file names: any name listed in
     * the image is accepted as long as the entry matches it exactly. */
    {
        m1i_fixture custom;
        uint32_t i;
        m1i_fixture_init(&custom, NULL);
        for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
            (void)snprintf(custom.artifact_names[i],
                           sizeof(custom.artifact_names[i]), "custom/part_%u.bin",
                           i);
            custom.entries[i].artifact = custom.artifact_names[i];
            custom.entries[i].path = "/var/tmp/custom/part.bin";
            (void)snprintf(custom.image_artifact_names[i],
                           sizeof(custom.image_artifact_names[i]), "custom/part_%u.bin",
                           i);
            custom.image_artifacts[i].name = custom.image_artifact_names[i];
        }
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&custom.plan, &custom.image,
                                                   &diag),
                       LV_OK);
    }
}

static void test_bad_arguments(void)
{
    m1i_fixture fx;
    lv_initial_plan bad;
    lv_diag diag;
    lv_err err;

    m1i_fixture_init(&fx, NULL);

    lvmps_diag_clear(&diag);
    err = lvmps_initial_plan_validate(NULL, &fx.image, &diag);
    T_CHECK_EQ_INT(err, LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.status, LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);

    bad = fx.plan;
    bad.struct_size = 1u;
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);

    bad = fx.plan;
    bad.struct_size = (uint32_t)(sizeof(lv_initial_plan) - 1u);
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                   LV_E_INTERNAL);

    bad = fx.plan;
    bad.flags = 1u;
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);

    bad = fx.plan;
    bad.reserved = 1u;
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                   LV_E_INTERNAL);

    bad = fx.plan;
    bad.entries = NULL;
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                   LV_E_INTERNAL);

    {
        lv_initial_material_entry entry = fx.entries[0];
        entry.flags = 1u;
        bad = fx.plan;
        bad.entries = &entry;
        bad.entry_count = 1u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&bad, &fx.image, &diag),
                       LV_E_INTERNAL);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_INTERNAL);
    }

    /* A malformed image (artifact count > 0 but no artifact array) is an
     * invalid argument, not a plan rejection. */
    {
        lv_program_image img = fx.image;
        img.artifacts = NULL;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &img, &diag),
                       LV_E_INTERNAL);
    }

    /* A NULL artifact name inside a non-empty image list is malformed. */
    {
        lv_artifact arts[2];
        lv_program_image img = fx.image;
        arts[0].name = NULL;
        m1i_digest_fill(&arts[0].digest, 1u);
        arts[1] = fx.image_artifacts[1];
        img.artifacts = arts;
        img.artifact_count = 2u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &img, &diag),
                       LV_E_INTERNAL);
    }
}

static void test_missing_required(void)
{
    m1i_fixture fx;
    lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
    lv_initial_plan plan;
    lv_diag diag;
    uint32_t skip;
    uint32_t i;

    m1i_fixture_init(&fx, NULL);
    for (skip = 0u; skip < M1I_REQUIRED_COUNT; ++skip) {
        uint32_t p = 0u;
        uint32_t named;
        lv_reason expected_reason;

        for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
            if (i != skip) {
                entries[p++] = fx.entries[i];
            }
        }
        plan = fx.plan;
        plan.entries = entries;
        plan.entry_count = p;
        /* Removing a middle material is first observed as a dependency order
         * violation on the next material (it now precedes its dependency).
         * Removing the last material (no dependents) is observed by the
         * completeness pass. Both are E_OUT_OF_SCOPE and name an entry. */
        if (skip + 1u < M1I_REQUIRED_COUNT) {
            named = skip + 1u;
            expected_reason = LV_REASON_OUT_OF_SCOPE;
        } else {
            named = skip;
            expected_reason = LV_REASON_MISSING_COVERAGE;
        }
        lvmps_diag_clear(&diag);
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, expected_reason);
        T_CHECK(detail_contains(diag.detail, k_m1i_plugin_ids[named]));
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, NULL, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, expected_reason);
        T_CHECK(detail_contains(diag.detail, k_m1i_plugin_ids[named]));
    }

    /* Empty plan: missing the first required material. */
    plan = fx.plan;
    plan.entries = NULL;
    plan.entry_count = 0u;
    T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                   LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK(detail_contains(diag.detail, "kplug.meta_loader"));
}

static void test_entry_rejections(void)
{
    m1i_fixture fx;
    lv_diag diag;
    lv_err err;

    m1i_fixture_init(&fx, NULL);

    /* duplicate id (base_types twice, constraint missing) */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[6] = entries[5];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.base_types"));
    }
    /* unknown id */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[3].id = 99u;
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(diag.detail != NULL);
    }
    /* unknown id 0 */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[0].id = 0u;
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
    }
    /* reserved boot_update entry in an M1 plan (even if its artifact is in
     * the image) */
    {
        lv_initial_material_entry entries[8];
        lv_artifact arts[8];
        lv_program_image img = fx.image;
        lv_initial_plan plan = fx.plan;
        uint32_t i;
        memcpy(entries, fx.entries, sizeof(fx.entries));
        entries[7].id = LV_INIT_BOOT_UPDATE;
        entries[7].flags = 0u;
        entries[7].artifact = "kplug_boot_update.so";
        entries[7].path = "/nonexistent/kplug_boot_update.so";
        for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
            arts[i] = fx.image_artifacts[i];
        }
        arts[7].name = "kplug_boot_update.so";
        m1i_digest_fill(&arts[7].digest, 9u);
        img.artifacts = arts;
        img.artifact_count = 8u;
        plan.entries = entries;
        plan.entry_count = 8u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &img, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.boot_update"));
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, NULL, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.boot_update"));
    }
    /* empty / NULL artifact */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[6].artifact = "";
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
        entries[6].artifact = NULL;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
    }
    /* empty / NULL path (image/artifact membership must not mask it) */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[6].path = "";
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
        entries[6].path = NULL;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, NULL, &diag),
                       LV_E_OUT_OF_SCOPE);
    }
    /* artifact not listed in the image (plan order/entries otherwise valid) */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[6].artifact = "kplug_not_in_image.so";
        plan.entries = entries;
        err = lvmps_initial_plan_validate(&plan, &fx.image, &diag);
        T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
        /* Same plan without an image only checks order/completeness. */
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, NULL, &diag), LV_OK);
    }
    /* exact string match: case differences are not accepted */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[0].artifact = "Kplug_meta_loader.so";
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
    }
    /* empty image artifact list -> artifact not present */
    {
        lv_program_image img = fx.image;
        img.artifact_count = 0u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &img, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
    }
    /* image missing one required artifact -> rejected naming the entry */
    {
        lv_artifact arts[6];
        lv_program_image img = fx.image;
        uint32_t i;
        for (i = 0u; i < 6u; ++i) {
            arts[i] = fx.image_artifacts[i];
        }
        img.artifacts = arts;
        img.artifact_count = 6u;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&fx.plan, &img, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
    }
}

static void test_order_violations(void)
{
    m1i_fixture fx;
    lv_diag diag;
    uint32_t i;

    m1i_fixture_init(&fx, NULL);

    /* swap base_checkers and base_types: the swapped base_types now precedes
     * its dependency base_checkers and must be named in the diagnostic. */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[4] = fx.entries[5];
        entries[5] = fx.entries[4];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.base_types"));
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, NULL, &diag),
                       LV_E_OUT_OF_SCOPE);
    }
    /* swap decider_cic and base_checkers */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[3] = fx.entries[4];
        entries[4] = fx.entries[3];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.base_checkers"));
    }
    /* move constraint before base_types */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[5] = fx.entries[6];
        entries[6] = fx.entries[5];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
    }
    /* constraint first: neither dependency is present */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        entries[0] = fx.entries[6];
        for (i = 1u; i < M1I_REQUIRED_COUNT; ++i) {
            entries[i] = fx.entries[i - 1u];
        }
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
    }
    /* kernel_auth before meta_loader */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        memcpy(entries, fx.entries, sizeof(entries));
        entries[0] = fx.entries[1];
        entries[1] = fx.entries[0];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.kernel_auth"));
    }
    /* reversed order: the first entry (constraint) already violates order */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
            entries[i] = fx.entries[M1I_REQUIRED_COUNT - 1u - i];
        }
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.constraint"));
    }
    /* base_types before decider_cic */
    {
        lv_initial_material_entry entries[M1I_REQUIRED_COUNT];
        lv_initial_plan plan = fx.plan;
        entries[0] = fx.entries[0];
        entries[1] = fx.entries[1];
        entries[2] = fx.entries[2];
        entries[3] = fx.entries[5];
        entries[4] = fx.entries[3];
        entries[5] = fx.entries[4];
        entries[6] = fx.entries[6];
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &fx.image, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK(detail_contains(diag.detail, "kplug.base_types"));
    }
}

int main(void)
{
    test_catalog();
    test_valid_plans();
    test_bad_arguments();
    test_missing_required();
    test_entry_rejections();
    test_order_violations();
    return t_finish("m1_initial_plan_test");
}
