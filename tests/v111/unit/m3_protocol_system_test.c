/* M3 protocol system implementation test (public contract + host entry).
 *
 * Covers: canonical hashes (worked example vector), immutable definitions,
 * compatibility matrix, instance lifecycle + attestation, implementation
 * claims, module-group predicates (ALL/ANY, MEMBER/NOT_MEMBER/UNDECIDABLE/
 * CONFLICT), domain table + meta governance (old controller rejected,
 * candidate self-publish rejected, A0-A3 recording), selfcheck/stats.
 */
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

#define ARENA_BYTES (4u * 1024u * 1024u)
#define REALM 0x4D335031ull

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

typedef struct ps_env {
    void *arena_mem;
    lv_arena *arena;
    lv_cell_core *cells;
    const lv_protocol_system_ops *ps;
    lv_cell_id root;
    lv_cell_id inst_cells[4];
    lv_cell_id prov_cells[4];
    lv_cell_id other_cells[4];
    uint64_t seq;
    uint64_t ctrl_gen;
    lv_cell_id controller;
} ps_env;

static lv_op_id next_op(ps_env *e) {
    lv_op_id op;
    e->seq += 1u;
    op.issuance_domain = 0x4D335031ull;
    op.boot_generation = 1u;
    op.sequence = e->seq;
    return op;
}

static lv_protocol_governance gov(ps_env *e, lv_cell_id actor) {
    lv_protocol_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.realm = REALM;
    g.op = next_op(e);
    g.actor = actor;
    g.control_gen = e->ctrl_gen;
    g.controller = e->controller;
    g.auth_version = 1u;
    g.mode = (uint32_t)LV_MODE_RESTRICTED;
    return g;
}

static lv_err cell_add(lv_cell_core *cells, lv_cell_id parent, uint32_t roles,
                       lv_cell_id *out) {
    lv_cell_spec s;
    lv_err e;
    memset(&s, 0, sizeof(s));
    s.parent = parent;
    s.mode = (uint32_t)LV_MODE_RESTRICTED;
    s.roles = roles;
    s.max_inflight = 4u;
    s.quota_units = 0u;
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

static int setup(ps_env *e) {
    lv_cell_core_config ccfg;
    lv_protocol_system_config pcfg;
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
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return 0;
    }
    if (cell_add(e->cells, (lv_cell_id){0u, 0u, 0u},
                 (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, &e->root) != LV_OK) {
        return 0;
    }
    {
        uint32_t i;
        for (i = 0u; i < 4u; ++i) {
            if (cell_add(e->cells, e->root,
                         (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE,
                         &e->inst_cells[i]) != LV_OK) {
                return 0;
            }
            if (cell_add(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                         &e->prov_cells[i]) != LV_OK) {
                return 0;
            }
            if (cell_add(e->cells, e->root, (uint32_t)LVMPS_ROLE_BUSINESS,
                         &e->other_cells[i]) != LV_OK) {
                return 0;
            }
        }
    }
    err = lvmps_protocol_system_create((void **)&e->ps, &e->ps);
    if (err != LV_OK) {
        return 0;
    }
    memset(&pcfg, 0, sizeof(pcfg));
    pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = e->arena;
    pcfg.cells = e->cells;
    pcfg.max_definitions = 32u;
    pcfg.max_instances = 16u;
    pcfg.max_groups = 16u;
    pcfg.max_implementations = 16u;
    pcfg.max_domains = 8u;
    err = e->ps->configure(e->ps->ctx, &pcfg, NULL);
    if (err != LV_OK) {
        return 0;
    }
    {
        lv_protocol_domain_spec d;
        lv_protocol_domain_record r;
        memset(&d, 0, sizeof(d));
        memset(&r, 0, sizeof(r));
        d.struct_size = (uint32_t)sizeof(d);
        d.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        d.realm = REALM;
        d.domain_name = "demo";
        d.system_cell = e->root;
        d.controller = e->root;
        d.control_gen = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        if (e->ps->register_domain(e->ps->ctx, &d, &r, NULL) != LV_OK) {
            return 0;
        }
        e->ctrl_gen = 1u;
        e->controller = e->root;
    }
    return 1;
}

/* Worked example protocol from include/lvmps/protocol.h. */
static lv_protocol_definition echo_def(lv_protocol_method *m,
                                       lv_protocol_capability *c) {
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
    d.protocol_id = "demo.echo";
    d.protocol_version = 1u;
    d.major = 1u;
    d.minor = 0u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "demo realm";
    d.semantics.io = "bytes in; bytes out";
    d.semantics.pre_post = "caller authorized; success means returned";
    d.semantics.timing = "idempotent by op id";
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow during call";
    d.semantics.observation = "content equality; re-resolve on failure";
    return d;
}

static uint64_t register_def(ps_env *e, lv_protocol_definition *d,
                             lv_protocol_record *out) {
    lv_protocol_governance g = gov(e, e->root);
    lv_diag diag;
    lv_err err;
    lvmps_diag_clear(&diag);
    err = e->ps->register_definition(e->ps->ctx, d, &g, out, &diag);
    if (err != LV_OK) {
        (void)fprintf(stderr, "register_definition failed: %s %s\n",
                      lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");
        return 0u;
    }
    return out->content_hash;
}

static void test_hashes_and_definitions(ps_env *e) {
    lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_definition d = echo_def(m, c);
    lv_protocol_record rec;
    lv_protocol_record got;
    lv_diag diag;
    lv_protocol_governance g;
    lv_err err;

    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->get_definition(e->ps->ctx, "demo.echo", 1u, &got, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE, "unknown definition before register: %s",
          lvmps_err_name(err));

    register_def(e, &d, &rec);
    CHECK(rec.interface_hash == 0xf8981fd328e72666ull &&
          rec.content_hash == 0xcb94d434eaa05c25ull,
          "worked-example hashes: iface=0x%llx content=0x%llx",
          (unsigned long long)rec.interface_hash,
          (unsigned long long)rec.content_hash);
    CHECK(rec.method_count == 1u && rec.capability_count == 1u &&
          strcmp(rec.methods[0].name, "echo") == 0 &&
          rec.capabilities[0].name_hash == 0xa8c0303dbbba6c3cull,
          "record fields filled");

    /* idempotent re-register */
    {
        lv_protocol_record again;
        memset(&again, 0, sizeof(again));
        again.struct_size = (uint32_t)sizeof(again);
        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->register_definition(e->ps->ctx, &d, &g, &again, &diag);
        CHECK(err == LV_OK && again.content_hash == rec.content_hash,
              "idempotent re-register: %s", lvmps_err_name(err));
    }
    /* same key different content -> VERSION_MISMATCH/protocol.duplicate */
    {
        lv_protocol_definition d2 = echo_def(m, c);
        lv_protocol_record r2;
        d2.minor = 9u;
        memset(&r2, 0, sizeof(r2));
        r2.struct_size = (uint32_t)sizeof(r2);
        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->register_definition(e->ps->ctx, &d2, &g, &r2, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH &&
              diag.reason == LV_REASON_VERSION_MISMATCH &&
              diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_DUPLICATE) == 0,
              "duplicate key conflict: %s reason=%s detail=%s",
              lvmps_err_name(err), lvmps_reason_name(diag.reason),
              diag.detail != NULL ? diag.detail : "");
    }
    /* lookup by key and by hash */
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    err = e->ps->get_definition(e->ps->ctx, "demo.echo", 1u, &got, &diag);
    CHECK(err == LV_OK && got.content_hash == rec.content_hash &&
          strcmp(got.semantics.observation,
                 "content equality; re-resolve on failure") == 0,
          "get_definition by key");
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    err = e->ps->get_definition_by_hash(e->ps->ctx, rec.content_hash, &got,
                                        &diag);
    CHECK(err == LV_OK && strcmp(got.protocol_id, "demo.echo") == 0,
          "get_definition_by_hash");
}

static void test_compare(ps_env *e) {
    lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_definition base = echo_def(m, c);
    lv_protocol_record rbase;
    lv_protocol_compat cmp;
    lv_diag diag;
    lv_err err;
    uint64_t h_same;
    uint64_t h_cap;
    uint64_t h_extra;
    uint64_t h_weak;
    uint64_t h_unknown;
    uint64_t h_sem;

    memset(&rbase, 0, sizeof(rbase));
    rbase.struct_size = (uint32_t)sizeof(rbase);
    h_same = register_def(e, &base, &rbase);

    /* capability added (same interface/semantics) */
    memset(m, 0, sizeof(m));
    memset(c, 0, sizeof(c));
    {
        lv_protocol_definition d = echo_def(m, c);
        lv_protocol_record r;
        d.protocol_version = 2u;
        m[0].name = "echo";
        m[0].signature = "echo(bytes)->bytes";
        c[0].name = "notify";
        c[0].name_hash = 0xa8c0303dbbba6c3cull;
        c[1].name = "audit";
        c[1].name_hash = lvmps_fnv1a64("audit", 5u);
        d.capability_count = 2u;
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        h_cap = register_def(e, &d, &r);
    }
    /* extra required method */
    memset(m, 0, sizeof(m));
    memset(c, 0, sizeof(c));
    {
        lv_protocol_definition d = echo_def(m, c);
        lv_protocol_record r;
        d.protocol_version = 3u;
        m[0].name = "echo";
        m[0].signature = "echo(bytes)->bytes";
        m[1].name = "flush";
        m[1].signature = "flush()->void";
        d.method_count = 2u;
        c[0].name = "notify";
        c[0].name_hash = 0xa8c0303dbbba6c3cull;
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        h_extra = register_def(e, &d, &r);
    }
    /* weakened handover class */
    memset(m, 0, sizeof(m));
    memset(c, 0, sizeof(c));
    {
        lv_protocol_definition d = echo_def(m, c);
        lv_protocol_record r;
        d.protocol_version = 4u;
        d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE;
        m[0].name = "echo";
        m[0].signature = "echo(bytes)->bytes";
        c[0].name = "notify";
        c[0].name_hash = 0xa8c0303dbbba6c3cull;
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        (void)register_def(e, &d, &r);
        /* same interface but semantics differ */
        d.protocol_version = 5u;
        d.semantics.timing = "at-least-once";
        (void)register_def(e, &d, &r);
        /* child data: capture hashes by lookup */
        {
            lv_protocol_record rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = (uint32_t)sizeof(rr);
            (void)e->ps->get_definition(e->ps->ctx, "demo.echo", 4u, &rr,
                                        &diag);
            h_weak = 0u;
            (void)h_weak;
        }
        {
            lv_protocol_record rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = (uint32_t)sizeof(rr);
            lvmps_diag_clear(&diag);
            (void)e->ps->get_definition(e->ps->ctx, "demo.echo", 5u, &rr,
                                        &diag);
            h_sem = rr.content_hash;
        }
        {
            lv_protocol_record rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = (uint32_t)sizeof(rr);
            lvmps_diag_clear(&diag);
            (void)e->ps->get_definition(e->ps->ctx, "demo.echo", 4u, &rr,
                                        &diag);
            h_weak = rr.content_hash;
        }
    }
    /* UNKNOWN handover class definition */
    memset(m, 0, sizeof(m));
    memset(c, 0, sizeof(c));
    {
        lv_protocol_definition d = echo_def(m, c);
        lv_protocol_record r;
        d.protocol_version = 6u;
        d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN;
        m[0].name = "echo";
        m[0].signature = "echo(bytes)->bytes";
        c[0].name = "notify";
        c[0].name_hash = 0xa8c0303dbbba6c3cull;
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        h_unknown = register_def(e, &d, &r);
    }

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    lvmps_diag_clear(&diag);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_same,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_SAME,
          "compare identical: %s verdict=%s kind=%u", lvmps_err_name(err),
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_cap,
                                     (uint32_t)LV_PROTOCOL_COMPARE_REQUIREMENT,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_CAPABILITY_ADDED,
          "capability-added legal: verdict=%s kind=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_extra,
                                     (uint32_t)LV_PROTOCOL_COMPARE_REQUIREMENT,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_PROVIDER_SUPERSET &&
          cmp.reclassify_required == 1u,
          "provider superset (requirement) reclassify: verdict=%s kind=%u rc=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind, cmp.reclassify_required);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_extra,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE,
          "provider superset (handover) rejected: verdict=%s kind=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_sem,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_UNDECIDABLE &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_SEMANTICS_CHANGED,
          "semantics change undecidable: verdict=%s kind=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_weak, h_same,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
          cmp.kind == (uint32_t)LV_PROTOCOL_COMPAT_INCOMPATIBLE_HANDOVER,
          "handover weakening rejected: verdict=%s kind=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, h_unknown,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_OK && cmp.verdict == LV_TRI_UNDECIDABLE,
          "unknown handover class undecidable: verdict=%s kind=%u",
          lvmps_tri_name(cmp.verdict), cmp.kind);

    memset(&cmp, 0, sizeof(cmp));
    cmp.struct_size = (uint32_t)sizeof(cmp);
    lvmps_diag_clear(&diag);
    err = e->ps->compare_definitions(e->ps->ctx, h_same, 0x1234u,
                                     (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER,
                                     &cmp, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE &&
          diag.detail != NULL &&
          strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_UNKNOWN) == 0,
          "compare unknown hash rejected: %s", lvmps_err_name(err));
}

static uint64_t echo_hash(ps_env *e) {
    lv_protocol_record r;
    lv_diag d;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    lvmps_diag_clear(&d);
    if (e->ps->get_definition(e->ps->ctx, "demo.echo", 1u, &r, &d) != LV_OK) {
        return 0u;
    }
    return r.content_hash;
}

static lv_protocol_attestation make_att(ps_env *e) {
    lv_protocol_attestation a;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    a.flags = (uint32_t)(LV_PROTOCOL_ATTEST_NO_USERS |
                         LV_PROTOCOL_ATTEST_NO_BINDINGS);
    a.op = next_op(e);
    return a;
}

static void test_instances(ps_env *e) {
    lv_protocol_instance_spec spec;
    lv_protocol_instance_record rec;
    lv_protocol_governance g;
    lv_protocol_attestation att;
    lv_diag diag;
    lv_err err;
    lv_cell_id id1;
    lv_cell_id id2;

    /* repeat registration rejected */
    {
        lv_protocol_domain_spec d;
        lv_protocol_domain_record r;
        memset(&d, 0, sizeof(d));
        memset(&r, 0, sizeof(r));
        d.struct_size = (uint32_t)sizeof(d);
        d.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        d.realm = REALM;
        d.domain_name = "demo";
        d.system_cell = e->root;
        d.controller = e->root;
        d.control_gen = 1u;
        r.struct_size = (uint32_t)sizeof(r);
        lvmps_diag_clear(&diag);
        err = e->ps->register_domain(e->ps->ctx, &d, &r, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "duplicate domain rejected: %s",
              lvmps_err_name(err));
    }
    /* non-instance Cell rejected */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.gov = gov(e, e->root);
    spec.realm = REALM;
    spec.cell = e->prov_cells[0];
    spec.protocol_id = "demo.echo";
    spec.protocol_version = 1u;
    spec.content_hash = echo_hash(e);
    spec.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->create_instance(e->ps->ctx, &spec, &rec, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
          strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_SCOPE) == 0,
          "instance requires PROTOCOL_INSTANCE role: %s detail=%s",
          lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");

    spec.cell = e->inst_cells[0];
    spec.gov = gov(e, e->root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->create_instance(e->ps->ctx, &spec, &rec, &diag);
    CHECK(err == LV_OK && rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED &&
          rec.instance_id != 0u && rec.generation == e->inst_cells[0].generation &&
          rec.control_gen == 1u,
          "create CONSTRUCTED instance: %s detail=%s", lvmps_err_name(err),
          diag.detail != NULL ? diag.detail : "");
    id1 = e->inst_cells[0];
    (void)id1;
    {
        uint64_t iid = rec.instance_id;
        lv_protocol_instance_record got;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        lvmps_diag_clear(&diag);
        err = e->ps->get_instance(e->ps->ctx, iid, &got, &diag);
        CHECK(err == LV_OK && got.state == (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED,
              "get CONSTRUCTED instance");
        /* publish */
        g = gov(e, e->root);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->publish_instance(e->ps->ctx, iid, &g, &rec, &diag);
        CHECK(err == LV_OK && rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
              rec.published_at.boot_generation != 0u,
              "publish: %s", lvmps_err_name(err));
        /* withdraw without attestation -> relation */
        g = gov(e, e->root);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->withdraw_instance(e->ps->ctx, iid, &g, NULL, &rec,
                                       &diag);
        CHECK(err == LV_E_NOT_READY && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_RELATION) == 0,
              "withdraw without attestation: %s detail=%s", lvmps_err_name(err),
              diag.detail != NULL ? diag.detail : "");
        /* retire before withdraw -> state */
        g = gov(e, e->root);
        att = make_att(e);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->retire_instance(e->ps->ctx, iid, &g, &att, &rec, &diag);
        CHECK(err == LV_E_NOT_READY && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_STATE) == 0,
              "retire before withdraw: %s", lvmps_err_name(err));
        /* withdraw + retire */
        g = gov(e, e->root);
        att = make_att(e);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->withdraw_instance(e->ps->ctx, iid, &g, &att, &rec,
                                       &diag);
        CHECK(err == LV_OK && rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_WITHDRAWN,
              "withdraw with attestation: %s", lvmps_err_name(err));
        g = gov(e, e->root);
        att = make_att(e);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->retire_instance(e->ps->ctx, iid, &g, &att, &rec, &diag);
        CHECK(err == LV_OK && rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED &&
              rec.retired_at.boot_generation != 0u,
              "retire: %s", lvmps_err_name(err));
        g = gov(e, e->root);
        att = make_att(e);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->retire_instance(e->ps->ctx, iid, &g, &att, &rec, &diag);
        CHECK(err == LV_E_NOT_READY, "retire terminal rejected: %s",
              lvmps_err_name(err));
    }
    /* second instance: stale governance publish rejected */
    spec.cell = e->inst_cells[1];
    spec.gov = gov(e, e->root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->create_instance(e->ps->ctx, &spec, &rec, &diag);
    CHECK(err == LV_OK, "second instance constructed: %s", lvmps_err_name(err));
    id2 = e->inst_cells[1];
    (void)id2;
    {
        uint64_t iid2 = rec.instance_id;
        lv_protocol_instance_record list[1];
        size_t cnt = 0u;
        lv_protocol_governance stale = gov(e, e->root);
        stale.control_gen += 7u;
        memset(&list, 0, sizeof(list));
        lvmps_diag_clear(&diag);
        err = e->ps->list_instances(e->ps->ctx, REALM, list, 1u, &cnt,
                                    &diag);
        CHECK(err == LV_E_ARENA_FULL && cnt == 2u,
              "list_instances short buffer: %s cnt=%zu", lvmps_err_name(err),
              cnt);
        memset(&list, 0, sizeof(list));
        lvmps_diag_clear(&diag);
        err = e->ps->list_instances(e->ps->ctx, REALM, list, 1u, &cnt,
                                    &diag);
        (void)err;
        {
            size_t cnt2 = 0u;
            lv_protocol_instance_record row[1];
            memset(&row, 0, sizeof(row));
            lvmps_diag_clear(&diag);
            err = e->ps->list_instances(e->ps->ctx, REALM, row, 1u, &cnt2,
                                        &diag);
            CHECK(err == LV_E_ARENA_FULL && cnt2 == 2u,
                  "list truncation convention: %s cnt=%zu",
                  lvmps_err_name(err), cnt2);
        }
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->publish_instance(e->ps->ctx, iid2, &stale, &rec, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_CONTROL_STALE) == 0,
              "stale control_gen publish rejected: %s detail=%s",
              lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");
    }
}

static lv_protocol_impl_decl make_impl(ps_env *e, lv_cell_id cell,
                                       const char *const *caps,
                                       uint32_t cap_count,
                                       lv_protocol_impl_ref *ref,
                                       const char *const *cap_ptrs,
                                       lv_protocol_impl_decl *out,
                                       const char *plugin_id,
                                       lv_type_pin *pins, uint32_t pin_count) {
    lv_protocol_impl_decl d;
    memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d);
    d.gov = gov(e, e->root);
    d.cell = cell;
    d.load_id = 100u + cell.instance;
    d.plugin_id = plugin_id;
    d.plugin_id_hash = lvmps_fnv1a64(plugin_id, strlen(plugin_id));
    d.plugin_version = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.impl_count = 1u;
    memset(ref, 0, sizeof(*ref));
    ref->protocol_id = "demo.echo";
    ref->protocol_version = 1u;
    ref->content_hash = echo_hash(e);
    ref->interface_hash = 0u;
    ref->capability_count = cap_count;
    ref->capabilities = cap_ptrs;
    (void)caps;
    d.impls = ref;
    d.type_pin_count = pin_count;
    d.type_pins = pins;
    *out = d;
    return d;
}

static uint64_t register_echo_impl(ps_env *e, lv_cell_id cell,
                                   const char *plugin_id, int with_notify,
                                   const lv_type_pin *pin) {
    lv_protocol_impl_ref ref;
    lv_protocol_impl_decl decl;
    lv_protocol_impl_record rec;
    lv_diag diag;
    lv_err err;
    const char *caps[1];
    lv_type_pin pins[1];
    uint32_t pin_count = 0u;
    caps[0] = "notify";
    if (pin != NULL) {
        pins[0] = *pin;
        pin_count = 1u;
    }
    memset(&decl, 0, sizeof(decl));
    memset(&ref, 0, sizeof(ref));
    memset(&rec, 0, sizeof(rec));
    (void)make_impl(e, cell, with_notify ? caps : NULL,
                    with_notify ? 1u : 0u, &ref,
                    with_notify ? caps : NULL, &decl, plugin_id, pins,
                    pin_count);
    if (!with_notify) {
        decl.impl_count = 1u;
        decl.impls = &ref;
        ref.capability_count = 0u;
        ref.capabilities = NULL;
    }
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->register_implementation(e->ps->ctx, &decl, &rec, &diag);
    CHECK(err == LV_OK, "register impl %s: %s detail=%s", plugin_id,
          lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");
    return err == LV_OK ? 1u : 0u;
}

static void test_impls_groups(ps_env *e) {
    lv_protocol_impl_record impl;
    lv_protocol_impl_decl decl;
    lv_protocol_impl_ref ref;
    lv_protocol_governance g;
    lv_protocol_attestation att;
    lv_diag diag;
    lv_err err;
    uint64_t echo_h = echo_hash(e);
    lv_type_pin pin;

    memset(&pin, 0, sizeof(pin));
    pin.struct_size = (uint32_t)sizeof(pin);
    pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin.type_id = 0x1001u;
    pin.type_version = 7u;
    pin.content_hash = 0xABCDull;

    /* impl before definition does not exist: use bogus content hash */
    {
        lv_protocol_impl_decl bad;
        lv_protocol_impl_ref bref;
        lv_protocol_impl_record br;
        memset(&decl, 0, sizeof(decl));
        memset(&ref, 0, sizeof(ref));
        memset(&bref, 0, sizeof(bref));
        memset(&br, 0, sizeof(br));
        decl.struct_size = (uint32_t)sizeof(decl);
        decl.gov = gov(e, e->root);
        decl.cell = e->prov_cells[3];
        decl.load_id = 1u;
        decl.plugin_id = "plug.bad";
        decl.plugin_id_hash = lvmps_fnv1a64("plug.bad", 8u);
        decl.plugin_version = 1u;
        decl.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        decl.impl_count = 1u;
        bref.protocol_id = "demo.echo";
        bref.protocol_version = 1u;
        bref.content_hash = 0xDEADBEEFull;
        decl.impls = &bref;
        br.struct_size = (uint32_t)sizeof(br);
        lvmps_diag_clear(&diag);
        err = e->ps->register_implementation(e->ps->ctx, &decl, &br, &diag);
        CHECK(err == LV_E_NOT_READY && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_PHASE) == 0,
              "impl before definition: %s detail=%s", lvmps_err_name(err),
              diag.detail != NULL ? diag.detail : "");
        bad = decl;
        (void)bad;
    }
    CHECK(register_echo_impl(e, e->prov_cells[0], "plug.a", 1, NULL) == 1u,
          "impl a");
    CHECK(register_echo_impl(e, e->prov_cells[1], "plug.b", 0, NULL) == 1u,
          "impl b");
    CHECK(register_echo_impl(e, e->prov_cells[2], "plug.c", 1, &pin) == 1u,
          "impl c with type pin");

    /* get + idempotent */
    memset(&impl, 0, sizeof(impl));
    impl.struct_size = (uint32_t)sizeof(impl);
    lvmps_diag_clear(&diag);
    err = e->ps->get_implementation(e->ps->ctx, e->prov_cells[0], &impl,
                                    &diag);
    CHECK(err == LV_OK && impl.impl_count == 1u && impl.load_id == 100u + e->prov_cells[0].instance,
          "get implementation: %s", lvmps_err_name(err));
    /* conflicting declaration on same cell */
    {
        lv_protocol_impl_record ir;
        const char *caps[1];
        lv_type_pin pins[1];
        caps[0] = "notify";
        pins[0] = pin;
        memset(&decl, 0, sizeof(decl));
        memset(&ref, 0, sizeof(ref));
        memset(&ir, 0, sizeof(ir));
        (void)make_impl(e, e->prov_cells[0], caps, 1u, &ref, caps, &decl,
                        "plug.a", pins, 0u);
        decl.load_id = 999u;
        ir.struct_size = (uint32_t)sizeof(ir);
        lvmps_diag_clear(&diag);
        err = e->ps->register_implementation(e->ps->ctx, &decl, &ir, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_CONFLICT) == 0,
              "conflicting impl declaration: %s detail=%s",
              lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");
    }

    /* group ALL: echo with notify */
    {
        lv_group_protocol_req req;
        const char *req_caps[1];
        lv_module_group grp;
        lv_module_group_record gr;
        lv_group_member_eval ev;
        lv_group_member_eval rows[3];
        size_t count = 0u;
        req_caps[0] = "notify";
        memset(&req, 0, sizeof(req));
        req.protocol_id = "demo.echo";
        req.protocol_version = 1u;
        req.content_hash = echo_h;
        req.required_capability_count = 1u;
        req.required_capabilities = req_caps;
        memset(&grp, 0, sizeof(grp));
        grp.struct_size = (uint32_t)sizeof(grp);
        grp.group_id = "group.echo";
        grp.group_version = 1u;
        grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
        grp.protocol_count = 1u;
        grp.protocols = &req;
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->register_group(e->ps->ctx, &grp, &g, &gr, &diag);
        CHECK(err == LV_OK && gr.content_hash != 0u && gr.protocol_count == 1u,
              "register group: %s detail=%s", lvmps_err_name(err),
              diag.detail != NULL ? diag.detail : "");
        /* prov a member */
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        lvmps_diag_clear(&diag);
        err = e->ps->evaluate_member(e->ps->ctx, "group.echo", 1u,
                                     e->prov_cells[0], &ev, &diag);
        CHECK(err == LV_OK && ev.state == (uint32_t)LV_MEMBER_MEMBER &&
              ev.reason == (uint32_t)LV_REASON_NONE,
              "eval member: %s state=%u reason=%s", lvmps_err_name(err),
              ev.state, lvmps_reason_name((lv_reason)ev.reason));
        /* prov b: missing required capability -> NOT_MEMBER */
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        lvmps_diag_clear(&diag);
        err = e->ps->evaluate_member(e->ps->ctx, "group.echo", 1u,
                                     e->prov_cells[1], &ev, &diag);
        CHECK(err == LV_OK && ev.state == (uint32_t)LV_MEMBER_NOT_MEMBER,
              "eval missing capability: state=%u", ev.state);
        /* no declaration -> NOT_MEMBER */
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        lvmps_diag_clear(&diag);
        err = e->ps->evaluate_member(e->ps->ctx, "group.echo", 1u,
                                     e->other_cells[0], &ev, &diag);
        CHECK(err == LV_OK && ev.state == (uint32_t)LV_MEMBER_NOT_MEMBER,
              "eval undeclared cell: state=%u", ev.state);
        /* unknown candidate cell -> error */
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        lvmps_diag_clear(&diag);
        err = e->ps->evaluate_member(e->ps->ctx, "group.echo", 1u,
                                     (lv_cell_id){REALM, 9999u, 1u}, &ev,
                                     &diag);
        CHECK(err == LV_E_STALE_HANDLE, "unknown candidate rejected: %s",
              lvmps_err_name(err));
        /* classify */
        memset(rows, 0, sizeof(rows));
        rows[0].struct_size = (uint32_t)sizeof(rows[0]);
        rows[1].struct_size = (uint32_t)sizeof(rows[1]);
        rows[2].struct_size = (uint32_t)sizeof(rows[2]);
        lvmps_diag_clear(&diag);
        err = e->ps->classify(e->ps->ctx, "group.echo", 1u, REALM, rows, 3u,
                              &count, &diag);
        CHECK(err == LV_OK && count == 3u,
              "classify classic: %s count=%zu", lvmps_err_name(err), count);
        {
            lv_group_member_eval one;
            size_t c2 = 0u;
            memset(&one, 0, sizeof(one));
            one.struct_size = (uint32_t)sizeof(one);
            lvmps_diag_clear(&diag);
            err = e->ps->classify(e->ps->ctx, "group.echo", 1u, REALM, &one,
                                  1u, &c2, &diag);
            CHECK(err == LV_E_ARENA_FULL && c2 == 3u,
                  "classify truncation: %s count=%zu", lvmps_err_name(err),
                  c2);
        }
    }
    /* group with unknown definition material -> UNDECIDABLE */
    {
        lv_group_protocol_req req;
        lv_module_group grp;
        lv_module_group_record gr;
        lv_group_member_eval ev;
        memset(&req, 0, sizeof(req));
        req.protocol_id = "demo.unknown";
        req.content_hash = 0xFEEDFACEull;
        memset(&grp, 0, sizeof(grp));
        grp.struct_size = (uint32_t)sizeof(grp);
        grp.group_id = "group.unknown";
        grp.group_version = 1u;
        grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
        grp.protocol_count = 1u;
        grp.protocols = &req;
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->register_group(e->ps->ctx, &grp, &g, &gr, &diag);
        CHECK(err == LV_OK, "register unknown-material group: %s",
              lvmps_err_name(err));
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = (uint32_t)sizeof(ev);
        lvmps_diag_clear(&diag);
        err = e->ps->evaluate_member(e->ps->ctx, "group.unknown", 1u,
                                     e->prov_cells[0], &ev, &diag);
        CHECK(err == LV_OK && ev.state == (uint32_t)LV_MEMBER_UNDECIDABLE,
              "insufficient material undecidable: state=%u", ev.state);
        /* group with conflict id -> CONFLICT */
        {
            const char *conf[1];
            conf[0] = "demo.echo";
            grp.group_id = "group.conflict";
            grp.group_version = 1u;
            grp.protocols = &req;
            grp.conflict_count = 1u;
            grp.conflict_protocol_ids = conf;
            g = gov(e, e->root);
            memset(&gr, 0, sizeof(gr));
            gr.struct_size = (uint32_t)sizeof(gr);
            lvmps_diag_clear(&diag);
            err = e->ps->register_group(e->ps->ctx, &grp, &g, &gr, &diag);
            CHECK(err == LV_OK, "register conflict group: %s",
                  lvmps_err_name(err));
            memset(&ev, 0, sizeof(ev));
            ev.struct_size = (uint32_t)sizeof(ev);
            lvmps_diag_clear(&diag);
            err = e->ps->evaluate_member(e->ps->ctx, "group.conflict", 1u,
                                         e->prov_cells[0], &ev, &diag);
            CHECK(err == LV_OK && ev.state == (uint32_t)LV_MEMBER_CONFLICT,
                  "conflict declaration: state=%u", ev.state);
        }
    }
    /* remove_group: published relation -> attestation required */
    {
        lv_protocol_instance_spec spec;
        lv_protocol_instance_record rec;
        uint64_t iid;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.gov = gov(e, e->root);
        spec.realm = REALM;
        spec.cell = e->inst_cells[2];
        spec.protocol_id = "demo.echo";
        spec.protocol_version = 1u;
        spec.content_hash = echo_h;
        spec.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->create_instance(e->ps->ctx, &spec, &rec, &diag);
        CHECK(err == LV_OK, "instance for relation: %s", lvmps_err_name(err));
        iid = rec.instance_id;
        g = gov(e, e->root);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        (void)e->ps->publish_instance(e->ps->ctx, iid, &g, &rec, &diag);

        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->remove_group(e->ps->ctx, "group.echo", 1u, &g, NULL,
                                  &diag);
        CHECK(err == LV_E_NOT_READY && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_RELATION) == 0,
              "remove group without attestation: %s", lvmps_err_name(err));
        g = gov(e, e->root);
        att = make_att(e);
        lvmps_diag_clear(&diag);
        err = e->ps->remove_group(e->ps->ctx, "group.echo", 1u, &g, &att,
                                  &diag);
        CHECK(err == LV_OK, "remove group with attestation: %s",
              lvmps_err_name(err));
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        lvmps_diag_clear(&diag);
        err = e->ps->get_instance(e->ps->ctx, iid, &rec, &diag);
        CHECK(err == LV_OK &&
              rec.state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED,
              "group removal never destroys instances: %s",
              lvmps_err_name(err));
        {
            lv_module_group_record gr2;
            memset(&gr2, 0, sizeof(gr2));
            gr2.struct_size = (uint32_t)sizeof(gr2);
            lvmps_diag_clear(&diag);
            err = e->ps->get_group(e->ps->ctx, "group.echo", 1u, &gr2,
                                   &diag);
        }
        CHECK(err == LV_E_OUT_OF_SCOPE, "removed group unknown: %s",
              lvmps_err_name(err));
    }
    /* revoke implementation: index removed, no lifecycle claim */
    {
        g = gov(e, e->root);
        lvmps_diag_clear(&diag);
        err = e->ps->revoke_implementation(e->ps->ctx, e->prov_cells[1],
                                           100u + e->prov_cells[1].instance,
                                           &g, &diag);
        CHECK(err == LV_OK, "revoke impl: %s", lvmps_err_name(err));
        memset(&impl, 0, sizeof(impl));
        impl.struct_size = (uint32_t)sizeof(impl);
        lvmps_diag_clear(&diag);
        err = e->ps->get_implementation(e->ps->ctx, e->prov_cells[1],
                                        &impl, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE, "revoked impl unknown: %s",
              lvmps_err_name(err));
    }
}

static void test_meta(ps_env *e) {
    lv_meta_install_spec spec;
    lv_meta_install_record rec;
    lv_meta_install_record got;
    lv_diag diag;
    lv_err err;
    lv_cell_id cand = e->other_cells[2];

    /* REPLACE: valid */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = (uint32_t)LV_META_INSTALL_REPLACE;
    spec.realm = REALM;
    spec.old_control_gen = 1u;
    spec.candidate_cell = cand;
    spec.candidate_content_hash = echo_hash(e);
    spec.rules_ref = "rules.v2";
    spec.rules_control_gen = 1u;
    spec.kernel_auth_ref = 0xAAull;
    spec.checks_passed = (uint32_t)LV_BOOT_CHECK_MASK;
    spec.checks_failed = 0u;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.gov = gov(e, e->root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e->ps->install_meta(e->ps->ctx, &spec, &rec, &diag);
    CHECK(err == LV_OK && rec.old_control_gen == 1u &&
          rec.new_control_gen == 2u &&
          rec.new_controller.instance == cand.instance &&
          rec.checks_passed == (uint32_t)LV_BOOT_CHECK_MASK,
          "install_meta REPLACE: %s detail=%s", lvmps_err_name(err),
          diag.detail != NULL ? diag.detail : "");
    {
        lv_protocol_domain_record dom;
        memset(&dom, 0, sizeof(dom));
        dom.struct_size = (uint32_t)sizeof(dom);
        lvmps_diag_clear(&diag);
        err = e->ps->get_domain(e->ps->ctx, REALM, &dom, &diag);
        CHECK(err == LV_OK && dom.control_gen == 2u &&
              dom.controller.instance == cand.instance,
              "domain controller switched: %s", lvmps_err_name(err));
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        lvmps_diag_clear(&diag);
        err = e->ps->get_meta_install(e->ps->ctx, rec.install_id, &got,
                                      &diag);
        CHECK(err == LV_OK && got.outcome == 1u && got.realm == REALM &&
              got.kernel_auth_ref == 0xAAull,
              "meta install audit record: %s", lvmps_err_name(err));
    }
    e->ctrl_gen = 2u;
    e->controller = cand;
    /* old controller command rejected */
    {
        lv_protocol_governance old = gov(e, e->root);
        old.control_gen = 1u;
        old.controller = e->root;
        old.op = next_op(e);
        lvmps_diag_clear(&diag);
        err = e->ps->register_group(e->ps->ctx, NULL, &old, NULL, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE || err == LV_E_INTERNAL,
              "old controller rejected: %s", lvmps_err_name(err));
        /* use a valid group payload to hit governance check first */
        {
            lv_type_pin pin;
            lv_module_group grp;
            lv_module_group_record gr;
            lv_group_protocol_req req;
            memset(&pin, 0, sizeof(pin));
            memset(&req, 0, sizeof(req));
            req.protocol_id = "demo.echo";
            req.content_hash = echo_hash(e);
            memset(&grp, 0, sizeof(grp));
            grp.struct_size = (uint32_t)sizeof(grp);
            grp.group_id = "group.oldctrl";
            grp.group_version = 1u;
            grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
            grp.protocol_count = 1u;
            grp.protocols = &req;
            memset(&gr, 0, sizeof(gr));
            gr.struct_size = (uint32_t)sizeof(gr);
            old = gov(e, e->root);
            old.control_gen = 1u;
            old.controller = e->root;
            old.op = next_op(e);
            lvmps_diag_clear(&diag);
            err = e->ps->register_group(e->ps->ctx, &grp, &old, &gr, &diag);
            CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
                  strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_CONTROL_STALE) == 0,
                  "old controller command rejected: %s detail=%s",
                  lvmps_err_name(err),
                  diag.detail != NULL ? diag.detail : "");
        }
    }
    /* new controller command accepted (register a new group) */
    {
        lv_module_group grp;
        lv_module_group_record gr;
        lv_group_protocol_req req;
        lv_protocol_governance cur = gov(e, e->root);
        memset(&req, 0, sizeof(req));
        req.protocol_id = "demo.echo";
        req.content_hash = echo_hash(e);
        memset(&grp, 0, sizeof(grp));
        grp.struct_size = (uint32_t)sizeof(grp);
        grp.group_id = "group.newctrl";
        grp.group_version = 1u;
        grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
        grp.protocol_count = 1u;
        grp.protocols = &req;
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        lvmps_diag_clear(&diag);
        err = e->ps->register_group(e->ps->ctx, &grp, &cur, &gr, &diag);
        CHECK(err == LV_OK, "new controller accepted: %s", lvmps_err_name(err));
    }
    /* self-publish rejected */
    {
        lv_meta_install_spec bad;
        lv_meta_install_record br;
        memset(&bad, 0, sizeof(bad));
        memset(&br, 0, sizeof(br));
        bad = spec;
        bad.old_control_gen = 2u;
        bad.rules_control_gen = 2u;
        bad.candidate_cell = e->other_cells[3];
        bad.gov = gov(e, e->other_cells[3]);
        br.struct_size = (uint32_t)sizeof(br);
        lvmps_diag_clear(&diag);
        err = e->ps->install_meta(e->ps->ctx, &bad, &br, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_SELF_PUBLISH) == 0,
              "candidate self-publish rejected: %s detail=%s",
              lvmps_err_name(err), diag.detail != NULL ? diag.detail : "");
    }
    /* rules gen mismatch */
    {
        lv_meta_install_spec bad = spec;
        lv_meta_install_record br;
        memset(&br, 0, sizeof(br));
        bad.old_control_gen = 2u;
        bad.rules_control_gen = 1u;
        bad.candidate_cell = e->other_cells[3];
        bad.gov = gov(e, e->root);
        br.struct_size = (uint32_t)sizeof(br);
        lvmps_diag_clear(&diag);
        err = e->ps->install_meta(e->ps->ctx, &bad, &br, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_VALIDATE) == 0,
              "rules gen mismatch rejected: %s detail=%s", lvmps_err_name(err),
              diag.detail != NULL ? diag.detail : "");
    }
    /* checks_failed rejected */
    {
        lv_meta_install_spec bad = spec;
        lv_meta_install_record br;
        memset(&br, 0, sizeof(br));
        bad.old_control_gen = 2u;
        bad.rules_control_gen = 2u;
        bad.candidate_cell = e->other_cells[3];
        bad.gov = gov(e, e->root);
        bad.checks_failed = 1u;
        br.struct_size = (uint32_t)sizeof(br);
        lvmps_diag_clear(&diag);
        err = e->ps->install_meta(e->ps->ctx, &bad, &br, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_VALIDATE) == 0,
              "failed checks rejected: %s", lvmps_err_name(err));
    }
    /* INITIAL_ROOT on realm that already has a controller */
    {
        lv_meta_install_spec bad;
        lv_meta_install_record br;
        memset(&bad, 0, sizeof(bad));
        memset(&br, 0, sizeof(br));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.flags = (uint32_t)LV_META_INSTALL_INITIAL_ROOT;
        bad.realm = REALM;
        bad.candidate_cell = e->other_cells[3];
        bad.gov = gov(e, e->root);
        br.struct_size = (uint32_t)sizeof(br);
        lvmps_diag_clear(&diag);
        err = e->ps->install_meta(e->ps->ctx, &bad, &br, &diag);
        CHECK(err == LV_E_NOT_READY, "INITIAL_ROOT on controlled realm: %s",
              lvmps_err_name(err));
    }
    /* INITIAL_ROOT on a deferred domain (no controller yet): a second realm
     * uses its own CellCore (CellCore is scoped to one realm). */
    {
        uint64_t realm2 = REALM + 1u;
        lv_cell_core_config ccfg;
        lv_cell_core *cells2 = NULL;
        const lv_protocol_system_ops *ps2 = NULL;
        lv_protocol_system_config pcfg2;
        lv_cell_spec cs;
        lv_cell_id root2;
        lv_protocol_domain_spec d;
        lv_protocol_domain_record dr;
        lv_meta_install_spec im;
        lv_meta_install_record ir;

        memset(&ccfg, 0, sizeof(ccfg));
        ccfg.arena = e->arena;
        ccfg.realm = realm2;
        ccfg.max_cells = 8u;
        CHECK(lvmps_cell_core_create(&ccfg, &cells2) == LV_OK,
              "realm2 cell core");
        memset(&cs, 0, sizeof(cs));
        cs.parent = (lv_cell_id){0u, 0u, 0u};
        cs.mode = (uint32_t)LV_MODE_RESTRICTED;
        cs.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM;
        cs.max_inflight = 4u;
        CHECK(lvmps_cell_core_add(cells2, &cs, &root2) == LV_OK,
              "realm2 root cell");
        (void)lvmps_cell_core_transition(cells2, &root2,
                                         (uint32_t)LV_CELL_LOADING);
        (void)lvmps_cell_core_transition(cells2, &root2,
                                         (uint32_t)LV_CELL_READY);
        (void)lvmps_cell_core_transition(cells2, &root2,
                                         (uint32_t)LV_CELL_RUNNING);
        CHECK(lvmps_protocol_system_create((void **)&ps2, &ps2) == LV_OK &&
              ps2 != NULL, "realm2 protocol system");
        memset(&pcfg2, 0, sizeof(pcfg2));
        pcfg2.struct_size = (uint32_t)sizeof(pcfg2);
        pcfg2.arena = e->arena;
        pcfg2.cells = cells2;
        pcfg2.max_definitions = 4u;
        pcfg2.max_instances = 4u;
        pcfg2.max_groups = 4u;
        pcfg2.max_implementations = 4u;
        pcfg2.max_domains = 4u;
        CHECK(ps2->configure(ps2->ctx, &pcfg2, NULL) == LV_OK,
              "realm2 configure");
        memset(&d, 0, sizeof(d));
        memset(&dr, 0, sizeof(dr));
        d.struct_size = (uint32_t)sizeof(d);
        d.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        d.realm = realm2;
        d.domain_name = "deferred";
        d.system_cell = root2;
        dr.struct_size = (uint32_t)sizeof(dr);
        lvmps_diag_clear(&diag);
        err = ps2->register_domain(ps2->ctx, &d, &dr, &diag);
        CHECK(err == LV_OK && dr.control_gen == 0u,
              "deferred domain registration: %s", lvmps_err_name(err));
        memset(&im, 0, sizeof(im));
        memset(&ir, 0, sizeof(ir));
        im.struct_size = (uint32_t)sizeof(im);
        im.flags = (uint32_t)LV_META_INSTALL_INITIAL_ROOT;
        im.realm = realm2;
        im.candidate_cell = root2;
        im.mode = (uint32_t)LV_MODE_RESTRICTED;
        im.gov.struct_size = (uint32_t)sizeof(im.gov);
        im.gov.realm = realm2;
        im.gov.op = next_op(e);
        im.gov.actor = (lv_cell_id){realm2, 1u, 1u};
        im.gov.auth_version = 1u;
        im.gov.mode = (uint32_t)LV_MODE_RESTRICTED;
        ir.struct_size = (uint32_t)sizeof(ir);
        lvmps_diag_clear(&diag);
        err = ps2->install_meta(ps2->ctx, &im, &ir, &diag);
        CHECK(err == LV_OK && ir.new_control_gen == 1u &&
              ir.old_control_gen == 0u,
              "INITIAL_ROOT install: %s detail=%s", lvmps_err_name(err),
              diag.detail != NULL ? diag.detail : "");
        lvmps_protocol_system_destroy((void *)ps2);
    }
}

static void test_observation(ps_env *e) {
    lv_meta_selfcheck_report rep;
    lv_protocol_system_stats st;
    lv_protocol_system_info info;
    lv_diag diag;
    lv_err err;

    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    lvmps_diag_clear(&diag);
    err = e->ps->selfcheck(e->ps->ctx, REALM, (uint32_t)LV_META_SELFCHECK_ALL,
                           &rep, &diag);
    CHECK(err == LV_OK && rep.failed == 0u && rep.checks == (uint32_t)LV_META_SELFCHECK_ALL,
          "selfcheck clean: %s failed=0x%x detail=%s", lvmps_err_name(err),
          rep.failed, diag.detail != NULL ? diag.detail : "");
    CHECK(rep.definition_count >= 5u && rep.domain_count >= 1u,
          "selfcheck counts: defs=%llu domains=%llu",
          (unsigned long long)rep.definition_count,
          (unsigned long long)rep.domain_count);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    lvmps_diag_clear(&diag);
    err = e->ps->stats(e->ps->ctx, &st, &diag);
    CHECK(err == LV_OK && st.domains == 1u && st.groups >= 3u &&
          st.rejected_operations > 0u && st.member_evaluations >= 5u &&
          st.members >= 1u && st.stale_control_rejects >= 1u &&
          st.self_publish_rejects >= 1u,
          "stats: %s rejected=%llu members=%llu stale=%llu self=%llu groups=%llu",
          lvmps_err_name(err), (unsigned long long)st.rejected_operations,
          (unsigned long long)st.members,
          (unsigned long long)st.stale_control_rejects,
          (unsigned long long)st.self_publish_rejects,
          (unsigned long long)st.groups);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&diag);
    err = e->ps->get_system_info(e->ps->ctx, REALM, &info, &diag);
    CHECK(err == LV_OK && info.control_gen == 2u &&
          info.published_instances >= 1u && info.definition_count >= 5u,
          "system info: %s gen=%llu published=%llu", lvmps_err_name(err),
          (unsigned long long)info.control_gen,
          (unsigned long long)info.published_instances);
}

int main(void) {
    ps_env e;

    if (!setup(&e)) {
        (void)fprintf(stderr, "FAIL: setup\n");
        return 1;
    }
    test_hashes_and_definitions(&e);
    test_compare(&e);
    test_instances(&e);
    test_impls_groups(&e);
    test_meta(&e);
    test_observation(&e);
    (void)printf("m3_protocol_system_test: checks=%d failed=%d\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}
