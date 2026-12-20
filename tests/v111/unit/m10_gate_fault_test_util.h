/* Shared helpers for the M10 WP-06 gate-origin fault observer tests. */
#ifndef LVMPS_M10_GATE_FAULT_TEST_UTIL_H
#define LVMPS_M10_GATE_FAULT_TEST_UTIL_H

#include "unit/gate_test_common.h"

#include "internal/cell/gate_internal.h"

#include <stdint.h>
#include <string.h>

#define GF_MAX_CAPTURE 64

typedef struct gf_capture {
    int calls;
    lv_err ret;
    lv_fault_fact facts[GF_MAX_CAPTURE];
    uint8_t evidence[GF_MAX_CAPTURE][LVMPS_FAULT_EVIDENCE_MAX];
    char detail[GF_MAX_CAPTURE][LVMPS_FAULT_DETAIL_MAX + 1u];
} gf_capture;

static inline void gf_capture_init(gf_capture *c, lv_err ret) {
    memset(c, 0, sizeof(*c));
    c->ret = ret;
}

static inline lv_err gf_observe_cb(void *ctx, const lv_fault_fact *fact,
                                   lv_diag *out_diag) {
    gf_capture *c = (gf_capture *)ctx;
    int i = c->calls;
    if (i < GF_MAX_CAPTURE) {
        c->facts[i] = *fact;
        if (fact->evidence.data != NULL && fact->evidence.len > 0u) {
            size_t n = fact->evidence.len <= (size_t)LVMPS_FAULT_EVIDENCE_MAX
                           ? fact->evidence.len
                           : (size_t)LVMPS_FAULT_EVIDENCE_MAX;
            memcpy(c->evidence[i], fact->evidence.data, n);
            c->facts[i].evidence.data = c->evidence[i];
        } else {
            c->facts[i].evidence.data = NULL;
        }
        if (fact->detail != NULL) {
            (void)snprintf(c->detail[i], sizeof(c->detail[i]), "%s",
                           fact->detail);
            c->facts[i].detail = c->detail[i];
        }
    }
    if (out_diag != NULL) {
        out_diag->status = c->ret == LV_OK ? LV_E_NOT_READY : c->ret;
        out_diag->reason = c->ret == LV_OK ? LV_REASON_NONE
                                           : LV_REASON_NOT_READY;
        out_diag->detail = "test.observer_failure";
    }
    c->calls += 1;
    return c->ret;
}

static inline lv_fault_observer gf_make_observer(gf_capture *c) {
    lv_fault_observer o;
    memset(&o, 0, sizeof(o));
    o.api_version = (uint32_t)LVMPS_FAULT_OBSERVER_API_VERSION;
    o.struct_size = (uint32_t)sizeof(o);
    o.ctx = c;
    o.observe = gf_observe_cb;
    return o;
}

static inline lv_err gf_gate_create_observed(test_env *e,
                                              const lv_fault_observer *observer,
                                              uint32_t required_kinds,
                                              uint32_t max_tickets,
                                              lv_gate **out) {
    lv_gate_config cfg;
    lv_err err;
    *out = NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e->arena;
    cfg.handles = e->handles;
    cfg.cells = e->cells;
    cfg.faults = e->faults;
    cfg.issuance_domain = 11u;
    cfg.max_hooks = 8u;
    cfg.max_tickets = max_tickets;
    cfg.required_hook_kinds = required_kinds;
    cfg.flags = 0u;
    cfg.fault_observer = observer;
    err = lvmps_gate_create(&cfg, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_gate_set_versions(*out, &e->root, &e->versions, NULL);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_gate_set_versions(*out, &e->child, &e->versions, NULL);
}

static inline lv_err gf_request(lv_gate *gate, const lv_cell_id *actor,
                                lv_gate_request *req) {
    lv_err err;
    memset(req, 0, sizeof(*req));
    err = lvmps_gate_op_id(gate, &req->op);
    if (err != LV_OK) {
        return err;
    }
    req->actor = *actor;
    req->mode = (uint32_t)LV_MODE_RESTRICTED;
    req->effect_kind = (uint32_t)LV_EFFECT_NONE;
    req->reserved_units = 1u;
    req->flags = 0u;
    req->reserved = 0u;
    return LV_OK;
}

static inline lv_err gf_env_req(lv_gate *gate, test_env *e,
                                const lv_cell_id *actor,
                                lv_gate_request *req) {
    lv_err err = gf_request(gate, actor, req);
    if (err != LV_OK) {
        return err;
    }
    req->target = e->target;
    req->versions = e->versions;
    req->deadline = test_time_in_ms(60000u);
    return LV_OK;
}

static inline lv_gate_stats gf_stats(const lv_gate *gate) {
    lv_gate_stats s;
    memset(&s, 0, sizeof(s));
    (void)lvmps_gate_stats(gate, &s);
    return s;
}

static inline uint32_t gf_fault_count(lv_fault_log *log) {
    uint32_t n = 0u;
    (void)lvmps_fault_count(log, &n);
    return n;
}

static inline int gf_cell_zero(const lv_cell_id *c) {
    return c->realm == 0u && c->instance == 0u && c->generation == 0u;
}

typedef struct gf_hook {
    int calls;
    lv_tri verdict;
    lv_err ret;
    lv_err dec_status;
    lv_reason reason;
    lv_evidence evidence;
    uint8_t ev_buf[LVMPS_FAULT_EVIDENCE_MAX];
} gf_hook;

static inline void gf_hook_init(gf_hook *h) {
    memset(h, 0, sizeof(*h));
    h->verdict = LV_TRI_LEGAL;
    h->ret = LV_OK;
    h->dec_status = LV_OK;
    h->reason = LV_REASON_NONE;
}

static inline void gf_hook_set_evidence(gf_hook *h, uint32_t kind,
                                        uint32_t version, uint32_t flags,
                                        const void *data, size_t len) {
    memset(&h->evidence, 0, sizeof(h->evidence));
    h->evidence.kind = kind;
    h->evidence.version = version;
    h->evidence.flags = flags;
    if (data != NULL && len > 0u) {
        size_t n = len <= (size_t)LVMPS_FAULT_EVIDENCE_MAX
                       ? len
                       : (size_t)LVMPS_FAULT_EVIDENCE_MAX;
        memcpy(h->ev_buf, data, n);
        h->evidence.data = h->ev_buf;
        h->evidence.len = n;
        h->evidence.digest = lvmps_fnv1a64(h->ev_buf, n);
    }
}

static inline lv_err gf_hook_eval(void *ctx, const lv_gate_request *req,
                                  lv_hook_decision *out) {
    gf_hook *h = (gf_hook *)ctx;
    (void)req;
    h->calls += 1;
    out->verdict = h->verdict;
    out->status = h->dec_status;
    out->reason = h->reason;
    out->evidence = h->evidence;
    return h->ret;
}

static inline lv_gate_hook gf_make_hook(uint32_t kind, uint32_t path_class,
                                        const char *id, uint32_t version,
                                        gf_hook *h) {
    lv_gate_hook hook;
    memset(&hook, 0, sizeof(hook));
    hook.api_version = (uint32_t)LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = kind;
    hook.path_class = path_class;
    hook.flags = 0u;
    hook.id = id;
    hook.id_hash = lvmps_fnv1a64(id, strlen(id));
    hook.version = version;
    hook.reserved = 0u;
    hook.ctx = h;
    hook.evaluate = gf_hook_eval;
    return hook;
}

/* A valid unrelated full fact for direct lv_faults_ops.emit calls. */
static inline void gf_valid_fact(lv_fault_fact *f, lv_cell_id subject) {
    memset(f, 0, sizeof(*f));
    f->struct_size = (uint32_t)sizeof(*f);
    f->record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f->mode = (uint32_t)LV_MODE_RESTRICTED;
    f->phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    f->reason = (uint32_t)LV_REASON_VERSION_MISMATCH;
    f->category = (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    f->effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    f->default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f->actual_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    f->fallback_used = 0u;
    f->subject = subject;
    f->domain = subject;
    f->execution_generation = subject.generation;
    f->detail = "test.direct_fact";
}

#endif /* LVMPS_M10_GATE_FAULT_TEST_UTIL_H */
