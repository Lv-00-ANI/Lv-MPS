/* Adversarial test: M1 initial plan dependency order is a strict total order.
 *
 * Exhaustively enumerates all 7! = 5040 permutations of the seven required M1
 * materials and requires exactly the canonical order to be accepted; every
 * other permutation must be rejected with E_OUT_OF_SCOPE/OUT_OF_SCOPE and a
 * diagnostic naming the first entry whose dependency is not yet satisfied.
 * Also checks image-artifact removal, unknown ids, entry flags and that
 * validation never mutates the plan. A canonical liveness control runs first
 * and last so an always-reject validator cannot pass.
 */
#include "unit/boot_test_util.h"

#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ADV_COUNT 7u

static const uint32_t k_ids[ADV_COUNT] = {
    LV_INIT_META_LOADER, LV_INIT_KERNEL_AUTH, LV_INIT_TYPE_SYSTEM,
    LV_INIT_DECIDER_CIC, LV_INIT_BASE_CHECKERS, LV_INIT_BASE_TYPES,
    LV_INIT_CONSTRAINT};

static const char *const k_ids_names[ADV_COUNT] = {
    "kplug.meta_loader", "kplug.kernel_auth", "kplug.type_system",
    "kplug.decider_cic", "kplug.base_checkers", "kplug.base_types",
    "kplug.constraint"};

/* Material index -> required predecessors (canonical indices). */
static const uint32_t k_preds[ADV_COUNT][2] = {
    {0u, 0u}, {0u, 0u}, {1u, 0u}, {2u, 0u}, {3u, 0u}, {4u, 0u}, {5u, 1u}};
static const uint32_t k_pred_counts[ADV_COUNT] = {0u, 1u, 1u, 1u, 1u, 1u, 2u};

static char g_names[ADV_COUNT][64];
static char g_paths[ADV_COUNT][512];
static lv_initial_material_entry g_entries[ADV_COUNT];
static lv_initial_plan g_plan;
static lv_artifact g_arts[ADV_COUNT];
static char g_art_names[ADV_COUNT][64];
static lv_program_image g_image;

static uint32_t g_perms;
static uint32_t g_accepted;
static uint32_t g_bad_reject;
static uint32_t g_bad_detail;
static uint32_t g_bad_identity;

static void fixture_init(void)
{
    uint32_t i;

    memset(g_names, 0, sizeof(g_names));
    memset(g_paths, 0, sizeof(g_paths));
    memset(g_entries, 0, sizeof(g_entries));
    memset(g_arts, 0, sizeof(g_arts));
    memset(g_art_names, 0, sizeof(g_art_names));
    memset(&g_plan, 0, sizeof(g_plan));
    memset(&g_image, 0, sizeof(g_image));
    for (i = 0u; i < ADV_COUNT; ++i) {
        /* <plugin_id with dots replaced by underscores>.so */
        (void)snprintf(g_art_names[i], sizeof(g_art_names[i]), "kplug_%s.so",
                       k_ids_names[i] + 6);
        (void)snprintf(g_names[i], sizeof(g_names[i]), "%s", g_art_names[i]);
        (void)snprintf(g_paths[i], sizeof(g_paths[i]), "/nonexistent/%s",
                       g_names[i]);
        g_entries[i].id = k_ids[i];
        g_entries[i].flags = 0u;
        g_entries[i].artifact = g_names[i];
        g_entries[i].path = g_paths[i];
        g_arts[i].name = g_art_names[i];
        g_arts[i].digest.algorithm = LVMPS_DIGEST_SHA256;
        g_arts[i].digest.reserved = 0u;
        memset(g_arts[i].digest.bytes, (int)(i + 1u), LVMPS_DIGEST_BYTES);
    }
    g_plan.struct_size = (uint32_t)sizeof(g_plan);
    g_plan.entries = g_entries;
    g_plan.entry_count = ADV_COUNT;
    g_image.repo = "adv-init";
    g_image.commit = "abcdefabcdefabcdefabcdefabcdefabcdefabcd";
    g_image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    g_image.abi_major = LVMPS_ABI_MAJOR;
    g_image.abi_minor = LVMPS_ABI_MINOR;
    g_image.abi_patch = LVMPS_ABI_PATCH;
    g_image.codec_version = LVMPS_CODEC_VERSION;
    g_image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    g_image.artifacts = g_arts;
    g_image.artifact_count = ADV_COUNT;
    g_image.manifest_root = "adv-manifest";
    g_image.compat_manifest = "adv-compat";
    g_image.signature_ref = NULL;
    g_image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
}

/* Per-material detail is built by the validator; check the named entry. */
static int detail_names(const char *detail, uint32_t material)
{
    return detail != NULL && strstr(detail, k_ids_names[material]) != NULL;
}

/* Check one permutation of canonical indices; returns true iff it is the
 * identity order. Fills expected offending material when not identity. */
static void check_order(const uint32_t *order)
{
    lv_initial_material_entry entries[ADV_COUNT];
    lv_initial_plan plan = g_plan;
    lv_diag diag;
    lv_err err;
    uint32_t i;
    bool identity = true;
    bool seen[ADV_COUNT];
    uint32_t offending = ADV_COUNT;

    for (i = 0u; i < ADV_COUNT; ++i) {
        entries[i] = g_entries[order[i]];
        if (order[i] != i) {
            identity = false;
        }
    }
    plan.entries = entries;
    memset(seen, 0, sizeof(seen));
    if (!identity) {
        for (i = 0u; i < ADV_COUNT; ++i) {
            uint32_t m = order[i];
            uint32_t p;
            bool ok = true;
            for (p = 0u; p < k_pred_counts[m]; ++p) {
                if (!seen[k_preds[m][p]]) {
                    ok = false;
                }
            }
            if (!ok) {
                offending = m;
                break;
            }
            seen[m] = true;
        }
        if (offending == ADV_COUNT) {
            g_bad_identity += 1u;
        }
    }

    lvmps_diag_clear(&diag);
    err = lvmps_initial_plan_validate(&plan, &g_image, &diag);
    /* No mutation of entries or plan by validation. */
    for (i = 0u; i < ADV_COUNT; ++i) {
        if (entries[i].id != g_entries[order[i]].id ||
            entries[i].artifact != g_entries[order[i]].artifact ||
            entries[i].path != g_entries[order[i]].path ||
            entries[i].flags != 0u) {
            g_bad_identity += 1u;
        }
    }
    if (plan.entries != entries || plan.entry_count != ADV_COUNT ||
        plan.struct_size != (uint32_t)sizeof(plan)) {
        g_bad_identity += 1u;
    }

    if (identity) {
        if (err == LV_OK) {
            g_accepted += 1u;
        } else {
            g_bad_reject += 1u;
        }
        return;
    }
    if (err != LV_E_OUT_OF_SCOPE || diag.status != LV_E_OUT_OF_SCOPE ||
        diag.reason != LV_REASON_OUT_OF_SCOPE) {
        g_bad_reject += 1u;
        return;
    }
    if (offending != ADV_COUNT) {
        if (!detail_names(diag.detail, offending)) {
            g_bad_detail += 1u;
        }
    }
}

/* Heap's algorithm over canonical indices. */
static void permute(uint32_t *a, uint32_t k)
{
    uint32_t i;

    if (k == 1u) {
        g_perms += 1u;
        check_order(a);
        return;
    }
    permute(a, k - 1u);
    for (i = 0u; i + 1u < k; ++i) {
        uint32_t t;
        if ((k % 2u) == 0u) {
            t = a[i];
            a[i] = a[k - 1u];
            a[k - 1u] = t;
        } else {
            t = a[0];
            a[0] = a[k - 1u];
            a[k - 1u] = t;
        }
        permute(a, k - 1u);
    }
}

static void test_exhaustive_order(void)
{
    uint32_t order[ADV_COUNT];
    uint32_t i;

    for (i = 0u; i < ADV_COUNT; ++i) {
        order[i] = i;
    }
    g_perms = 0u;
    g_accepted = 0u;
    g_bad_reject = 0u;
    g_bad_detail = 0u;
    g_bad_identity = 0u;
    permute(order, ADV_COUNT);

    T_CHECK_EQ_INT(g_perms, 5040u);
    /* Exactly the identity (canonical) order is accepted. */
    T_CHECK_EQ_INT(g_accepted, 1u);
    T_CHECK_EQ_INT(g_bad_reject, 0u);
    T_CHECK_EQ_INT(g_bad_detail, 0u);
    T_CHECK_EQ_INT(g_bad_identity, 0u);
}

static void test_image_removal(void)
{
    lv_artifact arts[ADV_COUNT];
    lv_program_image img = g_image;
    lv_diag diag;
    uint32_t skip;
    uint32_t i;

    for (skip = 0u; skip < ADV_COUNT; ++skip) {
        uint32_t p = 0u;
        for (i = 0u; i < ADV_COUNT; ++i) {
            if (i != skip) {
                arts[p++] = g_arts[i];
            }
        }
        img.artifacts = arts;
        img.artifact_count = p;
        lvmps_diag_clear(&diag);
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&g_plan, &img, &diag),
                       LV_E_OUT_OF_SCOPE);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
        T_CHECK(detail_names(diag.detail, skip));
        /* Without an image the same plan is still order/complete. */
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&g_plan, NULL, &diag),
                       LV_OK);
    }
}

static void test_unknown_and_flags(void)
{
    static const uint32_t bad_ids[] = {0u, 8u, 9u, 10u, 0xFFFFu, 0xFFFFFFFFu};
    lv_initial_material_entry entries[ADV_COUNT];
    lv_initial_plan plan = g_plan;
    lv_diag diag;
    uint32_t pos;
    size_t b;

    for (pos = 0u; pos < ADV_COUNT; ++pos) {
        for (b = 0u; b < sizeof(bad_ids) / sizeof(bad_ids[0]); ++b) {
            memcpy(entries, g_entries, sizeof(entries));
            entries[pos].id = bad_ids[b];
            plan.entries = entries;
            lvmps_diag_clear(&diag);
            T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &g_image, &diag),
                           LV_E_OUT_OF_SCOPE);
            T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
        }
        /* Non-zero entry flags are invalid arguments. */
        memcpy(entries, g_entries, sizeof(entries));
        entries[pos].flags = 1u;
        plan.entries = entries;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&plan, &g_image, &diag),
                       LV_E_INTERNAL);
    }
}

int main(void)
{
    fixture_init();

    /* Liveness control before the adversarial sweep. */
    {
        lv_diag diag;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&g_plan, &g_image, &diag),
                       LV_OK);
    }
    test_exhaustive_order();
    test_image_removal();
    test_unknown_and_flags();

    /* Liveness control after: canonical plan still accepted. */
    {
        lv_diag diag;
        T_CHECK_EQ_INT(lvmps_initial_plan_validate(&g_plan, &g_image, &diag),
                       LV_OK);
    }
    return t_finish("adv_m1_initial_plan_order");
}
