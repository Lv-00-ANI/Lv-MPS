/* M10 WP-10 ownership test utility (implementation-side tests).
 *
 * Builds on the real M1/M2 type-system fixture (real arena, handle table,
 * CellCore, fault log, judge, gate, CIC decider, type system and base types)
 * and starts the real ownership plugin ops through the host helper used by
 * kplug.resource. No mechanism is stubbed.
 */
#ifndef M10_OWNERSHIP_TEST_UTIL_H
#define M10_OWNERSHIP_TEST_UTIL_H

#include "unit/m2_type_test_util.h"
#include "internal/ownership/ownership_internal.h"

#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/store.h>
#include <lvmps/type.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M10O_DETAIL_IS(d, tok) \
    ((d).detail != NULL && strcmp((d).detail, (tok)) == 0)

typedef struct m10o_result {
    int passed;
    int failed;
} m10o_result;

static inline void m10o_check(m10o_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m10o_check(m10o_result *r, const char *name, int cond,
                              const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m10o_finish(const m10o_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

typedef struct m10o_env {
    m1ty_env base;
    void *own_state;
    const lv_ownership_ops *ops;
    lv_ownership *own;
    lv_diag diag;
} m10o_env;

static inline lv_err m10o_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

static inline lv_err m10o_start(m10o_env *e, int with_base)
{
    lv_err err;
    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    err = m1ty_env_start(&e->base, with_base, 0);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_ownership_plugin_init(&e->base.env, &e->own_state, &e->ops);
    if (err != LV_OK) {
        m1ty_env_stop(&e->base);
        return err;
    }
    return LV_OK;
}

static inline lv_err m10o_open_ex(m10o_env *e, uint32_t max_objects,
                                  uint32_t max_obligations,
                                  uint32_t max_transfers,
                                  const lv_store_ops *store,
                                  lv_store *store_handle,
                                  uint32_t required_durability,
                                  uint64_t writer_id,
                                  const lv_type_system_ops *types)
{
    lv_ownership_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->base.arena;
    cfg.cells = e->base.cells;
    cfg.gate = e->base.gate;
    cfg.faults = e->base.faults;
    cfg.types = types != NULL ? types : e->base.ts;
    cfg.store = store;
    cfg.store_handle = store_handle;
    cfg.required_durability = required_durability;
    cfg.max_objects = max_objects;
    cfg.max_obligations = max_obligations;
    cfg.max_transfers = max_transfers;
    cfg.writer_id = writer_id;
    cfg.clock = m10o_clock;
    cfg.clock_ctx = NULL;
    return e->ops->open(e->ops->ctx, &cfg, &e->own, &e->diag);
}

static inline lv_err m10o_open_default(m10o_env *e)
{
    return m10o_open_ex(e, 64u, 128u, 64u, NULL, NULL,
                        (uint32_t)LV_AT0_CONTEXT, 0u, NULL);
}

static inline void m10o_stop(m10o_env *e)
{
    if (e->own != NULL && e->ops != NULL) {
        (void)e->ops->close(e->own, &e->diag);
        e->own = NULL;
    }
    if (e->own_state != NULL) {
        (void)lvmps_ownership_plugin_fini(e->own_state);
        e->own_state = NULL;
        e->ops = NULL;
    }
    if (e->base.arena_mem != NULL) {
        m1ty_env_stop(&e->base);
    }
}

static inline lv_err m10o_add_cell(m10o_env *e, lv_cell_id parent,
                                   lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 16u;
    spec.quota_units = 4096u;
    err = lvmps_cell_core_add(e->base.cells, &spec, out);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->base.cells, out,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->base.cells, out,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->base.cells, out,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    return err;
}

static inline bool m10o_cell_zero(lv_cell_id c)
{
    return c.realm == 0u && c.instance == 0u && c.generation == 0u;
}

static inline uint64_t m10o_hash_cell(lv_cell_id c)
{
    uint64_t h = lvmps_fnv1a64(&c, sizeof(c));
    return h != 0u ? h : 1u;
}

static inline lv_ownership_owner m10o_owner_cell(lv_cell_id c)
{
    lv_ownership_owner o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint32_t)LV_OWNERSHIP_OWNER_CELL;
    o.cell = c;
    o.owner_id_hash = m10o_hash_cell(c);
    return o;
}

static inline lv_ownership_owner m10o_owner_tag(uint32_t kind,
                                                const char *tag)
{
    lv_ownership_owner o;
    memset(&o, 0, sizeof(o));
    o.kind = kind;
    o.owner_id_hash = lvmps_fnv1a64(tag, strlen(tag));
    return o;
}

static inline lv_ownership_owner m10o_owner_logical(const char *tag)
{
    return m10o_owner_tag((uint32_t)LV_OWNERSHIP_OWNER_LOGICAL, tag);
}

static inline lv_ownership_owner m10o_owner_pool(const char *tag)
{
    return m10o_owner_tag((uint32_t)LV_OWNERSHIP_OWNER_POOL, tag);
}

static inline lv_err m10o_op(m10o_env *e, lv_op_id *op)
{
    return lvmps_gate_op_id(e->base.gate, op);
}

static inline lv_type_pin m10o_pin(const lv_type_record *rec)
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

static inline lv_evidence m10o_ev(const char *text)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    ev.version = 1u;
    ev.data = (const uint8_t *)text;
    ev.len = text != NULL ? strlen(text) : 0u;
    return ev;
}

/* Register a real USER type with all five dimensions and per-dimension flags
 * (index 0..4 = resource, effect, lifecycle, definition, domain). */
static inline lv_err m10o_register_type(m10o_env *e, uint64_t type_id,
                                        uint32_t tag, const char *tag_name,
                                        const uint32_t flags_per_dim[5],
                                        lv_type_record *out)
{
    static const uint32_t bits[5] = {
        (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
        (uint32_t)LV_OWNERSHIP_DIM_EFFECT,
        (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE,
        (uint32_t)LV_OWNERSHIP_DIM_DEFINITION,
        (uint32_t)LV_OWNERSHIP_DIM_DOMAIN
    };
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_ownership own;
    m2ty_own_ext ext;
    lv_err err;
    uint32_t i;
    uint32_t j;

    memset(out, 0, sizeof(*out));
    err = m2ty_model(tag_name, model, sizeof(model), &mlen, &mhash);
    if (err != LV_OK) {
        return err;
    }
    m2ty_own_build(&ext, &own, (uint32_t)LV_OWNERSHIP_DIM_MASK, 0, 1);
    if (flags_per_dim != NULL) {
        for (i = 0u; i < 5u; ++i) {
            for (j = 0u; j < own.dim_decl_count; ++j) {
                if (own.dim_decls[j].dimension == bits[i]) {
                    ext.dims[j].flags = flags_per_dim[i];
                }
            }
        }
        own.dim_decls = ext.dims;
    }
    return m2ty_add_versioned_pair(&e->base, type_id, tag, tag_name, 1u, 0u,
                                   &own, model, mlen, mhash, NULL, NULL, out);
}

#endif /* M10_OWNERSHIP_TEST_UTIL_H */
