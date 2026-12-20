/* M10 WP-08 assembly stage-8/9 test utility (implementation-side tests).
 *
 * Real host: arena/handle/CellCore/fault log/gate + real type system (CIC
 * decider + base checkers/types sealed) + real authorization, mode, constraint,
 * slots, protocol-system and assembly services. The disposal host uses real
 * faults service and a public-ABI in-memory binding store fixture so real
 * DisposalBinding lookup/validation is exercised without git.
 *
 * ASCII-only by contract.
 */
#ifndef M10_ASSEMBLY_TEST_UTIL_H
#define M10_ASSEMBLY_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/assembly.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include <lvmps/protocol.h>

#include "unit/m1_type_test_util.h"

#include "internal/assembly/assembly_internal.h"
#include "internal/auth/auth_internal.h"
#include "internal/constraint/constraint_internal.h"
#include "internal/modes/modes_internal.h"
#include "internal/protocol/protocol_internal.h"
#include "internal/slots/slots_internal.h"

extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_disposal_host_ops *lvmps_disposal_host_ops_v1(void);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M10A_REALM M1TY_REALM
#define M10A_ISSUE UINT64_C(0x4D313041)

typedef struct m10a_store {
    lv_binding_record recs[16];
    uint32_t n;
    uint64_t seq;
} m10a_store;

static inline lv_err m10a_store_append(lv_store *store,
                                       const lv_store_log_append *spec,
                                       lv_store_log_append_result *out,
                                       lv_diag *diag) {
    m10a_store *s = (m10a_store *)store;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    s->seq += 1u;
    out->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = spec->required_durability;
    out->persisted = 1u;
    out->sequence = s->seq;
    out->writer_id = spec->writer_id;
    return LV_OK;
}

static inline int m10a_key_eq(const lv_binding_key *a,
                              const lv_binding_key *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

static inline lv_err m10a_store_get(lv_store *store, uint32_t kind,
                                    const lv_binding_key *key,
                                    const char *structure_commit,
                                    const lv_mono_time *now,
                                    lv_binding_state *out_state,
                                    lv_binding_record *out, lv_diag *diag) {
    m10a_store *s = (m10a_store *)store;
    uint32_t i;
    (void)structure_commit;
    *out_state = (lv_binding_state)0;
    memset(out, 0, sizeof(*out));
    for (i = 0u; i < s->n; ++i) {
        lv_binding_record *r = &s->recs[i];
        if (r->kind != kind || !m10a_key_eq(&r->key, key)) {
            continue;
        }
        {
            lv_binding_validation val;
            lv_diag vd;
            lv_err err;
            memset(&val, 0, sizeof(val));
            val.struct_size = (uint32_t)sizeof(val);
            lvmps_diag_clear(&vd);
            *out = *r;
            err = lvmps_binding_validate(r, now, &val, &vd);
            if (err != LV_OK) {
                *out_state = LV_BINDING_STATE_CORRUPT;
                if (diag != NULL) {
                    *diag = vd;
                    diag->detail = LVMPS_BINDING_DETAIL_CORRUPT;
                }
                return LV_E_TYPE_MISMATCH;
            }
            *out_state = val.state;
            if (val.state == LV_BINDING_STATE_ACTIVE) {
                lvmps_diag_clear(diag);
                return LV_OK;
            }
            if (val.state == LV_BINDING_STATE_EXPIRED) {
                if (diag != NULL) {
                    lvmps_diag_clear(diag);
                    diag->status = LV_E_LEASE_EXPIRED;
                    diag->reason = LV_REASON_LEASE_EXPIRED;
                    diag->detail = LVMPS_BINDING_DETAIL_EXPIRED;
                }
                return LV_E_LEASE_EXPIRED;
            }
            if (diag != NULL) {
                lvmps_diag_clear(diag);
                diag->status = LV_E_OUT_OF_SCOPE;
                diag->reason = LV_REASON_OUT_OF_SCOPE;
                diag->detail = LVMPS_BINDING_DETAIL_REVOKED;
            }
            return LV_E_OUT_OF_SCOPE;
        }
    }
    *out_state = LV_BINDING_STATE_ABSENT;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = LV_E_NOT_READY;
        diag->reason = LV_REASON_NOT_READY;
        diag->detail = LVMPS_BINDING_DETAIL_ABSENT;
    }
    return LV_E_NOT_READY;
}

static const lv_store_ops g_m10a_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = m10a_store_append,
    .get_binding = m10a_store_get
};

static inline lv_err m10a_clock(void *ctx, lv_mono_time *out) {
    (void)ctx;
    return lvmps_clock_mono(out);
}

static inline lv_err m10a_resolve_provider(void *ctx,
                                           const lv_binding_record *binding,
                                           const lv_disposal_ops **out_v1,
                                           const lv_disposal_ext_ops **out_ext,
                                           uint64_t *out_load_id,
                                           lv_cell_id *out_cell, lv_diag *diag) {
    int *unavailable = (int *)ctx;
    (void)binding;
    (void)out_load_id;
    (void)out_cell;
    if (out_v1 != NULL) {
        *out_v1 = NULL;
    }
    if (out_ext != NULL) {
        *out_ext = NULL;
    }
    if (unavailable != NULL && *unavailable != 0) {
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            diag->detail = LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
        }
        return LV_E_NOT_READY;
    }
    return LV_E_NOT_READY;
}

typedef struct m10a_env {
    m1ty_env ty;
    lv_cell_id root;
    lv_cell_id prov0;
    lv_cell_id prov1;
    void *cstate;
    lv_constraint_ops *cops;
    void *astate;
    lv_kernel_auth_ops *aops;
    void *mstate;
    lv_mode_service_ops *mops;
    lv_slots_service *sstate;
    lv_slots_ops *sops;
    const lv_protocol_system_ops *ps;
    void *ps_state;
    const lv_assembly_ops *as;
    void *as_state;
    m10a_store store;
    lv_faults *faults;
    lv_disposal_host *dh;
    int provider_unavailable;
    int with_disposal;
    uint64_t auth_root;
    uint64_t auth_prov0;
    uint64_t auth_prov1;
    uint64_t echo_hash;
    uint64_t slot_id;
    uint64_t seq;
    lv_diag diag;
} m10a_env;

static inline lv_op_id m10a_op(m10a_env *e) {
    lv_op_id op;
    e->seq += 1u;
    op.issuance_domain = M10A_ISSUE;
    op.boot_generation = 1u;
    op.sequence = e->seq;
    return op;
}

static inline lv_protocol_governance m10a_gov(m10a_env *e) {
    lv_protocol_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = M10A_REALM;
    g.op = m10a_op(e);
    g.actor = e->root;
    g.control_gen = 1u;
    g.controller = e->root;
    g.auth_version = e->auth_root;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    return g;
}

static inline lv_err m10a_add_cell(m10a_env *e, lv_cell_id parent,
                                   uint32_t roles, lv_cell_id *out) {
    lv_cell_spec s;
    lv_err err;
    memset(&s, 0, sizeof(s));
    s.parent = parent;
    s.mode = (uint32_t)LV_MODE_RESTRICTED;
    s.roles = roles;
    s.max_inflight = 4u;
    err = lvmps_cell_core_add(e->ty.cells, &s, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->ty.cells, out,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->ty.cells, out,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->ty.cells, out,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    return err;
}

static inline lv_err m10a_bind_auth(m10a_env *e, lv_cell_id cell,
                                    uint64_t *out_version) {
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    lv_err err;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = cell;
    in.policy_version = 1u;
    in.binding_gen = 1u;
    in.task_gen = 1u;
    err = e->aops->bind(e->aops->ctx, &in, &out, NULL);
    if (err == LV_OK && out_version != NULL) {
        *out_version = out.auth_version;
    }
    return err;
}

static inline lv_protocol_definition m10a_echo(lv_protocol_method *m,
                                               lv_protocol_capability *c) {
    lv_protocol_definition d;
    memset(&d, 0, sizeof(d));
    memset(m, 0, sizeof(*m) * LVMPS_PROTOCOL_METHOD_MAX);
    memset(c, 0, sizeof(*c) * LVMPS_PROTOCOL_CAPABILITY_MAX);
    m[0].name = "echo";
    m[0].signature = "echo(bytes)->bytes";
    c[0].name = "notify";
    c[0].name_hash = lvmps_fnv1a64("notify", 6u);
    d.struct_size = (uint32_t)sizeof(d);
    d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    d.protocol_id = "demo.m10";
    d.protocol_version = 1u;
    d.major = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "assembly m10";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = "idempotent";
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

static inline int m10a_start(m10a_env *e, int with_disposal) {
    lv_kernel_plugin_env env;
    lv_slots_config scfg;
    lv_protocol_system_config pcfg;
    lv_assembly_service_config acfg;
    lv_protocol_domain_spec dom;
    lv_protocol_domain_record drec;
    lv_protocol_definition def;
    lv_protocol_record rec;
    lv_protocol_governance gov;
    lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    if (m1ty_env_start(&e->ty, 1, 0) != LV_OK) {
        return 0;
    }
    e->with_disposal = with_disposal;
    if (m10a_add_cell(e, (lv_cell_id){0u, 0u, 0u},
                      (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, &e->root) != LV_OK ||
        m10a_add_cell(e, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                      &e->prov0) != LV_OK ||
        m10a_add_cell(e, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                      &e->prov1) != LV_OK) {
        return 0;
    }
    env = e->ty.env;
    env.cell = e->root;
    env.plugin_id = "test.assembly.m10";
    env.plugin_id_hash = lvmps_fnv1a64("test.assembly.m10", 17u);
    env.plugin_version = 1u;
    if (lvmps_auth_service_create(&env, &e->astate, &e->aops) != LV_OK ||
        m10a_bind_auth(e, e->root, &e->auth_root) != LV_OK ||
        m10a_bind_auth(e, e->prov0, &e->auth_prov0) != LV_OK ||
        m10a_bind_auth(e, e->prov1, &e->auth_prov1) != LV_OK) {
        return 0;
    }
    if (lvmps_mode_service_create(&env, NULL, &e->mstate, &e->mops) != LV_OK) {
        return 0;
    }
    if (lvmps_constraint_service_create(&env, &e->cstate, &e->cops) != LV_OK) {
        return 0;
    }
    if (lvmps_slots_service_create(&env, &e->sstate) != LV_OK) {
        return 0;
    }
    e->sops = &e->sstate->ops;
    memset(&scfg, 0, sizeof(scfg));
    scfg.struct_size = (uint32_t)sizeof(scfg);
    scfg.arena = e->ty.arena;
    scfg.cells = e->ty.cells;
    scfg.gate = e->ty.gate;
    scfg.faults = e->ty.faults;
    scfg.max_slots = 8u;
    scfg.max_leases = 8u;
    scfg.max_backends = 4u;
    if (e->sops->configure(e->sops->ctx, &scfg, NULL) != LV_OK) {
        return 0;
    }
    if (lvmps_protocol_system_create(&e->ps_state, &e->ps) != LV_OK) {
        return 0;
    }
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->ty.arena;
    pcfg.cells = e->ty.cells;
    pcfg.gate = e->ty.gate;
    pcfg.faults = e->ty.faults;
    pcfg.max_definitions = 8u;
    pcfg.max_instances = 8u;
    pcfg.max_groups = 8u;
    pcfg.max_implementations = 8u;
    pcfg.max_domains = 4u;
    if (e->ps->configure(e->ps->ctx, &pcfg, NULL) != LV_OK) {
        return 0;
    }
    if (with_disposal != 0) {
        lv_faults_config fcfg;
        lv_disposal_host_config hcfg;
        memset(&fcfg, 0, sizeof(fcfg));
        fcfg.struct_size = (uint32_t)sizeof(fcfg);
        fcfg.arena = e->ty.arena;
        fcfg.store = &g_m10a_store_ops;
        fcfg.store_handle = (lv_store *)&e->store;
        fcfg.writer_id = 21u;
        fcfg.max_facts = 32u;
        fcfg.max_audits = 128u;
        fcfg.max_pending_reports = 4u;
        fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
        fcfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
        fcfg.report_policy.batch_limit = 4u;
        fcfg.report_policy.max_pending = 4u;
        fcfg.report_policy.max_retries = 1u;
        fcfg.clock = m10a_clock;
        if (lvmps_faults_ops_v1()->open(NULL, &fcfg, &e->faults,
                                        &e->diag) != LV_OK) {
            return 0;
        }
        memset(&hcfg, 0, sizeof(hcfg));
        hcfg.struct_size = (uint32_t)sizeof(hcfg);
        hcfg.arena = e->ty.arena;
        hcfg.faults = lvmps_faults_ops_v1();
        hcfg.faults_handle = e->faults;
        hcfg.store = &g_m10a_store_ops;
        hcfg.store_handle = (lv_store *)&e->store;
        hcfg.resolve_provider = m10a_resolve_provider;
        hcfg.resolve_ctx = &e->provider_unavailable;
        hcfg.host_id_hash = 0xAA55u;
        hcfg.default_timeout_ns = 5000u;
        hcfg.default_budget_steps = 50u;
        hcfg.max_attempts_cap = 4u;
        hcfg.clock = m10a_clock;
        if (lvmps_disposal_host_ops_v1()->open(NULL, &hcfg, &e->dh,
                                               &e->diag) != LV_OK) {
            return 0;
        }
    }
    if (lvmps_assembly_create(&e->as_state, &e->as) != LV_OK) {
        return 0;
    }
    memset(&acfg, 0, sizeof(acfg));
    acfg.struct_size = (uint32_t)sizeof(acfg);
    acfg.arena = e->ty.arena;
    acfg.cells = e->ty.cells;
    acfg.gate = e->ty.gate;
    acfg.faults = e->ty.faults;
    acfg.max_assemblies = 8u;
    if (e->as->configure(e->as->ctx, &acfg, &e->diag) != LV_OK) {
        return 0;
    }
    memset(&dom, 0, sizeof(dom));
    memset(&drec, 0, sizeof(drec));
    dom.struct_size = (uint32_t)sizeof(dom);
    dom.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
    dom.realm = M10A_REALM;
    dom.domain_name = "assembly.m10";
    dom.system_cell = e->root;
    dom.controller = e->root;
    dom.control_gen = 1u;
    drec.struct_size = (uint32_t)sizeof(drec);
    if (e->ps->register_domain(e->ps->ctx, &dom, &drec, &e->diag) != LV_OK) {
        return 0;
    }
    def = m10a_echo(m, c);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    gov = m10a_gov(e);
    if (e->ps->register_definition(e->ps->ctx, &def, &gov, &rec,
                                   &e->diag) != LV_OK) {
        return 0;
    }
    e->echo_hash = rec.content_hash;
    return 1;
}

static inline void m10a_stop(m10a_env *e) {
    lv_diag d;
    lvmps_diag_clear(&d);
    if (e->as_state != NULL) {
        lvmps_assembly_destroy(e->as_state);
        e->as_state = NULL;
    }
    if (e->ps_state != NULL) {
        lvmps_protocol_system_destroy(e->ps_state);
        e->ps_state = NULL;
    }
    if (e->sstate != NULL) {
        lvmps_slots_service_destroy(e->sstate);
        e->sstate = NULL;
    }
    if (e->cstate != NULL) {
        lvmps_constraint_service_destroy(e->cstate);
        e->cstate = NULL;
    }
    if (e->mstate != NULL) {
        lvmps_mode_service_destroy(e->mstate);
        e->mstate = NULL;
    }
    if (e->astate != NULL) {
        (void)lvmps_auth_service_destroy(e->astate);
        e->astate = NULL;
    }
    if (e->dh != NULL) {
        lvmps_disposal_host_ops_v1()->close(e->dh, &d);
        e->dh = NULL;
    }
    if (e->faults != NULL) {
        lvmps_faults_ops_v1()->close(e->faults, &d);
        e->faults = NULL;
    }
    m1ty_env_stop(&e->ty);
}

typedef struct m10a_bundle {
    lv_config_layer layers[4];
    lv_config_entry cfg_entries[4][2];
    lv_assembly_config cfg;
    lv_protocol_definition defs[1];
    lv_protocol_method m[1][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[1][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_impl_ref refs[1];
    const char *cap_ptrs[1];
    lv_assembly_implementation impl[1];
    lv_assembly_component comp[1];
    lv_group_protocol_req greq[1];
    lv_module_group grp[1];
    lv_assembly_group_binding gb[1];
    lv_assembly_admission adm[2];
    lv_allow_entry view[2];
    lv_assembly_service_entry ent[1];
    lv_assembly_request req;
} m10a_bundle;

static inline void m10a_build(m10a_env *e, m10a_bundle *b,
                              lv_cell_id provider) {
    uint32_t s;
    uint32_t i;
    static const char *keys[4] = {"entry.port", "module_group.g",
                                  "run_group.r", "plugin.p"};
    static const char *scopes[4] = {"entry", "module_group", "run_group",
                                    "plugin"};
    memset(b, 0, sizeof(*b));
    for (s = 0u; s < 4u; ++s) {
        b->cfg_entries[s][0].struct_size = (uint32_t)sizeof(lv_config_entry);
        b->cfg_entries[s][0].segment = s + 1u;
        b->cfg_entries[s][0].key = keys[s];
        b->cfg_entries[s][0].value = "v1";
        b->cfg_entries[s][0].carrier = "harness";
        b->cfg_entries[s][0].key_location = "argv";
        b->cfg_entries[s][0].scope = scopes[s];
        b->cfg_entries[s][0].version = 1u;
        b->layers[s].entries = b->cfg_entries[s];
        b->layers[s].count = 1u;
    }
    b->cfg.struct_size = (uint32_t)sizeof(b->cfg);
    b->cfg.config_version = 7u;
    b->cfg.segment_count = 4u;
    b->cfg.segments = b->layers;
    b->defs[0] = m10a_echo(b->m[0], b->c[0]);
    b->cap_ptrs[0] = "notify";
    memset(&b->refs[0], 0, sizeof(b->refs[0]));
    b->refs[0].protocol_id = "demo.m10";
    b->refs[0].protocol_version = 1u;
    b->refs[0].content_hash = e->echo_hash;
    b->refs[0].capability_count = 1u;
    b->refs[0].capabilities = &b->cap_ptrs[0];
    memset(&b->impl[0], 0, sizeof(b->impl[0]));
    b->impl[0].struct_size = (uint32_t)sizeof(b->impl[0]);
    b->impl[0].cell = provider;
    b->impl[0].load_id = 77u;
    b->impl[0].plugin_id = "plug.m10";
    b->impl[0].plugin_id_hash = lvmps_fnv1a64("plug.m10", 8u);
    b->impl[0].plugin_version = 1u;
    b->impl[0].handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    b->impl[0].impl_count = 1u;
    b->impl[0].impls = b->refs;
    memset(&b->comp[0], 0, sizeof(b->comp[0]));
    b->comp[0].struct_size = (uint32_t)sizeof(b->comp[0]);
    b->comp[0].flags = (uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY;
    b->comp[0].cell = provider;
    memset(&b->greq[0], 0, sizeof(b->greq[0]));
    b->greq[0].protocol_id = "demo.m10";
    b->greq[0].protocol_version = 1u;
    b->greq[0].content_hash = e->echo_hash;
    memset(&b->grp[0], 0, sizeof(b->grp[0]));
    b->grp[0].struct_size = (uint32_t)sizeof(b->grp[0]);
    b->grp[0].group_id = "group.m10";
    b->grp[0].group_version = 1u;
    b->grp[0].match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    b->grp[0].protocol_count = 1u;
    b->grp[0].protocols = b->greq;
    memset(&b->gb[0], 0, sizeof(b->gb[0]));
    b->gb[0].struct_size = (uint32_t)sizeof(b->gb[0]);
    b->gb[0].group_id = "group.m10";
    b->gb[0].group_version = 1u;
    for (i = 0u; i < 2u; ++i) {
        memset(&b->view[i], 0, sizeof(b->view[i]));
        b->view[i].effect_kind = LVMPS_ALLOW_ANY;
        memset(&b->adm[i], 0, sizeof(b->adm[i]));
        b->adm[i].struct_size = (uint32_t)sizeof(b->adm[i]);
        b->adm[i].cell = i == 0u ? e->prov0 : e->prov1;
        b->adm[i].view.struct_size = (uint32_t)sizeof(b->adm[i].view);
        b->adm[i].view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        b->adm[i].view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        b->adm[i].view.entry_count = 1u;
        b->adm[i].view.entry_size = (uint32_t)sizeof(lv_allow_entry);
        b->adm[i].view.entries = &b->view[i];
        b->adm[i].auth_version = 0u;
        b->adm[i].binding_gen = 1u;
        b->adm[i].task_gen = 1u;
        b->adm[i].disposal_version = 0u;
        b->adm[i].service_gen = 1u;
        b->adm[i].mode = (uint32_t)LV_MODE_RESTRICTED;
    }
    memset(&b->ent[0], 0, sizeof(b->ent[0]));
    b->ent[0].struct_size = (uint32_t)sizeof(b->ent[0]);
    b->ent[0].flags = (uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY;
    b->ent[0].provider = provider;
    b->ent[0].protocol_version = 1u;
    b->ent[0].content_hash = e->echo_hash;
    b->req.struct_size = (uint32_t)sizeof(b->req);
    b->req.realm = M10A_REALM;
    b->req.parent = e->root;
    b->req.config = b->cfg;
    b->req.definition_count = 1u;
    b->req.definitions = b->defs;
    b->req.group_count = 1u;
    b->req.groups = b->grp;
    b->req.implementation_count = 1u;
    b->req.implementations = b->impl;
    b->req.component_count = 1u;
    b->req.components = b->comp;
    b->req.group_binding_count = 1u;
    b->req.group_bindings = b->gb;
    b->req.admission_count = 1u;
    b->req.admissions = b->adm;
    b->req.entry_count = 1u;
    b->req.entries = b->ent;
}

static inline lv_err m10a_pin_memory(m10a_env *e, lv_type_pin *pin) {
    lv_type_record rec;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    if (e->ty.ts->get_type(e->ty.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &rec,
                           &e->diag) != LV_OK) {
        return LV_E_NOT_READY;
    }
    memset(pin, 0, sizeof(*pin));
    pin->struct_size = (uint32_t)sizeof(*pin);
    pin->format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin->type_id = rec.type_id;
    pin->type_version = rec.type_version;
    pin->content_hash = rec.content_hash;
    return LV_OK;
}

static inline void m10a_store_clear(m10a_env *e) { e->store.n = 0u; }

static inline int m10a_store_add(m10a_env *e, lv_cell_id cell, uint64_t gen,
                                 uint32_t disposal_kind, int expired,
                                 int revoked, int corrupt, uint64_t *out_hash) {
    lv_binding_record r;
    lv_binding_validation val;
    lv_diag d;
    if (e->store.n >= 16u) {
        return 0;
    }
    memset(&r, 0, sizeof(r));
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    lvmps_diag_clear(&d);
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = revoked != 0 ? (uint32_t)LV_BINDING_FLAG_REVOKED : 0u;
    r.key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    r.key.realm = cell.realm;
    r.key.cell = cell;
    r.record_generation = gen;
    r.boot_generation = lvmps_boot_generation();
    r.expires_at_ns = expired != 0 ? 1u : 0u;
    r.u.disposal.disposal_kind = disposal_kind;
    r.u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r.u.disposal.issuer_id_hash = 0x12345u;
    if (disposal_kind == (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        r.u.disposal.provider_path_class = (uint32_t)LV_DISPOSAL_FAST;
        r.u.disposal.provider_api_version = LVMPS_DISPOSAL_API_VERSION;
        r.u.disposal.provider_version = 1u;
        r.u.disposal.provider_id_hash = 0x9999u;
    }
    r.content_hash = 0u;
    r.content_hash = lvmps_binding_content_hash(&r);
    if (r.content_hash == 0u) {
        return 0;
    }
    if (corrupt != 0) {
        r.content_hash ^= 1u;
    }
    (void)val;
    (void)d;
    e->store.recs[e->store.n] = r;
    e->store.n += 1u;
    if (out_hash != NULL) {
        *out_hash = r.content_hash;
    }
    return 1;
}

static inline lv_err m10a_advance_all(m10a_env *e, uint64_t id, uint32_t upto,
                                      lv_assembly_stage_record *fail_rec) {
    lv_err err = LV_OK;
    for (;;) {
        lv_assembly_info info;
        lv_assembly_stage_record sr;
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        if (e->as->get(e->as->ctx, id, &info, NULL) != LV_OK ||
            info.stages_completed >= upto) {
            break;
        }
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        err = e->as->advance(e->as->ctx, id, &sr, NULL);
        if (fail_rec != NULL) {
            *fail_rec = sr;
        }
        if (err != LV_OK) {
            return err;
        }
    }
    return err;
}

static inline void m10a_neg_result(int code, const char *reason) {
    (void)printf("LVMPS-NEG-RESULT exit=%d reason=%s side_effect=0\n", code,
                 reason);
    (void)fflush(stdout);
}

#endif /* M10_ASSEMBLY_TEST_UTIL_H */
