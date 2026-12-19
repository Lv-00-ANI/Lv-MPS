/* Shared helper for the M1 initial-material tests (unit / negative /
 * adversarial). NOT a public contract. Builds canonical plan/image fixtures
 * from the frozen M1 material order without consulting the implementation
 * catalogue, so catalogue/plan mismatches are detectable. */
#ifndef LVMPS_M1_INITIAL_TEST_UTIL_H
#define LVMPS_M1_INITIAL_TEST_UTIL_H

#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define M1I_MATERIAL_COUNT 8u
#define M1I_REQUIRED_COUNT 7u
#define M1I_COMMIT "abcdefabcdefabcdefabcdefabcdefabcdefabcd"
/* Large enough that a full 1 KiB fixture path plus a corrupt-file path never
 * approach the limit (avoids -Wformat-truncation false positives too). */
#define M1I_PATH_MAX 1200u

/* Independent expected material order (frozen M1 contract). */
static const uint32_t k_m1i_ids[M1I_MATERIAL_COUNT] = {
    LV_INIT_META_LOADER, LV_INIT_KERNEL_AUTH, LV_INIT_TYPE_SYSTEM,
    LV_INIT_DECIDER_CIC, LV_INIT_BASE_CHECKERS, LV_INIT_BASE_TYPES,
    LV_INIT_CONSTRAINT, LV_INIT_BOOT_UPDATE};

static const char *const k_m1i_plugin_ids[M1I_MATERIAL_COUNT] = {
    "kplug.meta_loader",
    "kplug.kernel_auth",
    "kplug.type_system",
    "kplug.decider_cic",
    "kplug.base_checkers",
    "kplug.base_types",
    "kplug.constraint",
    "kplug.boot_update"};

static const char *const k_m1i_artifact_names[M1I_MATERIAL_COUNT] = {
    "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_type_system.so",
    "kplug_decider_cic.so", "kplug_base_checkers.so", "kplug_base_types.so",
    "kplug_constraint.so", "kplug_boot_update.so"};

static const char *const k_m1i_ops_symbols[M1I_MATERIAL_COUNT] = {
    LVMPS_META_LOADER_OPS_SYMBOL, LVMPS_KERNEL_AUTH_OPS_SYMBOL,
    LVMPS_TYPE_SYSTEM_OPS_SYMBOL, LVMPS_DECIDER_CIC_SYMBOL,
    LVMPS_BASE_CHECKERS_OPS_SYMBOL, LVMPS_BASE_TYPES_OPS_SYMBOL,
    LVMPS_CONSTRAINT_OPS_SYMBOL, NULL};

typedef struct m1i_fixture {
    char artifact_names[M1I_MATERIAL_COUNT][64];
    char paths[M1I_MATERIAL_COUNT][M1I_PATH_MAX];
    lv_initial_material_entry entries[M1I_MATERIAL_COUNT];
    lv_initial_plan plan;
    char image_artifact_names[M1I_MATERIAL_COUNT][64];
    lv_artifact image_artifacts[M1I_MATERIAL_COUNT];
    lv_program_image image;
} m1i_fixture;

static inline void m1i_digest_fill(lv_digest *digest, uint8_t seed)
{
    size_t i;
    memset(digest, 0, sizeof(*digest));
    digest->algorithm = LVMPS_DIGEST_SHA256;
    digest->reserved = 0u;
    for (i = 0u; i < LVMPS_DIGEST_BYTES; ++i) {
        digest->bytes[i] = (uint8_t)(seed + (uint8_t)i * 7u + 1u);
    }
}

/* Canonical seven-entry plan and matching ProgramImage. path =
 * <plugin_dir>/<artifact> when plugin_dir is non-NULL, else "/nonexistent/<artifact>". */
static inline void m1i_fixture_init(m1i_fixture *fx, const char *plugin_dir)
{
    uint32_t i;

    memset(fx, 0, sizeof(*fx));
    for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
        (void)snprintf(fx->artifact_names[i], sizeof(fx->artifact_names[i]),
                       "%s", k_m1i_artifact_names[i]);
        if (plugin_dir != NULL && plugin_dir[0] != '\0') {
            (void)snprintf(fx->paths[i], sizeof(fx->paths[i]), "%s/%s",
                           plugin_dir, fx->artifact_names[i]);
        } else {
            (void)snprintf(fx->paths[i], sizeof(fx->paths[i]),
                           "/nonexistent/%s", fx->artifact_names[i]);
        }
        fx->entries[i].id = k_m1i_ids[i];
        fx->entries[i].flags = 0u;
        fx->entries[i].artifact = fx->artifact_names[i];
        fx->entries[i].path = fx->paths[i];

        (void)snprintf(fx->image_artifact_names[i],
                       sizeof(fx->image_artifact_names[i]), "%s",
                       k_m1i_artifact_names[i]);
        fx->image_artifacts[i].name = fx->image_artifact_names[i];
        m1i_digest_fill(&fx->image_artifacts[i].digest, (uint8_t)(i + 1u));
    }
    memset(&fx->plan, 0, sizeof(fx->plan));
    fx->plan.struct_size = (uint32_t)sizeof(fx->plan);
    fx->plan.flags = 0u;
    fx->plan.entries = fx->entries;
    fx->plan.entry_count = M1I_REQUIRED_COUNT;
    fx->plan.reserved = 0u;

    memset(&fx->image, 0, sizeof(fx->image));
    fx->image.repo = "m1-init-test";
    fx->image.commit = M1I_COMMIT;
    fx->image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    fx->image.abi_major = LVMPS_ABI_MAJOR;
    fx->image.abi_minor = LVMPS_ABI_MINOR;
    fx->image.abi_patch = LVMPS_ABI_PATCH;
    fx->image.codec_version = LVMPS_CODEC_VERSION;
    fx->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    fx->image.artifacts = fx->image_artifacts;
    fx->image.artifact_count = M1I_REQUIRED_COUNT;
    fx->image.manifest_root = "m1-init-test-manifest";
    fx->image.compat_manifest = "m1-init-test-compat";
    fx->image.signature_ref = NULL;
    fx->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    fx->image.reserved = 0u;
}

#endif /* LVMPS_M1_INITIAL_TEST_UTIL_H */
