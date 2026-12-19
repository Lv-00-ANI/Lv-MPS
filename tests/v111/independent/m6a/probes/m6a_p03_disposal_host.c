/* M6a-P03 independent disposal-host probe: binding states, explicit default,
 * plugin validation, hold/release, lock-free callback, bounded retries,
 * response deadlines, fallback + follow-up fact + audit, no allow/delete. */
#include "m6a_fixture.h"
#include "m6a_model.h"
#include "m6a_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P3_PROVIDER_ID "probe.provider.host"
#define P3_PROVIDER_HASH UINT64_C(0) /* set at runtime */

typedef struct RGH {
    int holds;
    int releases;
    uint64_t next_id;
} RGH;

static lv_err rg_hold(void *ctx, const lv_retire_hold *spec, lv_retire_hold *out,
                      lv_diag *diag) {
    RGH *r = (RGH *)ctx;
    (void)diag;
    if (spec == NULL || out == NULL || spec->target.kind !=
        (uint32_t)LV_RETIRE_TARGET_DISPOSAL_PROVIDER || spec->count == 0u) {
        return LV_E_INTERNAL;
    }
    r->holds++;
    r->next_id++;
    out->struct_size = (uint32_t)sizeof(*out);
    out->hold_id = r->next_id;
    return LV_OK;
}
static lv_err rg_release(void *ctx, uint64_t hold_id, lv_diag *diag) {
    RGH *r = (RGH *)ctx;
    (void)hold_id;
    (void)diag;
    r->releases++;
    return LV_OK;
}

typedef struct HP {
    const lv_faults_ops *fops;
    lv_faults *faults;
    const lv_disposal_host_ops *hops;
    lv_disposal_host *host;
    lv_mono_time *now;
    uint64_t fault_id;
    int calls;
    int mode; /* 0 handled, 1 failed, 2 retryable, 3 deferred, 4 handled bad action */
    int use_ext;
    int reentrant;
    int reentrant_rejected;
    int fact_seen;
    int containment_seen;
    int action_seen;
    uint64_t advance_ns;
    int evict_first;
    uint64_t first_hold_out_before;
} HP;

typedef struct HR {
    HP *hp;
    lv_disposal_ops v1;
    lv_disposal_ops v1_badver;
    lv_disposal_ops v1_badcat;
    lv_disposal_ext_ops ext;
    int unavailable;
    int badver;
    int badcat;
    int forces_ext;
} HR;

static lv_err hp_v1_dispose(void *ctx, const lv_disposal_request *req,
                            lv_disposal_result *out);
static lv_err hp_ext_dispose(void *ctx, const lv_disposal_ext_request *req,
                              lv_disposal_ext_result *out);

static int hr_use_ext(HR *hr);

static lv_err hr_resolve(void *ctx, const lv_binding_record *binding,
                         const lv_disposal_ops **out_v1,
                         const lv_disposal_ext_ops **out_ext,
                         uint64_t *out_load_id, lv_cell_id *out_cell, lv_diag *diag) {
    HR *hr = (HR *)ctx;
    (void)binding;
    (void)diag;
    *out_v1 = NULL;
    *out_ext = NULL;
    *out_load_id = 0u;
    memset(out_cell, 0, sizeof(*out_cell));
    if (hr->unavailable != 0) {
        return LV_E_NOT_READY;
    }
    hr->v1.ctx = hr->hp;
    hr->v1_badver.ctx = hr->hp;
    hr->v1_badcat.ctx = hr->hp;
    hr->ext.ctx = hr->hp;
    if (hr_use_ext(hr)) {
        *out_ext = &hr->ext;
    } else if (hr->badver != 0) {
        *out_v1 = &hr->v1_badver;
    } else if (hr->badcat != 0) {
        *out_v1 = &hr->v1_badcat;
    } else {
        *out_v1 = &hr->v1;
    }
    *out_load_id = UINT64_C(0x1c04d);
    *out_cell = m6a_cell(1u, 200u, 1u);
    return LV_OK;
}

static int hr_use_ext(HR *hr) {
    return hr->forces_ext != 0 || (hr->hp != NULL && hr->hp->use_ext != 0);
}

static void hp_common(HP *hp, uint64_t fault_id) {
    lv_fault_fact f;
    lv_diag d;
    memset(&f, 0, sizeof(f));
    memset(&d, 0, sizeof(d));
    hp->first_hold_out_before = 0u;
    if (hp->fops != NULL && hp->faults != NULL &&
        hp->fops->find_fact(hp->faults, fault_id, &f, &d) == LV_OK) {
        hp->fact_seen = 1;
        if (f.default_action != 0u || f.fault_id == fault_id) {
            hp->containment_seen = 1;
        }
    }
    if (hp->advance_ns != 0u && hp->now != NULL) {
        hp->now->ns += hp->advance_ns;
    }
    if (hp->reentrant != 0 && hp->hops != NULL && hp->host != NULL) {
        lv_disposal_host_request rq;
        lv_disposal_host_result rr;
        lv_diag rd;
        memset(&rq, 0, sizeof(rq));
        memset(&rr, 0, sizeof(rr));
        memset(&rd, 0, sizeof(rd));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = fault_id;
        if (hp->hops->handle(hp->host, &rq, &rr, &rd) != LV_OK &&
            rd.detail != NULL && strcmp(rd.detail, LVMPS_DISPOSAL_HOST_DETAIL_REENTRANT) == 0) {
            hp->reentrant_rejected = 1;
        }
    }
}

static lv_err hp_v1_dispose(void *ctx, const lv_disposal_request *req,
                            lv_disposal_result *out) {
    HP *hp = (HP *)ctx;
    hp->calls++;
    memset(out, 0, sizeof(*out));
    hp_common(hp, req->fault_ref);
    if (hp->mode == 1) {
        out->status = LV_E_INTERNAL;
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->flags = 0u;
    } else if (hp->mode == 2) {
        out->status = LV_E_NOT_READY;
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->flags = (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE;
    } else if (hp->mode == 3) {
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_DISPOSAL_DEFERRED;
        out->flags = 0u;
    } else {
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->flags = 0u;
    }
    out->reason = 0;
    return out->status;
}

static lv_err hp_ext_dispose(void *ctx, const lv_disposal_ext_request *req,
                              lv_disposal_ext_result *out) {
    HP *hp = (HP *)ctx;
    hp->calls++;
    memset(out, 0, sizeof(*out));
    hp->containment_seen = req->default_containment_applied == 1u ? 1 : hp->containment_seen;
    hp_common(hp, req->fault_id);
    if (hp->mode == 1) {
        out->status = LV_E_INTERNAL;
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->action = 0u;
    } else if (hp->mode == 2) {
        out->status = LV_E_NOT_READY;
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->action = 0u;
        out->flags = (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE;
    } else if (hp->mode == 3) {
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_DISPOSAL_DEFERRED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_PENDING;
    } else if (hp->mode == 4) {
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_BLOCK;
    } else {
        out->status = LV_OK;
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = hp->action_seen != 0 ? (uint32_t)hp->action_seen
                                          : (uint32_t)LVMPS_DISPOSAL_ACTION_ISOLATE;
    }
    out->reason = 0;
    return out->status;
}

static lv_binding_key p3_cell_key(lv_cell_id subject, lv_cell_id domain) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    k.realm = subject.realm;
    k.domain = domain.instance;
    k.cell = subject;
    return k;
}

static lv_err p3_put(m6a_fx *fx, const lv_binding_key *key, uint32_t disposal_kind,
                     uint32_t authority, uint32_t flags, uint64_t provider_hash,
                     uint32_t version, uint32_t path_class, uint64_t gen,
                     uint64_t expires, lv_binding_record *out, lv_diag *diag) {
    const lv_store_ops *so = lvmps_store_ops_v1();
    lv_binding_record rec;
    lv_store_write_result wres;
    lv_err err;
    memset(&rec, 0, sizeof(rec));
    memset(&wres, 0, sizeof(wres));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.flags = flags;
    rec.key = *key;
    rec.record_generation = gen;
    rec.issued_at_ns = fx->now.ns;
    rec.expires_at_ns = expires;
    rec.boot_generation = fx->now.boot_generation;
    rec.u.disposal.disposal_kind = disposal_kind;
    rec.u.disposal.authority = authority;
    rec.u.disposal.provider_path_class = path_class;
    if (disposal_kind == (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        rec.u.disposal.provider_api_version = LVMPS_DISPOSAL_API_VERSION;
        rec.u.disposal.provider_version = version;
        rec.u.disposal.provider_id_hash = provider_hash;
    }
    rec.u.disposal.issuer_id_hash = UINT64_C(0x697373756572);
    wres.struct_size = (uint32_t)sizeof(wres);
    err = so->put_binding(fx->store, &rec, (uint32_t)LV_AT3_REPO_COMMIT, &wres, diag);
    if (out != NULL) *out = rec;
    return err;
}

static void p3_handle(m6a_fx *fx, uint64_t fault_id, lv_disposal_host_result *r,
                      lv_err *out_err, lv_diag *diag) {
    lv_disposal_host_request rq;
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.fault_id = fault_id;
    memset(r, 0, sizeof(*r));
    *out_err = fx->host == NULL ? LV_E_NOT_READY
                                : lvmps_disposal_host_ops_v1()->handle(fx->host, &rq, r, diag);
}

static uint64_t p3_put_fact(m6a_fx *fx, lv_cell_id subject, lv_cell_id domain,
                            uint32_t phase, uint32_t flags, uint32_t category,
                            uint64_t comp_hash, uint32_t comp_version,
                            lv_fault_fact *out) {
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_fault_fact f;
    lv_diag d;
    lv_err err;
    memset(&f, 0, sizeof(f));
    memset(&d, 0, sizeof(d));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    f.flags = flags;
    f.mode = (uint32_t)LV_MODE_RESTRICTED;
    f.phase = phase;
    f.reason = (lv_reason)LV_REASON_AUTH_DENIED;
    f.category = category;
    f.effect_state = phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                          ? (uint32_t)LV_FAULT_EFFECT_NO
                      : phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                          ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                          : (uint32_t)LV_FAULT_EFFECT_OCCURRED;
    f.default_action = m6a_default_action_oracle(category, f.mode, phase);
    f.subject = subject;
    f.domain = domain;
    f.component_id_hash = comp_hash;
    f.component_version = comp_version;
    f.detail = "p3.fault";
    err = fo->emit(fx->faults, &f, out, &d);
    return err == LV_OK ? out->fault_id : 0u;
}

static int p3_audit_has(m6a_fx *fx, uint64_t fault_id, uint32_t kind) {
    lv_fault_audit_record a[64];
    uint32_t n = 0u;
    lv_diag d;
    memset(a, 0, sizeof(a));
    memset(&d, 0, sizeof(d));
    if (lvmps_faults_ops_v1()->list_audit(fx->faults, fault_id, a, 64u, &n, &d) != LV_OK && n == 0u) {
        return 0;
    }
    for (uint32_t i = 0; i < n && i < 64u; i++) {
        if (a[i].kind == kind) return 1;
    }
    return 0;
}

int main(void) {
    m6a_ctx ctx;
    m6a_fx fx;
    const lv_disposal_host_ops *ho = lvmps_disposal_host_ops_v1();
    const lv_faults_ops *fo = lvmps_faults_ops_v1();
    lv_err err;
    lv_diag diag;
    lv_cell_id dom_cell;
    RGH rgh;
    lv_retire_guard_ops rgops;
    HR hr;
    HP hp;
    uint64_t phash;
    uint64_t fid = 0u;
    uint64_t before_count = 0u;
    char detail400[400];

    m6a_init(&ctx, "M6a-P03", getenv("M6A_BACKEND") != NULL ? getenv("M6A_BACKEND") : "real-abi");
    if (ho == NULL || ho->open == NULL || fo == NULL || fo->open == NULL) {
        m6a_blocked(&ctx, "host.ops.available", "ops symbol missing");
        return m6a_finish(&ctx);
    }
    if (m6a_fx_init(&fx, "p03") != 0) {
        m6a_blocked(&ctx, "fixture.init", "init failed");
        return m6a_finish(&ctx);
    }
    err = m6a_store_open(&fx, (uint32_t)LV_AT3_REPO_COMMIT);
    if (err != LV_OK) {
        m6a_blocked(&ctx, "fixture.store", "store open failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    if (m6a_faults_open(&fx, 1, 256u, 2048u, 128u, 16u, 2u, (uint32_t)LV_AT2_MULTI_FILE) != LV_OK) {
        m6a_blocked(&ctx, "fixture.faults", "faults open failed");
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    phash = m6a_fnv1a64(P3_PROVIDER_ID, strlen(P3_PROVIDER_ID));
    memset(&rgh, 0, sizeof(rgh));
    memset(&rgops, 0, sizeof(rgops));
    rgops.api_version = LVMPS_RETIRE_API_VERSION;
    rgops.struct_size = (uint32_t)sizeof(rgops);
    rgops.ctx = &rgh;
    rgops.hold = rg_hold;
    rgops.release = rg_release;
    memset(&hr, 0, sizeof(hr));
    memset(&hp, 0, sizeof(hp));
    hp.fops = fo;
    hp.faults = fx.faults;
    hp.now = &fx.now;
    hp.mode = 0;
    hr.hp = &hp;
    hr.v1.api_version = LVMPS_DISPOSAL_API_VERSION;
    hr.v1.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    hr.v1.version = 7u;
    hr.v1.plugin_id = P3_PROVIDER_ID;
    hr.v1.plugin_id_hash = phash;
    hr.v1.categories = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    hr.v1.max_retries = 2u;
    hr.v1.dispose = hp_v1_dispose;
    hr.v1_badver = hr.v1;
    hr.v1_badver.version = 99u;
    hr.v1_badcat = hr.v1;
    hr.v1_badcat.categories = (uint32_t)LV_FAULT_CAT_CHECK_REJECT;
    hr.ext.api_version = LVMPS_DISPOSAL_EXT_API_VERSION;
    hr.ext.struct_size = (uint32_t)sizeof(hr.ext);
    hr.ext.version = 7u;
    hr.ext.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    hr.ext.categories = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    hr.ext.max_retries = 2u;
    hr.ext.plugin_id = P3_PROVIDER_ID;
    hr.ext.plugin_id_hash = phash;
    hr.ext.dispose_ext = hp_ext_dispose;
    err = m6a_host_open(&fx, hr_resolve, &hr, &rgops, 100000u, 8u, 3u);
    if (err != LV_OK) {
        m6a_blocked(&ctx, "fixture.host", "host open failed err=%u", (unsigned)err);
        m6a_fx_destroy(&fx);
        return m6a_finish(&ctx);
    }
    hp.hops = ho;
    hp.host = fx.host;
    dom_cell = m6a_cell(1u, 300u, 1u);

    /* ---- unknown fault id and ABSENT binding ---- */
    {
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, 999999u, &r, &err, &d);
        m6a_check(&ctx, "host.unknown_fault_rejected_before_plugin",
                  err == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
                      d.detail != NULL && strcmp(d.detail, LVMPS_DISPOSAL_HOST_DETAIL_FAULT_UNKNOWN) == 0 &&
                      hp.calls == 0 && r.original_blocked == 1u,
                  "err=%u detail=%s calls=%d", (unsigned)err, d.detail != NULL ? d.detail : "NULL",
                  hp.calls);
    }
    {
        lv_cell_id subj = m6a_cell(1u, 301u, 1u);
        lv_disposal_host_result r;
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        memset(&diag, 0, sizeof(diag));
        p3_handle(&fx, fid, &r, &err, &diag);
        m6a_check(&ctx, "host.absent_binding_default_recorded",
                  fid != 0u && err == LV_OK && r.default_applied == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FALLBACK_DEFAULT) == 0u &&
                      r.followup_fault_id == 0u && r.attempts == 0u && hp.calls == 0 &&
                      r.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                      r.actual_action == r.default_action && r.original_blocked == 1u &&
                      r.binding_state == (uint32_t)LV_BINDING_STATE_ABSENT,
                  "err=%u flags=%x default=%u actual=%u calls=%d followup=%llu state=%u", (unsigned)err,
                  r.flags, r.default_action, r.actual_action, hp.calls,
                  (unsigned long long)r.followup_fault_id, r.binding_state);
        {
            lv_binding_validation bv;
            lv_binding_record brec;
            lv_diag bd;
            memset(&bv, 0, sizeof(bv));
            memset(&brec, 0, sizeof(brec));
            memset(&bd, 0, sizeof(bd));
            err = ho->get_binding(fx.host, fid, &fx.now, &bv, &brec, &bd);
            m6a_check(&ctx, "host.get_binding_absent_distinct",
                      err == LV_E_NOT_READY && bv.state == (uint32_t)LV_BINDING_STATE_ABSENT,
                      "err=%u state=%u detail=%s", (unsigned)err, bv.state,
                      bd.detail != NULL ? bd.detail : "NULL");
        }
        m6a_check(&ctx, "host.absent_default_audited",
                  p3_audit_has(&fx, fid, (uint32_t)LV_FAULT_AUDIT_DEFAULT_DISPOSITION),
                  "DEFAULT_DISPOSITION audit missing");
    }

    /* ---- explicit kernel default binding ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 302u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, 0u, 0u, 0u, 1u, 0u, &rec, &d);
        m6a_check(&ctx, "host.explicit_default_binding_put", err == LV_OK,
                  "err=%u detail=%s", (unsigned)err, d.detail != NULL ? d.detail : "NULL");
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.explicit_default_is_not_absent",
                  err == LV_OK && r.default_applied == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT) == 0u &&
                      r.binding_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                      r.binding_kind == (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT &&
                      r.followup_fault_id == 0u && r.attempts == 0u && hp.calls == 0,
                  "err=%u flags=%x state=%u kind=%u calls=%d", (unsigned)err, r.flags,
                  r.binding_state, r.binding_kind, hp.calls);
    }

    /* ---- binding resolution order: DOMAIN used when CELL absent; CELL overrides DOMAIN ---- */
    {
        lv_cell_id dom2 = m6a_cell(1u, 320u, 1u);
        lv_cell_id subj_a = m6a_cell(1u, 321u, 1u);
        lv_cell_id subj_b = m6a_cell(1u, 322u, 1u);
        lv_binding_key dkey;
        lv_binding_key ckey;
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        uint64_t fida;
        uint64_t fidb;
        memset(&dkey, 0, sizeof(dkey));
        dkey.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        dkey.realm = dom2.realm;
        dkey.domain = dom2.instance;
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &dkey, (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, 0u, 0u, 0u, 1u, 0u,
                     &rec, &d);
        m6a_check(&ctx, "host.domain_binding_put", err == LV_OK, "err=%u detail=%s",
                  (unsigned)err, d.detail != NULL ? d.detail : "NULL");
        fida = p3_put_fact(&fx, subj_a, dom2, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                           (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        hp.calls = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fida, &r, &err, &d);
        m6a_check(&ctx, "host.domain_scope_resolved_when_cell_absent",
                  err == LV_OK && r.default_applied == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT) == 0u &&
                      r.binding_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                      r.binding_kind == (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT &&
                      r.attempts == 0u && hp.calls == 0,
                  "err=%u flags=%x state=%u kind=%u calls=%d detail=%s", (unsigned)err, r.flags,
                  r.binding_state, r.binding_kind, hp.calls,
                  d.detail != NULL ? d.detail : "NULL");
        ckey = p3_cell_key(subj_b, dom2);
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &ckey, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        fidb = p3_put_fact(&fx, subj_b, dom2, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                           (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 0;
        hp.advance_ns = 0u;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fidb, &r, &err, &d);
        m6a_check(&ctx, "host.cell_plugin_binding_takes_precedence_over_domain_default",
                  err == LV_OK && hp.calls == 1 && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                      r.original_blocked == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT) == 0u,
                  "err=%u calls=%d outcome=%u flags=%x detail=%s", (unsigned)err, hp.calls,
                  r.outcome, r.flags, d.detail != NULL ? d.detail : "NULL");
        (void)dkey;
    }
    /* ---- EXPIRED and REVOKED binding -> default, no plugin, no followup ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 303u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, fx.now.ns - 1u, &rec, &d);
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        hp.calls = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.expired_binding_default_no_plugin",
                  err == LV_OK && r.default_applied == 1u && hp.calls == 0 &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_EXPIRED) != 0u &&
                      r.binding_state == (uint32_t)LV_BINDING_STATE_EXPIRED &&
                      r.followup_fault_id == 0u && r.attempts == 0u,
                  "err=%u flags=%x state=%u calls=%d followup=%llu", (unsigned)err, r.flags,
                  r.binding_state, hp.calls, (unsigned long long)r.followup_fault_id);
    }
    {
        lv_cell_id subj = m6a_cell(1u, 304u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                     (uint32_t)LV_BINDING_FLAG_REVOKED, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        hp.calls = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.revoked_binding_default_no_plugin",
                  err == LV_OK && r.default_applied == 1u && hp.calls == 0 &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_REVOKED) != 0u &&
                      r.binding_state == (uint32_t)LV_BINDING_STATE_REVOKED &&
                      r.followup_fault_id == 0u && r.attempts == 0u,
                  "err=%u flags=%x state=%u calls=%d followup=%llu", (unsigned)err, r.flags,
                  r.binding_state, hp.calls, (unsigned long long)r.followup_fault_id);
    }

    /* ---- PLUGIN binding, v1 HANDLED: invocation order, hold, audit, still blocked ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 305u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        lv_fault_fact before;
        lv_fault_fact after;
        int holds0 = rgh.holds;
        int releases0 = rgh.releases;
        memset(&d, 0, sizeof(d));
        err = p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        m6a_check(&ctx, "host.plugin_binding_put", err == LV_OK, "err=%u detail=%s",
                  (unsigned)err, d.detail != NULL ? d.detail : "NULL");
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &before);
        hp.fault_id = fid;
        hp.calls = 0;
        hp.fact_seen = 0;
        hp.mode = 0;
        hp.advance_ns = 0u;
        hp.use_ext = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        memset(&after, 0, sizeof(after));
        (void)fo->find_fact(fx.faults, fid, &after, &d);
        m6a_check(&ctx, "host.plugin_handled_original_still_blocked",
                  err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                      r.original_blocked == 1u && r.default_applied == 0u &&
                      r.fallback_used == 0u && r.timed_out == 0u && r.attempts == 1u &&
                      hp.calls == 1 && r.provider_id_hash == phash && r.provider_version == 7u &&
                      r.provider_path == (uint32_t)LV_DISPOSAL_SLOW &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED) == 0u &&
                      r.actual_action == r.default_action &&
                      r.followup_fault_id == 0u &&
                      before.fault_id == after.fault_id && before.category == after.category &&
                      before.phase == after.phase && before.default_action == after.default_action &&
                      before.flags == after.flags,
                  "err=%u outcome=%u flags=%x blocked=%u attempts=%u calls=%d detail=%s", (unsigned)err,
                  r.outcome, r.flags, r.original_blocked, r.attempts, hp.calls,
                  d.detail != NULL ? d.detail : "NULL");
        m6a_check(&ctx, "host.fact_recorded_before_plugin_and_hold_taken_released",
                  hp.fact_seen == 1 && rgh.holds == holds0 + 1 && rgh.releases == releases0 + 1,
                  "fact_seen=%d holds=%d->%d releases=%d->%d", hp.fact_seen, holds0, rgh.holds,
                  releases0, rgh.releases);
        m6a_check(&ctx, "host.plugin_audit_trail_append_only",
                  p3_audit_has(&fx, fid, (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT) &&
                      p3_audit_has(&fx, fid, (uint32_t)LV_FAULT_AUDIT_PLUGIN_RESULT),
                  "plugin attempt/result audit missing");
    }

    /* ---- v1 FAILED (non-retryable) -> fallback + related fact + audit ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 306u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        lv_fault_fact before;
        lv_fault_fact after;
        lv_fault_fact fu;
        lv_diag fd;
        memset(&d, 0, sizeof(d));
        (void)p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &before);
        hp.calls = 0;
        hp.mode = 1;
        hp.use_ext = 0;
        hp.advance_ns = 0u;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        memset(&after, 0, sizeof(after));
        memset(&fd, 0, sizeof(fd));
        (void)fo->find_fact(fx.faults, fid, &after, &fd);
        memset(&fu, 0, sizeof(fu));
        if (r.followup_fault_id != 0u) {
            memset(&fd, 0, sizeof(fd));
            (void)fo->find_fact(fx.faults, r.followup_fault_id, &fu, &fd);
        }
        m6a_check(&ctx, "host.plugin_failure_falls_back_default",
                  err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                      d.detail != NULL && strcmp(d.detail, LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_FAILED) == 0 &&
                      r.fallback_used == 1u && r.default_applied == 1u &&
                      r.original_blocked == 1u && r.attempts == 1u && hp.calls == 1 &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FALLBACK_DEFAULT) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED) != 0u &&
                      r.actual_action == r.default_action,
                  "err=%u detail=%s flags=%x fallback=%u attempts=%u", (unsigned)err,
                  d.detail != NULL ? d.detail : "NULL", r.flags, r.fallback_used, r.attempts);
        m6a_check(&ctx, "host.followup_fact_fields_and_link",
                  r.followup_fault_id != 0u && fu.fault_id == r.followup_fault_id &&
                      fu.category == (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED &&
                      fu.related_fault_id == fid && fu.fallback_used == 1u &&
                      fu.phase == before.phase && fu.effect_state == before.effect_state &&
                      fu.default_action == m6a_default_action_oracle(fu.category, fu.mode, fu.phase) &&
                      fu.actual_action == fu.default_action &&
                      (fu.flags & (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED) != 0u &&
                      fu.disposition_plugin_id_hash == phash &&
                      fu.disposition_plugin_version == 7u,
                  "followup=%llu related=%llu cat=%x fallback=%u phase=%u eff=%u default=%u actual=%u",
                  (unsigned long long)r.followup_fault_id, (unsigned long long)fu.related_fault_id,
                  fu.category, fu.fallback_used, fu.phase, fu.effect_state, fu.default_action,
                  fu.actual_action);
        m6a_check(&ctx, "host.failure_original_fact_unchanged",
                  after.fault_id == before.fault_id && after.category == before.category &&
                      after.phase == before.phase && after.default_action == before.default_action &&
                      after.flags == before.flags && after.actual_action == before.actual_action,
                  "original fact changed");
        m6a_check(&ctx, "host.failure_audit_default_fallback",
                  p3_audit_has(&fx, fid, (uint32_t)LV_FAULT_AUDIT_PLUGIN_FAILED) &&
                      p3_audit_has(&fx, fid, (uint32_t)LV_FAULT_AUDIT_FALLBACK_DEFAULT),
                  "PLUGIN_FAILED/FALLBACK_DEFAULT audit missing");
    }

    /* ---- bounded retry: provider max_retries=2, host cap=3, request 0 -> 3 attempts ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 307u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        (void)p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        hp.calls = 0;
        hp.mode = 2;
        hp.use_ext = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.bounded_retry_capped_at_provider_plus_one",
                  hp.calls == 3 && r.attempts == 3u && r.fallback_used == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_RETRY_EXHAUSTED) != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED) != 0u,
                  "calls=%d attempts=%u flags=%x err=%u detail=%s", hp.calls, r.attempts, r.flags,
                  (unsigned)err, d.detail != NULL ? d.detail : "NULL");
    }
    {
        lv_disposal_host_request rq;
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 2;
        hp.use_ext = 0;
        memset(&rq, 0, sizeof(rq));
        memset(&r, 0, sizeof(r));
        memset(&d, 0, sizeof(d));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = fid;
        rq.max_attempts = 1u;
        err = ho->handle(fx.host, &rq, &r, &d);
        m6a_check(&ctx, "host.request_max_attempts_one_limits_retry",
                  hp.calls == 1 && r.attempts == 1u,
                  "calls=%d attempts=%u err=%u", hp.calls, r.attempts, (unsigned)err);
    }

    /* ---- expired deadline: zero plugin calls, timeout fallback, follow-up fact ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 308u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_request rq;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&d, 0, sizeof(d));
        (void)p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_EFFECTIVE, 0u,
                          (uint32_t)LV_FAULT_CAT_BYPASS, 0u, 0u, &(lv_fault_fact){0});
        /* provider categories must overlap: use CONSTRAINT fact for this binding instead */
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 0;
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        memset(&rq, 0, sizeof(rq));
        memset(&r, 0, sizeof(r));
        memset(&d, 0, sizeof(d));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = fid;
        rq.deadline = fx.now;
        err = ho->handle(fx.host, &rq, &r, &d);
        m6a_check(&ctx, "host.deadline_now_ge_deadline_no_plugin",
                  hp.calls == 0 && r.timed_out == 1u && r.fallback_used == 1u &&
                      r.original_blocked == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_TIMEOUT) != 0u &&
                      r.followup_fault_id != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED) != 0u,
                  "calls=%d err=%u timedout=%u fallback=%u followup=%llu flags=%x detail=%s",
                  hp.calls, (unsigned)err, r.timed_out, r.fallback_used,
                  (unsigned long long)r.followup_fault_id, r.flags,
                  d.detail != NULL ? d.detail : "NULL");
    }
    /* ---- over-deadline return from plugin is treated as timeout fallback ---- */
    {
        lv_disposal_host_request rq;
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 0;
        hp.advance_ns = 5000u;
        memset(&rq, 0, sizeof(rq));
        memset(&r, 0, sizeof(r));
        memset(&d, 0, sizeof(d));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = fid;
        rq.deadline.ns = fx.now.ns + 2000u;
        rq.deadline.boot_generation = fx.now.boot_generation;
        err = ho->handle(fx.host, &rq, &r, &d);
        hp.advance_ns = 0u;
        m6a_check(&ctx, "host.plugin_over_deadline_return_falls_back",
                  hp.calls == 1 && r.timed_out == 1u && r.fallback_used == 1u &&
                      r.attempts == 1u && r.original_blocked == 1u && r.followup_fault_id != 0u,
                  "calls=%d err=%u timedout=%u fallback=%u attempts=%u flags=%x detail=%s",
                  hp.calls, (unsigned)err, r.timed_out, r.fallback_used, r.attempts, r.flags,
                  d.detail != NULL ? d.detail : "NULL");
    }

    /* ---- ext provider: HANDLED with allowed action; forbidden action falls back ---- */
    {
        lv_cell_id subj = m6a_cell(1u, 309u, 1u);
        lv_binding_key key = p3_cell_key(subj, dom_cell);
        lv_binding_record rec;
        lv_disposal_host_result r;
        lv_diag d;
        memset(&rec, 0, sizeof(rec));
        memset(&d, 0, sizeof(d));
        (void)p3_put(&fx, &key, (uint32_t)LV_BINDING_DISPOSAL_PLUGIN,
                     (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u, phash, 7u,
                     (uint32_t)LV_DISPOSAL_SLOW, 1u, 0u, &rec, &d);
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 1;
        hp.containment_seen = 0;
        hp.action_seen = 0; /* default ISOLATE */
        fid = p3_put_fact(&fx, subj, dom_cell, (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                          (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &(lv_fault_fact){0});
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.ext_handled_allowed_action_isolate",
                  err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                      hp.calls == 1 && r.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                      r.actual_action == (uint32_t)LV_FAULT_ACTION_ISOLATE &&
                      r.actual_action != r.default_action && r.original_blocked == 1u &&
                      hp.containment_seen == 1 && r.attempts == 1u,
                  "err=%u outcome=%u default=%u actual=%u containment=%d detail=%s", (unsigned)err,
                  r.outcome, r.default_action, r.actual_action, hp.containment_seen,
                  d.detail != NULL ? d.detail : "NULL");
    }
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 4; /* ext returns forbidden BLOCK action */
        hp.use_ext = 1;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.ext_forbidden_action_falls_back",
                  hp.calls == 1 && r.fallback_used == 1u && r.original_blocked == 1u &&
                      r.followup_fault_id != 0u && r.actual_action == r.default_action &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED) != 0u,
                  "calls=%d err=%u fallback=%u followup=%llu actual=%u default=%u flags=%x detail=%s",
                  hp.calls, (unsigned)err, r.fallback_used, (unsigned long long)r.followup_fault_id,
                  r.actual_action, r.default_action, r.flags,
                  d.detail != NULL ? d.detail : "NULL");
    }
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 3; /* DEFERRED */
        hp.use_ext = 1;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        m6a_check(&ctx, "host.ext_deferred_is_not_done_not_retried",
                  err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_DEFERRED &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_DEFERRED) != 0u &&
                      r.original_blocked == 1u && hp.calls == 1 && r.attempts == 1u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED) == 0u,
                  "err=%u outcome=%u flags=%x calls=%d detail=%s", (unsigned)err, r.outcome,
                  r.flags, hp.calls, d.detail != NULL ? d.detail : "NULL");
    }

    /* ---- provider identity mismatch / categories mismatch / unavailable ---- */
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 0;
        hr.badver = 1;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        hr.badver = 0;
        m6a_check(&ctx, "host.provider_version_mismatch_falls_back",
                  hp.calls == 0 && r.fallback_used == 1u && r.original_blocked == 1u &&
                      r.followup_fault_id != 0u && r.actual_action == r.default_action &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_MISMATCH) != 0u &&
                      d.detail != NULL && strcmp(d.detail, LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_MISMATCH) == 0,
                  "calls=%d err=%u fallback=%u flags=%x detail=%s", hp.calls, (unsigned)err,
                  r.fallback_used, r.flags, d.detail != NULL ? d.detail : "NULL");
    }
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.use_ext = 0;
        hr.badcat = 1;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        hr.badcat = 0;
        m6a_check(&ctx, "host.provider_category_mismatch_falls_back",
                  hp.calls == 0 && r.fallback_used == 1u && r.followup_fault_id != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_MISMATCH) != 0u,
                  "calls=%d err=%u flags=%x detail=%s", hp.calls, (unsigned)err, r.flags,
                  d.detail != NULL ? d.detail : "NULL");
    }
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hr.unavailable = 1;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        hr.unavailable = 0;
        m6a_check(&ctx, "host.provider_unavailable_falls_back_with_followup",
                  hp.calls == 0 && r.fallback_used == 1u && r.original_blocked == 1u &&
                      r.followup_fault_id != 0u &&
                      (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_UNAVAILABLE) != 0u &&
                      d.detail != NULL && strcmp(d.detail, LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE) == 0,
                  "calls=%d err=%u flags=%x detail=%s", hp.calls, (unsigned)err, r.flags,
                  d.detail != NULL ? d.detail : "NULL");
    }

    /* ---- reentrant host call from the provider is rejected, outer still blocked ---- */
    {
        lv_disposal_host_result r;
        lv_diag d;
        hp.calls = 0;
        hp.mode = 0;
        hp.use_ext = 0;
        hp.reentrant = 1;
        hp.reentrant_rejected = 0;
        memset(&d, 0, sizeof(d));
        p3_handle(&fx, fid, &r, &err, &d);
        hp.reentrant = 0;
        m6a_check(&ctx, "host.reentrant_call_rejected_outer_continues",
                  hp.reentrant_rejected == 1 && err == LV_OK && hp.calls == 1 &&
                      r.original_blocked == 1u,
                  "reentrant_rejected=%d err=%u calls=%d detail=%s", hp.reentrant_rejected,
                  (unsigned)err, hp.calls, d.detail != NULL ? d.detail : "NULL");
    }

    /* ---- fault table capacity pressure: follow-up unrecorded is explicit ---- */
    {
        /* emit facts until the table is nearly full; follow-up emit should fail closed. */
        int guard = 0;
        (void)before_count;
        for (guard = 0; guard < 400; guard++) {
            lv_fault_fact tf;
            memset(&tf, 0, sizeof(tf));
            if (p3_put_fact(&fx, m6a_cell(1u, 400u, (uint64_t)guard + 1u), dom_cell,
                            (uint32_t)LV_FAULT_PHASE_BLOCKED, 0u,
                            (uint32_t)LV_FAULT_CAT_CONSTRAINT, 0u, 0u, &tf) == 0u) {
                break;
            }
        }
        {
            lv_disposal_host_result r;
            lv_diag d;
            hp.calls = 0;
            hp.mode = 1;
            hp.use_ext = 0;
            memset(&d, 0, sizeof(d));
            p3_handle(&fx, fid, &r, &err, &d);
            m6a_check(&ctx, "host.followup_unrecorded_explicit_fail_closed",
                      err == LV_E_ARENA_FULL && hp.calls == 1 && r.fallback_used == 1u &&
                          r.followup_fault_id == 0u && r.original_blocked == 1u &&
                          (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_UNRECORDED) != 0u &&
                          (r.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED) == 0u,
                      "err=%u calls=%d followup=%llu flags=%x detail=%s", (unsigned)err, hp.calls,
                      (unsigned long long)r.followup_fault_id, r.flags,
                      d.detail != NULL ? d.detail : "NULL");
        }
    }

    (void)detail400;
    printf("INFO p03-scratch %s\n", fx.root);
    m6a_fx_destroy(&fx);
    return m6a_finish(&ctx);
}
