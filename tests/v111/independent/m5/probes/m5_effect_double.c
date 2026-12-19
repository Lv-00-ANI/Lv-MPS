/* M5 effect boundary double implementation (see header). */
#include "m5_effect_double.h"
#include "m5_model.h"

#include <stdio.h>
#include <string.h>

static m5_ed_item *ed_find(m5_ed *ed, uint64_t id) {
    for (int i = 0; i < ed->n_items; i++) {
        if (ed->items[i].rec.contribution_id == id) {
            return &ed->items[i];
        }
    }
    return NULL;
}

static lv_err ed_get_contribution(const lv_effects *effects, uint64_t id,
                                  lv_contribution_record *out, lv_diag *diag) {
    m5_ed *ed = (m5_ed *)(uintptr_t)effects;
    m5_ed_item *it = ed_find(ed, id);
    if (it == NULL) {
        if (diag != NULL) {
            diag->status = LV_E_STALE_HANDLE;
            diag->reason = LV_REASON_HANDLE_STALE;
            diag->detail = "m5v.ed.unknown";
        }
        return LV_E_STALE_HANDLE;
    }
    *out = it->rec;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ed_get_template(const lv_effects *effects, uint64_t template_id,
                              uint64_t template_version,
                              lv_disposal_template *out, lv_diag *diag) {
    m5_ed *ed = (m5_ed *)(uintptr_t)effects;
    for (int i = 0; i < ed->n_tmpl; i++) {
        if (ed->tmpl[i].template_id == template_id &&
            ed->tmpl[i].template_version == template_version) {
            *out = ed->tmpl[i];
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
    }
    if (diag != NULL) {
        diag->status = LV_E_STALE_HANDLE;
        diag->reason = LV_REASON_HANDLE_STALE;
        diag->detail = "m5v.ed.template_unknown";
    }
    return LV_E_STALE_HANDLE;
}

static lv_err ed_dispose(lv_effects *effects,
                         const lv_effect_dispose_request *req,
                         lv_effect_dispose_result *out, lv_diag *diag) {
    m5_ed *ed = (m5_ed *)(uintptr_t)effects;
    m5_ed_item *it = ed_find(ed, req->contribution_id);
    int oob;
    if (it == NULL) {
        if (diag != NULL) {
            diag->status = LV_E_STALE_HANDLE;
            diag->reason = LV_REASON_HANDLE_STALE;
            diag->detail = "m5v.ed.unknown";
        }
        return LV_E_STALE_HANDLE;
    }
    it->dispose_calls += 1;
    ed->dispose_total += 1;
    if (ed->dispose_order_n < M5_ED_MAX_ITEMS) {
        ed->dispose_order[ed->dispose_order_n++] = req->contribution_id;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->contribution_id = it->rec.contribution_id;
    out->disposal_record_id = it->rec.disposal.record_id;
    out->record_generation = it->rec.record_generation + 1u;
    out->template_id = it->rec.disposal.template_id;
    out->template_version = it->rec.disposal.template_version;
    out->template_hash = it->rec.disposal.template_hash;
    out->requester_id_hash = req->requester_id_hash;
    out->deadline = req->deadline;
    out->attempts = 1u;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_NONE;
    oob = it->rec.boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND;
    switch (it->mode) {
    case M5_ED_OK:
        out->outcome = (uint32_t)(oob ? LV_EFFECT_DISPOSE_COMPENSATED
                                        : LV_EFFECT_DISPOSE_UNDONE);
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED;
        out->state = (uint32_t)(oob ? LV_CONTRIBUTION_COMPENSATED
                                        : LV_CONTRIBUTION_UNDONE);
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-dispose-verified");
        it->rec.state = out->state;
        it->rec.record_generation += 1u;
        break;
    case M5_ED_UNKNOWN:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN;
        out->state = (uint32_t)LV_CONTRIBUTION_UNKNOWN;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-dispose-unknown");
        it->rec.state = (uint32_t)LV_CONTRIBUTION_UNKNOWN;
        it->rec.record_generation += 1u;
        break;
    case M5_ED_CLAIM_UNVERIFIED:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->flags = 0u;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-dispose-unverified");
        break;
    case M5_ED_CLAIM_NO_EVIDENCE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED;
        out->state = (uint32_t)LV_CONTRIBUTION_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        it->rec.state = (uint32_t)LV_CONTRIBUTION_UNDONE;
        it->rec.record_generation += 1u;
        break;
    case M5_ED_STATE_NOT_UPDATED:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED;
        out->state = (uint32_t)LV_CONTRIBUTION_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-dispose-stale-state");
        break;
    case M5_ED_ALREADY_DONE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED |
                     LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE;
        out->state = (uint32_t)LV_CONTRIBUTION_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-already-done");
        it->rec.state = (uint32_t)LV_CONTRIBUTION_UNDONE;
        it->rec.record_generation += 1u;
        break;
    case M5_ED_SKIPPED_NO_EVIDENCE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_SKIPPED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        break;
    case M5_ED_REFUSED:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_REFUSED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        break;
    case M5_ED_FAILED_RESIDUAL:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL;
        out->residual = 1u;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-residual");
        break;
    case M5_ED_FAILED_NOCHANGE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        out->flags = 0u;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->diag.status = LV_E_NOT_READY;
        out->diag.reason = LV_REASON_NOT_READY;
        break;
    case M5_ED_PARTIAL:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-partial");
        break;
    case M5_ED_EXTERNAL_FORWARD:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-external-forward");
        break;
    case M5_ED_ENTRY_UNAVAILABLE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_ENTRY_UNAVAILABLE;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        break;
    case M5_ED_SKIPPED_WITH_EVIDENCE:
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_SKIPPED;
        out->flags = LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED;
        out->state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-skipped-evidence");
        break;
    default:
        break;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ed_resolve(lv_effects *effects,
                         const lv_effect_resolution *records, uint32_t count,
                         lv_effect_resolve_result *out, lv_diag *diag) {
    m5_ed *ed = (m5_ed *)(uintptr_t)effects;
    (void)records; (void)count;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (ed == NULL) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

void m5_ed_init(m5_ed *ed) {
    memset(ed, 0, sizeof(*ed));
    ed->ops.api_version = LVMPS_EFFECT_API_VERSION;
    ed->ops.struct_size = (uint32_t)sizeof(ed->ops);
    ed->ops.ctx = ed;
    ed->ops.get_contribution = ed_get_contribution;
    ed->ops.get_template = ed_get_template;
    ed->ops.dispose = ed_dispose;
    ed->ops.resolve = ed_resolve;
}

lv_err m5_ed_add_template(m5_ed *ed, uint64_t id, uint64_t version,
                          uint32_t boundary, uint32_t disposal_kind,
                          uint32_t effect_kind, lv_cell_id target_domain) {
    lv_disposal_template *t;
    if (ed->n_tmpl >= M5_ED_MAX_TEMPLATES) {
        return LV_E_POOL_FULL;
    }
    t = &ed->tmpl[ed->n_tmpl++];
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->disposal_kind = disposal_kind;
    t->boundary = boundary;
    t->effect_kind = effect_kind;
    t->template_id = id;
    t->template_version = version;
    t->target_domain = target_domain;
    return LV_OK;
}

lv_err m5_ed_add_item(m5_ed *ed, const m5_ed_item_spec *s) {
    m5_ed_item *it;
    lv_disposal_template *t = NULL;
    if (ed->n_items >= M5_ED_MAX_ITEMS) {
        return LV_E_POOL_FULL;
    }
    for (int i = 0; i < ed->n_tmpl; i++) {
        if (ed->tmpl[i].template_id == s->template_id &&
            ed->tmpl[i].template_version == s->template_version) {
            t = &ed->tmpl[i];
            break;
        }
    }
    if (t == NULL) {
        return LV_E_STALE_HANDLE;
    }
    it = &ed->items[ed->n_items++];
    memset(it, 0, sizeof(*it));
    (void)snprintf(it->target, sizeof(it->target), "%s",
                   s->target != NULL ? s->target : "m5v-target");
    (void)snprintf(it->dedup, sizeof(it->dedup), "%s",
                   s->dedup != NULL ? s->dedup : "m5v-dedup");
    it->rec.struct_size = (uint32_t)sizeof(it->rec);
    it->rec.flags = s->flags;
    it->rec.state = s->state;
    it->rec.disposal_kind = t->disposal_kind;
    it->rec.boundary = t->boundary;
    it->rec.effect_kind = t->effect_kind;
    it->rec.contribution_id = s->id;
    it->rec.effect_domain_id = s->domain_id;
    it->rec.domain = s->domain;
    it->rec.task = s->task;
    it->rec.instance = s->instance;
    it->rec.resource_owner = s->resource_owner;
    it->rec.execution_generation = s->execgen;
    it->rec.op = s->op;
    it->rec.target_ref = it->target;
    it->rec.target_ref_hash = m5v_fnv1a64(it->target, strlen(it->target));
    it->rec.target_generation = 1u;
    it->rec.expected_version = 2u;
    it->rec.version = 3u;
    it->rec.disposal.template_id = t->template_id;
    it->rec.disposal.template_version = t->template_version;
    it->rec.disposal.template_hash = t->content_hash;
    it->rec.disposal.record_id = s->id * 16u + 1u;
    it->rec.disposal.record_generation = 1u;
    it->rec.responsible = "m5v-owner";
    it->rec.responsible_hash = m5v_fnv1a64("m5v-owner", 9u);
    it->rec.handover_ref = s->handover_ref;
    it->rec.dedup_key = it->dedup;
    it->rec.dedup_key_hash = m5v_fnv1a64(it->dedup, strlen(it->dedup));
    it->rec.evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-record-evidence");
    it->rec.record_generation = 1u;
    it->mode = M5_ED_OK;
    return LV_OK;
}

void m5_ed_set_mode(m5_ed *ed, uint64_t id, int mode) {
    m5_ed_item *it = ed_find(ed, id);
    if (it != NULL) {
        it->mode = mode;
    }
}

void m5_ed_set_state(m5_ed *ed, uint64_t id, uint32_t state) {
    m5_ed_item *it = ed_find(ed, id);
    if (it != NULL) {
        it->rec.state = state;
        it->rec.record_generation += 1u;
    }
}

uint32_t m5_ed_get_state(m5_ed *ed, uint64_t id) {
    m5_ed_item *it = ed_find(ed, id);
    return it != NULL ? it->rec.state : 0u;
}

int m5_ed_calls(m5_ed *ed, uint64_t id) {
    m5_ed_item *it = ed_find(ed, id);
    return it != NULL ? it->dispose_calls : -1;
}

void m5_ed_set_deps(m5_ed *ed, uint64_t id, const lv_contribution_dep *deps,
                    int n) {
    m5_ed_item *it = ed_find(ed, id);
    if (it == NULL || n < 0 || n > M5_ED_MAX_DEPS) {
        return;
    }
    for (int i = 0; i < n; i++) {
        it->deps[i] = deps[i];
    }
    it->rec.deps = n > 0 ? it->deps : NULL;
    it->rec.dep_count = (uint32_t)n;
}
