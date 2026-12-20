/* lv-MPS v1.11 post-block disposal plugin host: kplug.faults (M6a.A).
 *
 * Implements LVMPS_DISPOSAL_HOST_OPS_SYMBOL ("lvmps_disposal_host_ops_v1")
 * per the frozen kernel/disposal.h contract. The host never allows, exempts or
 * unblocks the original operation, never edits a fault fact and has no
 * delete/suppress path. Reentrant handle() calls from inside a provider
 * callback are rejected with disposal.reentrant.
 *
 * ASCII-only by contract.
 */
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fixed_point.h>

#include "../../internal/assembly/assembly_lookup.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DH_COMPONENT "lvmps.kernel.disposal_host"
#define DH_COMPONENT_VERSION 1u

const lv_disposal_host_ops *lvmps_disposal_host_ops_v1(void);

struct lv_disposal_host {
    lv_disposal_host_config cfg;
    pthread_mutex_t stats_lock;
    lv_disposal_host_stats stats;
};

static _Thread_local lv_disposal_host *dh_tls_host = NULL;

#define DH_MAX_OPEN_HOSTS 16u
static pthread_mutex_t g_dh_host_lock = PTHREAD_MUTEX_INITIALIZER;
static lv_disposal_host *g_dh_hosts[DH_MAX_OPEN_HOSTS];

static lv_err dh_host_register(lv_disposal_host *h)
{
    uint32_t i;
    uint32_t free_idx = DH_MAX_OPEN_HOSTS;
    if (pthread_mutex_lock(&g_dh_host_lock) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < DH_MAX_OPEN_HOSTS; ++i) {
        if (g_dh_hosts[i] == h) {
            pthread_mutex_unlock(&g_dh_host_lock);
            return LV_OK;
        }
        if (g_dh_hosts[i] == NULL && free_idx == DH_MAX_OPEN_HOSTS) {
            free_idx = i;
        }
    }
    if (free_idx == DH_MAX_OPEN_HOSTS) {
        pthread_mutex_unlock(&g_dh_host_lock);
        return LV_E_POOL_FULL;
    }
    g_dh_hosts[free_idx] = h;
    pthread_mutex_unlock(&g_dh_host_lock);
    return LV_OK;
}

static void dh_host_unregister(lv_disposal_host *h)
{
    uint32_t i;
    if (pthread_mutex_lock(&g_dh_host_lock) != 0) {
        return;
    }
    for (i = 0u; i < DH_MAX_OPEN_HOSTS; ++i) {
        if (g_dh_hosts[i] == h) {
            g_dh_hosts[i] = NULL;
        }
    }
    pthread_mutex_unlock(&g_dh_host_lock);
}

typedef struct dh_binding {
    uint32_t state;
    lv_binding_record rec;
    int have_rec;
    lv_err lookup_err;
    uint32_t reason;
    const char *detail;
} dh_binding;

typedef struct dh_state {
    lv_disposal_host *h;
    const lv_fault_fact *fact;
    uint32_t default_action;
    uint32_t binding_state;
    uint32_t binding_kind;
    uint64_t binding_hash;
    uint64_t binding_generation;
    uint64_t provider_id_hash;
    uint32_t provider_version;
    uint32_t provider_path;
    uint32_t provider_api;
    uint32_t attempts;
    uint32_t timed_out;
    uint64_t elapsed_ns;
    lv_mono_time now;
    lv_mono_time deadline;
    lv_evidence evidence;
    uint8_t evbuf[LVMPS_FAULT_EVIDENCE_MAX];
    lv_diag last_diag;
    int audit_incomplete;
    int have_provider;
} dh_state;

typedef struct dh_provider {
    const lv_disposal_ops *v1;
    const lv_disposal_ext_ops *ext;
    uint64_t load_id;
    lv_cell_id cell;
    uint32_t max_retries;
    uint32_t path_class;
    uint32_t version;
    uint64_t id_hash;
    uint32_t api_version;
} dh_provider;

typedef struct dh_fallback_desc {
    lv_err primary_err;
    lv_reason primary_reason;
    const char *primary_detail;
    const char *fault_detail;
    lv_reason fault_reason;
    uint32_t extra_flags;
    const lv_evidence *ev;
} dh_fallback_desc;

static lv_err dh_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail, uint32_t line)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->component = DH_COMPONENT;
        diag->component_version = DH_COMPONENT_VERSION;
        diag->detail = detail;
        diag->line = line;
    }
    return err;
}

static void dh_ok(lv_diag *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_OK;
        diag->reason = LV_REASON_NONE;
        diag->component = DH_COMPONENT;
        diag->component_version = DH_COMPONENT_VERSION;
    }
}

#define DH_STAT_INC(h, field)                                              \
    do {                                                                   \
        if (pthread_mutex_lock(&(h)->stats_lock) == 0) {                   \
            if ((h)->stats.field != UINT64_MAX) {                          \
                (h)->stats.field += 1u;                                    \
            }                                                              \
            (void)pthread_mutex_unlock(&(h)->stats_lock);                  \
        }                                                                  \
    } while (0)

static int dh_ev_ok(const lv_evidence *e)
{
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || e->reserved != 0u ||
        e->len > (size_t)LVMPS_FAULT_EVIDENCE_MAX) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return 1;
}

static int dh_clock(lv_disposal_host *h, lv_mono_time *out)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    if (h->cfg.clock == NULL || h->cfg.clock(h->cfg.clock_ctx, &now) != LV_OK ||
        now.boot_generation == 0u) {
        return 0;
    }
    *out = now;
    return 1;
}

static int dh_deadline_expired(const lv_mono_time *now,
                               const lv_mono_time *deadline)
{
    bool exp = false;
    if (deadline->ns == 0u && deadline->boot_generation == 0u) {
        return 0;
    }
    if (deadline->boot_generation != now->boot_generation) {
        return 1;
    }
    if (lvmps_deadline_expired(*now, *deadline, &exp) != LV_OK) {
        return 1;
    }
    return exp ? 1 : 0;
}

static void dh_key_cell(lv_binding_key *k, const lv_fault_fact *fact)
{
    memset(k, 0, sizeof(*k));
    k->scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    k->realm = fact->subject.realm;
    k->domain = fact->domain.instance;
    k->cell = fact->subject;
}

static void dh_key_component(lv_binding_key *k, const lv_fault_fact *fact)
{
    memset(k, 0, sizeof(*k));
    k->scope = (uint32_t)LV_BINDING_SCOPE_COMPONENT;
    k->realm = fact->subject.realm;
    k->domain = fact->domain.instance;
    k->component_id_hash = fact->component_id_hash;
    k->component_version = fact->component_version;
}

static void dh_key_domain(lv_binding_key *k, const lv_fault_fact *fact)
{
    memset(k, 0, sizeof(*k));
    k->scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    k->realm = fact->domain.realm;
    k->domain = fact->domain.instance;
}

static void dh_key_kernel_component(lv_binding_key *k,
                                    const lv_fault_fact *fact)
{
    memset(k, 0, sizeof(*k));
    k->scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    k->realm = fact->domain.realm;
    k->component_id_hash = fact->component_id_hash;
    k->component_version = fact->component_version;
}

static int dh_lookup_key(lv_disposal_host *h, const lv_binding_key *key,
                         const lv_mono_time *now, dh_binding *out,
                         lv_diag *diag)
{
    lv_binding_state st = (lv_binding_state)0;
    lv_binding_record rec;
    lv_diag sdiag;
    lv_err err;

    memset(&rec, 0, sizeof(rec));
    memset(&sdiag, 0, sizeof(sdiag));
    err = h->cfg.store->get_binding(h->cfg.store_handle,
                                    (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                    key, NULL, now, &st, &rec, &sdiag);
    if (st == (lv_binding_state)LV_BINDING_STATE_ABSENT) {
        return 0;
    }
    if (st == (lv_binding_state)LV_BINDING_STATE_ACTIVE && err == LV_OK) {
        lv_binding_validation val;
        lv_diag vd;
        memset(&val, 0, sizeof(val));
        memset(&vd, 0, sizeof(vd));
        if (rec.kind != (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING ||
            lvmps_binding_validate(&rec, now, &val, &vd) != LV_OK) {
            out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
            out->have_rec = 0;
            out->lookup_err = LV_E_TYPE_MISMATCH;
            out->reason = LV_REASON_TYPE_MISMATCH;
            out->detail = LVMPS_BINDING_DETAIL_CORRUPT;
            return 1;
        }
        out->state = val.state;
        out->rec = rec;
        out->have_rec = 1;
        out->lookup_err = LV_OK;
        if (val.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
            out->reason = LV_REASON_NONE;
            out->detail = NULL;
        } else if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
            out->lookup_err = LV_E_LEASE_EXPIRED;
            out->reason = LV_REASON_LEASE_EXPIRED;
            out->detail = LVMPS_BINDING_DETAIL_EXPIRED;
        } else {
            out->lookup_err = LV_E_OUT_OF_SCOPE;
            out->reason = LV_REASON_OUT_OF_SCOPE;
            out->detail = LVMPS_BINDING_DETAIL_REVOKED;
        }
        return 1;
    }
    if (st == (lv_binding_state)LV_BINDING_STATE_CORRUPT ||
        err == LV_E_TYPE_MISMATCH) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->have_rec = 0;
        out->lookup_err = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        out->detail = LVMPS_BINDING_DETAIL_CORRUPT;
        return 1;
    }
    if (st == (lv_binding_state)LV_BINDING_STATE_EXPIRED ||
        (err == LV_E_LEASE_EXPIRED && st != 0u)) {
        out->state = (uint32_t)LV_BINDING_STATE_EXPIRED;
        out->have_rec = 1;
        out->rec = rec;
        out->lookup_err = LV_E_LEASE_EXPIRED;
        out->reason = LV_REASON_LEASE_EXPIRED;
        out->detail = LVMPS_BINDING_DETAIL_EXPIRED;
        return 1;
    }
    if (st == (lv_binding_state)LV_BINDING_STATE_REVOKED ||
        (err == LV_E_OUT_OF_SCOPE && st != 0u)) {
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
        out->have_rec = 1;
        out->rec = rec;
        out->lookup_err = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_OUT_OF_SCOPE;
        out->detail = LVMPS_BINDING_DETAIL_REVOKED;
        return 1;
    }
    if (err == LV_E_NOT_READY && sdiag.detail != NULL &&
        strcmp(sdiag.detail, LVMPS_BINDING_DETAIL_ABSENT) == 0) {
        return 0;
    }
    out->state = 0u;
    out->have_rec = 0;
    out->lookup_err = err != LV_OK ? err : LV_E_NOT_READY;
    out->reason = sdiag.reason != 0u ? sdiag.reason : LV_REASON_NOT_READY;
    out->detail = sdiag.detail != NULL ? sdiag.detail
                                       : LVMPS_DISPOSAL_HOST_DETAIL_BINDING_STATE;
    if (diag != NULL) {
        *diag = sdiag;
    }
    return 1;
}

static void dh_resolve_binding(lv_disposal_host *h, const lv_fault_fact *fact,
                               const lv_binding_key *explicit_key,
                               const lv_mono_time *now, dh_binding *out,
                               lv_diag *diag)
{
    lv_binding_key key;
    memset(out, 0, sizeof(*out));
    out->state = (uint32_t)LV_BINDING_STATE_ABSENT;
    out->detail = LVMPS_BINDING_DETAIL_ABSENT;
    out->lookup_err = LV_E_NOT_READY;
    out->reason = LV_REASON_NOT_READY;
    if (explicit_key != NULL && explicit_key->scope != 0u) {
        (void)dh_lookup_key(h, explicit_key, now, out, diag);
        if (out->state == (uint32_t)LV_BINDING_STATE_ABSENT) {
            out->lookup_err = LV_E_NOT_READY;
            out->reason = LV_REASON_NOT_READY;
            out->detail = LVMPS_BINDING_DETAIL_ABSENT;
        }
        return;
    }
    if ((fact->flags & (uint32_t)LV_FAULT_FACT_FLAG_KERNEL_COMPONENT) != 0u) {
        if (fact->component_id_hash == 0u) {
            return;
        }
        dh_key_kernel_component(&key, fact);
        (void)dh_lookup_key(h, &key, now, out, diag);
        return;
    }
    dh_key_cell(&key, fact);
    if (dh_lookup_key(h, &key, now, out, diag) != 0) {
        return;
    }
    if (fact->component_id_hash != 0u) {
        dh_key_component(&key, fact);
        if (dh_lookup_key(h, &key, now, out, diag) != 0) {
            return;
        }
    }
    dh_key_domain(&key, fact);
    (void)dh_lookup_key(h, &key, now, out, diag);
}

static void dh_state_evidence(dh_state *st, const lv_evidence *ev)
{
    memset(&st->evidence, 0, sizeof(st->evidence));
    if (ev == NULL) {
        return;
    }
    st->evidence.kind = ev->kind;
    st->evidence.version = ev->version;
    st->evidence.flags = ev->flags;
    st->evidence.len = ev->len;
    if (ev->len > 0u && ev->data != NULL) {
        memcpy(st->evbuf, ev->data, ev->len);
        st->evidence.data = st->evbuf;
        st->evidence.digest = lvmps_fnv1a64(st->evbuf, ev->len);
    } else {
        st->evidence.len = 0u;
        st->evidence.data = NULL;
        st->evidence.digest = 0u;
    }
}

static void dh_audit(dh_state *st, uint32_t kind, uint32_t action,
                     uint32_t outcome, uint32_t attempts,
                     uint32_t fallback_used, const lv_evidence *ev,
                     const lv_diag *d, const char *detail)
{
    lv_fault_audit_record a;
    lv_diag ad;
    lv_err err;
    if (st->h == NULL || st->h->cfg.faults == NULL ||
        st->h->cfg.faults->append_audit == NULL ||
        st->h->cfg.faults_handle == NULL || st->fact == NULL) {
        return;
    }
    memset(&a, 0, sizeof(a));
    memset(&ad, 0, sizeof(ad));
    a.struct_size = (uint32_t)sizeof(a);
    a.kind = kind;
    a.action = action;
    a.outcome = outcome;
    a.fault_id = st->fact->fault_id;
    a.plugin_id_hash = st->provider_id_hash;
    a.plugin_version = st->provider_version;
    a.plugin_path = st->provider_path;
    a.attempts = attempts;
    a.fallback_used = fallback_used;
    a.op = st->fact->op;
    a.subject = st->fact->subject;
    if (ev != NULL) {
        a.evidence = *ev;
    }
    a.source = "disposal.host";
    a.detail = detail;
    if (d != NULL) {
        a.diag = *d;
    }
    err = st->h->cfg.faults->append_audit(st->h->cfg.faults_handle, &a, NULL,
                                          &ad);
    if (err != LV_OK) {
        st->audit_incomplete = 1;
        DH_STAT_INC(st->h, audit_append_failures);
    }
}

static void dh_fill_result(dh_state *st, lv_disposal_host_result *out,
                           uint32_t flags, uint32_t outcome,
                           uint32_t actual_action, uint32_t default_applied,
                           uint32_t fallback_used, uint64_t followup_id,
                           lv_err err, lv_reason reason, const char *detail)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = flags | (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED;
    out->binding_state = st->binding_state;
    out->binding_kind = st->binding_kind;
    out->default_action = st->default_action;
    out->actual_action = actual_action;
    out->outcome = outcome;
    out->fallback_used = fallback_used;
    out->timed_out = st->timed_out;
    out->attempts = st->attempts;
    out->default_applied = default_applied;
    out->original_blocked = 1u;
    out->fault_id = st->fact != NULL ? st->fact->fault_id : 0u;
    out->followup_fault_id = followup_id;
    out->binding_hash = st->binding_hash;
    out->binding_generation = st->binding_generation;
    out->provider_id_hash = st->provider_id_hash;
    out->provider_version = st->provider_version;
    out->provider_path = st->provider_path;
    out->deadline = st->deadline;
    out->now = st->now;
    out->elapsed_ns = st->elapsed_ns;
    out->evidence = st->evidence;
    out->diag = st->last_diag;
    out->diag.status = err;
    out->diag.reason = reason;
    out->diag.detail = detail;
    if (out->diag.component == NULL) {
        out->diag.component = DH_COMPONENT;
        out->diag.component_version = DH_COMPONENT_VERSION;
    }
}

static void dh_mark_audit_incomplete(dh_state *st, uint32_t *flags)
{
    if (st->audit_incomplete != 0) {
        *flags |= (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_AUDIT_INCOMPLETE;
    }
}

static lv_err dh_fallback(dh_state *st, const dh_fallback_desc *fd,
                          lv_disposal_host_result *out, lv_diag *diag)
{
    lv_disposal_host *h = st->h;
    lv_fault_fact f;
    lv_fault_fact fout;
    lv_evidence fev;
    lv_diag ed;
    lv_err eerr = LV_E_NOT_READY;
    uint64_t followup_id = 0u;
    uint32_t flags;
    uint32_t fallback_default;
    static const uint8_t fail_token[4] = {0x44u, 0x48u, 0x46u, 0x01u};
    const uint8_t *evdata = fail_token;
    size_t evlen = sizeof(fail_token);

    memset(&ed, 0, sizeof(ed));
    memset(&f, 0, sizeof(f));
    memset(&fout, 0, sizeof(fout));
    memset(&fev, 0, sizeof(fev));
    if (fd->ev != NULL && fd->ev->len > 0u && fd->ev->data != NULL) {
        evdata = fd->ev->data;
        evlen = fd->ev->len;
    }
    fallback_default = 0u;
    if (h->cfg.faults->default_action != NULL) {
        (void)h->cfg.faults->default_action(
            h->cfg.faults_handle,
            (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED, st->fact->mode,
            st->fact->phase, &fallback_default, &ed);
    }
    if (fallback_default == 0u) {
        fallback_default = st->default_action;
    }
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f.flags = (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED |
              (uint32_t)LV_FAULT_FACT_FLAG_DISPOSITION_FAILED;
    if (st->fact->phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        st->fact->phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
    }
    if ((st->fact->flags & (uint32_t)LV_FAULT_FACT_FLAG_KERNEL_COMPONENT) !=
        0u) {
        f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_KERNEL_COMPONENT;
    }
    if ((st->fact->flags & (uint32_t)LV_FAULT_FACT_FLAG_COMPONENT) != 0u) {
        f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_COMPONENT;
    }
    if ((st->fact->flags & (uint32_t)LV_FAULT_FACT_FLAG_CRITICAL) != 0u) {
        f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_CRITICAL;
    }
    f.mode = st->fact->mode;
    f.phase = st->fact->phase;
    f.reason = (uint32_t)fd->fault_reason;
    f.category = (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED;
    f.effect_state = st->fact->effect_state;
    f.default_action = fallback_default;
    f.actual_action = fallback_default;
    f.fallback_used = 1u;
    f.related_fault_id = st->fact->fault_id;
    f.subject = st->fact->subject;
    f.domain = st->fact->domain;
    f.task = st->fact->task;
    f.execution_generation = st->fact->execution_generation;
    f.op = st->fact->op;
    f.commit_ref = st->fact->commit_ref;
    f.boundary_ref = st->fact->boundary_ref;
    f.rule_ref = st->fact->rule_ref;
    f.type_id = st->fact->type_id;
    f.type_version = st->fact->type_version;
    f.type_content_hash = st->fact->type_content_hash;
    f.checker_id_hash = st->fact->checker_id_hash;
    f.checker_version = st->fact->checker_version;
    f.checker_flags = st->fact->checker_flags;
    f.constraint_view_id = st->fact->constraint_view_id;
    f.constraint_version = st->fact->constraint_version;
    f.auth_ref = st->fact->auth_ref;
    f.effect_ref = st->fact->effect_ref;
    f.disposal_ref = st->fact->disposal_ref;
    f.outbox_ref = st->fact->outbox_ref;
    f.pending_ref = st->fact->pending_ref;
    f.affected_inflight = st->fact->affected_inflight;
    f.affected_outbox = st->fact->affected_outbox;
    f.affected_pending = st->fact->affected_pending;
    f.disposition_plugin_id_hash = st->provider_id_hash;
    f.disposition_plugin_version = st->provider_version;
    f.disposition_plugin_path = st->provider_path;
    f.disposition_plugin_api = st->provider_api;
    f.component_id_hash = st->fact->component_id_hash;
    f.component_version = st->fact->component_version;
    f.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    f.evidence.version = 1u;
    f.evidence.data = evdata;
    f.evidence.len = evlen;
    f.detail = fd->fault_detail;

    eerr = h->cfg.faults->emit(h->cfg.faults_handle, &f, &fout, &ed);
    if (eerr == LV_OK) {
        followup_id = fout.fault_id;
        DH_STAT_INC(h, followups_recorded);
    } else {
        DH_STAT_INC(h, followups_unrecorded);
    }
    dh_audit(st, (uint32_t)LV_FAULT_AUDIT_FALLBACK_DEFAULT,
             st->default_action, 0u, st->attempts, 1u, fd->ev, NULL,
             LVMPS_DISPOSAL_HOST_DETAIL_FALLBACK_DEFAULT);
    flags = fd->extra_flags |
            (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FALLBACK_DEFAULT |
            (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED |
            (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED;
    if (st->timed_out != 0u) {
        flags |= (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_TIMEOUT;
    }
    if (followup_id != 0u) {
        flags |= (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED;
    } else {
        flags |= (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_UNRECORDED;
    }
    dh_mark_audit_incomplete(st, &flags);
    dh_fill_result(st, out, flags, (uint32_t)LV_DISPOSAL_FAILED,
                   st->default_action, 1u, 1u, followup_id, fd->primary_err,
                   fd->primary_reason, fd->primary_detail);
    DH_STAT_INC(h, fallbacks);
    DH_STAT_INC(h, plugin_failed);
    if (st->timed_out != 0u) {
        DH_STAT_INC(h, plugin_timeouts);
    }
    if (followup_id == 0u) {
        dh_fail(diag, LV_E_ARENA_FULL, LV_REASON_FAULT_LOG_FULL,
                LVMPS_DISPOSAL_HOST_DETAIL_FOLLOWUP_UNRECORDED, __LINE__);
        return LV_E_ARENA_FULL;
    }
    dh_fail(diag, fd->primary_err, fd->primary_reason, fd->primary_detail,
            __LINE__);
    return fd->primary_err;
}

static int dh_provider_validate(const lv_binding_record *rec,
                                const dh_provider *p, uint32_t category)
{
    if (p->ext != NULL) {
        const lv_disposal_ext_ops *e = p->ext;
        uint64_t ih;
        if (e->api_version != LVMPS_DISPOSAL_EXT_API_VERSION ||
            e->struct_size < (uint32_t)sizeof(lv_disposal_ext_ops) ||
            e->flags != 0u || e->version == 0u ||
            e->path_class < (uint32_t)LV_DISPOSAL_FAST ||
            e->path_class > (uint32_t)LV_DISPOSAL_SLOW ||
            e->plugin_id == NULL || e->plugin_id[0] == '\0' ||
            e->dispose_ext == NULL) {
            return 0;
        }
        ih = lvmps_fnv1a64(e->plugin_id, strlen(e->plugin_id));
        if (ih == 0u || e->plugin_id_hash != ih ||
            e->plugin_id_hash != rec->u.disposal.provider_id_hash ||
            e->version != rec->u.disposal.provider_version ||
            e->path_class != rec->u.disposal.provider_path_class ||
            e->api_version != rec->u.disposal.provider_api_version) {
            return 0;
        }
        if (e->categories == 0u || (e->categories & category) == 0u) {
            return 0;
        }
        return 1;
    }
    if (p->v1 != NULL) {
        const lv_disposal_ops *v = p->v1;
        uint64_t ih;
        if (v->api_version != LVMPS_DISPOSAL_API_VERSION ||
            v->version == 0u ||
            v->path_class < (uint32_t)LV_DISPOSAL_FAST ||
            v->path_class > (uint32_t)LV_DISPOSAL_SLOW ||
            v->plugin_id == NULL || v->plugin_id[0] == '\0' ||
            v->dispose == NULL) {
            return 0;
        }
        ih = lvmps_fnv1a64(v->plugin_id, strlen(v->plugin_id));
        if (ih == 0u || v->plugin_id_hash != ih ||
            v->plugin_id_hash != rec->u.disposal.provider_id_hash ||
            v->version != rec->u.disposal.provider_version ||
            v->path_class != rec->u.disposal.provider_path_class ||
            v->api_version != rec->u.disposal.provider_api_version) {
            return 0;
        }
        if (v->categories == 0u || (v->categories & category) == 0u) {
            return 0;
        }
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- handle */
static lv_err op_handle(lv_disposal_host *host,
                        const lv_disposal_host_request *request,
                        lv_disposal_host_result *out, lv_diag *diag)
{
    lv_fault_fact fact;
    lv_diag fd;
    dh_state st;
    dh_binding b;
    lv_mono_time now;
    uint32_t defact = 0u;
    uint32_t flags;
    uint32_t eff_deadline_set;
    lv_err err = LV_OK;

    if (host == NULL || request == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->fault_id == 0u || request->binding_key.reserved != 0u ||
        request->binding_key.reserved2 != 0u ||
        request->binding_key.scope >
            (uint32_t)LV_BINDING_SCOPE_INSTANCE ||
        !dh_ev_ok(&request->evidence)) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    if (dh_tls_host == host) {
        DH_STAT_INC(host, reentrant_rejects);
        if (out != NULL) {
            out->flags =
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_REENTRANT |
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED;
            out->fault_id = request->fault_id;
            out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
            out->original_blocked = 1u;
        }
        return dh_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DISPOSAL_HOST_DETAIL_REENTRANT, __LINE__);
    }
    memset(&fact, 0, sizeof(fact));
    memset(&fd, 0, sizeof(fd));
    err = host->cfg.faults->find_fact(host->cfg.faults_handle,
                                      request->fault_id, &fact, &fd);
    if (err != LV_OK) {
        if (out != NULL) {
            out->fault_id = request->fault_id;
            out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
            out->flags =
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED;
            out->original_blocked = 1u;
        }
        return dh_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DISPOSAL_HOST_DETAIL_FAULT_UNKNOWN, __LINE__);
    }
    if (!dh_clock(host, &now)) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    memset(&fd, 0, sizeof(fd));
    err = host->cfg.faults->default_action(host->cfg.faults_handle,
                                           fact.category, fact.mode,
                                           fact.phase, &defact, &fd);
    if (err != LV_OK || defact == 0u) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    memset(&st, 0, sizeof(st));
    st.h = host;
    st.fact = &fact;
    st.default_action = defact;
    st.now = now;
    st.binding_state = (uint32_t)LV_BINDING_STATE_ABSENT;
    st.binding_kind = 0u;
    dh_state_evidence(&st, &fact.evidence);
    if (request->evidence.len > 0u) {
        dh_state_evidence(&st, &request->evidence);
    }
    st.deadline = request->deadline;
    if (st.deadline.ns == 0u) {
        st.deadline = fact.response_deadline;
    }
    if (st.deadline.ns == 0u && host->cfg.default_timeout_ns != 0u) {
        st.deadline.ns = now.ns + host->cfg.default_timeout_ns;
        st.deadline.boot_generation = now.boot_generation;
    }
    eff_deadline_set = st.deadline.ns != 0u ? 1u : 0u;
    if (eff_deadline_set == 0u) {
        dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                LVMPS_DISPOSAL_HOST_DETAIL_DEADLINE_MISSING, __LINE__);
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    dh_resolve_binding(host, &fact, &request->binding_key, &now, &b, &fd);
    st.binding_state = b.state;
    st.binding_kind = b.have_rec ? b.rec.u.disposal.disposal_kind : 0u;
    st.binding_hash = b.have_rec ? b.rec.content_hash : 0u;
    st.binding_generation = b.have_rec ? b.rec.record_generation : 0u;

    if (!(b.state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
          b.rec.u.disposal.disposal_kind ==
              (uint32_t)LV_BINDING_DISPOSAL_PLUGIN)) {
        flags = (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED;
        if (b.state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
            b.rec.u.disposal.disposal_kind ==
                (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT) {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT;
            DH_STAT_INC(host, explicit_default);
        } else if (b.state == (uint32_t)LV_BINDING_STATE_ABSENT) {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT;
            DH_STAT_INC(host, default_no_binding);
        } else if (b.state == (uint32_t)LV_BINDING_STATE_CORRUPT) {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_CORRUPT;
            DH_STAT_INC(host, binding_corrupt);
        } else if (b.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_EXPIRED;
            DH_STAT_INC(host, binding_expired_revoked);
        } else if (b.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_REVOKED;
            DH_STAT_INC(host, binding_expired_revoked);
        } else {
            flags |=
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_UNAVAILABLE;
            DH_STAT_INC(host, binding_unavailable);
        }
        dh_audit(&st, (uint32_t)LV_FAULT_AUDIT_DEFAULT_DISPOSITION,
                 defact, 0u, 0u, 0u, &fact.evidence, NULL,
                 b.detail != NULL
                     ? b.detail
                     : LVMPS_DISPOSAL_HOST_DETAIL_BINDING_STATE);
        dh_mark_audit_incomplete(&st, &flags);
        dh_fill_result(&st, out, flags, (uint32_t)LV_DISPOSAL_HANDLED,
                       defact, 1u, 0u, 0u, LV_OK, LV_REASON_NONE, NULL);
        DH_STAT_INC(host, handled);
        if (st.audit_incomplete != 0) {
            return dh_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY, __LINE__);
        }
        dh_ok(diag);
        return LV_OK;
    }

    st.binding_kind = (uint32_t)LV_BINDING_DISPOSAL_PLUGIN;
    if (eff_deadline_set != 0u &&
        (st.deadline.boot_generation != now.boot_generation ||
         dh_deadline_expired(&now, &st.deadline) != 0)) {
        dh_fallback_desc fb;
        lv_evidence zev;
        memset(&zev, 0, sizeof(zev));
        memset(&fb, 0, sizeof(fb));
        st.timed_out = 1u;
        st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
        st.provider_version = b.rec.u.disposal.provider_version;
        st.provider_path = b.rec.u.disposal.provider_path_class;
        st.provider_api = b.rec.u.disposal.provider_api_version;
        fb.primary_err = LV_E_NOT_READY;
        fb.primary_reason = LV_REASON_NOT_READY;
        fb.primary_detail = LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_TIMEOUT;
        fb.fault_detail = LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_TIMEOUT;
        fb.fault_reason = LV_REASON_LEASE_EXPIRED;
        fb.ev = &zev;
        return dh_fallback(&st, &fb, out, diag);
    }
    if (host->cfg.retire == NULL) {
        dh_fallback_desc fb;
        lv_evidence zev;
        memset(&zev, 0, sizeof(zev));
        memset(&fb, 0, sizeof(fb));
        st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
        st.provider_version = b.rec.u.disposal.provider_version;
        st.provider_path = b.rec.u.disposal.provider_path_class;
        st.provider_api = b.rec.u.disposal.provider_api_version;
        fb.primary_err = LV_E_NOT_READY;
        fb.primary_reason = LV_REASON_NOT_READY;
        fb.primary_detail = LVMPS_DISPOSAL_HOST_DETAIL_GUARD_UNAVAILABLE;
        fb.fault_detail = LVMPS_DISPOSAL_HOST_DETAIL_GUARD_UNAVAILABLE;
        fb.fault_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
        fb.extra_flags =
            (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_GUARD_UNAVAILABLE;
        fb.ev = &zev;
        return dh_fallback(&st, &fb, out, diag);
    }
    if (host->cfg.resolve_provider == NULL) {
        dh_fallback_desc fb;
        lv_evidence zev;
        memset(&zev, 0, sizeof(zev));
        memset(&fb, 0, sizeof(fb));
        st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
        st.provider_version = b.rec.u.disposal.provider_version;
        st.provider_path = b.rec.u.disposal.provider_path_class;
        st.provider_api = b.rec.u.disposal.provider_api_version;
        fb.primary_err = LV_E_NOT_READY;
        fb.primary_reason = LV_REASON_NOT_READY;
        fb.primary_detail = LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
        fb.fault_detail = LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
        fb.fault_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
        fb.extra_flags =
            (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_UNAVAILABLE;
        fb.ev = &zev;
        return dh_fallback(&st, &fb, out, diag);
    }
    {
        dh_provider prov;
        const lv_disposal_ops *v1 = NULL;
        const lv_disposal_ext_ops *ext = NULL;
        uint64_t load_id = 0u;
        lv_cell_id cell;
        lv_diag pdiag;
        lv_err perr;
        uint32_t max_attempts;
        uint32_t attempt;
        uint32_t actual = defact;
        uint32_t handled = 0;
        uint32_t deferred = 0;
        uint32_t retry_exhausted = 0;
        lv_retire_hold hold;
        lv_retire_hold holdout;
        uint64_t hold_id = 0u;
        int have_hold = 0;
        lv_evidence res_ev;

        memset(&prov, 0, sizeof(prov));
        memset(&cell, 0, sizeof(cell));
        memset(&pdiag, 0, sizeof(pdiag));
        memset(&hold, 0, sizeof(hold));
        memset(&holdout, 0, sizeof(holdout));
        memset(&res_ev, 0, sizeof(res_ev));
        perr = host->cfg.resolve_provider(host->cfg.resolve_ctx, &b.rec, &v1,
                                          &ext, &load_id, &cell, &pdiag);
        if (perr != LV_OK || (v1 == NULL && ext == NULL)) {
            dh_fallback_desc fb;
            lv_evidence zev;
            memset(&zev, 0, sizeof(zev));
            memset(&fb, 0, sizeof(fb));
            st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
            st.provider_version = b.rec.u.disposal.provider_version;
            st.provider_path = b.rec.u.disposal.provider_path_class;
            st.provider_api = b.rec.u.disposal.provider_api_version;
            fb.primary_err = LV_E_NOT_READY;
            fb.primary_reason = LV_REASON_NOT_READY;
            fb.primary_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
            fb.fault_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
            fb.fault_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            fb.extra_flags =
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_UNAVAILABLE;
            fb.ev = &zev;
            DH_STAT_INC(host, provider_unavailable);
            return dh_fallback(&st, &fb, out, diag);
        }
        prov.v1 = v1;
        prov.ext = ext;
        prov.load_id = load_id;
        prov.cell = cell;
        if (ext != NULL) {
            prov.max_retries = ext->max_retries;
            prov.path_class = ext->path_class;
            prov.version = ext->version;
            prov.id_hash = ext->plugin_id_hash;
            prov.api_version = ext->api_version;
        } else {
            prov.max_retries = v1->max_retries;
            prov.path_class = v1->path_class;
            prov.version = v1->version;
            prov.id_hash = v1->plugin_id_hash;
            prov.api_version = v1->api_version;
        }
        if (!dh_provider_validate(&b.rec, &prov, fact.category)) {
            dh_fallback_desc fb;
            lv_evidence zev;
            memset(&zev, 0, sizeof(zev));
            memset(&fb, 0, sizeof(fb));
            st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
            st.provider_version = b.rec.u.disposal.provider_version;
            st.provider_path = b.rec.u.disposal.provider_path_class;
            st.provider_api = b.rec.u.disposal.provider_api_version;
            fb.primary_err = LV_E_OUT_OF_SCOPE;
            fb.primary_reason = LV_REASON_OUT_OF_SCOPE;
            fb.primary_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_MISMATCH;
            fb.fault_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_MISMATCH;
            fb.fault_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            fb.extra_flags =
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_MISMATCH;
            fb.ev = &zev;
            DH_STAT_INC(host, provider_unavailable);
            return dh_fallback(&st, &fb, out, diag);
        }
        st.provider_id_hash = prov.id_hash;
        st.provider_version = prov.version;
        st.provider_path = prov.path_class;
        st.provider_api = prov.api_version;
        st.have_provider = 1;
        hold.struct_size = (uint32_t)sizeof(hold);
        hold.flags = 0u;
        hold.holder = fact.subject;
        if (lvmps_op_id_valid(fact.op)) {
            hold.op = fact.op;
        } else {
            hold.op.issuance_domain =
                host->cfg.host_id_hash != 0u ? host->cfg.host_id_hash : 1u;
            hold.op.boot_generation = now.boot_generation;
            hold.op.sequence = fact.fault_id != 0u ? fact.fault_id : 1u;
        }
        hold.target.struct_size = (uint32_t)sizeof(hold.target);
        hold.target.kind = (uint32_t)LV_RETIRE_TARGET_DISPOSAL_PROVIDER;
        hold.target.flags = 0u;
        hold.target.provider_id = NULL;
        hold.target.provider_id_hash = b.rec.u.disposal.provider_id_hash;
        hold.target.provider_version = b.rec.u.disposal.provider_version;
        hold.target.load_id = load_id;
        hold.target.cell = cell;
        hold.count = 1u;
        hold.evidence = fact.evidence;
        {
            lv_diag rd;
            memset(&rd, 0, sizeof(rd));
            perr = host->cfg.retire->hold(host->cfg.retire->ctx, &hold,
                                          &holdout, &rd);
        }
        if (perr != LV_OK || holdout.hold_id == 0u) {
            dh_fallback_desc fb;
            lv_evidence zev;
            memset(&zev, 0, sizeof(zev));
            memset(&fb, 0, sizeof(fb));
            st.provider_id_hash = b.rec.u.disposal.provider_id_hash;
            st.provider_version = b.rec.u.disposal.provider_version;
            st.provider_path = b.rec.u.disposal.provider_path_class;
            st.provider_api = b.rec.u.disposal.provider_api_version;
            fb.primary_err = LV_E_NOT_READY;
            fb.primary_reason = LV_REASON_NOT_READY;
            fb.primary_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_GUARD_UNAVAILABLE;
            fb.fault_detail =
                LVMPS_DISPOSAL_HOST_DETAIL_GUARD_UNAVAILABLE;
            fb.fault_reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            fb.extra_flags =
                (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_GUARD_UNAVAILABLE;
            fb.ev = &zev;
            return dh_fallback(&st, &fb, out, diag);
        }
        hold_id = holdout.hold_id;
        have_hold = 1;
        max_attempts = request->max_attempts != 0u
                           ? request->max_attempts
                           : prov.max_retries + 1u;
        if (max_attempts == 0u) {
            max_attempts = 1u;
        }
        if (max_attempts > host->cfg.max_attempts_cap) {
            max_attempts = host->cfg.max_attempts_cap;
        }
        for (attempt = 1u; attempt <= max_attempts; ++attempt) {
            lv_err rerr = LV_OK;
            uint32_t rout = (uint32_t)LV_DISPOSAL_FAILED;
            uint32_t rflags = 0u;
            uint32_t raction = 0u;
            lv_diag rd;
            lv_evidence rev;
            lv_mono_time now_after;
            memset(&rd, 0, sizeof(rd));
            memset(&rev, 0, sizeof(rev));
            memset(&res_ev, 0, sizeof(res_ev));
            if (eff_deadline_set != 0u &&
                (st.deadline.boot_generation != now.boot_generation ||
                 dh_deadline_expired(&now, &st.deadline) != 0)) {
                st.timed_out = 1u;
                break;
            }
            st.attempts = attempt;
            dh_audit(&st, (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT, 0u, 0u,
                     attempt, 0u, &fact.evidence, NULL, NULL);
            DH_STAT_INC(host, plugin_invocations);
            if (prov.ext != NULL) {
                lv_disposal_ext_request er;
                lv_disposal_ext_result ers;
                memset(&er, 0, sizeof(er));
                memset(&ers, 0, sizeof(ers));
                er.struct_size = (uint32_t)sizeof(er);
                er.op = fact.op;
                er.subject = fact.subject;
                er.domain = fact.domain;
                er.task = fact.task;
                er.execution_generation = fact.execution_generation;
                er.mode = fact.mode;
                er.phase = fact.phase;
                er.effect_state = fact.effect_state;
                er.reason = fact.reason;
                er.category = fact.category;
                er.default_action = defact;
                er.default_containment_applied = 1u;
                er.budget_steps = request->budget_steps != 0u
                                      ? request->budget_steps
                                      : host->cfg.default_budget_steps;
                er.fault_id = fact.fault_id;
                er.related_fault_id = fact.related_fault_id;
                er.commit_ref = fact.commit_ref;
                er.fault_ref = fact.fault_id;
                er.boundary_ref = fact.boundary_ref;
                er.rule_ref = fact.rule_ref;
                er.effect_ref = fact.effect_ref;
                er.disposal_ref = fact.disposal_ref;
                er.type_id = fact.type_id;
                er.type_version = fact.type_version;
                er.type_content_hash = fact.type_content_hash;
                er.checker_id_hash = fact.checker_id_hash;
                er.checker_version = fact.checker_version;
                er.checker_flags = fact.checker_flags;
                er.constraint_view_id = fact.constraint_view_id;
                er.constraint_version = fact.constraint_version;
                er.deadline = st.deadline;
                er.now = now;
                er.evidence = fact.evidence;
                if (fact.detail != NULL && fact.detail[0] != '\0') {
                    er.detail.ptr = (const uint8_t *)fact.detail;
                    er.detail.len = strlen(fact.detail);
                    er.detail_codec = 1u;
                }
                dh_tls_host = host;
                rerr = prov.ext->dispose_ext(prov.ext->ctx, &er, &ers);
                dh_tls_host = NULL;
                if (ers.struct_size == 0u ||
                    ers.struct_size == (uint32_t)sizeof(ers)) {
                    rout = ers.outcome;
                    rflags = ers.flags;
                    raction = ers.action;
                    if (rerr != LV_OK) {
                        rerr = ers.status != LV_OK ? ers.status : rerr;
                    } else if (ers.status != LV_OK) {
                        rerr = ers.status;
                    }
                    if ((rflags &
                         (uint32_t)LV_DISPOSAL_RESULT_FLAG_RESERVED_MASK) !=
                        0u) {
                        rerr = LV_E_INTERNAL;
                    }
                    rev = ers.evidence;
                    rd = ers.diag;
                } else {
                    rerr = LV_E_INTERNAL;
                    rout = (uint32_t)LV_DISPOSAL_FAILED;
                }
            } else {
                lv_disposal_request vr;
                lv_disposal_result vres;
                lv_bytes_in vd;
                memset(&vr, 0, sizeof(vr));
                memset(&vres, 0, sizeof(vres));
                memset(&vd, 0, sizeof(vd));
                vr.op = fact.op;
                vr.subject = fact.subject;
                vr.mode = fact.mode;
                vr.phase = fact.phase;
                vr.reason = fact.reason;
                vr.categories = fact.category;
                vr.fault_ref = fact.fault_id;
                vr.commit_ref = fact.commit_ref;
                vr.evidence = fact.evidence;
                if (fact.detail != NULL && fact.detail[0] != '\0') {
                    vd.ptr = (const uint8_t *)fact.detail;
                    vd.len = strlen(fact.detail);
                }
                vr.detail = vd;
                vr.detail_codec = fact.detail != NULL ? 1u : 0u;
                vr.budget_steps = request->budget_steps != 0u
                                      ? request->budget_steps
                                      : host->cfg.default_budget_steps;
                dh_tls_host = host;
                rerr = prov.v1->dispose(prov.v1->ctx, &vr, &vres);
                dh_tls_host = NULL;
                if (rerr != LV_OK) {
                    rerr = vres.status != LV_OK ? vres.status : rerr;
                } else if (vres.status != LV_OK) {
                    rerr = vres.status;
                }
                rout = vres.outcome;
                rflags = vres.flags;
                raction = 0u;
                rev = vres.evidence;
                rd = vres.diag;
            }
            if (rflags != 0u &&
                (rflags &
                 (uint32_t)LV_DISPOSAL_RESULT_FLAG_RESERVED_MASK) != 0u) {
                rerr = LV_E_INTERNAL;
            }
            if (rerr != LV_OK) {
                rout = (uint32_t)LV_DISPOSAL_FAILED;
                rflags &= ~(uint32_t)LV_DISPOSAL_RESULT_FLAG_ACTION_APPLIED;
            }
            if (prov.ext != NULL && rout == (uint32_t)LV_DISPOSAL_HANDLED) {
                if (raction != 0u &&
                    (raction > 9u ||
                     ((uint32_t)LVMPS_DISPOSAL_ACTION_PLUGIN_ALLOWED_MASK &
                      (1u << raction)) == 0u)) {
                    rout = (uint32_t)LV_DISPOSAL_FAILED;
                    rflags &=
                        ~(uint32_t)LV_DISPOSAL_RESULT_FLAG_ACTION_APPLIED;
                }
            }
            if (rout != (uint32_t)LV_DISPOSAL_HANDLED &&
                rout != (uint32_t)LV_DISPOSAL_DEFERRED &&
                rout != (uint32_t)LV_DISPOSAL_FAILED) {
                rout = (uint32_t)LV_DISPOSAL_FAILED;
            }
            st.elapsed_ns = 0u;
            if (dh_clock(host, &now_after)) {
                if (now_after.boot_generation == now.boot_generation &&
                    now_after.ns >= now.ns) {
                    st.elapsed_ns = now_after.ns - now.ns;
                }
            }
            if (eff_deadline_set != 0u &&
                (now_after.boot_generation != st.deadline.boot_generation ||
                 dh_deadline_expired(&now_after, &st.deadline) != 0)) {
                st.timed_out = 1u;
                rout = (uint32_t)LV_DISPOSAL_FAILED;
                rflags &=
                    ~(uint32_t)LV_DISPOSAL_RESULT_FLAG_ACTION_APPLIED;
            }
            if (rout == (uint32_t)LV_DISPOSAL_HANDLED) {
                actual = defact;
                if (prov.ext != NULL && raction != 0u) {
                    actual = raction;
                }
                dh_audit(&st, (uint32_t)LV_FAULT_AUDIT_PLUGIN_RESULT, actual,
                         rout, attempt, 0u, &rev, &rd, NULL);
                handled = 1u;
                break;
            }
            if (rout == (uint32_t)LV_DISPOSAL_DEFERRED) {
                dh_audit(&st, (uint32_t)LV_FAULT_AUDIT_PLUGIN_RESULT, defact,
                         rout, attempt, 0u, &rev, &rd,
                         LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_DEFERRED);
                deferred = 1u;
                break;
            }
            dh_audit(&st, (uint32_t)LV_FAULT_AUDIT_PLUGIN_FAILED, defact,
                     (uint32_t)LV_DISPOSAL_FAILED, attempt, 0u, &rev, &rd,
                     st.timed_out != 0u
                         ? LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_TIMEOUT
                         : LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_FAILED);
            if ((rflags & (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE) != 0u &&
                attempt < max_attempts && st.timed_out == 0u &&
                !(eff_deadline_set != 0u &&
                  (st.deadline.boot_generation != now_after.boot_generation ||
                   dh_deadline_expired(&now_after, &st.deadline) != 0))) {
                now = now_after;
                continue;
            }
            if ((rflags & (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE) != 0u &&
                attempt >= max_attempts) {
                retry_exhausted = 1u;
            }
            now = now_after;
            break;
        }
        if (have_hold != 0 && host->cfg.retire != NULL &&
            host->cfg.retire->release != NULL) {
            lv_diag rd;
            memset(&rd, 0, sizeof(rd));
            (void)host->cfg.retire->release(host->cfg.retire->ctx, hold_id,
                                            &rd);
            have_hold = 0;
        }
        if (handled != 0) {
            flags = (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED;
            dh_mark_audit_incomplete(&st, &flags);
            dh_fill_result(&st, out, flags, (uint32_t)LV_DISPOSAL_HANDLED,
                           actual, 0u, 0u, 0u, LV_OK, LV_REASON_NONE, NULL);
            DH_STAT_INC(host, plugin_handled);
            DH_STAT_INC(host, handled);
            if (st.audit_incomplete != 0) {
                return dh_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY,
                               __LINE__);
            }
            dh_ok(diag);
            return LV_OK;
        }
        if (deferred != 0) {
            flags = (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_DEFERRED;
            dh_mark_audit_incomplete(&st, &flags);
            dh_fill_result(&st, out, flags, (uint32_t)LV_DISPOSAL_DEFERRED,
                           defact, 0u, 0u, 0u, LV_OK, LV_REASON_NONE,
                           LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_DEFERRED);
            DH_STAT_INC(host, plugin_deferred);
            if (st.audit_incomplete != 0) {
                return dh_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY,
                               __LINE__);
            }
            dh_ok(diag);
            return LV_OK;
        }
        {
            dh_fallback_desc fb;
            memset(&fb, 0, sizeof(fb));
            fb.primary_err = LV_E_NOT_READY;
            fb.primary_reason = LV_REASON_NOT_READY;
            fb.primary_detail = st.timed_out != 0u
                                    ? LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_TIMEOUT
                                    : LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_FAILED;
            fb.fault_detail = fb.primary_detail;
            fb.fault_reason = st.timed_out != 0u
                                  ? LV_REASON_LEASE_EXPIRED
                                  : LV_REASON_DISPOSAL_FAILED;
            fb.extra_flags = retry_exhausted != 0u
                                 ? (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_RETRY_EXHAUSTED
                                 : 0u;
            fb.ev = &res_ev;
            return dh_fallback(&st, &fb, out, diag);
        }
    }
    (void)flags;
    (void)err;
    return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
}

static lv_err op_get_binding(const lv_disposal_host *host, uint64_t fault_id,
                             const lv_mono_time *now,
                             lv_binding_validation *out_state,
                             lv_binding_record *out, lv_diag *diag)
{
    lv_disposal_host *h = (lv_disposal_host *)host;
    lv_fault_fact fact;
    lv_diag fd;
    dh_binding b;
    lv_mono_time t;
    lv_err err;

    if (h == NULL || out_state == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    if (now != NULL && now->boot_generation == 0u) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    memset(&fact, 0, sizeof(fact));
    memset(&fd, 0, sizeof(fd));
    err = h->cfg.faults->find_fact(h->cfg.faults_handle, fault_id, &fact, &fd);
    if (err != LV_OK) {
        return dh_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DISPOSAL_HOST_DETAIL_FAULT_UNKNOWN, __LINE__);
    }
    if (now != NULL) {
        t = *now;
    } else if (!dh_clock(h, &t)) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    memset(&b, 0, sizeof(b));
    dh_resolve_binding(h, &fact, NULL, &t, &b, &fd);
    memset(out_state, 0, sizeof(*out_state));
    out_state->struct_size = (uint32_t)sizeof(*out_state);
    out_state->state = b.state;
    out_state->status = b.lookup_err;
    out_state->reason = b.reason;
    if (b.have_rec) {
        out_state->content_hash = b.rec.content_hash;
        out_state->record_generation = b.rec.record_generation;
        out_state->flags = b.rec.flags;
        if (out != NULL) {
            *out = b.rec;
        }
    } else if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (b.state == (uint32_t)LV_BINDING_STATE_ABSENT) {
        return dh_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_BINDING_DETAIL_ABSENT, __LINE__);
    }
    if (b.state == (uint32_t)LV_BINDING_STATE_CORRUPT) {
        return dh_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_BINDING_DETAIL_CORRUPT, __LINE__);
    }
    if (b.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        return dh_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       LVMPS_BINDING_DETAIL_EXPIRED, __LINE__);
    }
    if (b.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        return dh_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_BINDING_DETAIL_REVOKED, __LINE__);
    }
    if (b.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
        dh_ok(diag);
        return LV_OK;
    }
    return dh_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   LVMPS_DISPOSAL_HOST_DETAIL_BINDING_STATE, __LINE__);
}

static lv_err op_stats(const lv_disposal_host *host,
                       lv_disposal_host_stats *out, lv_diag *diag)
{
    lv_disposal_host *h = (lv_disposal_host *)host;
    if (h == NULL || out == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&h->stats_lock) != 0) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    *out = h->stats;
    (void)pthread_mutex_unlock(&h->stats_lock);
    dh_ok(diag);
    return LV_OK;
}

static lv_err op_open(void *ctx, const lv_disposal_host_config *cfg,
                      lv_disposal_host **out, lv_diag *diag)
{
    lv_disposal_host *h;
    (void)ctx;
    if (cfg == NULL || out == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    *out = NULL;
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u || cfg->arena == NULL || cfg->faults == NULL ||
        cfg->faults_handle == NULL ||
        cfg->faults->api_version != LVMPS_FAULTS_API_VERSION ||
        cfg->faults->struct_size < (uint32_t)sizeof(lv_faults_ops) ||
        cfg->faults->emit == NULL ||
        cfg->faults->append_audit == NULL ||
        cfg->faults->find_fact == NULL ||
        cfg->faults->default_action == NULL || cfg->store == NULL ||
        cfg->store_handle == NULL ||
        cfg->store->api_version != LVMPS_STORE_API_VERSION ||
        cfg->store->get_binding == NULL || cfg->host_id_hash == 0u ||
        cfg->default_budget_steps < 1u || cfg->max_attempts_cap < 1u ||
        cfg->clock == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    h = (lv_disposal_host *)calloc(1u, sizeof(*h));
    if (h == NULL) {
        return dh_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY, __LINE__);
    }
    if (pthread_mutex_init(&h->stats_lock, NULL) != 0) {
        free(h);
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    h->cfg = *cfg;
    if (dh_host_register(h) != LV_OK) {
        (void)pthread_mutex_destroy(&h->stats_lock);
        free(h);
        return dh_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY, __LINE__);
    }
    *out = h;
    dh_ok(diag);
    return LV_OK;
}

static lv_err op_close(lv_disposal_host *host, lv_diag *diag)
{
    if (host == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    dh_host_unregister(host);
    (void)pthread_mutex_destroy(&host->stats_lock);
    free(host);
    dh_ok(diag);
    return LV_OK;
}


/* Read-only DisposalBinding lookup through the unique open host for the
 * matching (arena, faults handle) context. Used by assembly stage 8. */
lv_err lvmps_disposal_host_lookup_binding(const lv_arena *arena,
                                          const lv_binding_key *key,
                                          const lv_mono_time *now,
                                          lv_binding_state *out_state,
                                          lv_binding_record *out,
                                          lv_diag *diag)
{
    uint32_t i;
    uint32_t matches = 0u;
    lv_disposal_host *h = NULL;
    lv_err err;

    if (arena == NULL || key == NULL || out_state == NULL ||
        out == NULL) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    *out_state = LV_BINDING_STATE_CORRUPT;
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock(&g_dh_host_lock) != 0) {
        return dh_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DISPOSAL_HOST_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < DH_MAX_OPEN_HOSTS; ++i) {
        if (g_dh_hosts[i] != NULL && g_dh_hosts[i]->cfg.arena == arena) {
            matches += 1u;
            h = g_dh_hosts[i];
        }
    }
    pthread_mutex_unlock(&g_dh_host_lock);
    if (matches != 1u || h == NULL || h->cfg.store == NULL ||
        h->cfg.store->get_binding == NULL) {
        return dh_fail(diag, LV_E_NOT_READY,
                       LV_REASON_DISPOSAL_UNAVAILABLE,
                       LVMPS_DISPOSAL_HOST_DETAIL_BINDING_STATE, __LINE__);
    }
    err = h->cfg.store->get_binding(h->cfg.store_handle,
                                    (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                    key, NULL, now, out_state, out, diag);
    if (err != LV_OK || *out_state != LV_BINDING_STATE_ACTIVE) {
        return err;
    }
    if (out->kind == (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING &&
        out->u.disposal.disposal_kind ==
            (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        const lv_disposal_ops *v1 = NULL;
        const lv_disposal_ext_ops *ext = NULL;
        uint64_t load_id = 0u;
        lv_cell_id pcell = {0u, 0u, 0u};
        lv_diag pd;
        lv_err pe;
        lvmps_diag_clear(&pd);
        pe = h->cfg.resolve_provider == NULL
                 ? LV_E_NOT_READY
                 : h->cfg.resolve_provider(h->cfg.resolve_ctx, out, &v1,
                                           &ext, &load_id, &pcell, &pd);
        if (pe != LV_OK || (v1 == NULL && ext == NULL)) {
            if (diag != NULL) {
                *diag = pd;
                if (diag->status == LV_OK) {
                    diag->status = LV_E_NOT_READY;
                }
                if (diag->reason == LV_REASON_NONE) {
                    diag->reason = LV_REASON_DISPOSAL_UNAVAILABLE;
                }
                diag->component = "lvmps.kernel.disposal_host";
                diag->component_version = DH_COMPONENT_VERSION;
                diag->detail =
                    LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
                diag->location = "lookup_binding.provider";
            }
            return LV_E_NOT_READY;
        }
    }
    return LV_OK;
}

static const lv_disposal_host_ops g_host_ops = {
    .api_version = LVMPS_DISPOSAL_HOST_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_disposal_host_ops),
    .ctx = NULL,
    .open = op_open,
    .close = op_close,
    .handle = op_handle,
    .get_binding = op_get_binding,
    .stats = op_stats
};

const lv_disposal_host_ops *lvmps_disposal_host_ops_v1(void)
{
    return &g_host_ops;
}
