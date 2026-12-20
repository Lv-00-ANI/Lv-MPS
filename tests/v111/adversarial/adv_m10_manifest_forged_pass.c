/* M10 WP-07 adversarial: attempts to make manifest_check report a pass
 * without the full required real load set must fail closed. Optional,
 * unlisted, duplicate, unloaded and wrong-version records may never satisfy a
 * missing/mismatched required manifest entry, and the check is read-only. */
#include "unit/m10_manifest_test_util.h"

#include <lvmps/kernel/initial.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, (msg)); \
            return 0;                                                        \
        }                                                                    \
    } while (0)

static lv_err load_fixture_spec(m10m_env *e, const char *name,
                                const char *expected_id, uint32_t version,
                                lv_plugin_load_record *out, lv_diag *diag)
{
    char path[1200];
    lv_plugin_load_spec spec;

    if (t_fixture_path(path, sizeof(path), name) != 0) {
        return LV_E_INTERNAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = expected_id;
    spec.expected_id_hash = lvmps_fnv1a64(expected_id, strlen(expected_id));
    spec.expected_version = version;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 2u;
    spec.cell_quota_units = 64u;
    return lvmps_plugin_loader_load(e->loader, path, &spec, out, diag);
}

static int optional_never_fills_missing(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t loaded = 0u;
    lv_err err;

    CHECK(m10m_env_init(&e, 64u) == 0, "env init");
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, (uint32_t)LV_INIT_EFFECTS, &loaded, &diag);
    CHECK(err == LV_OK && loaded == 21u, "load 21 required");
    memset(&rec, 0, sizeof(rec));
    err = load_fixture_spec(&e, "m10_manifest_fixture_optional.so",
                            "kplug.verify_hooks", 1u, &rec, &diag);
    CHECK(err == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE,
          "load optional fixture");
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    CHECK(err == LV_OK, "manifest check completes");
    CHECK(chk.manifest_ok == 0u, "optional does not make pass");
    CHECK(chk.matched == 21u && chk.missing == 1u &&
              chk.optional_loaded == 1u && chk.unlisted == 0u &&
              chk.duplicate == 0u && chk.mismatched == 0u &&
              chk.not_active == 0u,
          "counters expose the missing required entry");
    CHECK(chk.first_missing_id == (uint32_t)LV_INIT_EFFECTS,
          "missing required id named");
    CHECK(chk.first_error == LV_E_OUT_OF_SCOPE &&
              chk.reason == LV_REASON_MISSING_COVERAGE,
          "first error is missing coverage");
    CHECK(m10m_unload_all(&e) == LV_OK, "unload all");
    m10m_env_fini(&e);
    return 1;
}

static int optional_and_unlisted_never_pass(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t loaded = 0u;
    lv_err err;

    CHECK(m10m_env_init(&e, 64u) == 0, "env init");
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    CHECK(err == LV_OK && loaded == 22u, "load 22 required");
    memset(&rec, 0, sizeof(rec));
    err = load_fixture_spec(&e, "m10_manifest_fixture_optional.so",
                            "kplug.verify_hooks", 1u, &rec, &diag);
    CHECK(err == LV_OK, "load optional");
    memset(&rec, 0, sizeof(rec));
    err = load_fixture_spec(&e, "m10_manifest_fixture_unlisted.so",
                            "kplug.unlisted_fixture", 1u, &rec, &diag);
    CHECK(err == LV_OK, "load unlisted");
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    CHECK(err == LV_OK, "check completes");
    CHECK(chk.manifest_ok == 0u, "extra unlisted plugin never passes");
    CHECK(chk.matched == 22u && chk.optional_loaded == 1u &&
              chk.unlisted == 1u && chk.missing == 0u &&
              chk.duplicate == 0u && chk.mismatched == 0u,
          "unlisted/optional counters");
    CHECK(chk.first_error == LV_E_OUT_OF_SCOPE &&
              chk.reason == LV_REASON_OUT_OF_SCOPE,
          "unlisted first error");
    CHECK(m10m_unload_all(&e) == LV_OK, "unload all");
    m10m_env_fini(&e);
    return 1;
}

static int wrong_version_replacement_never_passes(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint64_t old_effects = 0u;
    lv_err err;

    CHECK(m10m_env_init(&e, 64u) == 0, "env init");
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    CHECK(err == LV_OK && loaded == 22u, "load 22 required");
    memset(snap, 0, sizeof(snap));
    CHECK(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u, &count,
                                               &diag) == LV_OK &&
              count == 22u,
          "snapshot 22");
    for (i = 0u; i < count; ++i) {
        if (snap[i].id == (uint32_t)LV_INIT_EFFECTS) {
            old_effects = snap[i].load_id;
        }
    }
    CHECK(old_effects != 0u, "effects record found");
    CHECK(lvmps_plugin_loader_unload(e.loader, old_effects, &diag) == LV_OK,
          "unload effects");
    memset(&rec, 0, sizeof(rec));
    err = load_fixture_spec(&e, "m10_manifest_fixture_wrong_version.so",
                            "kplug.effects", 0u, &rec, &diag);
    CHECK(err == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE,
          "wrong-version replacement loads ACTIVE");
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    CHECK(err == LV_OK, "check completes");
    CHECK(chk.manifest_ok == 0u, "wrong-version replacement never passes");
    CHECK(chk.loaded_count == 23u && chk.matched == 21u &&
              chk.mismatched == 1u && chk.duplicate == 1u &&
              chk.missing == 0u && chk.not_active == 0u &&
              chk.unlisted == 0u,
          "wrong version and duplicate records both counted");
    CHECK(chk.first_error == LV_E_TYPE_MISMATCH &&
              chk.reason == LV_REASON_VERSION_MISMATCH,
          "version mismatch reported");
    CHECK(chk.diag.detail != NULL &&
              strcmp(chk.diag.detail, "kplug.effects") == 0,
          "offending plugin named");
    CHECK(m10m_unload_all(&e) == LV_OK, "unload all");
    m10m_env_fini(&e);
    return 1;
}

static int check_is_read_only_and_stable(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check first;
    lv_kernel_plugin_manifest_check again;
    lv_kernel_plugin_manifest_check flagged;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_diag diag;
    uint32_t loaded = 0u;
    uint32_t before = 0u;
    uint32_t after = 0u;
    uint32_t i;
    lv_err err;
    uint64_t before_ids[22];

    CHECK(m10m_env_init(&e, 64u) == 0, "env init");
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    CHECK(err == LV_OK && loaded == 22u, "load 22 required");
    CHECK(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u, &before,
                                               &diag) == LV_OK &&
              before == 22u,
          "baseline snapshot");
    for (i = 0u; i < before; ++i) {
        before_ids[i] = snap[i].load_id;
    }
    memset(&first, 0, sizeof(first));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &first, &diag);
    CHECK(err == LV_OK && first.manifest_ok == 1u, "first check passes");
    memset(&flagged, 0x5A, sizeof(flagged));
    flagged.struct_size = (uint32_t)sizeof(flagged);
    flagged.flags = 0u;
    err = lvmps_kernel_plugin_manifest_check(e.loader, &flagged, &diag);
    CHECK(err == LV_OK && flagged.manifest_ok == 1u,
          "pre-filled output struct is overwritten cleanly");
    memset(&again, 0, sizeof(again));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &again, &diag);
    CHECK(err == LV_OK && again.manifest_ok == 1u, "third check passes");
    CHECK(memcmp(&first, &again, sizeof(first)) == 0,
          "repeated check is deterministic");
    memset(snap, 0, sizeof(snap));
    CHECK(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u, &after,
                                               &diag) == LV_OK &&
              after == before,
          "snapshot count unchanged");
    for (i = 0u; i < after; ++i) {
        CHECK(snap[i].load_id == before_ids[i], "load ids unchanged");
        CHECK(snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE,
              "records unchanged ACTIVE");
    }
    CHECK(m10m_unload_all(&e) == LV_OK, "unload all");
    m10m_env_fini(&e);
    return 1;
}

int main(void)
{
    if (!optional_never_fills_missing()) {
        return 1;
    }
    if (!optional_and_unlisted_never_pass()) {
        return 1;
    }
    if (!wrong_version_replacement_never_passes()) {
        return 1;
    }
    if (!check_is_read_only_and_stable()) {
        return 1;
    }
    printf("adv_m10_manifest_forged_pass: PASS\n");
    return 0;
}
