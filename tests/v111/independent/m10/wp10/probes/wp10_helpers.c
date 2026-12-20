/* WP-10 independent verification helpers (public ABI only). */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <stdlib.h>
#include <strings.h>
const lv_store_ops *lvmps_store_ops_v1(void);

lv_err wp10_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

lv_err wp10_open_own(wp10_env *e, uint32_t max_objects, uint32_t max_obligations,
                     uint32_t max_transfers, const lv_store_ops *store,
                     lv_store *store_handle, uint32_t required_durability,
                     uint64_t writer_id, const lv_type_system_ops *types,
                     lv_ownership **out, lv_diag *diag)
{
    lv_ownership_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->fx.arena;
    cfg.cells = e->fx.cells;
    cfg.gate = e->fx.gate;
    cfg.faults = e->fx.faults;
    cfg.types = types != NULL ? types : e->fx.services.type_system;
    cfg.store = store;
    cfg.store_handle = store_handle;
    cfg.required_durability = required_durability;
    cfg.max_objects = max_objects;
    cfg.max_obligations = max_obligations;
    cfg.max_transfers = max_transfers;
    cfg.writer_id = writer_id;
    cfg.clock = wp10_clock;
    cfg.clock_ctx = NULL;
    if (out != NULL) *out = NULL;
    return e->ops->open(e->ops->ctx, &cfg, out, diag);
}

typedef const void *(*wp10_ops_entry_fn)(void);

lv_err wp10_env_start(wp10_env *e, int open_default)
{
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    char path[800];
    void *p = NULL;
    wp10_ops_entry_fn fn;
    lv_cell_id zero;
    lv_err err;
    memset(e, 0, sizeof(*e));
    memset(&zero, 0, sizeof(zero));
    lvmps_diag_clear(&e->diag);
    err = m10_fx_start(&e->fx, NULL, &e->diag);
    if (err != LV_OK) return err;
    (void)snprintf(path, sizeof(path), "%s/kplug_resource.so", e->fx.plugin_dir);
    memset(&spec, 0, sizeof(spec));
    spec.role = LV_PLUGIN_ROLE_KERNEL;
    spec.expected_id = "kplug.resource";
    spec.cell_max_inflight = 8u;
    spec.cell_quota_units = 4096u;
    memset(&rec, 0, sizeof(rec));
    lvmps_diag_clear(&e->diag);
    err = lvmps_plugin_loader_load(e->fx.loader, path, &spec, &rec, &e->diag);
    if (err != LV_OK) return err;
    e->kplug_load_id = rec.load_id;
    if (rec.state != LV_PLUGIN_ACTIVE) return LV_E_NOT_READY;
    lvmps_diag_clear(&e->diag);
    err = lvmps_plugin_loader_resolve(e->fx.loader, rec.load_id,
                                      LVMPS_OWNERSHIP_OPS_SYMBOL, &p);
    if (err != LV_OK || p == NULL) return err != LV_OK ? err : LV_E_NOT_READY;
    fn = (wp10_ops_entry_fn)p;
    e->ops = (const lv_ownership_ops *)fn();
    if (e->ops == NULL) return LV_E_NOT_READY;
    err = m10_cell(&e->fx, zero, 0u, 16u, 4096u, &e->c1); if (err != LV_OK) return err;
    err = m10_cell(&e->fx, zero, 0u, 16u, 4096u, &e->c2); if (err != LV_OK) return err;
    err = m10_cell(&e->fx, zero, 0u, 16u, 4096u, &e->c3); if (err != LV_OK) return err;
    if (open_default) {
        lvmps_diag_clear(&e->diag);
        err = wp10_open_own(e, 64u, 128u, 64u, NULL, NULL,
                            (uint32_t)LV_AT0_CONTEXT, 0u, NULL, &e->own, &e->diag);
        if (err != LV_OK) return err;
    }
    return LV_OK;
}

void wp10_env_stop(wp10_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->own != NULL && e->ops != NULL) {
        (void)e->ops->close(e->own, &d);
        e->own = NULL;
    }
    if (e->kplug_load_id != 0u && e->fx.loader != NULL) {
        (void)lvmps_plugin_loader_unload(e->fx.loader, e->kplug_load_id, &d);
        e->kplug_load_id = 0u;
    }
}

uint64_t wp10_hash_cell(lv_cell_id c)
{
    uint64_t h = lvmps_fnv1a64(&c, sizeof(c));
    return h != 0u ? h : 1u;
}

lv_ownership_owner wp10_owner_cell(lv_cell_id c)
{
    lv_ownership_owner o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint32_t)LV_OWNERSHIP_OWNER_CELL;
    o.cell = c;
    o.owner_id_hash = wp10_hash_cell(c);
    return o;
}

lv_ownership_owner wp10_owner_tag(uint32_t kind, const char *tag)
{
    lv_ownership_owner o;
    memset(&o, 0, sizeof(o));
    o.kind = kind;
    o.owner_id_hash = lvmps_fnv1a64(tag, strlen(tag));
    if (o.owner_id_hash == 0u) o.owner_id_hash = 1u;
    return o;
}

lv_ownership_owner wp10_owner_logical(const char *tag)
{
    return wp10_owner_tag((uint32_t)LV_OWNERSHIP_OWNER_LOGICAL, tag);
}

lv_ownership_owner wp10_owner_pool(const char *tag)
{
    return wp10_owner_tag((uint32_t)LV_OWNERSHIP_OWNER_POOL, tag);
}

int wp10_owner_eq(const lv_ownership_owner *a, const lv_ownership_owner *b)
{
    return a->kind == b->kind && a->owner_id_hash == b->owner_id_hash &&
           a->cell.realm == b->cell.realm && a->cell.instance == b->cell.instance &&
           a->cell.generation == b->cell.generation;
}

lv_evidence wp10_ev(const char *text)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    ev.version = 1u;
    ev.data = (const uint8_t *)text;
    ev.len = text != NULL ? strlen(text) : 0u;
    return ev;
}

lv_err wp10_op(wp10_env *e, lv_op_id *op)
{
    memset(op, 0, sizeof(*op));
    return lvmps_gate_op_id(e->fx.gate, op);
}

lv_type_pin wp10_pin_of_record(const lv_type_record *rec)
{
    lv_type_pin p;
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    p.format = LVMPS_TYPE_PIN_FORMAT_V1;
    p.type_id = rec->type_id;
    p.type_version = rec->type_version;
    p.content_hash = rec->content_hash;
    return p;
}

lv_err wp10_base_pin(wp10_env *e, uint64_t base_type_id, lv_type_pin *out, lv_type_record *out_rec)
{
    lv_type_record rec;
    lv_diag td;
    lv_err err;
    memset(&rec, 0, sizeof(rec));
    memset(&td, 0, sizeof(td));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = e->fx.services.type_system->get_type_by_tag(
        e->fx.services.type_system->ctx, (uint32_t)base_type_id, 1u, &rec, &td);
    if (err != LV_OK) {
        memset(&td, 0, sizeof(td));
        err = e->fx.services.type_system->get_current_type(
            e->fx.services.type_system->ctx, base_type_id, &rec, &td);
    }
    if (err != LV_OK) return err;
    if (out_rec != NULL) *out_rec = rec;
    if (out != NULL) *out = wp10_pin_of_record(&rec);
    return LV_OK;
}

lv_ownership_key wp10_key(uint64_t object, uint64_t gen, uint32_t dim)
{
    lv_ownership_key k;
    memset(&k, 0, sizeof(k));
    k.struct_size = (uint32_t)sizeof(k);
    k.object_id = object;
    k.object_generation = gen;
    k.dimension = dim;
    return k;
}

lv_ownership_acquire_request wp10_acq(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                     uint64_t object, uint64_t gen, uint32_t dim,
                                     lv_ownership_owner owner, lv_type_pin pin)
{
    lv_ownership_acquire_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.object_id = object; r.object_generation = gen; r.dimension = dim;
    r.owner = owner; r.type_pin = pin;
    return r;
}

lv_ownership_derive_request wp10_derive(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                       uint64_t parent, uint64_t parent_gen, uint64_t exp_parent_gen,
                                       uint64_t child, uint64_t child_gen, uint32_t dim,
                                       lv_ownership_owner child_owner, lv_type_pin pin)
{
    lv_ownership_derive_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.parent_object_id = parent; r.parent_object_generation = parent_gen;
    r.expected_parent_ownership_generation = exp_parent_gen;
    r.child_object_id = child; r.child_object_generation = child_gen;
    r.dimension = dim; r.child_owner = child_owner; r.type_pin = pin;
    return r;
}

lv_ownership_transfer_request wp10_tbegin(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                         uint64_t object, uint64_t gen, uint32_t dim,
                                         uint64_t expected_gen, lv_ownership_owner receiver)
{
    lv_ownership_transfer_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.object_id = object; r.object_generation = gen; r.dimension = dim;
    r.expected_ownership_generation = expected_gen; r.receiver = receiver;
    return r;
}

lv_ownership_transfer_confirm_request wp10_tconfirm(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                                    uint64_t transfer_id, uint64_t expected_gen,
                                                    uint32_t accept, const lv_ownership_resolution *res,
                                                    uint32_t nres)
{
    lv_ownership_transfer_confirm_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.transfer_id = transfer_id; r.expected_ownership_generation = expected_gen;
    r.accept = accept; r.resolution_count = nres; r.resolutions = res;
    return r;
}

lv_ownership_end_request wp10_end(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                  uint64_t object, uint64_t gen, uint32_t dim, uint32_t action,
                                  uint64_t expected_gen, lv_ownership_owner target)
{
    lv_ownership_end_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.object_id = object; r.object_generation = gen; r.dimension = dim;
    r.action = action; r.expected_ownership_generation = expected_gen; r.target = target;
    return r;
}

lv_ownership_write_check wp10_wcheck(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                    uint64_t object, uint64_t gen, uint32_t dim, uint64_t own_gen)
{
    lv_ownership_write_check r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.object_id = object; r.object_generation = gen; r.dimension = dim;
    r.ownership_generation = own_gen;
    return r;
}

lv_ownership_obligation_add_request wp10_oadd(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                              uint64_t object, uint64_t gen, uint32_t dim,
                                              uint32_t kind, uint64_t ref)
{
    lv_ownership_obligation_add_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.object_id = object; r.object_generation = gen; r.dimension = dim;
    r.kind = kind; r.ref = ref;
    return r;
}

lv_ownership_resolution wp10_res(uint64_t obligation_id, uint32_t resolution,
                                 lv_ownership_owner new_responsible, const char *evidence)
{
    lv_ownership_resolution r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.obligation_id = obligation_id;
    r.resolution = resolution;
    r.new_responsible = new_responsible;
    r.evidence = wp10_ev(evidence);
    return r;
}

lv_ownership_obligation_resolve_request wp10_oresolve(lv_op_id op, lv_cell_id actor, uint64_t actor_hash,
                                                      uint64_t obligation_id,
                                                      lv_ownership_resolution resolution)
{
    lv_ownership_obligation_resolve_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.op = op; r.actor = actor; r.actor_id_hash = actor_hash;
    r.obligation_id = obligation_id; r.resolution = resolution;
    return r;
}

int wp10_diag_is(const lv_diag *d, lv_err err, lv_reason reason, const char *detail)
{
    if (d == NULL) return 0;
    if ((int)d->status != (int)err) return 0;
    if (d->reason != reason) return 0;
    if (detail == NULL) return 1;
    return d->detail != NULL && strcmp(d->detail, detail) == 0;
}

void wp10_diag_str(const lv_diag *d, char *out, size_t cap)
{
    if (d == NULL) { (void)snprintf(out, cap, "diag=NULL"); return; }
    (void)snprintf(out, cap, "status=%d reason=%d detail=%s", (int)d->status,
                   (int)d->reason, d->detail != NULL ? d->detail : "NULL");
}

lv_err wp10_open_store(const char *root, lv_store **out, lv_diag *diag)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    if (ops == NULL || ops->open == NULL || out == NULL) return LV_E_NOT_READY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.root_path = root;
    cfg.backend_id = NULL;
    cfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    *out = NULL;
    return ops->open(&cfg, out, diag);
}

lv_err wp10_verify_not_ready(void *ctx, const lv_type_pin *pin, lv_type_record *out, lv_diag *diag)
{
    (void)ctx; (void)pin; (void)out;
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY;
        diag->detail = "wp10.synthetic.type_unavailable";
    }
    return LV_E_NOT_READY;
}

lv_err wp10_verify_unavailable(void *ctx, const lv_type_pin *pin, lv_type_record *out, lv_diag *diag)
{
    (void)ctx; (void)pin; (void)out;
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_E_OUT_OF_SCOPE; diag->reason = LV_REASON_MISSING_COVERAGE;
        diag->detail = "wp10.synthetic.type_unknown";
    }
    return LV_E_OUT_OF_SCOPE;
}
