/* lv-MPS v1.11: loaded kernel plugin snapshot and manifest comparison
 * (M10 C6 / WP-07).
 *
 * Implements the read-only observation half of kernel/initial.h:
 *   - lvmps_kernel_plugin_loaded_snapshot: enumerates ALL real plugin loader
 *     records (ACTIVE, FAILED, UNLOADED and in-progress attempts) through the
 *     boot loader's internal enumeration accessor. It never loads/unloads and
 *     never invokes plugin code.
 *   - lvmps_kernel_plugin_manifest_check: compares the static manifest with
 *     those records. "manifest_ok" requires every REQUIRED manifest entry to
 *     have a matching ACTIVE record and no missing/not_active/mismatched/
 *     unlisted/duplicate observation.
 *
 * Counter definitions (matching the frozen header comment):
 *   matched       REQUIRED entries with at least one matching ACTIVE record
 *   missing       REQUIRED entries with zero loader records naming their id
 *   not_active    REQUIRED entries with records naming their id but none ACTIVE
 *   mismatched    loader records naming a manifest id whose hash/kind/version
 *                 does not match the manifest entry
 *   unlisted      loader records with no manifest entry (including failed
 *                 attempts that never reached an identity: NULL plugin_id)
 *   duplicate     record_count - 1 for every manifest id with more than one
 *                 record (ALL records, including failed/unloaded attempts:
 *                 the loader record history is audit evidence and a second
 *                 load/reload attempt is observable as a duplicate)
 *   optional_loaded OPTIONAL manifest entries with a matching ACTIVE record
 *
 * The matched counter intentionally counts REQUIRED entries only, so that the
 * contract identity manifest_ok == (matched == manifest_required and no
 * failure counter) holds and optional/non-required deployments do not change
 * the production required set. Non-REQUIRED active records remain visible via
 * loaded_count/optional_loaded and the snapshot.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>

#include "internal/initial/initial_loader_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define M10_COMPONENT "kplug.initial"
#define M10_COMPONENT_VERSION 1u
#define M10_MANIFEST_ENTRIES 32u

static lv_err m10_initial_fail(lv_diag *diag, lv_err err, lv_reason reason,
                               const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = M10_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = M10_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return err;
}

static uint32_t m10_expected_kind(uint32_t id)
{
    return id == (uint32_t)LV_INIT_DECIDER_CIC
               ? (uint32_t)LV_KPLUG_KIND_DECIDER
               : (uint32_t)LV_KPLUG_KIND_GENERIC;
}

static uint32_t m10_index_by_plugin_id(
    const lv_kernel_plugin_manifest_entry *manifest, uint32_t count,
    const char *plugin_id)
{
    uint32_t i;

    if (plugin_id == NULL) {
        return count;
    }
    for (i = 0u; i < count; ++i) {
        if (manifest[i].plugin_id != NULL &&
            strcmp(manifest[i].plugin_id, plugin_id) == 0) {
            return i;
        }
    }
    return count;
}

/* Classify one loader record against the manifest. Returns the manifest
 * index, or manifest_count when unlisted (NULL plugin_id included). */
static uint32_t m10_classify_record(
    const lv_kernel_plugin_manifest_entry *manifest, uint32_t count,
    const lv_plugin_load_record *rec, uint32_t *out_flags,
    uint32_t *out_id, uint32_t *out_expected_version, uint32_t *out_matches)
{
    uint32_t idx;
    uint32_t flags = 0u;

    *out_flags = 0u;
    *out_id = 0u;
    *out_expected_version = 0u;
    *out_matches = 0u;
    idx = m10_index_by_plugin_id(manifest, count, rec->plugin_id);
    if (idx >= count) {
        *out_flags = (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED;
        return count;
    }
    *out_id = manifest[idx].id;
    *out_expected_version = manifest[idx].expected_version;
    if (rec->plugin_id_hash != manifest[idx].plugin_id_hash ||
        rec->kind != m10_expected_kind(manifest[idx].id)) {
        flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_ID_MISMATCH;
    }
    if (rec->plugin_version != manifest[idx].expected_version) {
        flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH;
    }
    *out_flags = flags;
    *out_matches = (flags == 0u) ? 1u : 0u;
    return idx;
}

lv_err lvmps_kernel_plugin_loaded_snapshot(
    const lv_plugin_loader *loader, lv_kernel_plugin_loaded_entry *out,
    uint32_t cap, uint32_t *out_count, lv_diag *diag)
{
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    uint32_t manifest_count = 0u;
    lv_plugin_load_record *records = NULL;
    uint32_t counts[M10_MANIFEST_ENTRIES];
    uint32_t total = 0u;
    uint32_t got = 0u;
    uint32_t fill;
    uint32_t i;
    lv_err err;
    int attempt;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (loader == NULL || out_count == NULL || (out == NULL && cap != 0u)) {
        return m10_initial_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "invalid loaded snapshot argument");
    }
    err = lvmps_kernel_plugin_manifest(&manifest, &manifest_count);
    if (err != LV_OK || manifest == NULL ||
        manifest_count > M10_MANIFEST_ENTRIES) {
        return m10_initial_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "kernel plugin manifest is unavailable");
    }
    err = lvmps_initial_loader_snapshot_records(loader, NULL, 0u, &total);
    if (err != LV_OK) {
        return m10_initial_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "loader records could not be enumerated");
    }
    if (out == NULL) {
        /* Count query: must be cap == 0; always LV_OK. */
        *out_count = total;
        return LV_OK;
    }
    if (total == 0u) {
        *out_count = 0u;
        return LV_OK;
    }

    for (attempt = 0; attempt < 4; ++attempt) {
        uint32_t got_now = 0u;

        records = (lv_plugin_load_record *)malloc(
            (size_t)total * sizeof(*records));
        if (records == NULL) {
            *out_count = total;
            return m10_initial_fail(diag, LV_E_ARENA_FULL,
                                    LV_REASON_CAPACITY,
                                    "loaded snapshot allocation failed");
        }
        err = lvmps_initial_loader_snapshot_records(loader, records, total,
                                                    &got_now);
        if (err == LV_OK) {
            got = got_now;
            break;
        }
        free(records);
        records = NULL;
        if (err != LV_E_ARENA_FULL) {
            *out_count = total;
            return m10_initial_fail(diag, err, LV_REASON_INTERNAL,
                                    "loader records could not be enumerated");
        }
        total = got_now;
    }
    if (records == NULL) {
        *out_count = total;
        return m10_initial_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                "loader records changed during enumeration");
    }

    memset(counts, 0, sizeof(counts));
    for (i = 0u; i < got; ++i) {
        uint32_t idx = m10_index_by_plugin_id(manifest, manifest_count,
                                              records[i].plugin_id);
        if (idx < manifest_count) {
            counts[idx] += 1u;
        }
    }

    fill = cap < got ? cap : got;
    for (i = 0u; i < fill; ++i) {
        lv_kernel_plugin_loaded_entry *dst = &out[i];
        uint32_t flags = 0u;
        uint32_t id = 0u;
        uint32_t expected = 0u;
        uint32_t matches = 0u;
        uint32_t idx;
        const lv_plugin_load_record *rec = &records[i];

        memset(dst, 0, sizeof(*dst));
        dst->struct_size = (uint32_t)sizeof(*dst);
        idx = m10_classify_record(manifest, manifest_count, rec, &flags, &id,
                                  &expected, &matches);
        if (idx < manifest_count && counts[idx] > 1u) {
            flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_DUPLICATE;
        }
        dst->id = id;
        dst->state = rec->state;
        dst->flags = flags;
        dst->plugin_id = rec->plugin_id;
        dst->plugin_id_hash = rec->plugin_id_hash;
        dst->plugin_version = rec->plugin_version;
        dst->kind = rec->kind;
        dst->load_id = rec->load_id;
        dst->cell = rec->cell;
        dst->manifest_expected_version = expected;
        dst->manifest_matches = matches;
        dst->last_error = rec->last_error;
        dst->reason = rec->reason;
    }
    free(records);
    *out_count = got;
    if (got > cap) {
        return m10_initial_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                "loaded snapshot capacity is too small");
    }
    return LV_OK;
}

static void m10_set_report_diag(lv_kernel_plugin_manifest_check *out,
                                lv_diag *diag, lv_diag *local)
{
    out->diag = *local;
    if (diag != NULL) {
        *diag = *local;
    }
}

lv_err lvmps_kernel_plugin_manifest_check(
    const lv_plugin_loader *loader, lv_kernel_plugin_manifest_check *out,
    lv_diag *diag)
{
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    uint32_t manifest_count = 0u;
    uint32_t manifest_required = 0u;
    lv_kernel_plugin_loaded_entry *snap = NULL;
    lv_diag local;
    uint32_t rec_count[M10_MANIFEST_ENTRIES];
    uint32_t any_active[M10_MANIFEST_ENTRIES];
    uint32_t match_active[M10_MANIFEST_ENTRIES];
    uint32_t total = 0u;
    uint32_t got = 0u;
    uint32_t i;
    uint32_t j;
    uint32_t first_mismatch_flags = 0u;
    const char *first_mismatch_plugin = NULL;
    bool first_unlisted_seen = false;
    bool first_mismatch_seen = false;
    lv_err err;
    int attempt;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (loader == NULL || out == NULL) {
        return m10_initial_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "invalid manifest check argument");
    }
    if (out->flags != 0u ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        return m10_initial_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "invalid manifest check report header");
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->first_error = LV_OK;
    out->reason = LV_REASON_NONE;
    lvmps_diag_clear(&local);

    err = lvmps_kernel_plugin_manifest(&manifest, &manifest_count);
    if (err != LV_OK || manifest == NULL ||
        manifest_count > M10_MANIFEST_ENTRIES) {
        (void)m10_initial_fail(&local, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               "kernel plugin manifest is unavailable");
        m10_set_report_diag(out, diag, &local);
        return LV_E_INTERNAL;
    }
    for (j = 0u; j < manifest_count; ++j) {
        if ((manifest[j].flags &
             (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u) {
            manifest_required += 1u;
        }
    }
    out->manifest_count = manifest_count;
    out->manifest_required = manifest_required;

    err = lvmps_kernel_plugin_loaded_snapshot(loader, NULL, 0u, &total,
                                              &local);
    if (err != LV_OK) {
        m10_set_report_diag(out, diag, &local);
        return err;
    }
    for (attempt = 0; attempt < 4; ++attempt) {
        uint32_t got_now = 0u;

        if (total == 0u) {
            got = 0u;
            err = LV_OK;
            break;
        }
        snap = (lv_kernel_plugin_loaded_entry *)malloc(
            (size_t)total * sizeof(*snap));
        if (snap == NULL) {
            (void)m10_initial_fail(&local, LV_E_ARENA_FULL,
                                   LV_REASON_CAPACITY,
                                   "manifest check allocation failed");
            m10_set_report_diag(out, diag, &local);
            return LV_E_ARENA_FULL;
        }
        err = lvmps_kernel_plugin_loaded_snapshot(loader, snap, total,
                                                  &got_now, &local);
        if (err == LV_OK) {
            got = got_now;
            break;
        }
        free(snap);
        snap = NULL;
        if (err != LV_E_ARENA_FULL) {
            m10_set_report_diag(out, diag, &local);
            return err;
        }
        total = got_now;
    }
    if (err != LV_OK) {
        (void)m10_initial_fail(&local, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "loader records changed during manifest check");
        m10_set_report_diag(out, diag, &local);
        return LV_E_ARENA_FULL;
    }
    out->loaded_count = got;
    memset(rec_count, 0, sizeof(rec_count));
    memset(any_active, 0, sizeof(any_active));
    memset(match_active, 0, sizeof(match_active));

    for (i = 0u; i < got; ++i) {
        uint32_t idx = m10_index_by_plugin_id(manifest, manifest_count,
                                             snap[i].plugin_id);
        uint32_t mismatch_bits;

        if (idx >= manifest_count) {
            out->unlisted += 1u;
            if (!first_unlisted_seen) {
                first_unlisted_seen = true;
                out->first_unlisted_plugin = snap[i].plugin_id;
            }
            continue;
        }
        rec_count[idx] += 1u;
        if (snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE) {
            any_active[idx] = 1u;
            if (snap[i].manifest_matches != 0u) {
                match_active[idx] = 1u;
            }
        }
        mismatch_bits = snap[i].flags &
                        (uint32_t)(LV_KPLUG_LOADED_FLAG_ID_MISMATCH |
                                   LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH);
        if (mismatch_bits != 0u) {
            out->mismatched += 1u;
            if (!first_mismatch_seen) {
                first_mismatch_seen = true;
                first_mismatch_flags = mismatch_bits;
                first_mismatch_plugin = snap[i].plugin_id;
            }
        }
    }
    for (j = 0u; j < manifest_count; ++j) {
        uint32_t flags = manifest[j].flags;

        if (rec_count[j] > 1u) {
            out->duplicate += rec_count[j] - 1u;
        }
        if ((flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u) {
            if (rec_count[j] == 0u) {
                out->missing += 1u;
                if (out->first_missing_id == 0u) {
                    out->first_missing_id = manifest[j].id;
                    out->first_missing_plugin = manifest[j].plugin_id;
                }
            } else {
                if (any_active[j] == 0u) {
                    out->not_active += 1u;
                }
                if (match_active[j] != 0u) {
                    out->matched += 1u;
                }
            }
        } else if ((flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_OPTIONAL) != 0u) {
            if (match_active[j] != 0u) {
                out->optional_loaded += 1u;
            }
        }
    }

    out->manifest_ok =
        (out->missing == 0u && out->not_active == 0u &&
         out->mismatched == 0u && out->unlisted == 0u &&
         out->duplicate == 0u && out->matched == manifest_required)
            ? 1u
            : 0u;

    if (out->manifest_ok == 1u) {
        lvmps_diag_clear(&local);
        out->first_error = LV_OK;
        out->reason = LV_REASON_NONE;
    } else if (out->missing != 0u) {
        (void)m10_initial_fail(&local, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MISSING_COVERAGE,
                               out->first_missing_plugin != NULL
                                   ? out->first_missing_plugin
                                   : "missing required kernel plugin");
        out->first_error = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_MISSING_COVERAGE;
    } else if (out->not_active != 0u) {
        const char *detail = NULL;
        for (j = 0u; j < manifest_count; ++j) {
            if ((manifest[j].flags &
                 (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u &&
                rec_count[j] != 0u && any_active[j] == 0u) {
                detail = manifest[j].plugin_id;
                break;
            }
        }
        (void)m10_initial_fail(&local, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               detail != NULL ? detail
                                              : "required kernel plugin is not active");
        out->first_error = LV_E_NOT_READY;
        out->reason = LV_REASON_NOT_READY;
    } else if (out->mismatched != 0u) {
        lv_reason why =
            (first_mismatch_flags &
             (uint32_t)LV_KPLUG_LOADED_FLAG_ID_MISMATCH) != 0u
                ? LV_REASON_TYPE_MISMATCH
                : LV_REASON_VERSION_MISMATCH;
        (void)m10_initial_fail(&local, LV_E_TYPE_MISMATCH, why,
                               first_mismatch_plugin != NULL
                                   ? first_mismatch_plugin
                                   : "mismatched kernel plugin record");
        out->first_error = LV_E_TYPE_MISMATCH;
        out->reason = why;
    } else if (out->unlisted != 0u) {
        (void)m10_initial_fail(&local, LV_E_OUT_OF_SCOPE,
                               LV_REASON_OUT_OF_SCOPE,
                               out->first_unlisted_plugin != NULL
                                   ? out->first_unlisted_plugin
                                   : "unlisted kernel plugin record");
        out->first_error = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_OUT_OF_SCOPE;
    } else if (out->duplicate != 0u) {
        const char *detail = NULL;
        for (j = 0u; j < manifest_count; ++j) {
            if (rec_count[j] > 1u && manifest[j].plugin_id != NULL) {
                detail = manifest[j].plugin_id;
                break;
            }
        }
        (void)m10_initial_fail(&local, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               detail != NULL ? detail
                                              : "duplicate kernel plugin record");
        out->first_error = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
    } else {
        /* matched != manifest_required without any other counter should be
         * unreachable; fail closed and name the first unsatisfied entry. */
        const char *detail = NULL;
        for (j = 0u; j < manifest_count; ++j) {
            if ((manifest[j].flags &
                 (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u &&
                match_active[j] == 0u) {
                detail = manifest[j].plugin_id;
                break;
            }
        }
        (void)m10_initial_fail(&local, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               detail != NULL ? detail
                                              : "kernel plugin manifest is not satisfied");
        out->first_error = LV_E_NOT_READY;
        out->reason = LV_REASON_NOT_READY;
    }
    free(snap);
    m10_set_report_diag(out, diag, &local);
    return LV_OK;
}
