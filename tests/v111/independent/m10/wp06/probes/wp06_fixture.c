/* WP-06 independent public-ABI gate/fault fixture implementation. */
#define _POSIX_C_SOURCE 200809L
#include "wp06_fixture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const lv_faults_ops *lvmps_faults_ops_v1(void);

uint64_t wp06_fnv(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

const char *wp06_err_name(lv_err err) {
    return lvmps_err_name(err);
}

const lv_faults_ops *wp06_builtin_faults_ops(void) {
    return lvmps_faults_ops_v1();
}

static void wp06_capture_clear(wp06_capture *c) {
    memset(c, 0, sizeof(*c));
}

static void wp06_capture_fact(wp06_capture *c, const lv_fault_fact *fact) {
    wp06_capture_clear(c);
    c->fact = *fact;
    c->ev_ptr_seen = fact->evidence.data;
    c->detail_ptr_seen = fact->detail;
    c->fact_ptr_seen = (const void *)fact;
    if (fact->evidence.data != NULL && fact->evidence.len > 0u &&
        fact->evidence.len <= sizeof(c->evidence)) {
        memcpy(c->evidence, fact->evidence.data, fact->evidence.len);
        c->fact.evidence.data = c->evidence;
    } else {
        c->fact.evidence.data = NULL;
        c->fact.evidence.len = 0u;
    }
    if (fact->detail != NULL) {
        size_t n = strlen(fact->detail);
        if (n > LVMPS_FAULT_DETAIL_MAX) {
            n = LVMPS_FAULT_DETAIL_MAX;
        }
        memcpy(c->detail, fact->detail, n);
        c->detail[n] = '\0';
        c->fact.detail = c->detail;
        c->has_detail = 1;
    } else {
        c->detail[0] = '\0';
        c->fact.detail = NULL;
        c->has_detail = 0;
    }
    c->valid = 1;
}

void wp06_observer_init(wp06_observer *obs, uint32_t return_code) {
    memset(obs, 0, sizeof(*obs));
    obs->iface.api_version = LVMPS_FAULT_OBSERVER_API_VERSION;
    obs->iface.struct_size = (uint32_t)sizeof(lv_fault_observer);
    obs->iface.ctx = obs;
    obs->iface.observe = wp06_observer_cb;
    obs->return_code = return_code;
}

lv_err wp06_observer_cb(void *ctx, const lv_fault_fact *fact, lv_diag *out_diag) {
    wp06_observer *obs = (wp06_observer *)ctx;
    if (obs == NULL) {
        return LV_E_INTERNAL;
    }
    obs->calls++;
    if (fact != NULL) {
        wp06_capture_fact(&obs->last, fact);
        if (obs->history_count < 8u) {
            obs->history[obs->history_count++] = *fact;
        }
        if (obs->stats_gate != NULL) {
            memset(&obs->stats_at_call, 0, sizeof(obs->stats_at_call));
            if (lvmps_gate_stats(obs->stats_gate, &obs->stats_at_call) == LV_OK) {
                obs->have_stats = 1;
            }
        }
        if (obs->on_call != NULL) {
            obs->on_call(obs, fact);
        }
        if (obs->hostile_mutate) {
            lv_fault_fact *mutable_fact = (lv_fault_fact *)(uintptr_t)fact;
            mutable_fact->phase = 0u;
            mutable_fact->category = 0u;
            mutable_fact->reason = 0u;
            mutable_fact->default_action = 0u;
            mutable_fact->actual_action = 0u;
            mutable_fact->flags = 0xFFFFFFFFu;
            mutable_fact->subject = (lv_cell_id){0, 0, 0};
            mutable_fact->detail = "hostile.mutated";
            mutable_fact->evidence.len = 0u;
        }
    }
    if (obs->hostile_diag && out_diag != NULL) {
        memset(out_diag, 0, sizeof(*out_diag));
        out_diag->status = LV_OK;
        out_diag->reason = LV_REASON_NONE;
        out_diag->flags = 0u;
        out_diag->component = "observer.lie";
        out_diag->location = "observer.lie";
        out_diag->detail = "observer.lie";
    }
    return (lv_err)obs->return_code;
}

lv_gate_versions wp06_versions(void) {
    lv_gate_versions v;
    memset(&v, 0, sizeof(v));
    v.view_epoch = 11u;
    v.service_gen = 12u;
    v.binding_gen = 13u;
    v.task_gen = 14u;
    v.type_version = 15u;
    v.auth_version = 16u;
    v.constraint_version = 17u;
    v.disposal_version = 18u;
    return v;
}

static lv_err wp06_cell_make(wp06_fx *fx, lv_cell_id *out) {
    lv_cell_spec spec;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = (lv_cell_id){0, 0, 0};
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.roles = 0u;
    spec.image_ref = 0x575036u;
    spec.max_inflight = 8u;
    spec.quota_units = 1024u;
    err = lvmps_cell_core_add(fx->cells, &spec, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(fx->cells, out, (uint32_t)LV_CELL_LOADING);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(fx->cells, out, (uint32_t)LV_CELL_READY);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_cell_core_transition(fx->cells, out, (uint32_t)LV_CELL_RUNNING);
}

static lv_err wp06_handle_make(wp06_fx *fx, lv_cell_id owner, uint32_t mode,
                               lv_handle *out) {
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = WP06_TARGET_TYPE;
    spec.mode = mode;
    spec.flags = 0u;
    spec.reserved = 0u;
    return lvmps_handle_issue(fx->handles, &spec, out);
}

lv_err wp06_fx_init(wp06_fx *fx, uint32_t minimal_capacity, uint32_t minimal_reserved) {
    lv_err err;
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;

    memset(fx, 0, sizeof(*fx));
    fx->issuance = UINT64_C(0x57503036);
    fx->arena_bytes = WP06_ARENA_BYTES;
    fx->arena_mem = (uint8_t *)aligned_alloc(64u, fx->arena_bytes);
    if (fx->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena);
    if (err != LV_OK) {
        return err;
    }
    fx->boot_gen = lvmps_boot_generation();
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = fx->issuance;
    hcfg.boot_generation = fx->boot_gen;
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 64u;
    err = lvmps_handle_table_create(fx->arena, &hcfg, &fx->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = fx->arena;
    ccfg.realm = UINT64_C(0x57503652);
    ccfg.max_cells = 16u;
    err = lvmps_cell_core_create(&ccfg, &fx->cells);
    if (err != LV_OK) {
        return err;
    }
    if (minimal_capacity >= 1u) {
        memset(&fcfg, 0, sizeof(fcfg));
        fcfg.capacity = minimal_capacity;
        fcfg.reserved = minimal_reserved < minimal_capacity ? minimal_reserved : 0u;
        err = lvmps_fault_log_create(fx->arena, &fcfg, &fx->minimal);
        if (err != LV_OK) {
            return err;
        }
    }
    err = wp06_cell_make(fx, &fx->actor);
    if (err != LV_OK) {
        return err;
    }
    err = wp06_cell_make(fx, &fx->actor2);
    if (err != LV_OK) {
        return err;
    }
    err = wp06_handle_make(fx, fx->actor, (uint32_t)LV_MODE_RESTRICTED, &fx->target);
    if (err != LV_OK) {
        return err;
    }
    err = wp06_handle_make(fx, fx->actor, (uint32_t)LV_MODE_UNRESTRICTED, &fx->target_unrestricted);
    if (err != LV_OK) {
        return err;
    }
    return wp06_handle_make(fx, fx->actor2, (uint32_t)LV_MODE_RESTRICTED, &fx->target2);
}

void wp06_fx_destroy(wp06_fx *fx) {
    if (fx == NULL) {
        return;
    }
    free(fx->arena_mem);
    memset(fx, 0, sizeof(*fx));
}

void wp06_cfg(wp06_fx *fx, const lv_fault_observer *observer,
               uint32_t required_hook_kinds, uint32_t flags,
               uint32_t max_hooks, uint32_t max_tickets,
               lv_gate_config *out) {
    memset(out, 0, sizeof(*out));
    out->arena = fx->arena;
    out->handles = fx->handles;
    out->cells = fx->cells;
    out->faults = fx->minimal;
    out->issuance_domain = fx->issuance;
    out->max_hooks = max_hooks;
    out->max_tickets = max_tickets;
    out->required_hook_kinds = required_hook_kinds;
    out->flags = flags;
    out->fault_observer = observer;
}

lv_err wp06_gate_new(wp06_fx *fx, const lv_fault_observer *observer,
                     uint32_t required_hook_kinds, uint32_t flags,
                     uint32_t max_hooks, uint32_t max_tickets,
                     lv_gate **out) {
    lv_gate_config cfg;
    lv_gate_versions v = wp06_versions();
    lv_err err;

    wp06_cfg(fx, observer, required_hook_kinds, flags, max_hooks, max_tickets, &cfg);
    err = lvmps_gate_create(&cfg, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_gate_set_versions(*out, &fx->actor, &v, NULL);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_gate_set_versions(*out, &fx->actor2, &v, NULL);
}

void wp06_request(wp06_fx *fx, lv_gate *gate, lv_cell_id actor, lv_handle target,
                  uint32_t target_type, uint32_t mode, uint32_t effect_kind,
                  uint64_t units, lv_gate_request *out) {
    lv_mono_time now;
    memset(out, 0, sizeof(*out));
    (void)lvmps_gate_op_id(gate, &out->op);
    out->actor = actor;
    out->target = target;
    out->target_type = target_type;
    out->mode = mode;
    out->effect_kind = effect_kind;
    out->reserved_units = units;
    out->versions = wp06_versions();
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    out->deadline.boot_generation = now.boot_generation != 0u ? now.boot_generation : fx->boot_gen;
    out->deadline.ns = now.ns + UINT64_C(60000000000);
    out->disposal_ref = 0u;
    out->flags = 0u;
    out->reserved = 0u;
}

void wp06_hook_init(lv_gate_hook *h, uint32_t kind, uint32_t path_class,
                    const char *id, uint32_t version, void *ctx,
                    lv_err (*evaluate)(void *, const lv_gate_request *, lv_hook_decision *)) {
    memset(h, 0, sizeof(*h));
    h->api_version = LVMPS_GATE_HOOK_API_VERSION;
    h->kind = kind;
    h->path_class = path_class;
    h->flags = 0u;
    h->id = id;
    h->id_hash = wp06_fnv(id, strlen(id));
    h->version = version;
    h->reserved = 0u;
    h->ctx = ctx;
    h->evaluate = evaluate;
}

static lv_err wp06_clock(void *ctx, lv_mono_time *out) {
    (void)ctx;
    return lvmps_clock_mono(out);
}

void wp06_faults_cfg(wp06_fx *fx, uint32_t max_facts, uint32_t max_audits,
                     lv_faults_config *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->arena = fx->arena;
    out->writer_id = 0x57503657u;
    out->max_facts = max_facts;
    out->max_audits = max_audits;
    out->max_pending_reports = 8u;
    out->report_policy.struct_size = (uint32_t)sizeof(out->report_policy);
    out->report_policy.flags = 0u;
    out->report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    out->report_policy.batch_limit = 4u;
    out->report_policy.max_pending = 8u;
    out->report_policy.max_retries = 0u;
    out->report_policy.reserved_slots = 0u;
    out->report_policy.deadline = (lv_mono_time){0, 0};
    out->clock = wp06_clock;
    out->clock_ctx = NULL;
}

lv_err wp06_faults_open(wp06_fx *fx, uint32_t max_facts, uint32_t max_audits,
                        lv_faults **out) {
    const lv_faults_ops *ops = wp06_builtin_faults_ops();
    lv_faults_config cfg;
    lv_diag diag;
    if (ops == NULL || ops->open == NULL) {
        return LV_E_INTERNAL;
    }
    wp06_faults_cfg(fx, max_facts, max_audits, &cfg);
    lvmps_diag_clear(&diag);
    *out = NULL;
    return ops->open(ops->ctx, &cfg, out, &diag);
}
