/* M10 WP-08 independent environment implementation (public headers only). */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_disposal_ops g_dummy_v1;

static lv_err clock_cb(void *ctx, lv_mono_time *out) {
    (void)ctx;
    return lvmps_clock_mono(out);
}

/* ---- probe-local in-memory binding store (public lv_store_ops) ---- */
static lv_err store_append(lv_store *store, const lv_store_log_append *spec,
                           lv_store_log_append_result *out, lv_diag *diag) {
    wp08_store *s = (wp08_store *)store;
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

static int key_eq(const lv_binding_key *a, const lv_binding_key *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

static lv_err store_get(lv_store *store, uint32_t kind,
                        const lv_binding_key *key, const char *commit,
                        const lv_mono_time *now, lv_binding_state *out_state,
                        lv_binding_record *out, lv_diag *diag) {
    wp08_store *s = (wp08_store *)store;
    uint32_t i;
    (void)commit;
    *out_state = (lv_binding_state)0;
    memset(out, 0, sizeof(*out));
    if (s->fail_get != 0) {
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "store.unavailable";
        }
        return LV_E_NOT_READY;
    }
    for (i = 0u; i < s->n; ++i) {
        lv_binding_record *r = &s->recs[i];
        lv_binding_validation val;
        lv_diag vd;
        lv_err err;
        if (r->kind != kind || !key_eq(&r->key, key)) continue;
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
                if (diag->status == LV_OK) diag->status = LV_E_TYPE_MISMATCH;
                if (diag->reason == LV_REASON_NONE) diag->reason = LV_REASON_TYPE_MISMATCH;
            }
            return LV_E_TYPE_MISMATCH;
        }
        *out_state = val.state;
        if (val.state == LV_BINDING_STATE_ACTIVE) {
            if (diag != NULL) lvmps_diag_clear(diag);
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
        if (val.state == LV_BINDING_STATE_REVOKED) {
            if (diag != NULL) {
                lvmps_diag_clear(diag);
                diag->status = LV_E_OUT_OF_SCOPE;
                diag->reason = LV_REASON_OUT_OF_SCOPE;
                diag->detail = LVMPS_BINDING_DETAIL_REVOKED;
            }
            return LV_E_OUT_OF_SCOPE;
        }
        *out_state = LV_BINDING_STATE_CORRUPT;
        return LV_E_TYPE_MISMATCH;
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

static const lv_store_ops g_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = store_append,
    .get_binding = store_get
};

static lv_err resolve_provider_cb(void *ctx, const lv_binding_record *binding,
                                  const lv_disposal_ops **out_v1,
                                  const lv_disposal_ext_ops **out_ext,
                                  uint64_t *out_load_id, lv_cell_id *out_cell,
                                  lv_diag *diag) {
    wp08_env *e = (wp08_env *)ctx;
    (void)binding;
    (void)out_load_id;
    if (out_v1 != NULL) *out_v1 = NULL;
    if (out_ext != NULL) *out_ext = NULL;
    if (out_cell != NULL) memset(out_cell, 0, sizeof(*out_cell));
    if (e != NULL && e->provider_unavailable != 0) {
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_DISPOSAL_UNAVAILABLE;
            diag->detail = LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE;
        }
        return LV_E_NOT_READY;
    }
    if (out_v1 != NULL) *out_v1 = &g_dummy_v1;
    return LV_OK;
}

void wp08_store_clear(wp08_env *e) {
    memset(&e->store, 0, sizeof(e->store));
}

static int store_add_key(wp08_env *e, const lv_binding_key *key, uint64_t gen,
                         int plugin, int expired, int revoked, int corrupt,
                         uint64_t *out_hash) {
    lv_binding_record *r;
    if (e->store.n >= WP08_MAX_RECS) return 0;
    r = &e->store.recs[e->store.n];
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r->flags = revoked != 0 ? (uint32_t)LV_BINDING_FLAG_REVOKED : 0u;
    r->key = *key;
    r->record_generation = gen;
    r->boot_generation = lvmps_boot_generation();
    r->expires_at_ns = expired != 0 ? 1u : 0u;
    r->u.disposal.disposal_kind = plugin != 0
        ? (uint32_t)LV_BINDING_DISPOSAL_PLUGIN
        : (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r->u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.disposal.issuer_id_hash = 0x12345u;
    if (plugin != 0) {
        r->u.disposal.provider_path_class = (uint32_t)LV_DISPOSAL_FAST;
        r->u.disposal.provider_api_version = LVMPS_DISPOSAL_API_VERSION;
        r->u.disposal.provider_version = 1u;
        r->u.disposal.provider_id_hash = 0x9999u;
    }
    r->content_hash = lvmps_binding_content_hash(r);
    if (r->content_hash == 0u) return 0;
    if (corrupt != 0) r->content_hash ^= 1u;
    e->store.n += 1u;
    if (out_hash != NULL) *out_hash = r->content_hash;
    return 1;
}

int wp08_store_add_disposal(wp08_env *e, lv_cell_id cell, uint64_t gen,
                            int plugin, int expired, int revoked, int corrupt,
                            uint64_t *out_hash) {
    lv_binding_key key;
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    key.realm = cell.realm;
    key.cell = cell;
    return store_add_key(e, &key, gen, plugin, expired, revoked, corrupt, out_hash);
}

int wp08_store_add_disposal_domain(wp08_env *e, uint64_t domain, uint64_t gen,
                                   int plugin, int expired, int revoked,
                                   int corrupt, uint64_t *out_hash) {
    lv_binding_key key;
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = WP08_REALM;
    key.domain = domain;
    return store_add_key(e, &key, gen, plugin, expired, revoked, corrupt, out_hash);
}

/* ---- loader helpers ---- */
typedef const void *(*ops_entry_fn)(void);

static lv_err load_extra(wp08_env *e, const char *soname, const char *exp_id,
                         uint64_t *out_load, lv_diag *diag) {
    char path[1200];
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_err err;
    (void)snprintf(path, sizeof(path), "%s/%s", e->fx.plugin_dir, soname);
    memset(&spec, 0, sizeof(spec));
    spec.role = LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 8u;
    spec.cell_quota_units = 4096u;
    memset(&rec, 0, sizeof(rec));
    err = lvmps_plugin_loader_load(e->fx.loader, path, &spec, &rec, diag);
    if (err != LV_OK) return err;
    if (rec.state != LV_PLUGIN_ACTIVE) return LV_E_NOT_READY;
    if (rec.plugin_id == NULL || strcmp(rec.plugin_id, exp_id) != 0) {
        return LV_E_TYPE_MISMATCH;
    }
    *out_load = rec.load_id;
    return LV_OK;
}

static lv_err resolve_ops(wp08_env *e, uint64_t load_id, const char *symbol,
                          const void **out, lv_diag *diag) {
    void *p = NULL;
    ops_entry_fn fn;
    const void *ops;
    lv_err err = lvmps_plugin_loader_resolve(e->fx.loader, load_id, symbol, &p);
    if (err != LV_OK || p == NULL) {
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = err != LV_OK ? err : LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "wp08.resolve.symbol";
        }
        return err != LV_OK ? err : LV_E_NOT_READY;
    }
    fn = (ops_entry_fn)p;
    ops = fn();
    if (ops == NULL) return LV_E_NOT_READY;
    *out = ops;
    return LV_OK;
}

static uint64_t initial_load_id(wp08_env *e, const char *plugin_id) {
    uint32_t i;
    for (i = 0u; i < e->fx.initial_count && i < M4_FX_MAX_INITIAL; ++i) {
        if (e->fx.initial_records[i].plugin_id != NULL &&
            strcmp(e->fx.initial_records[i].plugin_id, plugin_id) == 0) {
            return e->fx.initial_records[i].load_id;
        }
    }
    return 0u;
}

lv_err wp08_env_start(wp08_env *e, const lv_assembly_verifier *verifier,
                      lv_diag *diag) {
    lv_err err;
    lv_faults_config fcfg;
    lv_disposal_host_config hcfg;
    lv_protocol_system_config pcfg;
    lv_slots_config scfg;
    lv_assembly_service_config acfg;
    const void *ops = NULL;
    uint64_t meta_load;

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(diag);
    err = m4_fx_start(&e->fx, NULL, diag);
    if (err != LV_OK) return err;

    err = load_extra(e, "kplug_protocol_system.so", "kplug.protocol_system",
                     &e->load_proto, diag);
    if (err == LV_OK)
        err = resolve_ops(e, e->load_proto, LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL,
                          &ops, diag);
    if (err == LV_OK) e->proto = (const lv_protocol_system_ops *)ops;
    if (err == LV_OK)
        err = load_extra(e, "kplug_slots_handover.so", "kplug.slots_handover",
                         &e->load_slots, diag);
    if (err == LV_OK)
        err = resolve_ops(e, e->load_slots, LVMPS_SLOTS_OPS_SYMBOL, &ops, diag);
    if (err == LV_OK) e->slots = (const lv_slots_ops *)ops;
    if (err == LV_OK)
        err = resolve_ops(e, e->load_slots, LVMPS_HANDOVER_OPS_SYMBOL, &ops, diag);
    if (err == LV_OK) e->ho = (const lv_handover_ops *)ops;

    meta_load = initial_load_id(e, "kplug.meta_loader");
    if (err == LV_OK && meta_load == 0u) err = LV_E_NOT_READY;
    if (err == LV_OK)
        err = resolve_ops(e, meta_load, LVMPS_ASSEMBLY_OPS_SYMBOL, &ops, diag);
    if (err == LV_OK) e->as = (const lv_assembly_ops *)ops;
    if (err != LV_OK) return err;

    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->fx.arena;
    pcfg.cells = e->fx.cells;
    pcfg.gate = e->fx.gate;
    pcfg.faults = e->fx.faults;
    pcfg.max_definitions = 128u;
    pcfg.max_instances = 128u;
    pcfg.max_groups = 32u;
    pcfg.max_implementations = 32u;
    pcfg.max_domains = 8u;
    err = e->proto->configure(e->proto->ctx, &pcfg, diag);
    if (err != LV_OK) return err;

    memset(&scfg, 0, sizeof(scfg));
    scfg.struct_size = (uint32_t)sizeof(scfg);
    scfg.arena = e->fx.arena;
    scfg.cells = e->fx.cells;
    scfg.gate = e->fx.gate;
    scfg.faults = e->fx.faults;
    scfg.max_slots = 32u;
    scfg.max_leases = 64u;
    scfg.max_backends = 32u;
    err = e->slots->configure(e->slots->ctx, &scfg, diag);
    if (err != LV_OK) return err;

    {
        ops_entry_fn ff = (ops_entry_fn)dlsym(RTLD_DEFAULT, LVMPS_FAULTS_OPS_SYMBOL);
        ops_entry_fn df = (ops_entry_fn)dlsym(RTLD_DEFAULT, LVMPS_DISPOSAL_HOST_OPS_SYMBOL);
        if (ff == NULL || df == NULL) return LV_E_NOT_READY;
        e->faults_ops = (const lv_faults_ops *)ff();
        e->dh_ops = (const lv_disposal_host_ops *)df();
        if (e->faults_ops == NULL || e->dh_ops == NULL) return LV_E_NOT_READY;
    }

    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.struct_size = (uint32_t)sizeof(fcfg);
    fcfg.arena = e->fx.arena;
    fcfg.store = &g_store_ops;
    fcfg.store_handle = (lv_store *)&e->store;
    fcfg.writer_id = 21u;
    fcfg.max_facts = 64u;
    fcfg.max_audits = 256u;
    fcfg.max_pending_reports = 8u;
    fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
    fcfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    fcfg.report_policy.batch_limit = 8u;
    fcfg.report_policy.max_pending = 8u;
    fcfg.report_policy.max_retries = 1u;
    fcfg.clock = clock_cb;
    err = e->faults_ops->open(NULL, &fcfg, &e->faults, diag);
    if (err != LV_OK) return err;

    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.arena = e->fx.arena;
    hcfg.faults = e->faults_ops;
    hcfg.faults_handle = e->faults;
    hcfg.store = &g_store_ops;
    hcfg.store_handle = (lv_store *)&e->store;
    hcfg.resolve_provider = resolve_provider_cb;
    hcfg.resolve_ctx = e;
    hcfg.host_id_hash = 0xAA55u;
    hcfg.default_timeout_ns = 5000u;
    hcfg.default_budget_steps = 50u;
    hcfg.max_attempts_cap = 4u;
    hcfg.clock = clock_cb;
    err = e->dh_ops->open(NULL, &hcfg, &e->dh, diag);
    if (err != LV_OK) return err;

    memset(&acfg, 0, sizeof(acfg));
    acfg.struct_size = (uint32_t)sizeof(acfg);
    acfg.arena = e->fx.arena;
    acfg.cells = e->fx.cells;
    acfg.gate = e->fx.gate;
    acfg.faults = e->fx.faults;
    acfg.max_assemblies = 24u;
    acfg.verifier = verifier;
    err = e->as->configure(e->as->ctx, &acfg, diag);
    return err;
}

lv_err wp08_make_cell_state(wp08_env *e, lv_cell_id parent, uint32_t roles,
                            uint32_t max_inflight, uint64_t quota_units,
                            uint32_t stop_state, lv_cell_id *out) {
    lv_cell_spec spec;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.roles = roles;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota_units;
    memset(out, 0, sizeof(*out));
    err = lvmps_cell_core_add(e->fx.cells, &spec, out);
    if (err != LV_OK) return err;
    if (stop_state >= (uint32_t)LV_CELL_LOADING) {
        err = lvmps_cell_core_transition(e->fx.cells, out, (uint32_t)LV_CELL_LOADING);
    }
    if (err == LV_OK && stop_state >= (uint32_t)LV_CELL_READY) {
        err = lvmps_cell_core_transition(e->fx.cells, out, (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK && stop_state >= (uint32_t)LV_CELL_RUNNING) {
        err = lvmps_cell_core_transition(e->fx.cells, out, (uint32_t)LV_CELL_RUNNING);
    }
    return err;
}

lv_err wp08_make_cell(wp08_env *e, lv_cell_id parent, uint32_t roles,
                      uint32_t max_inflight, uint64_t quota_units,
                      lv_cell_id *out) {
    return wp08_make_cell_state(e, parent, roles, max_inflight, quota_units,
                                (uint32_t)LV_CELL_RUNNING, out);
}

lv_err wp08_cell_run(wp08_env *e, lv_cell_id cell) {
    lv_err err = lvmps_cell_core_transition(e->fx.cells, &cell, (uint32_t)LV_CELL_RUNNING);
    return err;
}

lv_err wp08_bind_auth_m1(wp08_env *e, lv_cell_id cell, uint64_t *out_version) {
    lv_auth_binding_record in;
    lv_auth_binding_record out;
    lv_err err;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    out.struct_size = (uint32_t)sizeof(out);
    in.struct_size = (uint32_t)sizeof(in);
    in.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
    in.task = cell;
    in.policy_version = 1u;
    in.binding_gen = 1u;
    in.task_gen = 1u;
    err = e->fx.auth_v1->bind(e->fx.auth_v1->ctx, &in, &out, NULL);
    if (err == LV_OK && out_version != NULL) *out_version = out.auth_version;
    return err;
}

lv_err wp08_base_memory_pin(wp08_env *e, lv_type_pin *pin, lv_type_record *rec) {
    lv_type_record tmp;
    lv_err err;
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    err = e->fx.services.type_system->get_type(e->fx.services.type_system->ctx,
                                               LV_BASE_TYPE_MEMORY, 1u, &tmp, NULL);
    if (err != LV_OK) return err;
    memset(pin, 0, sizeof(*pin));
    pin->struct_size = (uint32_t)sizeof(*pin);
    pin->format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin->type_id = tmp.type_id;
    pin->type_version = tmp.type_version;
    pin->content_hash = tmp.content_hash;
    if (rec != NULL) *rec = tmp;
    return LV_OK;
}

void wp08_proto_init(wp08_proto *p, const char *id, lv_cell_id provider) {
    memset(p, 0, sizeof(*p));
    (void)snprintf(p->id, sizeof(p->id), "%s", id);
    (void)snprintf(p->plugin_id, sizeof(p->plugin_id), "wp08.plug.%s", id);
    p->provider = provider;
    p->load_id = 1000u + (lvmps_fnv1a64(id, strlen(id)) & 0xFFFFu);
    p->plugin_version = 1u;
    p->with_component = 1u;
    p->method[0].name = "echo";
    p->method[0].signature = "echo(bytes)->bytes";
    p->cap[0].name = "notify";
    p->cap[0].name_hash = lvmps_fnv1a64("notify", 6u);
    p->def.struct_size = (uint32_t)sizeof(p->def);
    p->def.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    p->def.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    p->def.protocol_id = p->id;
    p->def.protocol_version = 1u;
    p->def.major = 1u;
    p->def.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    p->def.method_count = 1u;
    p->def.methods = p->method;
    p->def.capability_count = 1u;
    p->def.capabilities = p->cap;
    p->def.semantics.applicable_scope = "wp08 assembly";
    p->def.semantics.io = "bytes";
    p->def.semantics.pre_post = "authorized";
    p->def.semantics.timing = "idempotent";
    p->def.semantics.effects = "none";
    p->def.semantics.ownership = "borrow";
    p->def.semantics.observation = "content equality";
}

void wp08_make_gov(wp08_env *e, lv_cell_id actor, uint64_t auth_version,
                   lv_protocol_governance *gov) {
    memset(gov, 0, sizeof(*gov));
    gov->struct_size = (uint32_t)sizeof(*gov);
    gov->realm = WP08_REALM;
    (void)lvmps_gate_op_id(e->fx.gate, &gov->op);
    gov->actor = actor;
    gov->control_gen = 1u;
    gov->controller = actor;
    gov->auth_version = auth_version;
    gov->mode = (uint32_t)LV_MODE_RESTRICTED;
}

lv_err wp08_register_domain(wp08_env *e, lv_cell_id root, lv_diag *diag) {
    lv_protocol_domain_record dom;
    memset(&dom, 0, sizeof(dom));
    dom.struct_size = (uint32_t)sizeof(dom);
    if (e->proto->get_domain(e->proto->ctx, WP08_REALM, &dom, diag) == LV_OK) {
        return LV_OK;
    }
    {
        lv_protocol_domain_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        spec.realm = WP08_REALM;
        spec.domain_name = "wp08.realm";
        spec.system_cell = root;
        spec.controller = root;
        spec.control_gen = 1u;
        memset(&dom, 0, sizeof(dom));
        dom.struct_size = (uint32_t)sizeof(dom);
        return e->proto->register_domain(e->proto->ctx, &spec, &dom, diag);
    }
}

lv_err wp08_proto_register(wp08_env *e, wp08_proto *p, lv_cell_id actor,
                           uint64_t auth_version, lv_diag *diag) {
    lv_protocol_governance gov;
    lv_protocol_record rec;
    lv_err err;
    wp08_make_gov(e, actor, auth_version, &gov);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = e->proto->register_definition(e->proto->ctx, &p->def, &gov, &rec, diag);
    if (err != LV_OK) return err;
    p->rec = rec;
    p->content_hash = rec.content_hash;
    return LV_OK;
}

void wp08_bundle_build(wp08_env *e, wp08_bundle *b, lv_cell_id parent,
                       wp08_proto **protos, uint32_t nproto) {
    static const char *keys[4] = {"wp08.entry.k", "wp08.mg.k", "wp08.rg.k", "wp08.plugin.k"};
    static const char *scopes[4] = {"entry", "module_group", "run_group", "plugin"};
    uint32_t i;
    uint32_t ncomp = 0u;
    (void)e;
    memset(b, 0, sizeof(*b));
    b->nproto = nproto > 2u ? 2u : nproto;
    for (i = 0u; i < b->nproto; ++i) b->protos[i] = protos[i];
    for (i = 0u; i < 4u; ++i) {
        lv_config_entry *ce = &b->cfg[i][0];
        ce->struct_size = (uint32_t)sizeof(*ce);
        ce->segment = i + 1u;
        ce->key = keys[i];
        ce->value = "wp08-v";
        ce->carrier = "wp08-probe";
        ce->key_location = "argv";
        ce->scope = scopes[i];
        ce->version = 1u;
        b->layers[i].entries = b->cfg[i];
        b->layers[i].count = 1u;
    }
    b->config.struct_size = (uint32_t)sizeof(b->config);
    b->config.config_version = 11u;
    b->config.segment_count = 4u;
    b->config.segments = b->layers;
    for (i = 0u; i < b->nproto; ++i) {
        wp08_proto *p = b->protos[i];
        b->defs[i] = p->def;
        b->greq[i].protocol_id = p->id;
        b->greq[i].protocol_version = 1u;
        b->greq[i].content_hash = p->content_hash;
        b->iref[i].protocol_id = p->id;
        b->iref[i].protocol_version = 1u;
        b->iref[i].content_hash = p->content_hash;
        b->impl[i].struct_size = (uint32_t)sizeof(b->impl[i]);
        b->impl[i].cell = p->provider;
        b->impl[i].load_id = p->load_id;
        b->impl[i].plugin_id = p->plugin_id;
        b->impl[i].plugin_id_hash = lvmps_fnv1a64(p->plugin_id, strlen(p->plugin_id));
        b->impl[i].plugin_version = p->plugin_version;
        b->impl[i].handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        b->impl[i].impl_count = 1u;
        b->impl[i].impls = &b->iref[i];
        if (p->with_component != 0u) {
            b->comp[ncomp].struct_size = (uint32_t)sizeof(b->comp[ncomp]);
            b->comp[ncomp].flags = (uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY;
            b->comp[ncomp].cell = p->provider;
            ncomp += 1u;
        }
        b->allow[i].effect_kind = LVMPS_ALLOW_ANY;
        b->allow[i].target_type = 0u;
        b->allow[i].flags = (uint32_t)LV_ALLOW_ENTRY_ALLOW;
        b->allow[i].max_units = 0u;
        b->adm[i].struct_size = (uint32_t)sizeof(b->adm[i]);
        b->adm[i].cell = p->provider;
        b->adm[i].view.struct_size = (uint32_t)sizeof(b->adm[i].view);
        b->adm[i].view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        b->adm[i].view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        b->adm[i].view.entry_count = 1u;
        b->adm[i].view.entry_size = (uint32_t)sizeof(lv_allow_entry);
        b->adm[i].view.entries = &b->allow[i];
        b->adm[i].auth_version = 0u;
        b->adm[i].binding_gen = 1u;
        b->adm[i].task_gen = 1u;
        b->adm[i].disposal_version = 0u;
        b->adm[i].service_gen = 1u;
        b->adm[i].mode = (uint32_t)LV_MODE_RESTRICTED;
        b->ent[i].struct_size = (uint32_t)sizeof(b->ent[i]);
        b->ent[i].flags = (uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY;
        b->ent[i].provider = p->provider;
        b->ent[i].protocol_version = 1u;
        b->ent[i].content_hash = p->content_hash;
        b->ent[i].slot_id = 0u;
    }
    (void)snprintf(b->group_id, sizeof(b->group_id), "wp08.grp.%s", b->protos[0]->id);
    memset(&b->grp, 0, sizeof(b->grp));
    b->grp.struct_size = (uint32_t)sizeof(b->grp);
    b->grp.group_id = b->group_id;
    b->grp.group_version = 1u;
    b->grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    b->grp.protocol_count = b->nproto;
    b->grp.protocols = b->greq;
    memset(&b->gb, 0, sizeof(b->gb));
    b->gb.struct_size = (uint32_t)sizeof(b->gb);
    b->gb.group_id = b->group_id;
    b->gb.group_version = 1u;
    b->req.struct_size = (uint32_t)sizeof(b->req);
    b->req.realm = WP08_REALM;
    b->req.parent = parent;
    b->req.config = b->config;
    b->req.definition_count = b->nproto;
    b->req.definitions = b->defs;
    b->req.group_count = 1u;
    b->req.groups = &b->grp;
    b->req.implementation_count = b->nproto;
    b->req.implementations = b->impl;
    b->req.component_count = ncomp;
    b->req.components = b->comp;
    b->req.group_binding_count = 1u;
    b->req.group_bindings = &b->gb;
    b->req.admission_count = b->nproto;
    b->req.admissions = b->adm;
    b->req.entry_count = b->nproto;
    b->req.entries = b->ent;
}

lv_err wp08_advance(wp08_env *e, uint64_t assembly_id, uint32_t upto,
                    lv_assembly_stage_record *last, uint32_t *fail_stage,
                    lv_diag *diag) {
    lv_assembly_stage_record rec;
    lv_assembly_info info;
    lv_err err = LV_OK;
    uint32_t s;
    if (fail_stage != NULL) *fail_stage = 0u;
    memset(&rec, 0, sizeof(rec));
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = e->as->get(e->as->ctx, assembly_id, &info, diag);
    if (err != LV_OK) return err;
    for (s = info.stages_completed + 1u; s <= upto; ++s) {
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(diag);
        err = e->as->advance(e->as->ctx, assembly_id, &rec, diag);
        if (last != NULL) *last = rec;
        if (err != LV_OK) {
            if (fail_stage != NULL) *fail_stage = s;
            return err;
        }
    }
    return LV_OK;
}

const lv_assembly_verify_item *wp08_item(const lv_assembly_verify_report *r,
                                         uint32_t dim) {
    if (r == NULL || dim < 1u || dim > LVMPS_ASSEMBLY_VERIFY_DIM_COUNT) return NULL;
    return &r->items[dim - 1u];
}

int wp08_item_ok(const lv_assembly_verify_report *r, uint32_t dim) {
    const lv_assembly_verify_item *it = wp08_item(r, dim);
    if (it == NULL) return 0;
    return (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY ||
            it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) &&
           it->status == LV_OK;
}

int wp08_tok(const lv_diag *d, const char *tok) {
    return d != NULL && d->detail != NULL && strcmp(d->detail, tok) == 0;
}

const char *wp08_detail(const lv_diag *d) {
    return d != NULL && d->detail != NULL ? d->detail : "(null)";
}