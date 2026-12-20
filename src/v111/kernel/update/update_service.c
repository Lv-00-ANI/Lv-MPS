/* lv-MPS v1.11 update service lifecycle, persistence and git state. */
#include <stdio.h>
#include "internal/update/update_internal.h"
#include <lvmps/abi.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/trust.h>
#include <stdlib.h>
#include <string.h>

/* Serializes the store's borrowed binding-read path across update service
 * instances that may share one store handle (same-process dual writers).
 * The supplied real store backend keeps per-handle borrowed binding buffers
 * and its get_binding() does not take the store's own lock, so concurrent
 * get_binding() calls on one handle race that buffer list (TSan: store_bindings
 * binding_bufs_clear). This is a cold control path (commit/authority checks),
 * never the gate fast path; git CAS and commit logic still run concurrently. */
static pthread_mutex_t upd_binding_read_lock = PTHREAD_MUTEX_INITIALIZER;

lv_err upd_clock(lv_update *u, lv_mono_time *out)
{
    if (u == NULL || out == NULL) return LV_E_INTERNAL;
    if (u->cfg.clock != NULL) {
        lv_mono_time t;
        lv_err e;
        memset(&t, 0, sizeof(t));
        e = u->cfg.clock(u->cfg.clock_ctx, &t);
        if (e != LV_OK) return e;
        *out = t;
        return LV_OK;
    }
    return lvmps_clock_mono(out);
}

upd_attempt *upd_find_attempt(lv_update *u, uint64_t attempt_id)
{
    uint32_t i;
    if (u == NULL) return NULL;
    for (i = 0u; i < u->attempt_count; ++i) {
        if (u->attempts[i].pub.attempt_id == attempt_id) return &u->attempts[i];
    }
    return NULL;
}

upd_gen *upd_find_gen(lv_update *u, uint64_t generation)
{
    uint32_t i;
    if (u == NULL) return NULL;
    for (i = 0u; i < u->gen_count; ++i) {
        if (u->gens[i].pub.generation == generation) return &u->gens[i];
    }
    return NULL;
}

int upd_attempt_add_item(upd_attempt *a, uint32_t criterion, uint32_t ok,
                         const char *name, const char *ref,
                         const char *detail)
{
    upd_evidence_item *it;
    if (a == NULL || a->item_count >= LVMPS_UPDATE_MAX_EVIDENCE_ITEMS) return 0;
    if (a->item_count == a->item_cap) {
        uint32_t ncap = a->item_cap == 0u ? 8u : a->item_cap * 2u;
        upd_evidence_item *ni;
        if (ncap > LVMPS_UPDATE_MAX_EVIDENCE_ITEMS) ncap = LVMPS_UPDATE_MAX_EVIDENCE_ITEMS;
        ni = (upd_evidence_item *)realloc(a->items, (size_t)ncap * sizeof(*ni));
        if (ni == NULL) return 0;
        memset(ni + a->item_cap, 0, (size_t)(ncap - a->item_cap) * sizeof(*ni));
        a->items = ni; a->item_cap = ncap;
    }
    it = &a->items[a->item_count];
    memset(it, 0, sizeof(*it));
    it->criterion = criterion; it->ok = ok;
    it->name = upd_strdup(name); it->ref = upd_strdup(ref);
    it->detail = upd_strdup(detail);
    if ((name != NULL && it->name == NULL) || (ref != NULL && it->ref == NULL) ||
        (detail != NULL && it->detail == NULL)) {
        free(it->name); free(it->ref); free(it->detail);
        memset(it, 0, sizeof(*it)); return 0;
    }
    a->item_count += 1u;
    return 1;
}

/* --------------------------------------------------------- store records */

static lv_err upd_store_publish(lv_update *u, const char *relname,
                                const uint8_t *data, size_t len,
                                int *out_unknown, lv_diag *diag)
{
    lv_store_object_spec spec;
    lv_store_write_result wr;
    lv_diag ld;
    lv_err err;
    if (out_unknown != NULL) *out_unknown = 0;
    memset(&spec, 0, sizeof(spec));
    memset(&wr, 0, sizeof(wr));
    lvmps_diag_clear(&ld);
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
    spec.namespace = LVMPS_UPDATE_NS;
    spec.name = relname;
    spec.data.ptr = data; spec.data.len = len;
    spec.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    err = u->store->publish_object(u->store_handle, &spec, &wr, &ld);
    if (err != LV_OK) {
        if (out_unknown != NULL &&
            (ld.detail != NULL &&
             (strcmp(ld.detail, LVMPS_STORE_DETAIL_SYNC_UNKNOWN) == 0 ||
              strcmp(ld.detail, LVMPS_STORE_DETAIL_IO) == 0 ||
              strcmp(ld.detail, LVMPS_STORE_DETAIL_UNAVAILABLE) == 0))) {
            *out_unknown = 1;
        }
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err),
                             LVMPS_UPDATE_DETAIL_DURABILITY);
    }
    if (wr.outcome == (uint32_t)LV_STORE_OUTCOME_UNKNOWN ||
        wr.outcome == (uint32_t)LV_STORE_OUTCOME_PUBLISHED_UNSYNCED ||
        wr.persisted != 1u) {
        if (out_unknown != NULL) *out_unknown = 1;
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                             LVMPS_UPDATE_DETAIL_DURABILITY);
    }
    return LV_OK;
}

static lv_err upd_store_publish_rev(lv_update *u, const char *kind,
                                    uint64_t id, uint32_t rev,
                                    const uint8_t *data, size_t len,
                                    int *out_unknown, lv_diag *diag)
{
    char name[128];
    (void)snprintf(name, sizeof(name), "%s/%016llx/%08x.rec", kind,
                   (unsigned long long)id, (unsigned)rev);
    return upd_store_publish(u, name, data, len, out_unknown, diag);
}

lv_err upd_attempt_persist(lv_update *u, upd_attempt *a, lv_diag *diag)
{
    uint8_t *buf = NULL; size_t len = 0u; lv_err err; int unknown = 0;
    if (u == NULL || a == NULL) return LV_E_INTERNAL;
    upd_attempt_sync_pub(a);
    err = upd_attempt_encode(a, &buf, &len);
    if (err != LV_OK) return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_DURABILITY);
    if (len > LVMPS_UPDATE_RECORD_MAX_BYTES) { free(buf); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_DURABILITY); }
    err = upd_store_publish_rev(u, LVMPS_UPDATE_ATTEMPT_NS, a->pub.attempt_id,
                                a->persisted_rev, buf, len, &unknown, diag);
    free(buf);
    if (err == LV_OK) a->persisted_rev += 1u;
    return err;
}

lv_err upd_gen_persist(lv_update *u, upd_gen *g, lv_diag *diag)
{
    uint8_t *buf = NULL; size_t len = 0u; lv_err err; int unknown = 0;
    if (u == NULL || g == NULL) return LV_E_INTERNAL;
    upd_gen_sync_pub(g);
    err = upd_gen_encode(g, &buf, &len);
    if (err != LV_OK) return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_DURABILITY);
    if (len > LVMPS_UPDATE_RECORD_MAX_BYTES) { free(buf); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_DURABILITY); }
    err = upd_store_publish_rev(u, LVMPS_UPDATE_GEN_NS, g->pub.generation,
                                g->persisted_rev, buf, len, &unknown, diag);
    free(buf);
    if (err == LV_OK) g->persisted_rev += 1u;
    return err;
}

static lv_err upd_store_read_rev(lv_update *u, const char *kind, uint64_t id,
                                 uint32_t rev, uint8_t **out, size_t *out_len,
                                 lv_diag *diag)
{
    lv_store_object_read rd;
    lv_bytes_out bo;
    lv_diag ld;
    lv_err err;
    char name[128];
    uint8_t *buf;
    *out = NULL; *out_len = 0u;
    memset(&rd, 0, sizeof(rd)); memset(&bo, 0, sizeof(bo));
    lvmps_diag_clear(&ld);
    (void)snprintf(name, sizeof(name), "%s/%016llx/%08x.rec", kind,
                   (unsigned long long)id, (unsigned)rev);
    rd.struct_size = (uint32_t)sizeof(rd);
    rd.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
    rd.namespace = LVMPS_UPDATE_NS; rd.name = name;
    bo.buf = NULL; bo.cap = 0u; bo.len = 0u;
    err = u->store->read_object(u->store_handle, &rd, &bo, NULL, &ld);
    if (err == LV_E_STALE_HANDLE) return err;
    if (err != LV_E_ARENA_FULL) {
        if (err == LV_OK && bo.len == 0u) {
            *out = (uint8_t *)calloc(1u, 1u); *out_len = 0u;
            return *out == NULL ? LV_E_ARENA_FULL : LV_OK;
        }
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    if (bo.len > LVMPS_UPDATE_RECORD_MAX_BYTES) return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    buf = (uint8_t *)malloc(bo.len == 0u ? 1u : bo.len);
    if (buf == NULL) return LV_E_ARENA_FULL;
    bo.buf = buf; bo.cap = bo.len; bo.len = 0u;
    lvmps_diag_clear(&ld);
    err = u->store->read_object(u->store_handle, &rd, &bo, NULL, &ld);
    if (err != LV_OK) {
        free(buf);
        if (err == LV_E_STALE_HANDLE) return err;
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    *out = buf; *out_len = bo.len;
    return LV_OK;
}

static lv_err upd_load_attempts(lv_update *u, lv_diag *diag)
{
    uint64_t id;
    for (id = 1u; id < 100000u; ++id) {
        upd_attempt latest;
        uint32_t rev; int have_any = 0;
        memset(&latest, 0, sizeof(latest));
        for (rev = 0u; rev < 1000u; ++rev) {
            uint8_t *buf = NULL; size_t len = 0u; lv_err err; upd_attempt tmp;
            err = upd_store_read_rev(u, LVMPS_UPDATE_ATTEMPT_NS, id, rev, &buf, &len, diag);
            if (err == LV_E_STALE_HANDLE) { free(buf); break; }
            if (err != LV_OK) { upd_attempt_free(&latest); return err; }
            memset(&tmp, 0, sizeof(tmp));
            err = upd_attempt_decode(buf, len, &tmp);
            free(buf);
            if (err != LV_OK) { upd_attempt_free(&latest); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
            if (have_any) upd_attempt_free(&latest);
            latest = tmp; latest.persisted_rev = rev + 1u; have_any = 1;
        }
        if (!have_any) break;
        upd_attempt_sync_pub(&latest);
        if (u->attempt_count == u->attempt_cap) {
            uint32_t ncap = u->attempt_cap == 0u ? 8u : u->attempt_cap * 2u;
            upd_attempt *na = (upd_attempt *)realloc(u->attempts, (size_t)ncap * sizeof(*na));
            if (na == NULL) { upd_attempt_free(&latest); return LV_E_ARENA_FULL; }
            u->attempts = na; u->attempt_cap = ncap;
        }
        u->attempts[u->attempt_count++] = latest;
        u->next_attempt_id = id + 1u;
    }
    return LV_OK;
}

/* --------------------------------------------------------------- git state */

static lv_err upd_read_blob(const char *repo, const char *commit,
                            const char *path, uint8_t **out, size_t *out_len,
                            int *out_missing, lv_diag *diag)
{
    lv_bytes_out bo; lv_diag ld; lv_err err; uint8_t *buf;
    *out = NULL; *out_len = 0u; *out_missing = 0;
    memset(&bo, 0, sizeof(bo)); lvmps_diag_clear(&ld);
    err = lvmps_git_read_file(repo, commit, path, &bo, &ld);
    if (err == LV_E_STALE_HANDLE) { *out_missing = 1; return LV_OK; }
    if (err == LV_OK) {
        if (bo.len == 0u) { *out = (uint8_t *)calloc(1u, 1u); if (*out == NULL) return LV_E_ARENA_FULL; return LV_OK; }
        /* some implementations may have copied with exactly zero cap? treat as query */
        err = LV_E_ARENA_FULL;
    }
    if (err != LV_E_ARENA_FULL) {
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    if (bo.len > LVMPS_UPDATE_STATE_MAX_BYTES) return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    buf = (uint8_t *)malloc(bo.len == 0u ? 1u : bo.len);
    if (buf == NULL) return LV_E_ARENA_FULL;
    bo.buf = buf; bo.cap = bo.len; bo.len = 0u;
    lvmps_diag_clear(&ld);
    err = lvmps_git_read_file(repo, commit, path, &bo, &ld);
    if (err != LV_OK) { free(buf); return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    *out = buf; *out_len = bo.len;
    return LV_OK;
}

static lv_err upd_choose_kernel_ref(lv_update *u, lv_diag *diag)
{
    lv_git_oid oid; lv_diag ld;
    lvmps_diag_clear(&ld);
    if (lvmps_git_resolve(u->kernel_repo_path, "refs/heads/main", &oid, &ld) == LV_OK) {
        strcpy(u->kernel_ref, "refs/heads/main"); return LV_OK;
    }
    lvmps_diag_clear(&ld);
    if (lvmps_git_resolve(u->kernel_repo_path, "refs/heads/master", &oid, &ld) == LV_OK) {
        strcpy(u->kernel_ref, "refs/heads/master"); return LV_OK;
    }
    strcpy(u->kernel_ref, "refs/heads/main");
    (void)diag;
    return LV_OK;
}

lv_err upd_git_snapshot(lv_update *u, upd_state_view *out, lv_diag *diag)
{
    lv_git_oid oid; lv_diag ld; lv_err err;
    uint8_t *buf = NULL; size_t len = 0u; int missing = 0;
    uint32_t i; int active_count = 0;
    if (u == NULL || out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    lvmps_diag_clear(&ld);
    err = lvmps_git_resolve(u->kernel_repo_path, u->kernel_ref, &oid, &ld);
    if (err != LV_OK) {
        if (ld.detail != NULL &&
            (strcmp(ld.detail, LVMPS_GIT_DETAIL_NOT_REPO) == 0 ||
             strcmp(ld.detail, LVMPS_GIT_DETAIL_UNAVAILABLE) == 0 ||
             strcmp(ld.detail, LVMPS_GIT_DETAIL_IO) == 0)) {
            return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_NOT_READY);
        }
        return LV_OK; /* branch not present yet */
    }
    err = upd_read_blob(u->kernel_repo_path, oid.hex, LVMPS_UPDATE_STATE_PATH,
                        &buf, &len, &missing, diag);
    if (err != LV_OK) { upd_state_view_free(out); return err; }
    if (missing) { free(buf); out->tip_commit = upd_strdup(oid.hex); if (out->tip_commit == NULL) { upd_state_view_free(out); return LV_E_ARENA_FULL; } return LV_OK; }
    err = upd_state_decode(buf, len, out);
    free(buf);
    if (err != LV_OK) { upd_state_view_free(out); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    /* upd_state_decode zeroed out; restore tip from oid */
    out->tip_commit = upd_strdup(oid.hex);
    if (out->tip_commit == NULL) { upd_state_view_free(out); return LV_E_ARENA_FULL; }
    for (i = 0u; i < out->count; ++i) {
        if (out->gens[i].pub.generation == 0u) { upd_state_view_free(out); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
        if (out->gens[i].pub.state == (uint32_t)LV_UPDATE_GEN_ACTIVE) active_count += 1;
    }
    if (out->active_generation != 0u) {
        int found = 0;
        for (i = 0u; i < out->count; ++i) {
            if (out->gens[i].pub.generation == out->active_generation) {
                found = 1;
                if (out->gens[i].pub.state != (uint32_t)LV_UPDATE_GEN_ACTIVE) {
                    upd_state_view_free(out); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
                }
                if (out->gens[i].pub.commit_ref == NULL || out->gens[i].pub.commit_ref[0] == 0) {
                    out->gens[i].s_commit_ref = upd_strdup(oid.hex);
                    if (out->gens[i].s_commit_ref == NULL) { upd_state_view_free(out); return LV_E_ARENA_FULL; }
                    upd_gen_sync_pub(&out->gens[i]);
                }
            }
        }
        if (!found || active_count != 1) { upd_state_view_free(out); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    } else if (active_count != 0) {
        upd_state_view_free(out); return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    return LV_OK;
}

lv_err upd_refresh_from_git(lv_update *u, upd_state_view *out, lv_diag *diag)
{
    return upd_git_snapshot(u, out, diag);
}

void upd_fill_identity(lv_git_identity *id)
{
    memset(id, 0, sizeof(*id));
    id->name = "lvmps-update"; id->email = "update@lvmps.local";
    id->when_seconds = 0; id->tz_offset_minutes = 0; id->flags = 0u;
}

lv_err upd_git_commit_state(lv_update *u, upd_state_view *view,
                            const uint8_t *state_bytes, size_t state_len,
                            const char *message, char **out_commit,
                            lv_diag *diag)
{
    lv_git_commit_request cr;
    lv_git_file_change ch;
    lv_git_commit_result res;
    lv_git_identity ident;
    lv_diag ld; lv_err err;
    lv_git_oid head; lv_diag hd; int has_head = 0;
    if (out_commit != NULL) *out_commit = NULL;
    memset(&cr, 0, sizeof(cr)); memset(&ch, 0, sizeof(ch)); memset(&res, 0, sizeof(res));
    upd_fill_identity(&ident);
    ch.struct_size = (uint32_t)sizeof(ch);
    ch.flags = 0u; ch.path = LVMPS_UPDATE_STATE_PATH;
    ch.data.ptr = state_bytes; ch.data.len = state_len;
    cr.struct_size = (uint32_t)sizeof(cr);
    cr.repo_path = u->kernel_repo_path; cr.ref = u->kernel_ref;
    if (view != NULL && view->tip_commit != NULL) {
        cr.expected_old = view->tip_commit; cr.parent = NULL;
    } else {
        cr.expected_old = NULL;
        lvmps_diag_clear(&hd);
        if (lvmps_git_resolve(u->kernel_repo_path, "HEAD", &head, &hd) == LV_OK) {
            has_head = 1;
        }
        cr.parent = has_head ? head.hex : NULL;
    }
    cr.message = message; cr.author = ident; cr.committer = ident;
    cr.changes = &ch; cr.change_count = 1u;
    lvmps_diag_clear(&ld);
    err = lvmps_git_commit(u->kernel_repo_path, &cr, &res, &ld);
    if (err != LV_OK) {
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_STAGE);
    }
    if (out_commit != NULL) {
        *out_commit = upd_strdup(res.commit.hex);
        if (*out_commit == NULL) return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

/* ----------------------------------------------------- kernel auth binding */

int upd_kernel_auth_record_ok(const lv_update *u, const lv_binding_record *rec,
                              const lv_mono_time *now)
{
    lv_binding_validation val;
    lv_diag ld;
    lv_err err;
    const lv_auth_binding_payload *a;
    (void)u;
    if (rec == NULL || now == NULL) return 0;
    if (rec->struct_size != (uint32_t)sizeof(*rec)) return 0;
    if (rec->kind != (uint32_t)LV_BINDING_KIND_AUTH_BINDING) return 0;
    if (rec->key.scope != (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT) return 0;
    if ((rec->flags & LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) return 0;
    if ((rec->flags & LV_BINDING_FLAG_REVOKED) != 0u) return 0;
    if (rec->key.component_id_hash != (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH) return 0;
    a = &rec->u.auth;
    if (a->auth_kind != (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) return 0;
    if (a->authority != (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH) return 0;
    if (a->provider_path_class != (uint64_t)LV_AUTH_FAST) return 0;
    if (a->provider_api_version != (uint32_t)LVMPS_AUTH_API_VERSION) return 0;
    if (a->provider_id_hash != (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH) return 0;
    if (a->provider_version == 0u) return 0;
    if (rec->content_hash == 0u) return 0;
    memset(&val, 0, sizeof(val)); memset(&ld, 0, sizeof(ld));
    val.struct_size = (uint32_t)sizeof(val);
    err = lvmps_binding_validate(rec, now, &val, &ld);
    if (err != LV_OK) return 0;
    if (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) return 0;
    return 1;
}

lv_err upd_check_kernel_auth_current(lv_update *u,
                                     const lv_binding_record *captured,
                                     lv_diag *diag, int *out_present)
{
    lv_mono_time now;
    lv_binding_state st;
    lv_binding_record rec;
    lv_diag ld; lv_err err;
    if (out_present != NULL) *out_present = 0;
    if (captured == NULL) return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
    err = upd_clock(u, &now);
    if (err != LV_OK) return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
    if (!upd_kernel_auth_record_ok(u, captured, &now)) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
    }
    memset(&st, 0, sizeof(st)); memset(&rec, 0, sizeof(rec)); lvmps_diag_clear(&ld);
    {
        lv_binding_state st_snap;
        uint64_t rec_hash_snap, rec_gen_snap;
        memset(&st_snap, 0, sizeof(st_snap));
        rec_hash_snap = 0u; rec_gen_snap = 0u;
        (void)pthread_mutex_lock(&upd_binding_read_lock);
        err = u->store->get_binding(u->store_handle, (uint32_t)LV_BINDING_KIND_AUTH_BINDING,
                                    &captured->key, NULL, &now, &st, &rec, &ld);
        /* Snapshot the scalar fields actually used before releasing the lock:
         * the store's borrowed record storage may be reused by another read. */
        st_snap = st; rec_hash_snap = rec.content_hash; rec_gen_snap = rec.record_generation;
        (void)pthread_mutex_unlock(&upd_binding_read_lock);
        st = st_snap; rec.content_hash = rec_hash_snap; rec.record_generation = rec_gen_snap;
    }
    if (err == LV_OK) {
        if (st != (uint32_t)LV_BINDING_STATE_ACTIVE) {
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
        }
        if (rec.content_hash != captured->content_hash ||
            rec.record_generation != captured->record_generation) {
            return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
        }
        if (out_present != NULL) *out_present = 1;
        return LV_OK;
    }
    if (st == (uint32_t)LV_BINDING_STATE_ABSENT ||
        (ld.detail != NULL && strcmp(ld.detail, LVMPS_STORE_DETAIL_BINDING_ABSENT) == 0)) {
        if (out_present != NULL) *out_present = 0;
        return LV_OK;
    }
    if (st == (uint32_t)LV_BINDING_STATE_REVOKED || st == (uint32_t)LV_BINDING_STATE_EXPIRED ||
        st == (uint32_t)LV_BINDING_STATE_CORRUPT) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
    }
    return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
}

/* ----------------------------------------------------------- evidence view */

lv_err upd_build_attempt_evidence(lv_update *u, upd_attempt *a,
                                  lv_update_evidence *out)
{
    uint32_t i;
    lv_update_evidence_item *items = NULL;
    if (u == NULL || a == NULL || out == NULL) return LV_E_INTERNAL;
    if (a->item_count > 0u) {
        items = (lv_update_evidence_item *)calloc(a->item_count, sizeof(*items));
        if (items == NULL) return LV_E_ARENA_FULL;
        for (i = 0u; i < a->item_count; ++i) {
            items[i].struct_size = (uint32_t)sizeof(items[i]);
            items[i].criterion = a->items[i].criterion;
            items[i].ok = a->items[i].ok;
            items[i].name = a->items[i].name;
            items[i].ref = a->items[i].ref;
            items[i].digest = a->items[i].digest;
            items[i].has_digest = a->items[i].has_digest;
            items[i].detail = a->items[i].detail;
            items[i].evidence = a->items[i].evidence;
        }
    }
    free(u->ev_cache); u->ev_cache = items; u->ev_cache_count = a->item_count;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->attempt_id = a->pub.attempt_id;
    out->state = a->pub.state;
    out->image_commit = a->pub.new_image_commit;
    out->old_image_commit = a->pub.old_image_commit;
    out->staging_path = a->pub.candidate_staging_path;
    out->commit_ref = a->pub.commit_ref;
    out->old_rules_ref = a->s_old_rules_ref;
    out->new_rules_ref = a->s_new_rules_ref;
    out->old_rule_generation = a->pub.old_rule_generation;
    out->new_rule_generation = a->pub.new_rule_generation;
    out->old_kernel_auth_ref = a->pub.old_kernel_auth_ref;
    out->new_kernel_auth_ref = a->pub.new_kernel_auth_ref;
    out->checks_passed = a->pub.checks_passed;
    out->checks_failed = a->pub.checks_failed;
    out->compat_class = a->pub.compat_class;
    out->a3_class = a->pub.a3_class;
    out->environment = a->s_environment;
    out->failure_reason = (a->pub.state == (uint32_t)LV_UPDATE_REJECTED ||
                           a->pub.state == (uint32_t)LV_UPDATE_FAILED)
                              ? a->s_detail : NULL;
    out->withdraw_reason = a->s_withdraw_reason;
    out->detail = a->s_detail;
    out->items = items; out->item_count = a->item_count;
    out->evidence = a->pub.evidence;
    return LV_OK;
}

/* ----------------------------------------------------------- open / close */

static void upd_free_owned_config(lv_update *u)
{
    upd_rule_ref_free(&u->active_rules);
    upd_contract_free(&u->active_a2);
    upd_binding_free(&u->active_kernel_auth);
    upd_anchor_free(&u->operator_anchor);
    free(u->kernel_repo_path); free(u->structure_repo_path);
    u->kernel_repo_path = NULL; u->structure_repo_path = NULL;
}

static void upd_service_destroy(lv_update *u, int lock_inited)
{
    uint32_t i;
    if (u == NULL) return;
    if (u->attempts != NULL) {
        for (i = 0u; i < u->attempt_count; ++i) upd_attempt_free(&u->attempts[i]);
        free(u->attempts);
    }
    if (u->gens != NULL) {
        for (i = 0u; i < u->gen_count; ++i) upd_gen_free(&u->gens[i]);
        free(u->gens);
    }
    free(u->ev_cache);
    upd_free_owned_config(u);
    if (lock_inited) (void)pthread_mutex_destroy(&u->lock);
    free(u);
}

lv_err lvmps_update_open(void *ctx, const lv_update_config *cfg,
                         lv_update **out, lv_diag *diag)
{
    lv_update *u = NULL;
    lv_store_info info; lv_diag ld; lv_err err;
    bool is_repo = false;
    upd_state_view view;
    uint32_t i;
    (void)ctx;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (out != NULL) *out = NULL;
    if (cfg == NULL || out == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->store == NULL || cfg->store_handle == NULL ||
        cfg->artifacts == NULL || cfg->kernel_repo_path == NULL ||
        cfg->kernel_repo_path[0] == 0 || cfg->operator_anchor == NULL ||
        cfg->active_rules == NULL || cfg->active_a2 == NULL ||
        cfg->active_kernel_auth == NULL ||
        cfg->max_retained_generations < 1u || cfg->max_retained_generations > LVMPS_UPDATE_MAX_RETAINED ||
        cfg->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        cfg->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        cfg->store->info == NULL || cfg->store->publish_object == NULL ||
        cfg->store->read_object == NULL || cfg->store->get_binding == NULL ||
        cfg->artifacts->api_version != LVMPS_ARTIFACT_API_VERSION ||
        cfg->artifacts->struct_size != (uint32_t)sizeof(*cfg->artifacts) ||
        cfg->artifacts->verify_image_artifacts == NULL) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (cfg->retire != NULL &&
        (cfg->retire->api_version != LVMPS_RETIRE_API_VERSION ||
         cfg->retire->struct_size != (uint32_t)sizeof(*cfg->retire) ||
         cfg->retire->query == NULL)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&ld);
    err = cfg->store->info(cfg->store_handle, &info, &ld);
    if (err != LV_OK) {
        return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_DURABILITY);
    }
    if (info.effective_durability < cfg->required_durability ||
        info.effective_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        (info.flags & LV_STORE_INFO_FLAG_VOLATILE) != 0u) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_DURABILITY);
    }
    u = (lv_update *)calloc(1u, sizeof(*u));
    if (u == NULL) return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    if (pthread_mutex_init(&u->lock, NULL) != 0) { free(u); return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS); }
    u->arena = cfg->arena; u->store = cfg->store; u->store_handle = cfg->store_handle;
    u->artifacts = cfg->artifacts; u->retire = cfg->retire;
    u->kernel_repo_path = upd_strdup(cfg->kernel_repo_path);
    u->structure_repo_path = upd_strdup(cfg->structure_repo_path);
    if (u->kernel_repo_path == NULL ||
        (cfg->structure_repo_path != NULL && u->structure_repo_path == NULL)) {
        upd_service_destroy(u, 1); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    }
    u->cfg = *cfg;
    u->cfg.kernel_repo_path = u->kernel_repo_path;
    u->cfg.structure_repo_path = u->structure_repo_path;
    u->cfg.operator_anchor = &u->operator_anchor;
    u->cfg.active_rules = &u->active_rules;
    u->cfg.active_a2 = &u->active_a2;
    u->cfg.active_kernel_auth = &u->active_kernel_auth;
    if (upd_rule_ref_copy(cfg->active_rules, &u->active_rules) != LV_OK ||
        upd_contract_copy(cfg->active_a2, &u->active_a2) != LV_OK ||
        upd_binding_copy(cfg->active_kernel_auth, &u->active_kernel_auth) != LV_OK ||
        upd_anchor_copy(cfg->operator_anchor, &u->operator_anchor) != LV_OK) {
        upd_service_destroy(u, 1); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    }
    lvmps_diag_clear(&ld);
    err = lvmps_trust_anchor_validate(&u->operator_anchor, &ld);
    if (err != LV_OK) {
        if (diag != NULL) *diag = ld;
        upd_service_destroy(u, 1); return err;
    }
    lvmps_diag_clear(&ld);
    err = lvmps_git_is_repo(u->kernel_repo_path, &is_repo, &ld);
    if (err != LV_OK || !is_repo) {
        upd_service_destroy(u, 1);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_NOT_READY);
    }
    err = upd_choose_kernel_ref(u, diag);
    if (err != LV_OK) { upd_service_destroy(u, 1); return err; }
    memset(&view, 0, sizeof(view));
    err = upd_git_snapshot(u, &view, diag);
    if (err != LV_OK) { upd_state_view_free(&view); upd_service_destroy(u, 1); return err; }
    u->gens = view.gens; u->gen_count = view.count; u->gen_cap = view.count;
    u->active_generation = view.active_generation;
    u->next_attempt_id = 1u;
    /* Recover the next free store revision per generation so a reopened service
     * never rewrites an immutable earlier revision. */
    for (i = 0u; i < u->gen_count; ++i) {
        uint32_t rev;
        for (rev = 0u; rev < 1000u; ++rev) {
            uint8_t *gbuf = NULL; size_t glen = 0u; lv_err gerr;
            gerr = upd_store_read_rev(u, LVMPS_UPDATE_GEN_NS, u->gens[i].pub.generation,
                                      rev, &gbuf, &glen, diag);
            free(gbuf);
            if (gerr == LV_E_STALE_HANDLE) break;
            if (gerr != LV_OK) { upd_service_destroy(u, 1); return gerr; }
            u->gens[i].persisted_rev = rev + 1u;
        }
    }
    view.gens = NULL; view.count = 0u; upd_state_view_free(&view);
    err = upd_load_attempts(u, diag);
    if (err != LV_OK) { upd_service_destroy(u, 1); return err; }
    *out = u;
    upd_diag_ok(diag, NULL);
    return LV_OK;
}

lv_err lvmps_update_close(lv_update *u, lv_diag *diag)
{
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL) return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    (void)pthread_mutex_lock(&u->lock);
    (void)pthread_mutex_unlock(&u->lock);
    upd_service_destroy(u, 1);
    upd_diag_ok(diag, NULL);
    return LV_OK;
}

lv_err lvmps_update_status(const lv_update *cupdate, lv_update_attempt *out,
                           lv_diag *diag)
{
    lv_update *u = (lv_update *)cupdate;
    uint32_t i; upd_attempt *latest = NULL;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || out == NULL) return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    (void)pthread_mutex_lock(&u->lock);
    for (i = 0u; i < u->attempt_count; ++i) {
        if (latest == NULL || u->attempts[i].pub.attempt_id > latest->pub.attempt_id) latest = &u->attempts[i];
    }
    if (latest == NULL) {
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->state = (uint32_t)LV_UPDATE_IDLE; out->last_error = LV_OK;
        (void)pthread_mutex_unlock(&u->lock);
        upd_diag_ok(diag, NULL); return LV_OK;
    }
    if (latest->pub.state == (uint32_t)LV_UPDATE_COMMITTING) {
        lv_diag fd; lvmps_diag_clear(&fd);
        (void)upd_finalize_committing(u, latest, &fd);
    }
    out->struct_size = (uint32_t)sizeof(*out);
    *out = latest->pub;
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL);
    return LV_OK;
}

lv_err lvmps_update_list_generations(const lv_update *cupdate,
                                     lv_update_generation *out, uint32_t cap,
                                     uint32_t *out_count, lv_diag *diag)
{
    lv_update *u = (lv_update *)cupdate;
    uint32_t i;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    *out_count = u->gen_count;
    for (i = 0u; i < u->gen_count && i < cap; ++i) {
        out[i] = u->gens[i].pub;
        out[i].struct_size = (uint32_t)sizeof(out[i]);
    }
    (void)pthread_mutex_unlock(&u->lock);
    if (cap < u->gen_count) {
        return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY);
    }
    upd_diag_ok(diag, NULL); return LV_OK;
}

lv_err lvmps_update_get_active_generation(const lv_update *cupdate,
                                          lv_update_generation *out,
                                          lv_diag *diag)
{
    lv_update *u = (lv_update *)cupdate;
    upd_gen *g;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || out == NULL) return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    (void)pthread_mutex_lock(&u->lock);
    g = upd_find_gen(u, u->active_generation);
    if (g == NULL) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN);
    }
    *out = g->pub; out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL); return LV_OK;
}

lv_err lvmps_update_get_evidence(const lv_update *cupdate, uint64_t attempt_id,
                                 lv_update_evidence *out, lv_diag *diag)
{
    lv_update *u = (lv_update *)cupdate;
    upd_attempt *a; lv_err err;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || out == NULL) return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    (void)pthread_mutex_lock(&u->lock);
    a = upd_find_attempt(u, attempt_id);
    if (a == NULL) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN);
    }
    err = upd_build_attempt_evidence(u, a, out);
    (void)pthread_mutex_unlock(&u->lock);
    if (err != LV_OK) return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ARGS);
    upd_diag_ok(diag, NULL); return LV_OK;
}
