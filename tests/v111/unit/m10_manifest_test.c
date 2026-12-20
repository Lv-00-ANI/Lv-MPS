/* M10 WP-07 unit test: kernel plugin manifest, loaded snapshot and
 * manifest-vs-loaded check (MPS-30/53) plus the 9 new kplug wrappers loaded
 * through the real kernel loader.
 *
 * Covers:
 *   - complete static manifest (ids 1..25, flags, classes, deps, ops symbols)
 *   - M1 initial catalogue unchanged (8 entries, 7 required)
 *   - empty loader: every required missing, never a pass
 *   - full required set loaded through real dlopen: manifest_ok == 1
 *   - snapshot capacity/count semantics and record fields
 *   - unload -> not_active/not pass; reload -> duplicate/not pass
 *   - duplicate active attempt -> duplicate/not pass
 *   - wrong version / wrong kind fixture records -> mismatched/not pass
 *   - unlisted fixture and failed NULL-identity attempt -> unlisted/not pass
 *   - optional fixture loaded -> optional_loaded, required manifest still ok
 */
#include "unit/m10_manifest_test_util.h"
#include "internal/initial/initial_manifest_internal.h"

#include <lvmps/bridge.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/store.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define REQ_AVAIL ((uint32_t)(LV_KPLUG_MANIFEST_FLAG_REQUIRED | \
                              LV_KPLUG_MANIFEST_FLAG_AVAILABLE))

static lv_err load_path_with_spec(m10m_env *e, const char *path,
                                  const char *expected_id,
                                  uint64_t expected_hash,
                                  uint32_t expected_version,
                                  lv_plugin_load_record *out, lv_diag *diag)
{
    lv_plugin_load_spec spec;

    memset(&spec, 0, sizeof(spec));
    spec.expected_id = expected_id;
    spec.expected_id_hash = expected_hash;
    spec.expected_version = expected_version;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 2u;
    spec.cell_quota_units = 64u;
    return lvmps_plugin_loader_load(e->loader, path, &spec, out, diag);
}

static lv_err load_fixture(m10m_env *e, const char *name,
                           const char *expected_id, uint32_t expected_version,
                           lv_plugin_load_record *out, lv_diag *diag)
{
    char path[1200];

    if (t_fixture_path(path, sizeof(path), name) != 0) {
        return LV_E_INTERNAL;
    }
    return load_path_with_spec(e, path, expected_id,
                               lvmps_fnv1a64(expected_id,
                                             strlen(expected_id)),
                               expected_version, out, diag);
}

static void test_manifest_static(void)
{
    const lv_kernel_plugin_manifest_entry *m = NULL;
    const lv_initial_material_desc *cat = NULL;
    uint32_t n = 0u;
    uint32_t cn = 0u;
    uint32_t i;
    uint32_t j;
    uint32_t required = 0u;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(NULL, &n), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&m, NULL), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&m, &n), LV_OK);
    T_CHECK(m != NULL);
    T_CHECK_EQ_INT(n, 25u);
    if (m == NULL || n != 25u) {
        return;
    }
    for (i = 0u; i < n; ++i) {
        uint32_t dep;
        T_CHECK_EQ_INT(m[i].struct_size,
                       (uint32_t)sizeof(lv_kernel_plugin_manifest_entry));
        T_CHECK_EQ_INT(m[i].id, i + 1u);
        T_CHECK(m[i].plugin_id != NULL &&
                strncmp(m[i].plugin_id, "kplug.", 6u) == 0);
        T_CHECK(m[i].plugin_id != NULL &&
                m[i].plugin_id_hash ==
                    lvmps_fnv1a64(m[i].plugin_id, strlen(m[i].plugin_id)));
        T_CHECK_EQ_INT(m[i].expected_version, 1u);
        T_CHECK(m[i].artifact_name != NULL && m[i].artifact_name[0] != '\0');
        T_CHECK(m[i].plugin_class >= (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT &&
                m[i].plugin_class <= (uint32_t)LV_KPLUG_CLASS_OPTIONAL_VERIFY);
        T_CHECK((m[i].flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_RESERVED_MASK) ==
                0u);
        T_CHECK_EQ_INT(m[i].reserved, 0u);
        T_CHECK_EQ_INT(m[i].reserved2, 0u);
        T_CHECK(m[i].dependency_count == 0u || m[i].depends_on != NULL);
        for (j = 0u; j < m[i].dependency_count; ++j) {
            dep = m[i].depends_on[j];
            T_CHECK(dep >= 1u && dep < m[i].id && dep < n);
        }
        if ((m[i].flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u) {
            required += 1u;
            T_CHECK((m[i].flags &
                     (uint32_t)LV_KPLUG_MANIFEST_FLAG_AVAILABLE) != 0u);
        }
        if (m[i].id != (uint32_t)LV_INIT_DIAG &&
            m[i].id != (uint32_t)LV_INIT_SCHEDULER &&
            m[i].id != (uint32_t)LV_INIT_VERIFY_HOOKS) {
            T_CHECK(m[i].ops_symbol != NULL && m[i].ops_symbol[0] != '\0');
        }
    }
    T_CHECK_EQ_INT(required, 22u);
    T_CHECK_EQ_INT(m[0].id, LV_INIT_META_LOADER);
    T_CHECK_EQ_INT(m[0].plugin_class, LV_KPLUG_CLASS_INITIAL_ROOT);
    T_CHECK_EQ_INT(m[0].flags, REQ_AVAIL);
    T_CHECK_EQ_INT(m[0].dependency_count, 0u);
    T_CHECK_EQ_INT(m[6].id, LV_INIT_CONSTRAINT);
    T_CHECK_EQ_INT(m[6].dependency_count, 2u);
    T_CHECK_EQ_INT(m[7].plugin_class, LV_KPLUG_CLASS_BOOT_UPDATE);
    T_CHECK_EQ_INT(m[7].flags, REQ_AVAIL);
    T_CHECK_EQ_INT(m[8].plugin_class, LV_KPLUG_CLASS_KERNEL_PLUGIN);
    T_CHECK_EQ_INT(m[21].id, LV_INIT_BRIDGE_PYTHON);
    T_CHECK_EQ_INT(m[21].flags, REQ_AVAIL);
    T_CHECK_EQ_INT(m[22].id, LV_INIT_RESOURCE);
    T_CHECK_EQ_INT(m[22].flags,
                   (uint32_t)LV_KPLUG_MANIFEST_FLAG_AVAILABLE);
    T_CHECK_EQ_INT(m[22].plugin_class, LV_KPLUG_CLASS_KERNEL_PLUGIN);
    T_CHECK_EQ_INT(m[23].id, LV_INIT_SCHEDULER);
    T_CHECK_EQ_INT(m[23].flags, 0u);
    T_CHECK_EQ_INT(m[24].id, LV_INIT_VERIFY_HOOKS);
    T_CHECK_EQ_INT(m[24].plugin_class, LV_KPLUG_CLASS_OPTIONAL_VERIFY);
    T_CHECK_EQ_INT(m[24].flags, (uint32_t)LV_KPLUG_MANIFEST_FLAG_OPTIONAL);
    T_CHECK_EQ_INT(m[13].id, LV_INIT_EFFECTS);
    T_CHECK(strcmp(m[13].ops_symbol, LVMPS_EFFECT_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[14].ops_symbol, LVMPS_OUTBOX_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[15].ops_symbol, LVMPS_FAULTS_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[16].ops_symbol, LVMPS_STORE_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[17].ops_symbol, LVMPS_RECOVERY_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[18].ops_symbol, LVMPS_ARTIFACT_OPS_SYMBOL) == 0);
    T_CHECK(strcmp(m[20].ops_symbol, LVMPS_BRIDGE_SYMBOL) == 0);
    T_CHECK(strcmp(m[21].ops_symbol, LVMPS_BRIDGE_SYMBOL) == 0);
    T_CHECK(m[19].ops_symbol == NULL);
    T_CHECK(m[22].ops_symbol != NULL &&
            strcmp(m[22].ops_symbol, LVMPS_OWNERSHIP_OPS_SYMBOL) == 0);

    T_CHECK_EQ_INT(lvmps_initial_catalog(&cat, &cn), LV_OK);
    T_CHECK(cat != NULL);
    T_CHECK_EQ_INT(cn, 8u);
    if (cat != NULL && cn == 8u) {
        for (i = 0u; i < 7u; ++i) {
            T_CHECK_EQ_INT(cat[i].id, i + 1u);
            T_CHECK_EQ_INT(cat[i].required, 1u);
            T_CHECK_EQ_INT(cat[i].available, 1u);
        }
        T_CHECK_EQ_INT(cat[7].id, LV_INIT_BOOT_UPDATE);
        T_CHECK_EQ_INT(cat[7].required, 0u);
        T_CHECK_EQ_INT(cat[7].available, 0u);
    }
    /* Explicit checks for the two entries a naming-based static scan can
     * misread: kplug.meta_loader has no dependencies at all, and
     * kplug.lifecycle depends on auth/type/constraint, never on itself. */
    T_CHECK(m[0].id == (uint32_t)LV_INIT_META_LOADER &&
            m[0].dependency_count == 0u && m[0].depends_on == NULL);
    {
        const lv_kernel_plugin_manifest_entry *life =
            m10m_manifest_find(m, n, LV_INIT_LIFECYCLE);
        uint32_t seen_auth = 0u;
        uint32_t seen_type = 0u;
        uint32_t seen_constraint = 0u;
        uint32_t seen_self = 0u;
        uint32_t seen_other = 0u;

        T_CHECK(life != NULL && life->dependency_count == 3u &&
                life->depends_on != NULL);
        if (life != NULL) {
            for (i = 0u; i < life->dependency_count; ++i) {
                uint32_t dep = life->depends_on[i];
                if (dep == (uint32_t)LV_INIT_KERNEL_AUTH) {
                    seen_auth += 1u;
                } else if (dep == (uint32_t)LV_INIT_TYPE_SYSTEM) {
                    seen_type += 1u;
                } else if (dep == (uint32_t)LV_INIT_CONSTRAINT) {
                    seen_constraint += 1u;
                } else if (dep == (uint32_t)LV_INIT_LIFECYCLE) {
                    seen_self += 1u;
                } else {
                    seen_other += 1u;
                }
            }
            T_CHECK_EQ_INT(seen_auth, 1u);
            T_CHECK_EQ_INT(seen_type, 1u);
            T_CHECK_EQ_INT(seen_constraint, 1u);
            T_CHECK_EQ_INT(seen_self, 0u);
            T_CHECK_EQ_INT(seen_other, 0u);
        }
    }
}

static void test_dependency_validator(void)
{
    lv_kernel_plugin_manifest_entry e[3];
    uint32_t dep1[2];
    uint32_t dep2[2];

    memset(e, 0, sizeof(e));
    memset(dep1, 0, sizeof(dep1));
    memset(dep2, 0, sizeof(dep2));
    e[0].id = 1u;
    e[1].id = 2u;
    e[2].id = 3u;
    dep1[0] = 1u;
    e[1].depends_on = dep1;
    e[1].dependency_count = 1u;
    dep2[0] = 1u;
    dep2[1] = 2u;
    e[2].depends_on = dep2;
    e[2].dependency_count = 2u;
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 3u),
                   LV_OK);

    /* self-dependency: id 2 depends on id 2 */
    e[1].depends_on = &e[1].id;
    e[1].dependency_count = 1u;
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                   LV_E_INTERNAL);
    e[1].depends_on = dep1;
    e[1].dependency_count = 1u;

    /* future id: id 1 depends on id 2 (which exists but is later) */
    e[0].depends_on = &e[1].id;
    e[0].dependency_count = 1u;
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                   LV_E_INTERNAL);
    e[0].depends_on = NULL;
    e[0].dependency_count = 0u;

    /* unknown earlier id (9 is not present in the entry list) */
    {
        uint32_t unknown[1];
        unknown[0] = 9u;
        e[1].depends_on = unknown;
        T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                       LV_E_INTERNAL);
        unknown[0] = 0u;
        T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                       LV_E_INTERNAL);
    }
    e[1].depends_on = dep1;

    /* duplicate dependency within one entry */
    {
        uint32_t dup[2];
        dup[0] = 1u;
        dup[1] = 1u;
        e[1].depends_on = dup;
        e[1].dependency_count = 2u;
        T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                       LV_E_INTERNAL);
    }
    e[1].depends_on = dep1;
    e[1].dependency_count = 1u;

    /* count > 0 with NULL array */
    e[1].depends_on = NULL;
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                   LV_E_INTERNAL);
    e[1].depends_on = dep1;

    /* non-canonical order / duplicate entry ids */
    e[0].id = 2u;
    e[1].id = 2u;
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 2u),
                   LV_E_INTERNAL);
    e[0].id = 1u;
    e[1].id = 2u;

    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(NULL, 2u),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_initial_manifest_validate_dependencies(e, 0u),
                   LV_E_INTERNAL);
}

static void test_empty_and_invalid(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_kernel_plugin_manifest_check bad;
    lv_kernel_plugin_loaded_entry snap[4];
    lv_diag diag;
    uint32_t count = 77u;
    lv_err err;

    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(NULL, NULL, 0u,
                                                       &count, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(count, 0u);
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 1u,
                                                       &count, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 0u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 0u);
    memset(snap, 0xAA, sizeof(snap));
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 4u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 0u);
    T_CHECK_EQ_INT(snap[0].struct_size, 0xAAAAAAAAu);

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest_check(NULL, &chk, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest_check(e.loader, NULL, &diag),
                   LV_E_INTERNAL);
    memset(&bad, 0, sizeof(bad));
    bad.flags = 1u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest_check(e.loader, &bad, &diag),
                   LV_E_INTERNAL);
    memset(&bad, 0, sizeof(bad));
    bad.struct_size = 7u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest_check(e.loader, &bad, &diag),
                   LV_E_INTERNAL);

    memset(&chk, 0, sizeof(chk));
    lvmps_diag_clear(&diag);
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.struct_size,
                   (uint32_t)sizeof(lv_kernel_plugin_manifest_check));
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.manifest_count, 25u);
    T_CHECK_EQ_INT(chk.manifest_required, 22u);
    T_CHECK_EQ_INT(chk.loaded_count, 0u);
    T_CHECK_EQ_INT(chk.matched, 0u);
    T_CHECK_EQ_INT(chk.missing, 22u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.optional_loaded, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK_EQ_INT(chk.first_missing_id, LV_INIT_META_LOADER);
    T_CHECK(chk.first_missing_plugin != NULL &&
            strcmp(chk.first_missing_plugin, "kplug.meta_loader") == 0);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.meta_loader") == 0);
    T_CHECK(diag.detail != NULL &&
            strcmp(diag.detail, "kplug.meta_loader") == 0);
    T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_MISSING_COVERAGE);
    m10m_env_fini(&e);
}

static void test_full_manifest_loaded(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    const lv_kernel_plugin_manifest_entry *eff = NULL;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t count = 0u;
    uint32_t loaded = 0u;
    uint32_t found_effects = 0u;
    uint64_t effects_old_load = 0u;
    uint64_t effects_new_load = 0u;
    lv_err err;
    uint32_t i;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&manifest, &count), LV_OK);
    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL || manifest == NULL) {
        return;
    }
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 22u);
    eff = m10m_manifest_find(manifest, count, LV_INIT_EFFECTS);
    T_CHECK(eff != NULL);

    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 1u);
    T_CHECK_EQ_INT(chk.manifest_count, 25u);
    T_CHECK_EQ_INT(chk.manifest_required, 22u);
    T_CHECK_EQ_INT(chk.loaded_count, 22u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.optional_loaded, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_OK);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(chk.first_missing_id, 0u);
    T_CHECK(chk.first_missing_plugin == NULL);
    T_CHECK(chk.first_unlisted_plugin == NULL);
    T_CHECK(chk.diag.detail == NULL);
    T_CHECK(diag.detail == NULL);
    T_CHECK_EQ_INT(diag.status, LV_OK);

    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 0u,
                                                       &count, NULL),
                   LV_OK);
    T_CHECK_EQ_INT(count, 22u);
    memset(snap, 0, sizeof(snap));
    count = 0u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 22u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 22u);
    for (i = 0u; i < 22u; ++i) {
        const lv_kernel_plugin_manifest_entry *me =
            m10m_manifest_find(manifest, 25u, snap[i].id);
        lv_cell_info ci;

        T_CHECK_EQ_INT(snap[i].struct_size,
                       (uint32_t)sizeof(lv_kernel_plugin_loaded_entry));
        T_CHECK(me != NULL);
        T_CHECK(snap[i].plugin_id != NULL && me->plugin_id != NULL &&
                strcmp(snap[i].plugin_id, me->plugin_id) == 0);
        T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_ACTIVE);
        T_CHECK_EQ_INT(snap[i].flags, 0u);
        T_CHECK_EQ_INT(snap[i].manifest_matches, 1u);
        T_CHECK_EQ_INT(snap[i].plugin_version, 1u);
        T_CHECK_EQ_INT(snap[i].manifest_expected_version, 1u);
        T_CHECK_EQ_INT(snap[i].plugin_id_hash, me->plugin_id_hash);
        T_CHECK_EQ_INT(snap[i].kind,
                       me->id == (uint32_t)LV_INIT_DECIDER_CIC
                           ? (uint32_t)LV_KPLUG_KIND_DECIDER
                           : (uint32_t)LV_KPLUG_KIND_GENERIC);
        T_CHECK(snap[i].load_id != 0u);
        T_CHECK(i == 0u || snap[i].load_id > snap[i - 1u].load_id);
        T_CHECK(lvmps_cell_id_valid(snap[i].cell));
        memset(&ci, 0, sizeof(ci));
        T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &snap[i].cell, &ci),
                       LV_OK);
        T_CHECK_EQ_INT(ci.state, LV_CELL_READY);
        T_CHECK_EQ_INT(snap[i].last_error, LV_OK);
        T_CHECK_EQ_INT(snap[i].reason, LV_REASON_NONE);
        if (snap[i].id == (uint32_t)LV_INIT_EFFECTS) {
            found_effects = 1u;
            effects_old_load = snap[i].load_id;
        }
    }
    T_CHECK_EQ_INT(found_effects, 1u);

    /* Small capacity: fills cap entries, reports total, ARENA_FULL. */
    memset(snap, 0, sizeof(snap));
    count = 0u;
    snap[5].struct_size = 0xDEADu;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 5u, &count,
                                              &diag);
    T_CHECK_EQ_INT(err, LV_E_ARENA_FULL);
    T_CHECK_EQ_INT(count, 22u);
    T_CHECK_EQ_INT(diag.status, LV_E_ARENA_FULL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_CAPACITY);
    T_CHECK_EQ_INT(snap[4].struct_size,
                   (uint32_t)sizeof(lv_kernel_plugin_loaded_entry));
    T_CHECK_EQ_INT(snap[5].struct_size, 0xDEADu);

    /* Unload one required wrapper: record stays in history as UNLOADED. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, effects_old_load,
                                              &diag),
                   LV_OK);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 22u);
    T_CHECK_EQ_INT(chk.matched, 21u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 1u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_NOT_READY);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_NOT_READY);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.effects") == 0);

    /* Reload the same wrapper: two real records for one manifest id. */
    err = m10m_load_entry(&e, eff, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK(rec.load_id > effects_old_load);
    effects_new_load = rec.load_id;
    count = 0u;
    memset(snap, 0, sizeof(snap));
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 23u);
    {
        uint32_t seen_old = 0u;
        uint32_t seen_new = 0u;
        for (i = 0u; i < 23u; ++i) {
            if (snap[i].load_id == effects_old_load) {
                seen_old += 1u;
                T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_UNLOADED);
                T_CHECK_EQ_INT(snap[i].id, LV_INIT_EFFECTS);
                T_CHECK((snap[i].flags &
                         (uint32_t)LV_KPLUG_LOADED_FLAG_DUPLICATE) != 0u);
            }
            if (snap[i].load_id == effects_new_load) {
                seen_new += 1u;
                T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_ACTIVE);
                T_CHECK_EQ_INT(snap[i].id, LV_INIT_EFFECTS);
                T_CHECK_EQ_INT(snap[i].manifest_matches, 1u);
                T_CHECK((snap[i].flags &
                         (uint32_t)LV_KPLUG_LOADED_FLAG_DUPLICATE) != 0u);
            }
        }
        T_CHECK_EQ_INT(seen_old, 1u);
        T_CHECK_EQ_INT(seen_new, 1u);
    }
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 23u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 1u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_TYPE_MISMATCH);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.effects") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_duplicate_active_attempt(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    const lv_kernel_plugin_manifest_entry *eff = NULL;
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&manifest, &count), LV_OK);
    eff = m10m_manifest_find(manifest, count, LV_INIT_EFFECTS);
    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL || eff == NULL) {
        return;
    }
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 22u);
    memset(&rec, 0, sizeof(rec));
    err = m10m_load_entry(&e, eff, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_TYPE_MISMATCH);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    T_CHECK(rec.plugin_id != NULL &&
            strcmp(rec.plugin_id, "kplug.effects") == 0);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 23u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.duplicate, 1u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_TYPE_MISMATCH);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_missing_required(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_diag diag;
    uint32_t loaded = 0u;
    lv_err err;

    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    err = m10m_load_required(&e, (uint32_t)LV_INIT_EFFECTS, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 21u);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 21u);
    T_CHECK_EQ_INT(chk.matched, 21u);
    T_CHECK_EQ_INT(chk.missing, 1u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.first_missing_id, LV_INIT_EFFECTS);
    T_CHECK(chk.first_missing_plugin != NULL &&
            strcmp(chk.first_missing_plugin, "kplug.effects") == 0);
    T_CHECK_EQ_INT(chk.first_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.effects") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_version_mismatch(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    const lv_kernel_plugin_manifest_entry *eff = NULL;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t saw = 0u;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&manifest, &count), LV_OK);
    eff = m10m_manifest_find(manifest, count, LV_INIT_EFFECTS);
    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL || eff == NULL) {
        return;
    }
    err = m10m_load_required(&e, (uint32_t)LV_INIT_EFFECTS, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 21u);
    memset(&rec, 0, sizeof(rec));
    err = load_fixture(&e, "m10_manifest_fixture_wrong_version.so",
                       "kplug.effects", 0u, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(rec.plugin_version, 2u);
    memset(snap, 0, sizeof(snap));
    count = 0u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 22u);
    for (i = 0u; i < count; ++i) {
        if (snap[i].load_id == rec.load_id) {
            saw += 1u;
            T_CHECK_EQ_INT(snap[i].id, LV_INIT_EFFECTS);
            T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_ACTIVE);
            T_CHECK_EQ_INT(snap[i].flags,
                           (uint32_t)LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH);
            T_CHECK_EQ_INT(snap[i].manifest_matches, 0u);
            T_CHECK_EQ_INT(snap[i].manifest_expected_version, 1u);
            T_CHECK_EQ_INT(snap[i].plugin_version, 2u);
        }
    }
    T_CHECK_EQ_INT(saw, 1u);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 22u);
    T_CHECK_EQ_INT(chk.matched, 21u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 1u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_VERSION_MISMATCH);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.effects") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_kind_mismatch(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&manifest, &count), LV_OK);
    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    err = m10m_load_required(&e, (uint32_t)LV_INIT_META_LOADER, &loaded,
                             &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 21u);
    memset(&rec, 0, sizeof(rec));
    err = load_fixture(&e, "m10_manifest_fixture_wrong_kind.so",
                       "kplug.meta_loader", 0u, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(rec.kind, LV_KPLUG_KIND_DECIDER);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 22u);
    T_CHECK_EQ_INT(chk.matched, 21u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 1u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_TYPE_MISMATCH);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_TYPE_MISMATCH);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.meta_loader") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_unlisted(void)
{
    m10m_env e;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t saw = 0u;

    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 22u);
    memset(&rec, 0, sizeof(rec));
    err = load_fixture(&e, "m10_manifest_fixture_unlisted.so",
                       "kplug.unlisted_fixture", 1u, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    memset(snap, 0, sizeof(snap));
    count = 0u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 23u);
    for (i = 0u; i < 23u; ++i) {
        if (snap[i].load_id == rec.load_id) {
            saw += 1u;
            T_CHECK_EQ_INT(snap[i].id, 0u);
            T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_ACTIVE);
            T_CHECK_EQ_INT(snap[i].flags,
                           (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED);
            T_CHECK_EQ_INT(snap[i].manifest_matches, 0u);
            T_CHECK_EQ_INT(snap[i].manifest_expected_version, 0u);
            T_CHECK(snap[i].plugin_id != NULL &&
                    strcmp(snap[i].plugin_id, "kplug.unlisted_fixture") == 0);
        }
    }
    T_CHECK_EQ_INT(saw, 1u);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 23u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 1u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK(chk.first_unlisted_plugin != NULL &&
            strcmp(chk.first_unlisted_plugin, "kplug.unlisted_fixture") == 0);
    T_CHECK_EQ_INT(chk.first_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.unlisted_fixture") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_optional(void)
{
    m10m_env e;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t saw = 0u;

    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 22u);
    memset(&rec, 0, sizeof(rec));
    err = load_fixture(&e, "m10_manifest_fixture_optional.so",
                       "kplug.verify_hooks", 1u, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);
    memset(snap, 0, sizeof(snap));
    count = 0u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 23u);
    for (i = 0u; i < 23u; ++i) {
        if (snap[i].load_id == rec.load_id) {
            saw += 1u;
            T_CHECK_EQ_INT(snap[i].id, LV_INIT_VERIFY_HOOKS);
            T_CHECK_EQ_INT(snap[i].flags, 0u);
            T_CHECK_EQ_INT(snap[i].manifest_matches, 1u);
        }
    }
    T_CHECK_EQ_INT(saw, 1u);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 1u);
    T_CHECK_EQ_INT(chk.loaded_count, 23u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.optional_loaded, 1u);
    T_CHECK_EQ_INT(chk.missing, 0u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);
    T_CHECK_EQ_INT(chk.first_error, LV_OK);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

static void test_failed_null_identity_record(void)
{
    m10m_env e;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t saw = 0u;

    T_CHECK_EQ_INT(m10m_env_init(&e, 64u), 0);
    if (e.loader == NULL) {
        return;
    }
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(loaded, 22u);
    memset(&rec, 0, sizeof(rec));
    err = load_path_with_spec(&e, "/nonexistent/kplug_missing.so", NULL, 0u,
                              0u, &rec, &diag);
    T_CHECK_EQ_INT(err, LV_E_NOT_READY);
    T_CHECK(rec.plugin_id == NULL);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_FAILED);
    memset(snap, 0, sizeof(snap));
    count = 0u;
    T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u,
                                                       &count, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(count, 23u);
    for (i = 0u; i < 23u; ++i) {
        if (snap[i].load_id == rec.load_id) {
            saw += 1u;
            T_CHECK_EQ_INT(snap[i].id, 0u);
            T_CHECK(snap[i].plugin_id == NULL);
            T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_FAILED);
            T_CHECK_EQ_INT(snap[i].flags,
                           (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED);
            T_CHECK_EQ_INT(snap[i].manifest_matches, 0u);
        }
    }
    T_CHECK_EQ_INT(saw, 1u);
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 23u);
    T_CHECK_EQ_INT(chk.matched, 22u);
    T_CHECK_EQ_INT(chk.unlisted, 1u);
    T_CHECK(chk.first_unlisted_plugin == NULL);
    T_CHECK_EQ_INT(chk.first_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "unlisted kernel plugin record") == 0);
    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

int main(void)
{
    test_manifest_static();
    test_dependency_validator();
    test_empty_and_invalid();
    test_full_manifest_loaded();
    test_duplicate_active_attempt();
    test_missing_required();
    test_version_mismatch();
    test_kind_mismatch();
    test_unlisted();
    test_optional();
    test_failed_null_identity_record();
    return t_finish("m10_manifest_test");
}
