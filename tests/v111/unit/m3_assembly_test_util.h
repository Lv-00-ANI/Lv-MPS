/* Shared setup/request helpers for M3 assembly negative/adversarial tests. */
#ifndef M3_ASSEMBLY_TEST_UTIL_H
#define M3_ASSEMBLY_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/assembly.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/protocol.h>

#include <lvmps/kernel/auth.h>

#include "internal/assembly/assembly_internal.h"
#include "internal/auth/auth_internal.h"
#include "internal/constraint/constraint_internal.h"
#include "internal/protocol/protocol_internal.h"
#include "internal/slots/slots_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M3A_ARENA_BYTES (8u * 1024u * 1024u)
#define M3A_REALM 0x4D334141ull
#define M3A_ISSUE 0x4D334141ull

typedef struct m3a_env {
    void *arena_mem;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_handle_table *handles;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_constraint_ops *cops;
    void *cstate;
    void *auth_state;
    lv_kernel_auth_ops *auth_ops;
    lv_slots_service *sstate;
    lv_slots_ops *sops;
    const lv_protocol_system_ops *ps;
    void *ps_state;
    const lv_assembly_ops *as;
    void *as_state;
    lv_cell_id root;
    lv_cell_id prov0;
    lv_cell_id prov1;
    uint64_t echo_hash;
    uint64_t seq;
} m3a_env;

typedef struct m3a_bundle {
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
    lv_assembly_admission adm[1];
    lv_allow_entry view[1];
    lv_assembly_service_entry ent[1];
    lv_assembly_request req;
} m3a_bundle;

static inline lv_op_id m3a_op(m3a_env *e) {
    lv_op_id op;
    e->seq += 1u;
    op.issuance_domain = M3A_ISSUE;
    op.boot_generation = 1u;
    op.sequence = e->seq;
    return op;
}

static inline lv_protocol_governance m3a_gov(m3a_env *e) {
    lv_protocol_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = M3A_REALM;
    g.op = m3a_op(e);
    g.actor = e->root;
    g.control_gen = 1u;
    g.controller = e->root;
    g.auth_version = 1u;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    return g;
}

static inline lv_err m3a_cell(lv_cell_core *cells, lv_cell_id parent,
                              uint32_t roles, lv_cell_id *out) {
    lv_cell_spec s;
    lv_err err;
    memset(&s, 0, sizeof(s));
    s.parent = parent;
    s.mode = (uint32_t)LV_MODE_RESTRICTED;
    s.roles = roles;
    s.max_inflight = 4u;
    err = lvmps_cell_core_add(cells, &s, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_LOADING);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_READY);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_RUNNING);
}

static inline lv_protocol_definition m3a_echo(lv_protocol_method *m,
                                              lv_protocol_capability *c,
                                              const char *id) {
    lv_protocol_definition d;
    memset(&d, 0, sizeof(d));
    memset(m, 0, sizeof(*m) * LVMPS_PROTOCOL_METHOD_MAX);
    memset(c, 0, sizeof(*c) * LVMPS_PROTOCOL_CAPABILITY_MAX);
    m[0].name = "echo";
    m[0].signature = "echo(bytes)->bytes";
    c[0].name = "notify";
    c[0].name_hash = 0xa8c0303dbbba6c3cull;
    d.struct_size = (uint32_t)sizeof(d);
    d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    d.protocol_id = id;
    d.protocol_version = 1u;
    d.major = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "assembly neg";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = "idempotent";
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

static inline int m3a_bind_auth(m3a_env *e, lv_cell_id cell) {
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = cell;
    in.policy_version = 1u;
    in.binding_gen = 1u;
    in.task_gen = 1u;
    return e->auth_ops->bind(e->auth_ops->ctx, &in, &out, NULL) == LV_OK;
}

static inline int m3a_setup(m3a_env *e) {
    lv_cell_core_config ccfg;
    lv_handle_config hcfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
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
    e->arena_mem = malloc(M3A_ARENA_BYTES + 64u);
    if (e->arena_mem == NULL) {
        return 0;
    }
    {
        uintptr_t p = (uintptr_t)e->arena_mem;
        p = (p + 63u) & ~(uintptr_t)63u;
        if (lvmps_arena_create((void *)p, M3A_ARENA_BYTES, &e->arena) !=
            LV_OK) {
            return 0;
        }
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M3A_REALM;
    ccfg.max_cells = 32u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return 0;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M3A_ISSUE;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 32u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return 0;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 32u;
    fcfg.reserved = 8u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return 0;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M3A_ISSUE;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 16u;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) {
        return 0;
    }
    if (m3a_cell(e->cells, (lv_cell_id){0u, 0u, 0u},
                 (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, &e->root) != LV_OK ||
        m3a_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                 &e->prov0) != LV_OK ||
        m3a_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                 &e->prov1) != LV_OK) {
        return 0;
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.cell = e->root;
    env.arena = e->arena;
    env.handles = e->handles;
    env.cells = e->cells;
    env.gate = e->gate;
    env.faults = e->faults;
    env.plugin_id = "test.assembly.neg";
    env.plugin_id_hash = lvmps_fnv1a64("test.assembly.neg", 17u);
    env.plugin_version = 1u;
    if (lvmps_auth_service_create(&env, &e->auth_state, &e->auth_ops) !=
            LV_OK ||
        !m3a_bind_auth(e, e->root) || !m3a_bind_auth(e, e->prov0) ||
        !m3a_bind_auth(e, e->prov1)) {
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
    scfg.arena = e->arena;
    scfg.cells = e->cells;
    scfg.gate = e->gate;
    scfg.faults = e->faults;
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
    pcfg.arena = e->arena;
    pcfg.cells = e->cells;
    pcfg.gate = e->gate;
    pcfg.faults = e->faults;
    pcfg.max_definitions = 8u;
    pcfg.max_instances = 8u;
    pcfg.max_groups = 8u;
    pcfg.max_implementations = 8u;
    pcfg.max_domains = 4u;
    if (e->ps->configure(e->ps->ctx, &pcfg, NULL) != LV_OK) {
        return 0;
    }
    if (lvmps_assembly_create(&e->as_state, &e->as) != LV_OK) {
        return 0;
    }
    memset(&acfg, 0, sizeof(acfg));
    acfg.struct_size = (uint32_t)sizeof(acfg);
    acfg.arena = e->arena;
    acfg.cells = e->cells;
    acfg.gate = e->gate;
    acfg.faults = e->faults;
    acfg.max_assemblies = 8u;
    if (e->as->configure(e->as->ctx, &acfg, NULL) != LV_OK) {
        return 0;
    }
    /* initial domain root + one registered definition for stage 3 */
    memset(&dom, 0, sizeof(dom));
    memset(&drec, 0, sizeof(drec));
    dom.struct_size = (uint32_t)sizeof(dom);
    dom.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
    dom.realm = M3A_REALM;
    dom.domain_name = "assembly.neg";
    dom.system_cell = e->root;
    dom.controller = e->root;
    dom.control_gen = 1u;
    drec.struct_size = (uint32_t)sizeof(drec);
    if (e->ps->register_domain(e->ps->ctx, &dom, &drec, NULL) != LV_OK) {
        return 0;
    }
    def = m3a_echo(m, c, "demo.neg");
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    gov = m3a_gov(e);
    if (e->ps->register_definition(e->ps->ctx, &def, &gov, &rec, NULL) !=
        LV_OK) {
        return 0;
    }
    e->echo_hash = rec.content_hash;
    return 1;
}

/* Build a valid single-protocol, single-entry request; callers may mutate the
 * bundle fields before begin(). */
static inline void m3a_build(m3a_env *e, m3a_bundle *b,
                             lv_cell_id impl_cell, lv_cell_id adm_cell,
                             lv_cell_id entry_provider) {
    uint32_t s;
    static const char *keys[4] = {"entry.port", "module_group.g", "run_group.r",
                                  "plugin.p"};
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
    b->cfg_entries[0][1].struct_size = (uint32_t)sizeof(lv_config_entry);
    b->cfg_entries[0][1].segment = 1u;
    b->cfg_entries[0][1].key = "entry.mode";
    b->cfg_entries[0][1].value = "strict";
    b->cfg_entries[0][1].carrier = "harness";
    b->cfg_entries[0][1].key_location = "argv";
    b->cfg_entries[0][1].scope = "entry";
    b->cfg_entries[0][1].version = 1u;
    b->layers[0].count = 2u;
    b->cfg.struct_size = (uint32_t)sizeof(b->cfg);
    b->cfg.config_version = 7u;
    b->cfg.segment_count = 4u;
    b->cfg.segments = b->layers;

    b->defs[0] = m3a_echo(b->m[0], b->c[0], "demo.neg");
    b->cap_ptrs[0] = "notify";
    memset(&b->refs[0], 0, sizeof(b->refs[0]));
    b->refs[0].protocol_id = "demo.neg";
    b->refs[0].protocol_version = 1u;
    b->refs[0].content_hash = e->echo_hash;
    b->refs[0].capability_count = 1u;
    b->refs[0].capabilities = &b->cap_ptrs[0];
    memset(&b->impl[0], 0, sizeof(b->impl[0]));
    b->impl[0].struct_size = (uint32_t)sizeof(b->impl[0]);
    b->impl[0].cell = impl_cell;
    b->impl[0].load_id = 77u;
    b->impl[0].plugin_id = "plug.neg";
    b->impl[0].plugin_id_hash = lvmps_fnv1a64("plug.neg", 8u);
    b->impl[0].plugin_version = 1u;
    b->impl[0].handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    b->impl[0].impl_count = 1u;
    b->impl[0].impls = b->refs;

    memset(&b->comp[0], 0, sizeof(b->comp[0]));
    b->comp[0].struct_size = (uint32_t)sizeof(b->comp[0]);
    b->comp[0].flags = (uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY;
    b->comp[0].cell = impl_cell;

    memset(&b->greq[0], 0, sizeof(b->greq[0]));
    b->greq[0].protocol_id = "demo.neg";
    b->greq[0].protocol_version = 1u;
    b->greq[0].content_hash = e->echo_hash;
    memset(&b->grp[0], 0, sizeof(b->grp[0]));
    b->grp[0].struct_size = (uint32_t)sizeof(b->grp[0]);
    b->grp[0].group_id = "group.neg";
    b->grp[0].group_version = 1u;
    b->grp[0].match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    b->grp[0].protocol_count = 1u;
    b->grp[0].protocols = b->greq;
    memset(&b->gb[0], 0, sizeof(b->gb[0]));
    b->gb[0].struct_size = (uint32_t)sizeof(b->gb[0]);
    b->gb[0].group_id = "group.neg";
    b->gb[0].group_version = 1u;

    memset(&b->view[0], 0, sizeof(b->view[0]));
    b->view[0].effect_kind = LVMPS_ALLOW_ANY;
    memset(&b->adm[0], 0, sizeof(b->adm[0]));
    b->adm[0].struct_size = (uint32_t)sizeof(b->adm[0]);
    b->adm[0].cell = adm_cell;
    b->adm[0].view.struct_size = (uint32_t)sizeof(b->adm[0].view);
    b->adm[0].view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    b->adm[0].view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    b->adm[0].view.entry_count = 1u;
    b->adm[0].view.entry_size = (uint32_t)sizeof(lv_allow_entry);
    b->adm[0].view.entries = &b->view[0];
    b->adm[0].binding_gen = 1u;
    b->adm[0].task_gen = 1u;
    b->adm[0].service_gen = 1u;
    b->adm[0].mode = (uint32_t)LV_MODE_RESTRICTED;

    memset(&b->ent[0], 0, sizeof(b->ent[0]));
    b->ent[0].struct_size = (uint32_t)sizeof(b->ent[0]);
    b->ent[0].flags = (uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY;
    b->ent[0].provider = entry_provider;
    b->ent[0].protocol_version = 1u;
    b->ent[0].content_hash = e->echo_hash;

    b->req.struct_size = (uint32_t)sizeof(b->req);
    b->req.realm = M3A_REALM;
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

static inline lv_err m3a_advance_all(m3a_env *e, uint64_t id, uint32_t upto,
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
        if (err != LV_OK) {
            if (fail_rec != NULL) {
                *fail_rec = sr;
            }
            return err;
        }
    }
    return err;
}

static inline void m3a_teardown(m3a_env *e) {
    lvmps_assembly_destroy((void *)e->as);
    lvmps_protocol_system_destroy((void *)e->ps);
    lvmps_slots_service_destroy(e->sstate);
    lvmps_constraint_service_destroy(e->cstate);
    (void)lvmps_auth_service_destroy(e->auth_state);
    free(e->arena_mem);
    e->arena_mem = NULL;
}

static inline void m3a_neg_result(int code, const char *reason) {
    (void)printf("LVMPS-NEG-RESULT exit=%d reason=%s side_effect=0\n", code,
                 reason);
    (void)fflush(stdout);
}

#endif /* M3_ASSEMBLY_TEST_UTIL_H */
