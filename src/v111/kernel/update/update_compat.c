/* lv-MPS v1.11 compatibility bootstrap check (MPS-31). */
#include "internal/update/update_internal.h"
#include <lvmps/abi.h>
#include <stdlib.h>
#include <string.h>

static int compat_detail_is_version(const char *d)
{
    return d != NULL &&
           (strcmp(d, LVMPS_UPDATE_DETAIL_COMPAT_ABI) == 0 ||
            strcmp(d, LVMPS_UPDATE_DETAIL_COMPAT_CODEC) == 0 ||
            strcmp(d, LVMPS_UPDATE_DETAIL_COMPAT_IMAGE_FORMAT) == 0 ||
            strcmp(d, LVMPS_UPDATE_DETAIL_COMPAT_TYPE_SCHEMA) == 0);
}

static int compat_mode_index(const lv_update_compat_mode *ms, uint32_t n,
                             uint32_t kind, const char *identity)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (ms[i].kind == kind && ms[i].identity != NULL &&
            strcmp(ms[i].identity, identity) == 0) return (int)i;
    }
    return -1;
}

lv_err upd_compat_impl(lv_update *u, const lv_update_compat_request *req,
                       lv_update_compat_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL; lv_err err;
    const lv_update_compat_decl *d; const lv_update_current_bottom *c;
    uint32_t mask = 0u, i, j, missing_caps = 0u, mode_failures = 0u;
    uint64_t missing_mech = 0u; uint32_t abi_mm = 0u, codec_mm = 0u, img_mm = 0u, ts_mm = 0u;
    int undec = 0; const char *first = NULL; uint32_t cls;
    lv_mono_time now;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->reserved2 != 0u ||
        req->decl == NULL || req->current == NULL || req->attempt_id == 0u) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    d = req->decl; c = req->current;
    if (d->struct_size != (uint32_t)sizeof(*d) || d->flags != 0u || d->reserved != 0u ||
        d->reserved2 != 0u || d->evidence.reserved != 0u ||
        (d->capability_count > 0u && d->required_capabilities == NULL) ||
        (d->mode_count > 0u && d->mode_requirements == NULL) ||
        c->struct_size != (uint32_t)sizeof(*c) || c->flags != 0u ||
        c->reserved != 0u || c->reserved2 != 0u ||
        (c->capability_count > 0u && c->supported_capabilities == NULL) ||
        (c->mode_count > 0u && c->mode_current == NULL)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    a = upd_find_attempt(u, req->attempt_id);
    if (a == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN); }
    if (a->pub.state != (uint32_t)LV_UPDATE_STAGED && a->pub.state != (uint32_t)LV_UPDATE_CHECKING) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_CHECK_ORDER);
    }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    /* mechanisms */
    missing_mech = d->required_mechanisms_mask & ~c->supported_mechanisms_mask;
    if (missing_mech != 0u) { mask |= LV_UPDATE_COMPAT_FAIL_MECHANISM; first = LVMPS_UPDATE_DETAIL_COMPAT_MECHANISM; }
    /* ABI: actual tuple relation, never version ordering alone */
    if (d->abi_major == 0u || c->abi_major == 0u || d->abi_minor > 0xFFFFu || c->abi_minor > 0xFFFFu) {
        undec = 1;
    } else if (!lvmps_abi_compatible(lvmps_abi_pack(c->abi_major, c->abi_minor),
                                     lvmps_abi_pack(d->abi_major, d->abi_minor))) {
        abi_mm = 1u; mask |= LV_UPDATE_COMPAT_FAIL_ABI; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_ABI;
    }
    /* codec / image format / type schema: explicit equality of actual versions */
    if (d->codec_version == 0u || c->codec_version == 0u) undec = 1;
    else if (d->codec_version != c->codec_version) { codec_mm = 1u; mask |= LV_UPDATE_COMPAT_FAIL_CODEC; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_CODEC; }
    if (d->image_format == 0u || c->image_format == 0u) undec = 1;
    else if (d->image_format != c->image_format) { img_mm = 1u; mask |= LV_UPDATE_COMPAT_FAIL_IMAGE_FORMAT; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_IMAGE_FORMAT; }
    if (d->type_schema_version == 0u || c->type_schema_version == 0u) undec = 1;
    else if (d->type_schema_version != c->type_schema_version) { ts_mm = 1u; mask |= LV_UPDATE_COMPAT_FAIL_TYPE_SCHEMA; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_TYPE_SCHEMA; }
    /* capabilities: each required bit/value must be provided by the current bottom */
    for (i = 0u; i < d->capability_count; ++i) {
        int found = 0;
        for (j = 0u; j < c->capability_count; ++j) {
            if (d->required_capabilities[i] == c->supported_capabilities[j]) { found = 1; break; }
        }
        if (!found) { missing_caps += 1u; mask |= LV_UPDATE_COMPAT_FAIL_CAPABILITY; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_CAPABILITY; }
    }
    /* modes: old-rule relation + actual content hashes; version numbers ignored */
    for (i = 0u; i < d->mode_count; ++i) {
        const lv_update_compat_mode *r = &d->mode_requirements[i];
        int ci;
        if (r->struct_size != (uint32_t)sizeof(*r) || r->kind < 1u || r->kind > 3u ||
            !upd_str_nonempty(r->identity) || !upd_str_bounded(r->identity, LVMPS_UPDATE_REF_MAX) ||
            r->compat_class > (uint32_t)LV_UPDATE_COMPAT_REL_UNDECIDABLE) {
            (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
        }
        ci = compat_mode_index(c->mode_current, c->mode_count, r->kind, r->identity);
        if (r->compat_class == (uint32_t)LV_UPDATE_COMPAT_REL_NONE ||
            r->compat_class == (uint32_t)LV_UPDATE_COMPAT_REL_UNDECIDABLE) {
            int hard = r->compat_class == (uint32_t)LV_UPDATE_COMPAT_REL_UNDECIDABLE && 0;
            (void)hard;
            undec = 1; mode_failures += 1u; mask |= LV_UPDATE_COMPAT_FAIL_MODE;
            if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_MODE;
            continue;
        }
        if (r->compat_class != (uint32_t)LV_UPDATE_COMPAT_REL_SAME &&
            r->compat_class != (uint32_t)LV_UPDATE_COMPAT_REL_ADDITIVE) {
            mode_failures += 1u; mask |= LV_UPDATE_COMPAT_FAIL_MODE;
            if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_MODE;
            continue;
        }
        if (ci < 0) { mode_failures += 1u; mask |= LV_UPDATE_COMPAT_FAIL_MODE; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_MODE; continue; }
        {
            const lv_update_compat_mode *cur = &c->mode_current[ci];
            int bad = 0, unknown = 0;
            if (cur->struct_size != (uint32_t)sizeof(*cur) || cur->kind != r->kind ||
                cur->identity == NULL || strcmp(cur->identity, r->identity) != 0) bad = 1;
            if (!bad && r->current_content_hash != 0u && cur->current_content_hash != 0u &&
                r->current_content_hash != cur->current_content_hash) bad = 1;
            if (!bad) {
                if (r->current_content_hash == 0u || r->target_content_hash == 0u) unknown = 1;
                else if (r->compat_class == (uint32_t)LV_UPDATE_COMPAT_REL_SAME &&
                         r->current_content_hash != r->target_content_hash) bad = 1;
                else if (r->compat_class == (uint32_t)LV_UPDATE_COMPAT_REL_ADDITIVE &&
                         r->current_content_hash == r->target_content_hash) {
                    /* an additive relation may not be claimed for identical content */
                    bad = 1;
                }
            }
            if (unknown) { undec = 1; }
            if (bad || unknown) { mode_failures += 1u; mask |= LV_UPDATE_COMPAT_FAIL_MODE; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_MODE; }
        }
    }
    /* compatibility declaration/manifest must be present and verifiable-reference shaped */
    if (!upd_str_nonempty(d->compat_manifest_ref) ||
        !upd_str_bounded(d->compat_manifest_ref, LVMPS_TRUST_REF_MAX)) {
        mask |= LV_UPDATE_COMPAT_FAIL_MANIFEST; if (first == NULL) first = LVMPS_UPDATE_DETAIL_COMPAT_MANIFEST;
    } else if (d->migration_plan_ref != NULL &&
               (!upd_str_nonempty(d->migration_plan_ref) ||
                !upd_str_bounded(d->migration_plan_ref, LVMPS_TRUST_REF_MAX))) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (undec) {
        cls = (uint32_t)LV_UPDATE_COMPAT_UNDECIDABLE;
        mask |= LV_UPDATE_COMPAT_FAIL_UNDECIDABLE;
        first = LVMPS_UPDATE_DETAIL_COMPAT_UNDECIDABLE;
    } else if (mask != 0u) {
        cls = upd_str_nonempty(d->migration_plan_ref) ? (uint32_t)LV_UPDATE_COMPAT_MIGRATION_REQUIRED
                                                       : (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE;
    } else {
        cls = (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE;
    }
    out->compat = cls; out->failure_mask = mask; out->missing_mechanisms = missing_mech;
    out->missing_capabilities = missing_caps; out->mode_failures = mode_failures;
    out->abi_mismatch = abi_mm; out->codec_mismatch = codec_mm; out->image_format_mismatch = img_mm;
    out->type_schema_mismatch = ts_mm; out->version_only_used = 0u; out->reserved = 0u;
    out->jump_versions = (req->source_version != NULL && req->target_version != NULL &&
                          strcmp(req->source_version, req->target_version) != 0) ? 1u : 0u;
    out->first_failure = first;
    out->migration_plan_ref = (cls == (uint32_t)LV_UPDATE_COMPAT_MIGRATION_REQUIRED)
                                  ? d->migration_plan_ref : NULL;
    out->evidence = d->evidence; out->reserved3 = 0u;
    a->pub.compat_class = cls;
    if (cls == (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE ||
        cls == (uint32_t)LV_UPDATE_COMPAT_UNDECIDABLE) {
        lv_err cerr; lv_reason cr; lv_err rerr;
        if (cls == (uint32_t)LV_UPDATE_COMPAT_UNDECIDABLE) { cerr = LV_E_TYPE_MISMATCH; cr = LV_REASON_UNDECIDABLE; }
        else {
            cerr = LV_E_TYPE_MISMATCH;
            cr = compat_detail_is_version(first)
                     ? LV_REASON_VERSION_MISMATCH : LV_REASON_MISSING_COVERAGE;
        }
        a->pub.last_error = cerr; a->pub.reason = (uint32_t)cr; a->pub.state = (uint32_t)LV_UPDATE_REJECTED;
        (void)upd_set_detail(a, first != NULL ? first : LVMPS_UPDATE_DETAIL_COMPAT);
        (void)upd_attempt_add_item(a, 0u, 0u, "compat bootstrap", first, first);
        if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
        rerr = upd_attempt_persist(u, a, diag);
        (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = cerr; diag->reason = cr; diag->component = LVMPS_UPDATE_COMPONENT;
            diag->component_version = LVMPS_UPDATE_COMPONENT_VERSION;
            diag->detail = first != NULL ? first : LVMPS_UPDATE_DETAIL_COMPAT;
        }
        return cerr;
    }
    /* COMPATIBLE or MIGRATION_REQUIRED (not auto-run, not committable) */
    a->pub.last_error = LV_OK; a->pub.reason = (uint32_t)LV_REASON_NONE;
    (void)upd_set_detail(a, NULL);
    (void)upd_attempt_add_item(a, 0u, cls == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE ? 1u : 2u,
                               "compat bootstrap", d->compat_manifest_ref, first);
    upd_attempt_state_sync(a);
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    err = upd_attempt_persist(u, a, diag);
    (void)pthread_mutex_unlock(&u->lock);
    if (err != LV_OK) return err;
    upd_diag_ok(diag, cls == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE ? NULL : LVMPS_UPDATE_DETAIL_COMPAT);
    return LV_OK;
}
