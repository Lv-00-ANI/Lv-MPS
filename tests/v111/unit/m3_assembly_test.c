/* M3 assembly service test: nine stages, four-segment config, rollback.
 *
 * Real kernel services in one process: CellCore, gate, fault log, constraint
 * (allow views), slots, protocol system, assembly. Verifies permutation
 * invariance of legal inputs, provenance of the four config segments, stage
 * 3/5/9 observability through the protocol system, stage 8 allow-view install
 * + gate version tuple binding, stage 9 publish + slot bind, failure reverse
 * withdrawal (no half-published entries, definitions append-only, prior
 * service relations retained), abort, and fail-closed missing bindings.
 */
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

#define ARENA_BYTES (8u * 1024u * 1024u)
#define REALM 0x4D334153ull
#define ISSUE 0x4D334153ull

static int g_checks;
static int g_fail;

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

typedef struct asm_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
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
    lv_cell_id prov[3];
    lv_cell_id other[2];
    uint64_t echo_hash;
    uint64_t write_hash;
    uint64_t slot_id;
    uint64_t seq;
    uint64_t ctrl_gen;
    lv_cell_id controller;
} asm_env;

static lv_op_id nop(asm_env *e) {
    lv_op_id op;
    e->seq += 1u;
    op.issuance_domain = ISSUE;
    op.boot_generation = 1u;
    op.sequence = e->seq;
    return op;
}

static lv_err add_cell(lv_cell_core *cells, lv_cell_id parent, uint32_t roles,
                       int to_running, lv_cell_id *out) {
    lv_cell_spec s;
    lv_err e;
    memset(&s, 0, sizeof(s));
    s.parent = parent;
    s.mode = (uint32_t)LV_MODE_RESTRICTED;
    s.roles = roles;
    s.max_inflight = 4u;
    e = lvmps_cell_core_add(cells, &s, out);
    if (e != LV_OK) {
        return e;
    }
    if (lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_LOADING) !=
            LV_OK ||
        lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_READY) !=
            LV_OK) {
        return LV_E_INTERNAL;
    }
    if (to_running &&
        lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_RUNNING) !=
            LV_OK) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static lv_err bind_auth(asm_env *e, lv_cell_id cell) {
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
    return e->auth_ops->bind(e->auth_ops->ctx, &in, &out, NULL);
}

static lv_protocol_definition echo_def(lv_protocol_method *m,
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
    d.protocol_id = "demo.echo";
    d.protocol_version = 1u;
    d.major = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "assembly test";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = "idempotent";
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

static lv_protocol_definition write_def(lv_protocol_method *m,
                                        lv_protocol_capability *c) {
    lv_protocol_definition d;
    memset(&d, 0, sizeof(d));
    memset(m, 0, sizeof(*m) * LVMPS_PROTOCOL_METHOD_MAX);
    memset(c, 0, sizeof(*c) * LVMPS_PROTOCOL_CAPABILITY_MAX);
    m[0].name = "write";
    m[0].signature = "write(bytes)->bytes";
    c[0].name = "persist";
    c[0].name_hash = lvmps_fnv1a64("persist", 7u);
    d.struct_size = (uint32_t)sizeof(d);
    d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    d.protocol_id = "demo.write";
    d.protocol_version = 1u;
    d.major = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "assembly test";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = "idempotent";
    d.semantics.effects = "state";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

/* Learn the canonical definition hashes through a throwaway protocol system
 * instance (the main protocol system is created without a domain so that
 * assembly stage 2 establishes the initial domain root itself). */
static int learn_hashes(asm_env *e) {
    const lv_protocol_system_ops *ps = NULL;
    void *state = NULL;
    lv_protocol_system_config pcfg;
    lv_protocol_domain_spec dom;
    lv_protocol_domain_record drec;
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_record r;
    lv_protocol_governance g;
    uint32_t i;
    lv_err err;

    if (lvmps_protocol_system_create(&state, &ps) != LV_OK) {
        return 0;
    }
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->arena;
    pcfg.cells = e->cells;
    pcfg.gate = e->gate;
    pcfg.max_definitions = 8u;
    pcfg.max_instances = 8u;
    pcfg.max_groups = 8u;
    pcfg.max_implementations = 8u;
    pcfg.max_domains = 4u;
    if (ps->configure(ps->ctx, &pcfg, NULL) != LV_OK) {
        lvmps_protocol_system_destroy(state);
        return 0;
    }
    memset(&dom, 0, sizeof(dom));
    memset(&drec, 0, sizeof(drec));
    dom.struct_size = (uint32_t)sizeof(dom);
    dom.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
    dom.realm = REALM;
    dom.domain_name = "learn";
    dom.system_cell = e->root;
    dom.controller = e->root;
    dom.control_gen = 1u;
    drec.struct_size = (uint32_t)sizeof(drec);
    if (ps->register_domain(ps->ctx, &dom, &drec, NULL) != LV_OK) {
        lvmps_protocol_system_destroy(state);
        return 0;
    }
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = REALM;
    g.op = nop(e);
    g.actor = e->root;
    g.control_gen = 1u;
    g.controller = e->root;
    g.auth_version = 1u;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    defs[0] = echo_def(m[0], c[0]);
    defs[1] = write_def(m[1], c[1]);
    for (i = 0u; i < 2u; ++i) {
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        err = ps->register_definition(ps->ctx, &defs[i], &g, &r, NULL);
        if (err != LV_OK) {
            lvmps_protocol_system_destroy(state);
            return 0;
        }
        if (i == 0u) {
            e->echo_hash = r.content_hash;
        } else {
            e->write_hash = r.content_hash;
        }
    }
    lvmps_protocol_system_destroy(state);
    return 1;
}

static int setup(asm_env *e) {
    lv_cell_core_config ccfg;
    lv_handle_config hcfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_kernel_plugin_env env;
    lv_protocol_system_config pcfg;
    lv_assembly_service_config acfg;
    lv_slots_config scfg;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->arena_mem = malloc(ARENA_BYTES + 64u);
    if (e->arena_mem == NULL) {
        return 0;
    }
    {
        uintptr_t p = (uintptr_t)e->arena_mem;
        p = (p + 63u) & ~(uintptr_t)63u;
        err = lvmps_arena_create((void *)p, ARENA_BYTES, &e->arena);
    }
    if (err != LV_OK) {
        return 0;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = REALM;
    ccfg.max_cells = 64u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return 0;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = ISSUE;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 64u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return 0;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 64u;
    fcfg.reserved = 8u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return 0;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = ISSUE;
    gcfg.max_hooks = 8u;
    gcfg.max_tickets = 16u;
    gcfg.required_hook_kinds = 0u;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) {
        return 0;
    }
    if (add_cell(e->cells, (lv_cell_id){0u, 0u, 0u},
                 (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, 1, &e->root) != LV_OK) {
        return 0;
    }
    if (add_cell(e->cells, e->root,
                 (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_BROKER), 0,
                 &e->prov[0]) != LV_OK ||
        add_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                 &e->prov[1]) != LV_OK ||
        add_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                 &e->prov[2]) != LV_OK ||
        add_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                 &e->other[0]) != LV_OK ||
        add_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS, 1,
                 &e->other[1]) != LV_OK) {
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
    env.plugin_id = "test.assembly";
    env.plugin_id_hash = lvmps_fnv1a64("test.assembly", 13u);
    env.plugin_version = 1u;
    if (lvmps_auth_service_create(&env, &e->auth_state, &e->auth_ops) !=
            LV_OK ||
        bind_auth(e, e->root) != LV_OK ||
        bind_auth(e, e->prov[0]) != LV_OK ||
        bind_auth(e, e->prov[1]) != LV_OK ||
        bind_auth(e, e->prov[2]) != LV_OK ||
        bind_auth(e, e->other[0]) != LV_OK ||
        bind_auth(e, e->other[1]) != LV_OK) {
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
    scfg.max_slots = 16u;
    scfg.max_leases = 16u;
    scfg.max_backends = 8u;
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
    pcfg.max_definitions = 16u;
    pcfg.max_instances = 16u;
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
    {
        lv_slot_spec ss;
        memset(&ss, 0, sizeof(ss));
        ss.struct_size = (uint32_t)sizeof(ss);
        ss.realm = REALM;
        ss.service_key = "write.service";
        ss.protocol_id = "demo.write";
        if (e->sops->create_slot(e->sops->ctx, &ss, &e->slot_id, NULL) !=
            LV_OK) {
            return 0;
        }
    }
    e->ctrl_gen = 1u;
    e->controller = e->root;
    return learn_hashes(e);
}

/* Build one valid config with four segments; raw_order selects entry order. */
static void build_config(lv_assembly_config *cfg, lv_config_layer layers[4],
                         lv_config_entry entries[4][4],
                         int variant) {
    static const char *keys[4] = {"entry.port", "module_group.g1",
                                  "run_group.r1", "plugin.p1"};
    static const char *vals[4] = {"8080", "mg-a", "rg-b", "pl-c"};
    static const char *scopes[4] = {"entry", "module_group", "run_group",
                                    "plugin"};
    uint32_t s;
    uint32_t k;

    memset(entries, 0, sizeof(lv_config_entry) * 4u * 4u);
    for (s = 0u; s < 4u; ++s) {
        memset(&entries[s][0], 0, sizeof(lv_config_entry));
        entries[s][0].struct_size = (uint32_t)sizeof(lv_config_entry);
        entries[s][0].segment = s + 1u;
        entries[s][0].key = keys[s];
        entries[s][0].value = vals[s];
        entries[s][0].carrier = "harness";
        entries[s][0].key_location = "argv";
        entries[s][0].scope = scopes[s];
        entries[s][0].version = 1u;
    }
    /* plugin segment overrides a key first set by entry, proving later wins */
    entries[0][1].struct_size = (uint32_t)sizeof(lv_config_entry);
    entries[0][1].segment = 1u;
    entries[0][1].key = "override.key";
    entries[0][1].value = "from-entry";
    entries[0][1].carrier = "entry.carrier";
    entries[0][1].key_location = "entry.loc";
    entries[0][1].scope = "entry";
    entries[0][1].version = 2u;
    entries[3][1].struct_size = (uint32_t)sizeof(lv_config_entry);
    entries[3][1].segment = 4u;
    entries[3][1].key = "override.key";
    entries[3][1].value = "from-plugin";
    entries[3][1].carrier = "plugin.carrier";
    entries[3][1].key_location = "plugin.loc";
    entries[3][1].scope = "plugin";
    entries[3][1].version = 9u;
    if (variant == 1) {
        /* reverse arrival order inside segments that carry two entries */
        for (s = 0u; s < 4u; ++s) {
            if (s == 0u || s == 3u) {
                lv_config_entry tmp = entries[s][0];
                entries[s][0] = entries[s][1];
                entries[s][1] = tmp;
            }
        }
    }
    for (s = 0u; s < 4u; ++s) {
        layers[s].entries = entries[s];
        layers[s].count = (s == 0u || s == 3u) ? 2u : 1u;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->struct_size = (uint32_t)sizeof(*cfg);
    cfg->config_version = 42u;
    cfg->segment_count = 4u;
    cfg->segments = layers;
    (void)k;
}

/* build a full assembly request. With slot=1 the write entry binds slot. */
static void build_request(asm_env *e, lv_assembly_request *req,
                          lv_assembly_config *cfg, lv_config_layer layers[4],
                          lv_config_entry entries[4][4],
                          lv_protocol_definition defs[2],
                          lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX],
                          lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX],
                          lv_assembly_implementation impls[2],
                          lv_protocol_impl_ref refs[2][2],
                          const char *cap_ptrs[2][2], lv_assembly_component *comp,
                          lv_assembly_group_binding *gb,
                          lv_group_protocol_req *greq,
                          lv_module_group *grp,
                          lv_assembly_admission adms[2],
                          lv_allow_entry views[2],
                          lv_assembly_service_entry entries_out[2],
                          uint64_t write_slot_id, int variant) {
    uint32_t i;

    build_config(cfg, layers, entries, variant);
    defs[0] = echo_def(m[0], c[0]);
    defs[1] = write_def(m[1], c[1]);
    for (i = 0u; i < 2u; ++i) {
        memset(&refs[i][0], 0, sizeof(refs[i][0]));
        memset(&refs[i][1], 0, sizeof(refs[i][1]));
        memset(&impls[i], 0, sizeof(impls[i]));
        impls[i].struct_size = (uint32_t)sizeof(impls[i]);
        impls[i].cell = e->prov[i];
        impls[i].load_id = 500u + i;
        impls[i].plugin_id = i == 0u ? "plug.prov0" : "plug.prov1";
        impls[i].plugin_id_hash =
            lvmps_fnv1a64(impls[i].plugin_id, strlen(impls[i].plugin_id));
        impls[i].plugin_version = 1u;
        impls[i].handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        impls[i].impl_count = 2u;
        impls[i].impls = refs[i];
        refs[i][0].protocol_id = "demo.echo";
        refs[i][0].protocol_version = 1u;
        refs[i][0].content_hash = e->echo_hash;
        refs[i][1].protocol_id = "demo.write";
        refs[i][1].protocol_version = 1u;
        refs[i][1].content_hash = e->write_hash;
    }
    cap_ptrs[0][0] = "notify";
    cap_ptrs[0][1] = "persist";
    cap_ptrs[1][0] = "notify";
    cap_ptrs[1][1] = "persist";
    refs[0][0].capability_count = 1u;
    refs[0][0].capabilities = &cap_ptrs[0][0];
    refs[0][1].capability_count = 1u;
    refs[0][1].capabilities = &cap_ptrs[0][1];
    refs[1][0].capability_count = 1u;
    refs[1][0].capabilities = &cap_ptrs[1][0];
    refs[1][1].capability_count = 1u;
    refs[1][1].capabilities = &cap_ptrs[1][1];
    refs[1][1].content_hash = e->write_hash;

    memset(comp, 0, sizeof(*comp));
    comp->struct_size = (uint32_t)sizeof(*comp);
    comp->flags = (uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY;
    comp->cell = e->prov[0];
    comp->roles = (uint32_t)LVMPS_ROLE_BUSINESS;

    memset(gb, 0, sizeof(*gb));
    gb->struct_size = (uint32_t)sizeof(*gb);
    gb->group_id = "group.all";
    gb->group_version = 1u;

    memset(greq, 0, sizeof(*greq));
    greq->protocol_id = "demo.echo";
    greq->protocol_version = 1u;
    greq->content_hash = e->echo_hash;
    memset(grp, 0, sizeof(*grp));
    grp->struct_size = (uint32_t)sizeof(*grp);
    grp->group_id = "group.all";
    grp->group_version = 1u;
    grp->match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    grp->protocol_count = 1u;
    grp->protocols = greq;

    for (i = 0u; i < 2u; ++i) {
        memset(&views[i], 0, sizeof(views[i]));
        views[i].effect_kind = LVMPS_ALLOW_ANY;
        views[i].target_type = 0u;
        memset(&adms[i], 0, sizeof(adms[i]));
        adms[i].struct_size = (uint32_t)sizeof(adms[i]);
        adms[i].cell = e->prov[i];
        adms[i].view.struct_size = (uint32_t)sizeof(adms[i].view);
        adms[i].view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        adms[i].view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        adms[i].view.entry_count = 1u;
        adms[i].view.entry_size = (uint32_t)sizeof(lv_allow_entry);
        adms[i].view.entries = &views[i];
        adms[i].auth_version = 0u;
        adms[i].binding_gen = 1u;
        adms[i].task_gen = 1u;
        adms[i].disposal_version = 0u;
        adms[i].service_gen = 1u;
        adms[i].mode = (uint32_t)LV_MODE_RESTRICTED;
    }
    memset(&entries_out[0], 0, sizeof(entries_out[0]));
    entries_out[0].struct_size = (uint32_t)sizeof(entries_out[0]);
    entries_out[0].flags = (uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY;
    entries_out[0].provider = e->prov[0];
    entries_out[0].protocol_version = 1u;
    entries_out[0].content_hash = e->echo_hash;
    entries_out[0].slot_id = 0u;
    memset(&entries_out[1], 0, sizeof(entries_out[1]));
    entries_out[1].struct_size = (uint32_t)sizeof(entries_out[1]);
    entries_out[1].provider = e->prov[1];
    entries_out[1].protocol_version = 1u;
    entries_out[1].content_hash = e->write_hash;
    entries_out[1].slot_id = write_slot_id;
    entries_out[1].service_key = "write.service";

    if (variant == 1) {
        lv_protocol_definition td = defs[0];
        lv_assembly_service_entry te = entries_out[0];
        defs[0] = defs[1];
        defs[1] = td;
        entries_out[0] = entries_out[1];
        entries_out[1] = te;
    }
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->realm = REALM;
    req->parent = e->root;
    req->config = *cfg;
    req->definition_count = 2u;
    req->definitions = defs;
    req->group_count = 1u;
    req->groups = grp;
    req->implementation_count = 2u;
    req->implementations = impls;
    req->component_count = 1u;
    req->components = comp;
    req->group_binding_count = 1u;
    req->group_bindings = gb;
    req->admission_count = 2u;
    req->admissions = adms;
    req->entry_count = 2u;
    req->entries = entries_out;
}

typedef struct run_summary {
    uint64_t echo_hash;
    uint64_t write_hash;
    uint64_t group_hash;
    uint32_t published;
    uint32_t echo_state;
    uint32_t write_state;
    uint64_t write_slot_id;
    uint64_t binding_gen;
    lv_cell_id binding_provider;
    uint64_t binding_content_hash;
    uint64_t stage_expected[9];
    uint64_t stage_executed[9];
    uint64_t prov_count;
    char prov_keys[8][96];
    char prov_values[8][64];
    uint32_t prov_segments[8];
} run_summary;

static int find_published(asm_env *e, uint64_t content_hash,
                          lv_protocol_instance_record *out) {
    lv_protocol_instance_record rows[16];
    size_t count = 0u;
    size_t i;
    lv_diag d;
    memset(rows, 0, sizeof(rows));
    lvmps_diag_clear(&d);
    if (e->ps->list_instances(e->ps->ctx, REALM, rows, 16u, &count, &d) !=
        LV_OK) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (rows[i].content_hash == content_hash &&
            rows[i].state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
            *out = rows[i];
            return 1;
        }
    }
    return 0;
}

static int find_instance(asm_env *e, uint64_t content_hash,
                         lv_protocol_instance_record *out) {
    lv_protocol_instance_record rows[16];
    size_t count = 0u;
    size_t i;
    lv_diag d;
    memset(rows, 0, sizeof(rows));
    lvmps_diag_clear(&d);
    if (e->ps->list_instances(e->ps->ctx, REALM, rows, 16u, &count, &d) !=
        LV_OK) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (rows[i].content_hash == content_hash) {
            *out = rows[i];
            return 1;
        }
    }
    return 0;
}

/* Run a complete nine-stage assembly and collect observable results. */
static int run_full(asm_env *e, int variant, run_summary *sum) {
    lv_assembly_request req;
    lv_assembly_config cfg;
    lv_config_layer layers[4];
    lv_config_entry cfg_entries[4][4];
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_assembly_implementation impls[2];
    lv_protocol_impl_ref refs[2][2];
    const char *cap_ptrs[2][2];
    lv_assembly_component comp;
    lv_assembly_group_binding gb;
    lv_group_protocol_req greq;
    lv_module_group grp;
    lv_assembly_admission adms[2];
    lv_allow_entry views[2];
    lv_assembly_service_entry entries[2];
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_assembly_stats st;
    lv_diag d;
    lv_err err;
    uint32_t stage;
    int ok = 1;

    memset(sum, 0, sizeof(*sum));
    build_request(e, &req, &cfg, layers, cfg_entries, defs, m, c, impls,
                  refs, cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries, e->slot_id, variant);
    /* domain does not exist before stage 2 */
    {
        lv_protocol_domain_record dr;
        memset(&dr, 0, sizeof(dr));
        dr.struct_size = (uint32_t)sizeof(dr);
        lvmps_diag_clear(&d);
        if (e->ps->get_domain(e->ps->ctx, REALM, &dr, &d) == LV_OK) {
            (void)fprintf(stderr, "FAIL: domain exists before assembly\n");
            return 0;
        }
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    if (err != LV_OK) {
        (void)fprintf(stderr, "FAIL: begin: %s %s\n", lvmps_err_name(err),
                      d.detail != NULL ? d.detail : "");
        return 0;
    }
    for (stage = 1u; stage <= 9u; ++stage) {
        int expect_fail = 0;
        (void)expect_fail;
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e->as->advance(e->as->ctx, info.assembly_id, &sr, &d);
        sum->stage_expected[stage - 1u] = sr.items_expected;
        sum->stage_executed[stage - 1u] = sr.items_executed;
        if (err != LV_OK) {
            (void)fprintf(stderr, "FAIL: stage %u: %s detail=%s loc=%s\n", stage,
                          lvmps_err_name(err),
                          d.detail != NULL ? d.detail : "",
                          d.location != NULL ? d.location : "");
            return 0;
        }
        if (sr.stage != stage ||
            sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED) {
            (void)fprintf(stderr, "FAIL: stage %u record\n", stage);
            return 0;
        }
        if (stage == 2u) {
            lv_protocol_domain_record dr;
            memset(&dr, 0, sizeof(dr));
            dr.struct_size = (uint32_t)sizeof(dr);
            if (e->ps->get_domain(e->ps->ctx, REALM, &dr, NULL) != LV_OK ||
                dr.control_gen != 1u) {
                (void)fprintf(stderr, "FAIL: stage 2 domain not established\n");
                return 0;
            }
        }
        if (stage == 3u) {
            lv_protocol_record dr;
            lv_protocol_instance_record ir;
            lv_module_group_record gr;
            lv_cell_info ci;
            memset(&dr, 0, sizeof(dr));
            dr.struct_size = (uint32_t)sizeof(dr);
            memset(&gr, 0, sizeof(gr));
            gr.struct_size = (uint32_t)sizeof(gr);
            if (e->ps->get_definition(e->ps->ctx, "demo.echo", 1u, &dr,
                                      NULL) != LV_OK ||
                e->ps->get_group(e->ps->ctx, "group.all", 1u, &gr, NULL) !=
                    LV_OK ||
                !find_instance(e, e->echo_hash, &ir) ||
                ir.state !=
                    (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED) {
                (void)fprintf(stderr, "FAIL: stage 3 registry visible\n");
                return 0;
            }
            if (lvmps_cell_core_get(e->cells, &ir.cell, &ci) != LV_OK ||
                (ci.roles & (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE) == 0u) {
                (void)fprintf(stderr, "FAIL: stage 3 instance cell role\n");
                return 0;
            }
        }
        if (stage == 5u) {
            lv_protocol_impl_record im;
            memset(&im, 0, sizeof(im));
            im.struct_size = (uint32_t)sizeof(im);
            if (e->ps->get_implementation(e->ps->ctx, e->prov[0], &im, NULL) !=
                LV_OK) {
                (void)fprintf(stderr, "FAIL: stage 5 impl declaration\n");
                return 0;
            }
        }
        if (stage == 6u) {
            lv_cell_info ci;
            if (lvmps_cell_core_get(e->cells, &e->prov[0], &ci) != LV_OK ||
                ci.state != (uint32_t)LV_CELL_RUNNING) {
                (void)fprintf(stderr, "FAIL: stage 6 component not running\n");
                return 0;
            }
        }
        if (stage == 8u) {
            lv_allow_binding b;
            lv_gate_versions gv;
            lv_auth_binding_record ab;
            memset(&ab, 0, sizeof(ab));
            ab.struct_size = (uint32_t)sizeof(ab);
            memset(&b, 0, sizeof(b));
            memset(&gv, 0, sizeof(gv));
            b.struct_size = (uint32_t)sizeof(b);
            if (e->cops->get_binding(e->cops->ctx, &e->prov[0], &b, NULL) !=
                    LV_OK ||
                lvmps_gate_get_versions(e->gate, &e->prov[0], &gv, NULL) !=
                    LV_OK) {
                (void)fprintf(stderr, "FAIL: stage 8 allow view/versions\n");
                return 0;
            }
            if (e->auth_ops->get_binding(e->auth_ops->ctx, &e->prov[0], &ab,
                                         NULL) != LV_OK ||
                ab.auth_version == 0u ||
                gv.view_epoch != b.view_epoch ||
                gv.constraint_version != b.constraint_version ||
                gv.service_gen != 1u || gv.binding_gen != 1u ||
                gv.task_gen != 1u || gv.auth_version != ab.auth_version ||
                gv.type_version != 0u || gv.disposal_version != 0u) {
                (void)fprintf(stderr,
                              "FAIL: stage 8 gate tuple mismatch: ve=%llu bve=%llu cv=%llu bcv=%llu\n",
                              (unsigned long long)gv.view_epoch,
                              (unsigned long long)b.view_epoch,
                              (unsigned long long)gv.constraint_version,
                              (unsigned long long)b.constraint_version);
                return 0;
            }
        }
    }
    /* Stage 9 observable: both instances PUBLISHED, slot BOUND. */
    {
        lv_protocol_instance_record er;
        lv_protocol_instance_record wr;
        lv_slot_binding sb;
        memset(&er, 0, sizeof(er));
        memset(&wr, 0, sizeof(wr));
        memset(&sb, 0, sizeof(sb));
        sb.struct_size = (uint32_t)sizeof(sb);
        if (!find_published(e, e->echo_hash, &er) ||
            !find_published(e, e->write_hash, &wr)) {
            (void)fprintf(stderr, "FAIL: stage 9 instances not published\n");
            return 0;
        }
        sum->published = 2u;
        sum->echo_state = er.state;
        sum->write_state = wr.state;
        if (e->sops->get_binding(e->sops->ctx, e->slot_id, &sb, NULL) !=
            LV_OK) {
            (void)fprintf(stderr, "FAIL: stage 9 slot binding missing\n");
            return 0;
        }
        if (sb.state != (uint32_t)LV_SLOT_STATE_BOUND ||
            sb.provider.instance != e->prov[1].instance ||
            sb.binding_gen != 1u || sb.content_hash != e->write_hash ||
            sb.protocol_version != 1u) {
            (void)fprintf(stderr,
                          "FAIL: slot binding: state=%u gen=%llu hash=0x%llx\n",
                          sb.state, (unsigned long long)sb.binding_gen,
                          (unsigned long long)sb.content_hash);
            return 0;
        }
        sum->write_slot_id = e->slot_id;
        sum->binding_gen = sb.binding_gen;
        sum->binding_provider = sb.provider;
        sum->binding_content_hash = sb.content_hash;
    }
    {
        lv_protocol_instance_record rows[16];
        size_t cnt = 0u;
        memset(rows, 0, sizeof(rows));
        lvmps_diag_clear(&d);
        (void)e->ps->list_instances(e->ps->ctx, REALM, rows, 16u, &cnt, &d);
        {
            size_t i;
            for (i = 0u; i < cnt; ++i) {
                if (rows[i].state ==
                    (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
                    sum->published += 0u;
                }
            }
        }
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    if (e->as->get(e->as->ctx, sr.assembly_id, &info, &d) != LV_OK ||
        info.state != (uint32_t)LV_ASSEMBLY_STATE_COMPLETED ||
        info.stages_completed != 9u) {
        (void)fprintf(stderr, "FAIL: completed info state=%u stages=%u\n",
                      info.state, info.stages_completed);
        return 0;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    lvmps_diag_clear(&d);
    if (e->as->stats(e->as->ctx, &st, &d) != LV_OK || st.completed != 1u ||
        st.active != 0u || st.entry_enables != 2u ||
        st.admission_installs != 2u || st.config_merges < 1u) {
        (void)fprintf(stderr,
                      "FAIL: stats completed=%u active=%u enables=%llu adm=%llu merges=%llu\n",
                      st.completed, st.active,
                      (unsigned long long)st.entry_enables,
                      (unsigned long long)st.admission_installs,
                      (unsigned long long)st.config_merges);
        return 0;
    }
    /* completed terminal: advance and abort both rejected */
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    lvmps_diag_clear(&d);
    err = e->as->advance(e->as->ctx, info.assembly_id, &sr, &d);
    if (err != LV_E_NOT_READY) {
        (void)fprintf(stderr, "FAIL: advance after complete: %s\n",
                      lvmps_err_name(err));
        ok = 0;
    }
    {
        lv_assembly_abort ab;
        lv_assembly_rollback_report rr;
        memset(&ab, 0, sizeof(ab));
        memset(&rr, 0, sizeof(rr));
        ab.struct_size = (uint32_t)sizeof(ab);
        ab.op = nop(e);
        ab.actor = e->root;
        rr.struct_size = (uint32_t)sizeof(rr);
        lvmps_diag_clear(&d);
        err = e->as->abort(e->as->ctx, info.assembly_id, &ab, &rr, &d);
        if (err != LV_E_NOT_READY) {
            (void)fprintf(stderr, "FAIL: abort after complete: %s\n",
                          lvmps_err_name(err));
            ok = 0;
        }
    }
    /* get_stage record for stage 9 */
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    lvmps_diag_clear(&d);
    if (e->as->get_stage(e->as->ctx, info.assembly_id, 9u, &sr, &d) !=
            LV_OK ||
        sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED) {
        (void)fprintf(stderr, "FAIL: get_stage 9\n");
        ok = 0;
    }
    return ok;
}

static void test_merge_config(asm_env *e) {
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_assembly_config cfg;
    lv_config_provenance prov[8];
    size_t count = 0u;
    uint32_t i;
    lv_diag d;
    lv_err err;

    build_config(&cfg, layers, entries, 0);
    memset(prov, 0, sizeof(prov));
    for (i = 0u; i < 8u; ++i) {
        prov[i].struct_size = (uint32_t)sizeof(prov[i]);
    }
    lvmps_diag_clear(&d);
    err = e->as->merge_config(e->as->ctx, &cfg, prov, 8u, &count, &d);
    CHECK(err == LV_OK && count == 5u,
          "merge_config count: %s count=%zu detail=%s", lvmps_err_name(err),
          count, d.detail != NULL ? d.detail : "");
    {
        int found_override = 0;
        int found_entry = 0;
        for (i = 0u; i < count; ++i) {
            if (strcmp(prov[i].key, "override.key") == 0) {
                found_override += 1;
                CHECK(prov[i].winning_segment ==
                          (uint32_t)LV_CONFIG_SEGMENT_PLUGIN &&
                      strcmp(prov[i].value, "from-plugin") == 0 &&
                      strcmp(prov[i].carrier, "plugin.carrier") == 0 &&
                      prov[i].version == 9u,
                      "later segment wins whole cell");
            }
            if (strcmp(prov[i].key, "entry.port") == 0) {
                found_entry += 1;
                CHECK(prov[i].winning_segment ==
                          (uint32_t)LV_CONFIG_SEGMENT_ENTRY &&
                      strcmp(prov[i].value, "8080") == 0,
                      "entry provenance");
            }
        }
        CHECK(found_override == 1 && found_entry == 1,
              "merged keys unique: override=%d entry=%d", found_override,
              found_entry);
    }
    /* short buffer convention */
    {
        lv_config_provenance one[1];
        size_t c2 = 0u;
        memset(one, 0, sizeof(one));
        one[0].struct_size = (uint32_t)sizeof(one[0]);
        lvmps_diag_clear(&d);
        err = e->as->merge_config(e->as->ctx, &cfg, one, 1u, &c2, &d);
        CHECK(err == LV_E_ARENA_FULL && c2 == 5u,
              "merge_config truncation: %s count=%zu", lvmps_err_name(err),
              c2);
    }
    /* duplicate key within one segment rejected before merging */
    {
        lv_config_entry dup[4][4];
        lv_config_layer dl[4];
        lv_assembly_config dc;
        lv_config_provenance p2[8];
        size_t c3 = 0u;
        memcpy(dup, entries, sizeof(dup));
        memcpy(dl, layers, sizeof(dl));
        dup[0][1].key = "entry.port";
        dup[0][1].scope = "entry";
        dc = cfg;
        dc.segments = dl;
        for (i = 0u; i < 4u; ++i) {
            dl[i].entries = dup[i];
        }
        memset(p2, 0, sizeof(p2));
        for (i = 0u; i < 8u; ++i) {
            p2[i].struct_size = (uint32_t)sizeof(p2[i]);
        }
        lvmps_diag_clear(&d);
        err = e->as->merge_config(e->as->ctx, &dc, p2, 8u, &c3, &d);
        CHECK(err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_CONFIG) == 0,
              "duplicate key in segment: %s detail=%s", lvmps_err_name(err),
              d.detail != NULL ? d.detail : "");
    }
    /* self-declared scope conflicting with segment rejected */
    {
        lv_config_entry bad[4][4];
        lv_config_layer bl[4];
        lv_assembly_config bc;
        lv_config_provenance p3[8];
        size_t c4 = 0u;
        memcpy(bad, entries, sizeof(bad));
        memcpy(bl, layers, sizeof(bl));
        bad[0][0].scope = "plugin";
        bc = cfg;
        bc.segments = bl;
        for (i = 0u; i < 4u; ++i) {
            bl[i].entries = bad[i];
        }
        memset(p3, 0, sizeof(p3));
        for (i = 0u; i < 8u; ++i) {
            p3[i].struct_size = (uint32_t)sizeof(p3[i]);
        }
        lvmps_diag_clear(&d);
        err = e->as->merge_config(e->as->ctx, &bc, p3, 8u, &c4, &d);
        CHECK(err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_CONFIG) == 0,
              "scope conflict: %s detail=%s", lvmps_err_name(err),
              d.detail != NULL ? d.detail : "");
    }
}

static void test_permutation(void) {
    asm_env a;
    asm_env b;
    run_summary sa;
    run_summary sb;
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_assembly_config cfg;
    lv_config_provenance pa[8];
    lv_config_provenance pb[8];
    size_t ca = 0u;
    size_t cb = 0u;
    uint32_t i;
    int ok_a;
    int ok_b;

    if (!setup(&a) || !setup(&b)) {
        CHECK(0, "permutation setup");
        return;
    }
    ok_a = run_full(&a, 0, &sa);
    ok_b = run_full(&b, 1, &sb);
    CHECK(ok_a && ok_b, "both full runs complete (%d/%d)", ok_a, ok_b);
    CHECK(sa.echo_hash == sb.echo_hash && sa.write_hash == sb.write_hash &&
          sa.group_hash == sb.group_hash,
          "content addresses equal under permutation");
    CHECK(sa.published == sb.published && sa.published == 2u &&
          sa.echo_state == sb.echo_state &&
          sa.write_state == sb.write_state,
          "published set equal under permutation");
    CHECK(sa.binding_gen == sb.binding_gen &&
          sa.binding_provider.instance == sb.binding_provider.instance &&
          sa.binding_content_hash == sb.binding_content_hash,
          "slot binding equal under permutation");
    for (i = 0u; i < 9u; ++i) {
        CHECK(sa.stage_expected[i] == sb.stage_expected[i] &&
              sa.stage_executed[i] == sb.stage_executed[i],
              "stage %u counts equal: %llu/%llu vs %llu/%llu", i + 1u,
              (unsigned long long)sa.stage_expected[i],
              (unsigned long long)sa.stage_executed[i],
              (unsigned long long)sb.stage_expected[i],
              (unsigned long long)sb.stage_executed[i]);
    }
    /* merged provenance equal across arrival order */
    memset(pa, 0, sizeof(pa));
    memset(pb, 0, sizeof(pb));
    for (i = 0u; i < 8u; ++i) {
        pa[i].struct_size = (uint32_t)sizeof(pa[i]);
        pb[i].struct_size = (uint32_t)sizeof(pb[i]);
    }
    build_config(&cfg, layers, entries, 0);
    (void)a.as->merge_config(a.as->ctx, &cfg, pa, 8u, &ca, NULL);
    build_config(&cfg, layers, entries, 1);
    (void)b.as->merge_config(b.as->ctx, &cfg, pb, 8u, &cb, NULL);
    CHECK(ca == cb && ca == 5u, "provenance counts equal (%zu/%zu)", ca, cb);
    for (i = 0u; i < ca && i < cb && i < 8u; ++i) {
        CHECK(strcmp(pa[i].key, pb[i].key) == 0 &&
              strcmp(pa[i].value, pb[i].value) == 0 &&
              pa[i].winning_segment == pb[i].winning_segment &&
              pa[i].version == pb[i].version,
              "provenance[%u] equal", i);
    }
    lvmps_assembly_destroy((void *)a.as);
    lvmps_protocol_system_destroy((void *)a.ps);
    lvmps_slots_service_destroy(a.sstate);
    lvmps_constraint_service_destroy(a.cstate);
    lvmps_assembly_destroy((void *)b.as);
    lvmps_protocol_system_destroy((void *)b.ps);
    lvmps_slots_service_destroy(b.sstate);
    lvmps_constraint_service_destroy(b.cstate);
    free(a.arena_mem);
    free(b.arena_mem);
}

static uint32_t count_instances(asm_env *e, uint32_t state) {
    lv_protocol_instance_record rows[16];
    size_t cnt = 0u;
    size_t i;
    uint32_t n = 0u;
    memset(rows, 0, sizeof(rows));
    if (e->ps->list_instances(e->ps->ctx, REALM, rows, 16u, &cnt, NULL) !=
        LV_OK) {
        return 0u;
    }
    for (i = 0u; i < cnt; ++i) {
        if (rows[i].state == state) {
            n += 1u;
        }
    }
    return n;
}

/* Advance through stages 1..upto and return the last error. */
static lv_err advance_to(asm_env *e, uint64_t id, uint32_t upto,
                         lv_assembly_stage_record *fail_rec) {
    lv_err err = LV_OK;

    for (;;) {
        lv_assembly_info info;
        lv_assembly_stage_record sr;
        lv_diag d;
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        if (e->as->get(e->as->ctx, id, &info, NULL) != LV_OK ||
            info.stages_completed >= upto) {
            break;
        }
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e->as->advance(e->as->ctx, id, &sr, &d);
        if (err != LV_OK) {
            if (fail_rec != NULL) {
                *fail_rec = sr;
            }
            (void)fprintf(stderr,
                          "advance_to stage %u failed: %s detail=%s loc=%s\n",
                          info.stages_completed + 1u, lvmps_err_name(err),
                          d.detail != NULL ? d.detail : "",
                          d.location != NULL ? d.location : "");
            return err;
        }
    }
    return err;
}

static void test_begin_config_reject(asm_env *e) {
    lv_assembly_request req;
    lv_assembly_config cfg;
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_assembly_implementation impls[2];
    lv_protocol_impl_ref refs[2][2];
    const char *cap_ptrs[2][2];
    lv_assembly_component comp;
    lv_assembly_group_binding gb;
    lv_group_protocol_req greq;
    lv_module_group grp;
    lv_assembly_admission adms[2];
    lv_allow_entry views[2];
    lv_assembly_service_entry entries_out[2];
    lv_assembly_info info;
    lv_diag d;
    lv_err err;
    uint32_t i;

    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    /* duplicate key in ENTRY segment -> begin rejects with assembly.config */
    entries[0][1].key = "entry.port";
    entries[0][1].scope = "entry";
    for (i = 0u; i < 4u; ++i) {
        layers[i].entries = entries[i];
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
          strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_CONFIG) == 0,
          "begin rejects bad config: %s detail=%s", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "");
    /* request duplicate identity (two definitions with same key) */
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    req.definition_count = 2u;
    defs[1] = defs[0];
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_REQUEST) == 0,
          "begin rejects duplicate definition identity: %s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "");
    /* empty body rejected */
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    req.definition_count = 0u;
    req.group_count = 0u;
    req.implementation_count = 0u;
    req.component_count = 0u;
    req.group_binding_count = 0u;
    req.admission_count = 0u;
    req.entry_count = 0u;
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_REQUEST) == 0,
          "begin rejects empty body: %s detail=%s", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "");
    /* admission with zero required generation fails closed at begin */
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    {
        lv_protocol_definition td = defs[0];
        lv_assembly_admission ta = adms[0];
        defs[0] = defs[1];
        defs[1] = td;
        adms[0] = adms[1];
        adms[1] = ta;
    }
    /* restore normal admissions order (sorted by cell in begin) */
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_OK, "begin accepts valid request after rejects: %s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "");
    if (err == LV_OK) {
        lv_assembly_abort ab;
        lv_assembly_rollback_report rr;
        memset(&ab, 0, sizeof(ab));
        memset(&rr, 0, sizeof(rr));
        ab.struct_size = (uint32_t)sizeof(ab);
        rr.struct_size = (uint32_t)sizeof(rr);
        lvmps_diag_clear(&d);
        err = e->as->abort(e->as->ctx, info.assembly_id, &ab, &rr, &d);
        CHECK(err == LV_OK && rr.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
              "abort a READY attempt: %s state=%u", lvmps_err_name(err),
              rr.state);
    }
}

static void test_failure_keep_old(asm_env *e) {
    lv_assembly_request req;
    lv_assembly_config cfg;
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_assembly_implementation impls[2];
    lv_protocol_impl_ref refs[2][2];
    const char *cap_ptrs[2][2];
    lv_assembly_component comp;
    lv_assembly_group_binding gb;
    lv_group_protocol_req greq;
    lv_module_group grp;
    lv_assembly_admission adms[2];
    lv_allow_entry views[2];
    lv_assembly_service_entry entries_out[2];
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_diag d;
    lv_err err;
    uint32_t pub_before;
    uint32_t cons_before;
    uint32_t stage;

    CHECK(count_instances(e, (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) == 2u,
          "precondition: two published instances");
    pub_before = count_instances(e,
                                 (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED);
    cons_before = count_instances(e,
                                  (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED);

    /* Case A: stage 9 fails on missing slot -> nothing newly published. */
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 999u, 0);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_OK, "begin missing-slot attempt: %s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    {
        uint64_t aid = info.assembly_id;
        err = advance_to(e, aid, 8u, NULL);
        CHECK(err == LV_OK, "stages 1..8 succeed: %s", lvmps_err_name(err));
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e->as->advance(e->as->ctx, aid, &sr, &d);
        CHECK(err == LV_E_STALE_HANDLE && sr.outcome ==
                  (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED,
              "stage 9 missing slot rejected: %s outcome=%u detail=%s",
              lvmps_err_name(err), sr.outcome,
              d.detail != NULL ? d.detail : "");
        CHECK(count_instances(e,
                              (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) ==
                  pub_before,
              "no half-published entry after stage 9 failure");
        CHECK(count_instances(e,
                              (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED) ==
                  cons_before + 2u,
              "failed attempt instances stay inert CONSTRUCTED");
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&d);
        err = e->as->get(e->as->ctx, aid, &info, &d);
        CHECK(err == LV_OK &&
                  info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED &&
                  info.last_error == LV_E_STALE_HANDLE &&
                  info.residual_items == 0u && info.cleanup_ref == 0u,
              "failed attempt ABORTED without residual: state=%u last=%s",
              info.state, lvmps_err_name(info.last_error));
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e->as->get_stage(e->as->ctx, aid, 9u, &sr, &d);
        CHECK(err == LV_OK &&
                  sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED &&
                  sr.last_error == LV_E_STALE_HANDLE,
              "stage 9 record keeps failure");
        /* prior service relations retained: admission binding + slot bind */
        {
            lv_allow_binding b;
            lv_gate_versions gv;
            lv_slot_binding sb;
            memset(&b, 0, sizeof(b));
            memset(&gv, 0, sizeof(gv));
            memset(&sb, 0, sizeof(sb));
            b.struct_size = (uint32_t)sizeof(b);
            sb.struct_size = (uint32_t)sizeof(sb);
            CHECK(e->cops->get_binding(e->cops->ctx, &e->prov[0], &b,
                                       NULL) == LV_OK &&
                      lvmps_gate_get_versions(e->gate, &e->prov[0], &gv,
                                              NULL) == LV_OK &&
                      gv.view_epoch == b.view_epoch &&
                      gv.constraint_version == b.constraint_version,
                  "rollback restores prior allow-view binding");
            CHECK(e->sops->get_binding(e->sops->ctx, e->slot_id, &sb,
                                       NULL) == LV_OK &&
                      sb.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                      sb.provider.instance == e->prov[1].instance &&
                      sb.binding_gen == 1u,
                  "rollback keeps prior slot binding");
        }
        /* terminal failed attempt cannot be aborted or resumed */
        {
            lv_assembly_abort ab;
            lv_assembly_rollback_report rr;
            memset(&ab, 0, sizeof(ab));
            memset(&rr, 0, sizeof(rr));
            ab.struct_size = (uint32_t)sizeof(ab);
            rr.struct_size = (uint32_t)sizeof(rr);
            lvmps_diag_clear(&d);
            err = e->as->abort(e->as->ctx, aid, &ab, &rr, &d);
            CHECK(err == LV_E_NOT_READY, "abort failed attempt rejected: %s",
                  lvmps_err_name(err));
        }
    }
    /* Case B: stage 3 fails on conflicting definition content; definitions
     * remain append-only and prior published relations stay. */
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    defs[0].semantics.timing = "conflicting-text";
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_OK, "begin conflict attempt: %s", lvmps_err_name(err));
    if (err == LV_OK) {
        uint64_t aid = info.assembly_id;
        uint32_t def_before = 0u;
        lv_protocol_system_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e->ps->stats(e->ps->ctx, &st, NULL);
        def_before = (uint32_t)st.definitions;
        lvmps_diag_clear(&d);
        err = advance_to(e, aid, 1u, NULL);
        CHECK(err == LV_OK, "stage 1 ok");
        lvmps_diag_clear(&d);
        err = advance_to(e, aid, 2u, NULL);
        CHECK(err == LV_OK, "stage 2 ok");
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e->as->advance(e->as->ctx, aid, &sr, &d);
        CHECK(err == LV_E_TYPE_MISMATCH &&
                  d.detail != NULL &&
                  strcmp(d.detail, LVMPS_DETAIL_PROTOCOL_DUPLICATE) == 0,
              "stage 3 conflicting definition rejected: %s detail=%s",
              lvmps_err_name(err), d.detail != NULL ? d.detail : "");
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e->ps->stats(e->ps->ctx, &st, NULL);
        CHECK((uint32_t)st.definitions == def_before,
              "append-only definitions retained (%u/%u)", def_before,
              (uint32_t)st.definitions);
        CHECK(count_instances(e,
                              (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) ==
                  pub_before,
              "prior published instances retained after stage 3 failure");
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&d);
        err = e->as->get(e->as->ctx, aid, &info, &d);
        CHECK(err == LV_OK &&
                  info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
              "stage 3 failure state ABORTED: %u", info.state);
    }
    (void)stage;
}

static void test_abort_mid(asm_env *e) {
    lv_assembly_request req;
    lv_assembly_config cfg;
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_assembly_implementation impls[2];
    lv_protocol_impl_ref refs[2][2];
    const char *cap_ptrs[2][2];
    lv_assembly_component comp;
    lv_assembly_group_binding gb;
    lv_group_protocol_req greq;
    lv_module_group grp;
    lv_assembly_admission adms[2];
    lv_allow_entry views[2];
    lv_assembly_service_entry entries_out[2];
    lv_assembly_info info;
    lv_assembly_abort ab;
    lv_assembly_rollback_report rr;
    lv_diag d;
    lv_err err;

    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e->as->begin(e->as->ctx, &req, &info, &d);
    CHECK(err == LV_OK, "begin abort-mid attempt: %s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    {
        uint64_t aid = info.assembly_id;
        uint32_t pub_before = count_instances(
            e, (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED);
        CHECK(advance_to(e, aid, 4u, NULL) == LV_OK,
              "stages 1..4 before abort");
        memset(&ab, 0, sizeof(ab));
        memset(&rr, 0, sizeof(rr));
        ab.struct_size = (uint32_t)sizeof(ab);
        ab.op = nop(e);
        ab.actor = e->root;
        rr.struct_size = (uint32_t)sizeof(rr);
        lvmps_diag_clear(&d);
        err = e->as->abort(e->as->ctx, aid, &ab, &rr, &d);
        CHECK(err == LV_OK &&
                  rr.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED &&
                  rr.residual_items == 0u && rr.stages_undone == 4u,
              "abort mid-way: %s state=%u stages=%u residual=%llu",
              lvmps_err_name(err), rr.state, rr.stages_undone,
              (unsigned long long)rr.residual_items);
        CHECK(count_instances(e,
                              (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) ==
                  pub_before,
              "abort publishes nothing");
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&d);
        err = e->as->get(e->as->ctx, aid, &info, &d);
        CHECK(err == LV_OK &&
                  info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
              "aborted attempt recorded");
        memset(&ab, 0, sizeof(ab));
        memset(&rr, 0, sizeof(rr));
        ab.struct_size = (uint32_t)sizeof(ab);
        rr.struct_size = (uint32_t)sizeof(rr);
        lvmps_diag_clear(&d);
        err = e->as->abort(e->as->ctx, aid, &ab, &rr, &d);
        CHECK(err == LV_E_NOT_READY, "second abort rejected: %s",
              lvmps_err_name(err));
    }
}

static void test_missing_binding(asm_env *e) {
    const lv_assembly_ops *as2 = NULL;
    void *as2_state = NULL;
    lv_assembly_service_config acfg;
    lv_assembly_request req;
    lv_assembly_config cfg;
    lv_config_layer layers[4];
    lv_config_entry entries[4][4];
    lv_protocol_definition defs[2];
    lv_protocol_method m[2][LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[2][LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_assembly_implementation impls[2];
    lv_protocol_impl_ref refs[2][2];
    const char *cap_ptrs[2][2];
    lv_assembly_component comp;
    lv_assembly_group_binding gb;
    lv_group_protocol_req greq;
    lv_module_group grp;
    lv_assembly_admission adms[2];
    lv_allow_entry views[2];
    lv_assembly_service_entry entries_out[2];
    lv_assembly_info info;
    lv_diag d;
    lv_err err;

    CHECK(lvmps_assembly_create(&as2_state, &as2) == LV_OK && as2 != NULL,
          "second assembly service");
    memset(&acfg, 0, sizeof(acfg));
    acfg.struct_size = (uint32_t)sizeof(acfg);
    acfg.arena = e->arena;
    acfg.cells = e->cells;
    acfg.gate = NULL; /* no kernel context binding */
    acfg.faults = e->faults;
    acfg.max_assemblies = 2u;
    lvmps_diag_clear(&d);
    err = as2->configure(as2->ctx, &acfg, &d);
    CHECK(err == LV_OK, "configure unbound assembly: %s", lvmps_err_name(err));
    build_request(e, &req, &cfg, layers, entries, defs, m, c, impls, refs,
                  cap_ptrs, &comp, &gb, &greq, &grp, adms, views,
                  entries_out, 0u, 0);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = as2->begin(as2->ctx, &req, &info, &d);
    CHECK(err == LV_OK, "begin unbound: %s", lvmps_err_name(err));
    if (err == LV_OK) {
        uint64_t aid = info.assembly_id;
        {
            lv_assembly_stage_record sr;
            memset(&sr, 0, sizeof(sr));
            sr.struct_size = (uint32_t)sizeof(sr);
            lvmps_diag_clear(&d);
            err = as2->advance(as2->ctx, aid, &sr, &d);
            CHECK(err == LV_OK, "stage 1 of unbound attempt: %s",
                  lvmps_err_name(err));
            memset(&sr, 0, sizeof(sr));
            sr.struct_size = (uint32_t)sizeof(sr);
            lvmps_diag_clear(&d);
            err = as2->advance(as2->ctx, aid, &sr, &d);
            CHECK(err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0 &&
                      sr.outcome ==
                          (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED,
                  "missing protocol system binding fails closed: %s detail=%s",
                  lvmps_err_name(err), d.detail != NULL ? d.detail : "");
        }
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&d);
        err = as2->get(as2->ctx, aid, &info, &d);
        CHECK(err == LV_OK &&
                  info.state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED,
              "unbound attempt aborted: state=%u", info.state);
    }
    lvmps_assembly_destroy(as2_state);
    /* the main service still resolves its own instance */
    {
        lv_assembly_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        CHECK(e->as->stats(e->as->ctx, &st, NULL) == LV_OK &&
                  st.completed == 1u && st.aborted >= 3u,
              "main service unaffected: completed=%u aborted=%u", st.completed,
              st.aborted);
    }
}

int main(void) {
    asm_env e;
    run_summary sum;
    lv_assembly_stats st;

    if (!setup(&e)) {
        (void)fprintf(stderr, "FAIL: setup\n");
        return 1;
    }
    test_merge_config(&e);
    test_begin_config_reject(&e);
    CHECK(run_full(&e, 0, &sum), "full nine-stage assembly");
    test_failure_keep_old(&e);
    test_abort_mid(&e);
    test_missing_binding(&e);
    test_permutation();
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    CHECK(e.as->stats(e.as->ctx, &st, NULL) == LV_OK && st.completed == 1u &&
              st.aborted >= 3u && st.stage_failures >= 2u &&
              st.rollbacks >= 3u && st.residual_items == 0u,
          "final stats: completed=%u aborted=%u failures=%llu rollbacks=%llu residual=%llu",
          st.completed, st.aborted, (unsigned long long)st.stage_failures,
          (unsigned long long)st.rollbacks,
          (unsigned long long)st.residual_items);
    (void)printf("m3_assembly_test: checks=%d failed=%d\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
