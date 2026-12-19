/* Shared setup helpers for M3 protocol negative/adversarial tests.
 * Test-only header (not installed); includes host internal entry. */
#ifndef M3_PROTOCOL_TEST_UTIL_H
#define M3_PROTOCOL_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/protocol.h>

#include "internal/protocol/protocol_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M3P_ARENA_BYTES (4u * 1024u * 1024u)
#define M3P_REALM 0x4D33504Eull

typedef struct m3p_env {
    void *arena_mem;
    lv_arena *arena;
    lv_cell_core *cells;
    const lv_protocol_system_ops *ps;
    lv_cell_id root;
    lv_cell_id inst;
    lv_cell_id prov;
    lv_cell_id controller;
    uint64_t seq;
    uint64_t ctrl_gen;
} m3p_env;

static inline lv_op_id m3p_op(m3p_env *e) {
    lv_op_id op;
    e->seq += 1u;
    op.issuance_domain = 0x4D33504Eull;
    op.boot_generation = 1u;
    op.sequence = e->seq;
    return op;
}

static inline lv_protocol_governance m3p_gov(m3p_env *e, lv_cell_id actor) {
    lv_protocol_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = M3P_REALM;
    g.op = m3p_op(e);
    g.actor = actor;
    g.control_gen = e->ctrl_gen;
    g.controller = e->controller;
    g.auth_version = 1u;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    return g;
}

static inline lv_err m3p_add_cell(lv_cell_core *cells, lv_cell_id parent,
                                  uint32_t roles, lv_cell_id *out) {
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
    e = lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_LOADING);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_READY);
    if (e != LV_OK) {
        return e;
    }
    return lvmps_cell_core_transition(cells, out, (uint32_t)LV_CELL_RUNNING);
}

static inline lv_protocol_definition m3p_echo_def(
    lv_protocol_method *m, lv_protocol_capability *c, const char *suffix) {
    static char ids[8][64];
    static uint32_t next_id;
    lv_protocol_definition d;
    char *id;
    memset(&d, 0, sizeof(d));
    memset(m, 0, sizeof(*m) * LVMPS_PROTOCOL_METHOD_MAX);
    memset(c, 0, sizeof(*c) * LVMPS_PROTOCOL_CAPABILITY_MAX);
    m[0].name = "echo";
    m[0].signature = "echo(bytes)->bytes";
    c[0].name = "notify";
    c[0].name_hash = 0xa8c0303dbbba6c3cull;
    id = ids[next_id % 8u];
    next_id += 1u;
    (void)snprintf(id, 64u, "demo.echo%s", suffix != NULL ? suffix : "");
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
    d.semantics.applicable_scope = "neg test";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = "idempotent";
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

/* Returns 1 on success. Creates arena/cells/root/protocol system; optionally
 * registers the initial domain root (controller=root, control_gen=1). */
static inline int m3p_setup(m3p_env *e, int with_domain) {
    lv_cell_core_config ccfg;
    lv_protocol_system_config pcfg;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->arena_mem = malloc(M3P_ARENA_BYTES + 64u);
    if (e->arena_mem == NULL) {
        return 0;
    }
    {
        uintptr_t p = (uintptr_t)e->arena_mem;
        p = (p + 63u) & ~(uintptr_t)63u;
        err = lvmps_arena_create((void *)p, M3P_ARENA_BYTES, &e->arena);
    }
    if (err != LV_OK) {
        return 0;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M3P_REALM;
    ccfg.max_cells = 32u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return 0;
    }
    if (m3p_add_cell(e->cells, (lv_cell_id){0u, 0u, 0u},
                     (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, &e->root) !=
            LV_OK ||
        m3p_add_cell(e->cells, e->root,
                     (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE, &e->inst) !=
            LV_OK ||
        m3p_add_cell(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                     &e->prov) != LV_OK) {
        return 0;
    }
    if (lvmps_protocol_system_create((void **)&e->ps, &e->ps) != LV_OK ||
        e->ps == NULL) {
        return 0;
    }
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->arena;
    pcfg.cells = e->cells;
    pcfg.max_definitions = 16u;
    pcfg.max_instances = 8u;
    pcfg.max_groups = 8u;
    pcfg.max_implementations = 8u;
    pcfg.max_domains = 4u;
    if (e->ps->configure(e->ps->ctx, &pcfg, NULL) != LV_OK) {
        return 0;
    }
    e->ctrl_gen = 1u;
    e->controller = e->root;
    if (with_domain) {
        lv_protocol_domain_spec d;
        lv_protocol_domain_record r;
        memset(&d, 0, sizeof(d));
        memset(&r, 0, sizeof(r));
        d.struct_size = (uint32_t)sizeof(d);
        d.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        d.realm = M3P_REALM;
        d.domain_name = "neg";
        d.system_cell = e->root;
        d.controller = e->root;
        d.control_gen = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        if (e->ps->register_domain(e->ps->ctx, &d, &r, NULL) != LV_OK) {
            return 0;
        }
    }
    return 1;
}

static inline void m3p_teardown(m3p_env *e) {
    lvmps_protocol_system_destroy((void *)e->ps);
    free(e->arena_mem);
    e->arena_mem = NULL;
}

static inline void m3p_neg_result(int code, const char *reason) {
    (void)printf("LVMPS-NEG-RESULT exit=%d reason=%s side_effect=0\n", code,
                 reason);
    (void)fflush(stdout);
}

#endif /* M3_PROTOCOL_TEST_UTIL_H */
