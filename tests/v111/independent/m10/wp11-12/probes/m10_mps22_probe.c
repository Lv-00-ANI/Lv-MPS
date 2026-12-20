/* M10 WP-12 independent probe: MPS-22 module groups never hold member
 * lifecycle. Public ABI only. Oracle: D13 3.2.3/5.1.3/5.1.5/9, T5 3.3 MPS-22. */
#define _POSIX_C_SOURCE 200809L
#include "m10_fx.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static int cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance && a.generation == b.generation;
}
static lv_op_id op_new(m10_fx *fx) { lv_op_id op; memset(&op, 0, sizeof(op)); (void)lvmps_gate_op_id(fx->gate, &op); return op; }
static lv_protocol_governance mk_gov(m10_fx *fx, lv_cell_id ctrl_actor, uint64_t gen) {
    lv_protocol_governance g; memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g); g.realm = M10_FX_REALM; g.op = op_new(fx);
    g.actor = ctrl_actor; g.control_gen = gen; g.controller = ctrl_actor; g.auth_version = 1u; g.mode = LV_MODE_RESTRICTED;
    return g;
}
static lv_protocol_attestation mk_att(m10_fx *fx, uint32_t flags) {
    lv_protocol_attestation a; memset(&a, 0, sizeof(a)); a.struct_size = (uint32_t)sizeof(a); a.flags = flags; a.op = op_new(fx); return a;
}
static lv_protocol_semantics mk_sem(void) {
    lv_protocol_semantics s; memset(&s, 0, sizeof(s));
    s.applicable_scope = "m10 realm"; s.io = "bytes in; bytes out"; s.pre_post = "caller authorized; success means returned";
    s.timing = "idempotent by op id"; s.effects = "none"; s.ownership = "borrow during call"; s.observation = "re-observe on failure";
    return s;
}
static lv_protocol_definition mk_def(const char *id, lv_protocol_method *m, lv_protocol_semantics *s) {
    lv_protocol_definition d; memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d); d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1; d.protocol_id = id; d.protocol_version = 1u;
    d.major = 1u; d.minor = 0u; d.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; d.method_count = 1u; d.methods = m; d.semantics = *s; return d;
}
static void mk_method(lv_protocol_method *m, const char *name, const char *sig) {
    memset(m, 0, sizeof(*m)); m->name = name; m->signature = sig; m->effect_kind = LV_PROTOCOL_EFFECT_NONE;
}

typedef const lv_kernel_plugin_desc *(*m10_desc_fn)(void);
typedef const lv_deps_ops *(*m10_deps_fn)(void);
static lv_err deps_open(m10_fx *fx, const lv_deps_ops **out, void **dl_out, void **inst_out, const lv_kernel_plugin_desc **desc_out, lv_diag *diag) {
    char path[M10_FX_PATH_MAX + 64]; void *dl; m10_desc_fn df; m10_deps_fn of; lv_kernel_plugin_env env; lv_deps_config cfg; lv_err err;
    (void)snprintf(path, sizeof(path), "%s/kplug_deps.so", fx->plugin_dir);
    dl = dlopen(path, RTLD_NOW | RTLD_LOCAL); if (dl == NULL) { if (diag) { diag->detail = dlerror(); } return LV_E_NOT_READY; }
    *(void **)(&df) = dlsym(dl, "lvmps_kernel_plugin_v1"); *(void **)(&of) = dlsym(dl, "lvmps_deps_ops_v1");
    if (df == NULL || of == NULL) return LV_E_NOT_READY;
    *desc_out = df(); if ((*desc_out) == NULL || (*desc_out)->init == NULL) return LV_E_NOT_READY;
    memset(&env, 0, sizeof(env)); env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION; env.struct_size = (uint32_t)sizeof(env); env.arena = fx->arena;
    env.plugin_id = "kplug.deps"; env.plugin_id_hash = lvmps_fnv1a64("kplug.deps", 10u); env.plugin_version = 1u;
    err = (*desc_out)->init(&env, inst_out); if (err != LV_OK) return err;
    *out = of(); if (*out == NULL || (*out)->api_version != LVMPS_DEPS_API_VERSION) return LV_E_TYPE_MISMATCH;
    memset(&cfg, 0, sizeof(cfg)); cfg.struct_size = (uint32_t)sizeof(cfg); cfg.arena = fx->arena; cfg.cells = fx->cells; cfg.faults = fx->faults;
    cfg.max_edges = 128u; cfg.max_providers = 64u; cfg.max_cells = 64u;
    err = (*out)->configure((*out)->ctx, &cfg, diag); if (err != LV_OK) return err;
    *dl_out = dl; return LV_OK;
}
static lv_err announce(m10_fx *fx, const lv_deps_ops *d, uint64_t realm, const char *key, const char *pid, uint64_t hash, lv_cell_id provider, uint64_t gen, lv_dep_provider_publication *out, lv_diag *diag) {
    lv_dep_provider_publication p; memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p); p.realm = realm; p.service_key = key; p.protocol.protocol_id = pid; p.protocol.protocol_version = 1u; p.protocol.content_hash = hash;
    p.provider_kind = (uint32_t)LV_DEP_PROVIDER_DIRECT; p.provider = provider; p.provider_gen = gen; p.op = op_new(fx); p.actor = provider;
    return d->announce_provider(d->ctx, &p, out, diag);
}
static lv_err declare_edge(m10_fx *fx, const lv_deps_ops *d, lv_cell_id consumer, const char *key, const char *pid, uint64_t hash, const char *role, lv_dep_edge *out, lv_diag *diag) {
    lv_dep_edge e; memset(&e, 0, sizeof(e)); e.struct_size = (uint32_t)sizeof(e); e.flags = LV_DEP_EDGE_FLAG_REQUIRED; e.consumer = consumer;
    e.role = role; e.realm = M10_FX_REALM; e.service_key = key; e.protocol.protocol_id = pid; e.protocol.protocol_version = 1u; e.protocol.content_hash = hash;
    return d->declare_edge(d->ctx, &e, out, diag);
}
static lv_err refresh_all(m10_fx *fx, const lv_deps_ops *d, lv_dep_refresh_result *rr, lv_diag *diag) {
    lv_dep_refresh_request rq; memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq); rq.flags = LV_DEP_REFRESH_ALL; rq.op = op_new(fx);
    memset(rr, 0, sizeof(*rr)); rr->struct_size = (uint32_t)sizeof(*rr);
    return d->refresh(d->ctx, &rq, rr, NULL, 0u, diag);
}
static int classify_has(const lv_group_member_eval *rows, size_t n, lv_cell_id x) {
    int c = 0; for (size_t i = 0; i < n; i++) if (cell_eq(rows[i].candidate, x) && rows[i].state == LV_MEMBER_MEMBER) c++; return c;
}

typedef struct race { m10_fx *fx; const lv_deps_ops *deps; lv_cell_id ctrl; lv_cell_id x; lv_cell_id c2; lv_dep_edge edge2; int kind; lv_err err; int ok; } race;
static void *race_fn(void *arg) {
    race *r = (race *)arg; lv_diag dg; memset(&dg, 0, sizeof(dg));
    if (r->kind == 0) {
        lv_protocol_governance g = mk_gov(r->fx, r->ctrl, 1u); lv_protocol_attestation a = mk_att(r->fx, LV_PROTOCOL_ATTEST_NO_BINDINGS);
        r->err = r->fx->proto->remove_group(r->fx->proto->ctx, "m10.g1", 1u, &g, &a, &dg);
        r->ok = (r->err == LV_OK);
    } else if (r->kind == 1) {
        lv_group_member_eval rows[16]; size_t n = 0; memset(rows, 0, sizeof(rows));
        r->err = r->fx->proto->classify(r->fx->proto->ctx, "m10.g2", 1u, M10_FX_REALM, rows, 16u, &n, &dg);
        r->ok = (r->err == LV_OK && classify_has(rows, n, r->x) == 1);
    } else if (r->kind == 2) {
        lv_resolution_binding res; memset(&res, 0, sizeof(res)); res.struct_size = (uint32_t)sizeof(res);
        r->err = r->deps->resolve_service(r->deps->ctx, &r->edge2, &res, &dg);
        r->ok = (r->err == LV_OK && res.state == LV_DEP_STATE_SATISFIED && cell_eq(res.provider, r->x));
    } else {
        lv_group_member_eval ev; memset(&ev, 0, sizeof(ev));
        r->err = r->fx->proto->evaluate_member(r->fx->proto->ctx, "m10.g2", 1u, r->x, &ev, &dg);
        r->ok = (r->err == LV_OK && ev.state == LV_MEMBER_MEMBER);
    }
    return NULL;
}

int main(void) {
    m10_ctx ctx; m10_fx fx; lv_diag diag; lv_err err;
    lv_cell_id zero = {0, 0, 0}, ctrl = zero, sysc = zero, x = zero, c1 = zero, c2 = zero;
    lv_protocol_method m1, m2; lv_protocol_semantics sem = mk_sem(); lv_protocol_definition d1, d2;
    lv_protocol_record r1, r2; lv_protocol_impl_decl decl; lv_protocol_impl_record irec;
    lv_protocol_impl_ref refs[2];
    lv_group_protocol_req req1[1], req2[1]; lv_module_group g1, g2; lv_module_group_record gr1, gr2, grx;
    lv_group_member_eval ev, rows[16]; size_t n = 0;
    lv_protocol_instance_spec isp; lv_protocol_instance_record i1, i2, irx;
    lv_dep_provider_publication p1, p2; lv_dep_edge edge1, edge2; lv_dep_refresh_result rr; lv_resolution_binding res;
    const lv_deps_ops *deps = NULL; void *dl = NULL, *dinst = NULL; const lv_kernel_plugin_desc *ddesc = NULL;
    lv_protocol_system_stats st; lv_cell_info ci;
    uint64_t g1hash = 0, g2hash = 0;

    m10_init(&ctx, "M10-WP12-P01", "real-abi"); memset(&diag, 0, sizeof(diag));
    err = m10_fx_start(&fx, m10_plugin_dir(), &diag);
    m10_check(&ctx, "setup.boot_initial_group_committed", err == LV_OK, "err=%u (%s) detail=%s", (unsigned)err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    err = m10_fx_services(&fx, &diag);
    m10_check(&ctx, "setup.protocol_lifecycle_services", err == LV_OK, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_META_PROTOCOL, 4u, 1000u, &ctrl);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_PROTOCOL_SYSTEM, 4u, 1000u, &sysc);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)(LVMPS_ROLE_BUSINESS | LVMPS_ROLE_PROTOCOL_INSTANCE), 4u, 1000u, &x);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &c1);
    if (err == LV_OK) err = m10_cell(&fx, zero, (uint32_t)LVMPS_ROLE_BUSINESS, 4u, 1000u, &c2);
    m10_check(&ctx, "setup.cells_created", err == LV_OK, "err=%u", (unsigned)err);
    if (err != LV_OK) return m10_finish(&ctx);
    {
        lv_protocol_domain_spec ds; lv_protocol_domain_record dr; memset(&ds, 0, sizeof(ds)); memset(&dr, 0, sizeof(dr));
        ds.struct_size = (uint32_t)sizeof(ds); ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT; ds.realm = M10_FX_REALM; ds.domain_name = "m10.wp12.domain"; ds.system_cell = sysc; ds.controller = ctrl; ds.control_gen = 1u;
        err = fx.proto->register_domain(fx.proto->ctx, &ds, &dr, &diag);
        m10_check(&ctx, "setup.domain_initial_root", err == LV_OK, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    }
    mk_method(&m1, "alpha", "alpha(bytes)->bytes"); mk_method(&m2, "beta", "beta(bytes)->bytes");
    d1 = mk_def("m10.p1", &m1, &sem); d2 = mk_def("m10.p2", &m2, &sem);
    { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); err = fx.proto->register_definition(fx.proto->ctx, &d1, &g, &r1, &diag); if (err == LV_OK) { g = mk_gov(&fx, ctrl, 1u); err = fx.proto->register_definition(fx.proto->ctx, &d2, &g, &r2, &diag); } }
    m10_check(&ctx, "setup.two_definitions_registered", err == LV_OK && r1.content_hash != 0u && r2.content_hash != 0u, "err=%u detail=%s", (unsigned)err, diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    {
        memset(&decl, 0, sizeof(decl)); memset(&irec, 0, sizeof(irec));
        refs[0].protocol_id = "m10.p1"; refs[0].protocol_version = 1u; refs[0].content_hash = r1.content_hash; refs[0].interface_hash = 0u; refs[0].capability_count = 0u; refs[0].flags = 0u; refs[0].capabilities = NULL;
        refs[1].protocol_id = "m10.p2"; refs[1].protocol_version = 1u; refs[1].content_hash = r2.content_hash; refs[1].interface_hash = 0u; refs[1].capability_count = 0u; refs[1].flags = 0u; refs[1].capabilities = NULL;
        decl.struct_size = (uint32_t)sizeof(decl); decl.gov = mk_gov(&fx, ctrl, 1u); decl.cell = x; decl.plugin_id = "m10.shared.impl"; decl.plugin_id_hash = lvmps_fnv1a64("m10.shared.impl", 15u); decl.plugin_version = 1u;
        decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; decl.impl_count = 2u; decl.impls = refs;
        err = fx.proto->register_implementation(fx.proto->ctx, &decl, &irec, &diag);
        m10_check(&ctx, "setup.shared_impl_declares_two_protocols", err == LV_OK && irec.impl_count == 2u, "err=%u impl_count=%u detail=%s", (unsigned)err, irec.impl_count, diag.detail ? diag.detail : "");
    }
    if (err != LV_OK) return m10_finish(&ctx);
    memset(req1, 0, sizeof(req1)); req1[0].protocol_id = "m10.p1"; req1[0].protocol_version = 1u; req1[0].content_hash = r1.content_hash;
    memset(req2, 0, sizeof(req2)); req2[0].protocol_id = "m10.p2"; req2[0].protocol_version = 1u; req2[0].content_hash = r2.content_hash;
    memset(&g1, 0, sizeof(g1)); g1.struct_size = (uint32_t)sizeof(g1); g1.group_id = "m10.g1"; g1.group_version = 1u; g1.match_mode = LV_GROUP_MATCH_ALL; g1.protocol_count = 1u; g1.protocols = req1;
    memset(&g2, 0, sizeof(g2)); g2.struct_size = (uint32_t)sizeof(g2); g2.group_id = "m10.g2"; g2.group_version = 1u; g2.match_mode = LV_GROUP_MATCH_ALL; g2.protocol_count = 1u; g2.protocols = req2;
    { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); memset(&gr1, 0, sizeof(gr1)); err = fx.proto->register_group(fx.proto->ctx, &g1, &g, &gr1, &diag);
      if (err == LV_OK) { g = mk_gov(&fx, ctrl, 1u); memset(&gr2, 0, sizeof(gr2)); err = fx.proto->register_group(fx.proto->ctx, &g2, &g, &gr2, &diag); } }
    g1hash = gr1.content_hash; g2hash = gr2.content_hash;
    m10_check(&ctx, "setup.two_groups_registered", err == LV_OK && g1hash != 0u && g2hash != 0u && g1hash != g2hash, "err=%u g1=%llx g2=%llx detail=%s", (unsigned)err, (unsigned long long)g1hash, (unsigned long long)g2hash, diag.detail ? diag.detail : "");
    if (err != LV_OK) return m10_finish(&ctx);
    /* publish one instance per protocol on the same implementation Cell X */
    {
        lv_protocol_governance g; memset(&isp, 0, sizeof(isp));
        isp.struct_size = (uint32_t)sizeof(isp); g = mk_gov(&fx, ctrl, 1u); isp.gov = g; isp.realm = M10_FX_REALM; isp.cell = x; isp.protocol_id = "m10.p1"; isp.protocol_version = 1u; isp.content_hash = r1.content_hash; isp.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        memset(&i1, 0, sizeof(i1)); err = fx.proto->create_instance(fx.proto->ctx, &isp, &i1, &diag);
        if (err == LV_OK) { g = mk_gov(&fx, ctrl, 1u); err = fx.proto->publish_instance(fx.proto->ctx, i1.instance_id, &g, &i1, &diag); }
        lv_err e2 = err;
        if (e2 == LV_OK) { g = mk_gov(&fx, ctrl, 1u); isp.gov = g; isp.protocol_id = "m10.p2"; isp.content_hash = r2.content_hash; memset(&i2, 0, sizeof(i2)); e2 = fx.proto->create_instance(fx.proto->ctx, &isp, &i2, &diag); }
        if (e2 == LV_OK) { g = mk_gov(&fx, ctrl, 1u); e2 = fx.proto->publish_instance(fx.proto->ctx, i2.instance_id, &g, &i2, &diag); }
        m10_check(&ctx, "pos_two_groups_shared_instance.two_published_instances_on_same_impl_cell", e2 == LV_OK && i1.state == LV_PROTOCOL_INSTANCE_PUBLISHED && i2.state == LV_PROTOCOL_INSTANCE_PUBLISHED && cell_eq(i1.cell, x) && cell_eq(i2.cell, x) && i1.instance_id != i2.instance_id, "err=%u i1=%llu i2=%llu", (unsigned)e2, (unsigned long long)i1.instance_id, (unsigned long long)i2.instance_id);
        err = e2;
    }
    /* deps: two consumer cells with edges resolved to shared provider X */
    err = deps_open(&fx, &deps, &dl, &dinst, &ddesc, &diag);
    m10_check(&ctx, "setup.deps_kernel_plugin_opened", err == LV_OK && deps != NULL, "err=%u", (unsigned)err);
    if (err == LV_OK) {
        lv_err e = announce(&fx, deps, M10_FX_REALM, "svc.g1", "m10.p1", r1.content_hash, x, 1u, &p1, &diag);
        if (e == LV_OK) e = announce(&fx, deps, M10_FX_REALM, "svc.g2", "m10.p2", r2.content_hash, x, 1u, &p2, &diag);
        if (e == LV_OK) e = declare_edge(&fx, deps, c1, "svc.g1", "m10.p1", r1.content_hash, "r1", &edge1, &diag);
        if (e == LV_OK) e = declare_edge(&fx, deps, c2, "svc.g2", "m10.p2", r2.content_hash, "r2", &edge2, &diag);
        if (e == LV_OK) e = refresh_all(&fx, deps, &rr, &diag);
        lv_resolution_binding q1, q2; memset(&q1, 0, sizeof(q1)); memset(&q2, 0, sizeof(q2)); q1.struct_size = (uint32_t)sizeof(q1); q2.struct_size = (uint32_t)sizeof(q2);
        if (e == LV_OK) e = deps->resolve_service(deps->ctx, &edge1, &q1, &diag);
        if (e == LV_OK) e = deps->resolve_service(deps->ctx, &edge2, &q2, &diag);
        m10_check(&ctx, "pos_two_groups_shared_instance.two_consumers_use_shared_provider", e == LV_OK && q1.state == LV_DEP_STATE_SATISFIED && q2.state == LV_DEP_STATE_SATISFIED && cell_eq(q1.provider, x) && cell_eq(q2.provider, x), "err=%u s1=%u s2=%u detail=%s", (unsigned)e, q1.state, q2.state, diag.detail ? diag.detail : "");
    } else { m10_blocked(&ctx, "pos_two_groups_shared_instance.two_consumers_use_shared_provider", "kplug_deps.so unavailable: %s", dlerror() ? dlerror() : ""); }

    /* ================= pos_two_groups_shared_instance baseline ================= */
    {
        memset(&ev, 0, sizeof(ev)); err = fx.proto->evaluate_member(fx.proto->ctx, "m10.g1", 1u, x, &ev, &diag); int s1 = ev.state;
        memset(&ev, 0, sizeof(ev)); lv_err e2 = fx.proto->evaluate_member(fx.proto->ctx, "m10.g2", 1u, x, &ev, &diag);
        memset(rows, 0, sizeof(rows)); lv_err e3 = fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int c1n = classify_has(rows, n, x);
        memset(rows, 0, sizeof(rows)); lv_err e4 = fx.proto->classify(fx.proto->ctx, "m10.g2", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int c2n = classify_has(rows, n, x);
        m10_check(&ctx, "pos_two_groups_shared_instance.same_impl_member_of_both", err == LV_OK && e2 == LV_OK && s1 == LV_MEMBER_MEMBER && ev.state == LV_MEMBER_MEMBER && e3 == LV_OK && e4 == LV_OK && c1n == 1 && c2n == 1, "s1=%d s2=%u c1=%d c2=%d errs=%u/%u/%u/%u", s1, ev.state, c1n, c2n, (unsigned)err, (unsigned)e2, (unsigned)e3, (unsigned)e4);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st); (void)fx.proto->stats(fx.proto->ctx, &st, &diag);
        m10_check(&ctx, "pos_two_groups_shared_instance.baseline_counts", st.groups == 2u && st.implementations == 1u && st.published >= 2u, "groups=%llu impls=%llu published=%llu", (unsigned long long)st.groups, (unsigned long long)st.implementations, (unsigned long long)st.published);
    }

    /* ================= neg_group_kills_other: active relation blocks group removal ================= */
    {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u);
        err = fx.proto->remove_group(fx.proto->ctx, "m10.g2", 1u, &g, NULL, &diag);
        const char *rdet = diag.detail != NULL ? diag.detail : "";
        lv_err ge = fx.proto->get_group(fx.proto->ctx, "m10.g2", 1u, &grx, &diag);
        memset(&irx, 0, sizeof(irx)); lv_err ie = fx.proto->get_instance(fx.proto->ctx, i2.instance_id, &irx, &diag);
        m10_check(&ctx, "neg_group_kills_other.remove_group_with_published_relation_requires_attestation", err == LV_E_NOT_READY && strcmp(rdet, "protocol.relation") == 0 && ge == LV_OK && ie == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_PUBLISHED, "err=%u detail=%s get=%u inst=%u", (unsigned)err, rdet, (unsigned)ge, irx.state);
    }

    /* ================= neg_stale_index: revoke/re-register declaration ================= */
    {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); int before1, before2;
        memset(rows, 0, sizeof(rows)); (void)fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag); before1 = classify_has(rows, n, x);
        memset(rows, 0, sizeof(rows)); (void)fx.proto->classify(fx.proto->ctx, "m10.g2", 1u, M10_FX_REALM, rows, 16u, &n, &diag); before2 = classify_has(rows, n, x);
        err = fx.proto->revoke_implementation(fx.proto->ctx, x, 0u, &g, &diag);
        memset(rows, 0, sizeof(rows)); lv_err e2 = fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int after1 = classify_has(rows, n, x);
        memset(rows, 0, sizeof(rows)); lv_err e3 = fx.proto->classify(fx.proto->ctx, "m10.g2", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int after2 = classify_has(rows, n, x);
        (void)lvmps_cell_core_get(fx.cells, &x, &ci); memset(&irx, 0, sizeof(irx)); lv_err e4 = fx.proto->get_instance(fx.proto->ctx, i1.instance_id, &irx, &diag);
        m10_check(&ctx, "neg_stale_index.revoke_impl_updates_both_groups_without_touching_instances", err == LV_OK && before1 == 1 && before2 == 1 && e2 == LV_OK && e3 == LV_OK && after1 == 0 && after2 == 0 && ci.state == LV_CELL_RUNNING && e4 == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_PUBLISHED, "revoke=%u before=%d/%d after=%d/%d cell=%u inst=%u", (unsigned)err, before1, before2, after1, after2, ci.state, irx.state);
        /* re-register same declaration: candidate returns in both groups, exactly once */
        memset(&decl, 0, sizeof(decl)); memset(&irec, 0, sizeof(irec)); decl.struct_size = (uint32_t)sizeof(decl); decl.gov = mk_gov(&fx, ctrl, 1u); decl.cell = x; decl.plugin_id = "m10.shared.impl"; decl.plugin_id_hash = lvmps_fnv1a64("m10.shared.impl", 15u); decl.plugin_version = 1u; decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS; decl.impl_count = 2u; decl.impls = refs;
        { lv_err re = fx.proto->register_implementation(fx.proto->ctx, &decl, &irec, &diag);
          memset(rows, 0, sizeof(rows)); lv_err ce = fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int c1a = classify_has(rows, n, x);
          m10_check(&ctx, "neg_stale_index.rejoin_impl_restores_membership_once", re == LV_OK && ce == LV_OK && c1a == 1, "re=%u classify=%u count=%d", (unsigned)re, (unsigned)ce, c1a); }
    }

    /* ================= fault_concurrent_group_exit race ================= */
    {
        pthread_t th[8]; race args[8]; int spawned = 0; int removes_ok = 0, others_ok = 0, total = 0;
        memset(args, 0, sizeof(args));
        for (int i = 0; i < 2; i++) { args[i].fx = &fx; args[i].deps = deps; args[i].ctrl = ctrl; args[i].x = x; args[i].c2 = c2; args[i].edge2 = edge2; args[i].kind = 0; }
        for (int i = 2; i < 4; i++) { args[i] = args[1]; args[i].kind = 1; }
        for (int i = 4; i < 6; i++) { args[i] = args[1]; args[i].kind = 2; }
        for (int i = 6; i < 8; i++) { args[i] = args[1]; args[i].kind = 3; }
        for (int i = 0; i < 8; i++) if (pthread_create(&th[i], NULL, race_fn, &args[i]) == 0) spawned++;
        for (int i = 0; i < spawned; i++) (void)pthread_join(th[i], NULL);
        for (int i = 0; i < 8; i++) { if (args[i].ok) { if (args[i].kind == 0) removes_ok++; else others_ok++; } total++; }
        m10_check(&ctx, "fault_concurrent_group_exit.group_exit_race_keeps_g2_service", spawned == 8 && total == 8 && removes_ok == 1 && others_ok == 6, "spawned=%d removes_ok=%d others_ok=%d (expect 1 / 6)", spawned, removes_ok, others_ok);
        { lv_group_member_eval evt; memset(&evt, 0, sizeof(evt)); lv_err e = fx.proto->evaluate_member(fx.proto->ctx, "m10.g2", 1u, x, &evt, &diag);
          (void)lvmps_cell_core_get(fx.cells, &x, &ci);
          m10_check(&ctx, "fault_concurrent_group_exit.g2_and_instances_alive_after_race", e == LV_OK && evt.state == LV_MEMBER_MEMBER && ci.state == LV_CELL_RUNNING, "eval=%u state=%u cell=%u", (unsigned)e, evt.state, ci.state); }
    }

    /* ================= pos_two_groups_shared_instance: G1 exit keeps G2 ================= */
    {
        memset(&grx, 0, sizeof(grx)); lv_err e1 = fx.proto->get_group(fx.proto->ctx, "m10.g1", 1u, &grx, &diag);
        memset(&grx, 0, sizeof(grx)); lv_err e2 = fx.proto->get_group(fx.proto->ctx, "m10.g2", 1u, &grx, &diag);
        lv_err e3 = fx.proto->evaluate_member(fx.proto->ctx, "m10.g2", 1u, x, &ev, &diag);
        memset(&irx, 0, sizeof(irx)); lv_err e4 = fx.proto->get_instance(fx.proto->ctx, i1.instance_id, &irx, &diag); lv_err e5 = fx.proto->get_instance(fx.proto->ctx, i2.instance_id, &irx, &diag);
        (void)lvmps_cell_core_get(fx.cells, &x, &ci);
        memset(&res, 0, sizeof(res)); res.struct_size = (uint32_t)sizeof(res); lv_err e6 = (deps != NULL) ? deps->resolve_service(deps->ctx, &edge2, &res, &diag) : LV_E_NOT_READY;
        m10_check(&ctx, "pos_two_groups_shared_instance.exit_g1_keeps_g2_and_instances", e1 != LV_OK && e2 == LV_OK && grx.content_hash == g2hash && e3 == LV_OK && ev.state == LV_MEMBER_MEMBER && e4 == LV_OK && e5 == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_PUBLISHED && ci.state == LV_CELL_RUNNING && e6 == LV_OK && res.state == LV_DEP_STATE_SATISFIED && cell_eq(res.provider, x), "gone=%d g2=%u member=%u inst=%u cell=%u deps=%u state=%u", (unsigned)e1, (unsigned)e2, ev.state, (unsigned)e4, ci.state, (unsigned)e6, res.state);
    }
    /* stale index: removed G1 gone (no rows), stats updated */
    {
        lv_err e1 = fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag);
        const char *gdet = diag.detail != NULL ? diag.detail : "";
        lv_err e2 = fx.proto->evaluate_member(fx.proto->ctx, "m10.g1", 1u, x, &ev, &diag);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st); (void)fx.proto->stats(fx.proto->ctx, &st, &diag);
        m10_check(&ctx, "neg_stale_index.removed_group_has_no_stale_rows", e1 == LV_E_OUT_OF_SCOPE && e2 == LV_E_OUT_OF_SCOPE && strcmp(gdet, "protocol.unknown") == 0 && st.groups == 1u, "classify=%u eval=%u groups=%llu detail=%s", (unsigned)e1, (unsigned)e2, (unsigned long long)st.groups, gdet);
    }
    /* rejoin G1: same definition re-registered, member again exactly once, G2 unchanged */
    {
        lv_err e; memset(&grx, 0, sizeof(grx)); { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); memset(&gr1, 0, sizeof(gr1)); e = fx.proto->register_group(fx.proto->ctx, &g1, &g, &gr1, &diag); }
        memset(rows, 0, sizeof(rows)); lv_err e2 = fx.proto->classify(fx.proto->ctx, "m10.g1", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int c1 = classify_has(rows, n, x);
        memset(rows, 0, sizeof(rows)); lv_err e3 = fx.proto->classify(fx.proto->ctx, "m10.g2", 1u, M10_FX_REALM, rows, 16u, &n, &diag); int c2 = classify_has(rows, n, x);
        m10_check(&ctx, "pos_two_groups_shared_instance.rejoin_g1_member_once_g2_stable", e == LV_OK && e2 == LV_OK && e3 == LV_OK && c1 == 1 && c2 == 1 && gr1.content_hash == g1hash, "rejoin=%u c1=%d c2=%d", (unsigned)e, c1, c2);
    }

    /* ================= ctrl_last_user_exit ================= */
    {
        /* last consumer leaves G2: withdraw edge + provider, resolve becomes unsatisfied */
        lv_err e = LV_OK;
        { lv_dep_edge_withdraw w; memset(&w, 0, sizeof(w)); w.struct_size = (uint32_t)sizeof(w); w.edge_id = edge2.edge_id; w.op = op_new(&fx); w.actor = c2; w.reason = LV_REASON_NONE; e = (deps != NULL) ? deps->withdraw_edge(deps->ctx, &w, &edge1, &diag) : LV_E_NOT_READY; }
        if (e == LV_OK && deps != NULL) { lv_dep_provider_withdraw pw; memset(&pw, 0, sizeof(pw)); pw.struct_size = (uint32_t)sizeof(pw); pw.realm = M10_FX_REALM; pw.service_key = "svc.g2"; pw.op = op_new(&fx); pw.actor = x; e = deps->withdraw_provider(deps->ctx, &pw, &diag); }
        memset(&res, 0, sizeof(res)); res.struct_size = (uint32_t)sizeof(res); lv_err e2r = (deps != NULL) ? deps->resolve_service(deps->ctx, &edge2, &res, &diag) : LV_E_NOT_READY;
        m10_check(&ctx, "ctrl_last_user_exit.last_consumer_withdraw_breaks_resolution", e == LV_OK && e2r == LV_OK && res.state != LV_DEP_STATE_SATISFIED, "withdraw=%u resolve=%u state=%u", (unsigned)e, (unsigned)e2r, res.state);
        /* withdraw/retire instance I2 only with attestation; then G2 can be removed without relation */
        { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); lv_protocol_attestation a = mk_att(&fx, LV_PROTOCOL_ATTEST_NO_USERS | LV_PROTOCOL_ATTEST_NO_BINDINGS); memset(&irx, 0, sizeof(irx)); e = fx.proto->withdraw_instance(fx.proto->ctx, i2.instance_id, &g, &a, &irx, &diag); }
        { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); lv_protocol_attestation a = mk_att(&fx, LV_PROTOCOL_ATTEST_NO_USERS | LV_PROTOCOL_ATTEST_NO_BINDINGS); memset(&irx, 0, sizeof(irx)); lv_err e2w = e == LV_OK ? fx.proto->retire_instance(fx.proto->ctx, i2.instance_id, &g, &a, &irx, &diag) : e;
          m10_check(&ctx, "ctrl_last_user_exit.instance_withdraw_retire_requires_attestation", e == LV_OK && e2w == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_RETIRED, "withdraw=%u retire=%u state=%u", (unsigned)e, (unsigned)e2w, irx.state); e = e2w; }
        { lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); err = e == LV_OK ? fx.proto->remove_group(fx.proto->ctx, "m10.g2", 1u, &g, NULL, &diag) : e; }
        memset(&irx, 0, sizeof(irx)); lv_err e4 = fx.proto->get_instance(fx.proto->ctx, i1.instance_id, &irx, &diag); (void)lvmps_cell_core_get(fx.cells, &x, &ci);
        m10_check(&ctx, "ctrl_last_user_exit.last_user_exit_enables_group_exit_without_destroy", err == LV_OK && e4 == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_PUBLISHED && ci.state == LV_CELL_RUNNING, "remove_g2=%u i1_state=%u cell=%u", (unsigned)err, irx.state, ci.state);
    }
    /* remove re-joined G1 (relation via I1) with attestation; instance stays until explicit retire + cell destroy */
    {
        lv_protocol_governance g = mk_gov(&fx, ctrl, 1u); lv_protocol_attestation a = mk_att(&fx, LV_PROTOCOL_ATTEST_NO_BINDINGS);
        err = fx.proto->remove_group(fx.proto->ctx, "m10.g1", 1u, &g, &a, &diag);
        memset(&irx, 0, sizeof(irx)); lv_err e2 = fx.proto->get_instance(fx.proto->ctx, i1.instance_id, &irx, &diag); (void)lvmps_cell_core_get(fx.cells, &x, &ci);
        m10_check(&ctx, "ctrl_last_user_exit.remove_remaining_group_keeps_instance_and_cell", err == LV_OK && e2 == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_PUBLISHED && ci.state == LV_CELL_RUNNING, "remove=%u inst=%u cell=%u", (unsigned)err, irx.state, ci.state);
        { lv_protocol_governance gg = mk_gov(&fx, ctrl, 1u); lv_protocol_attestation aa = mk_att(&fx, LV_PROTOCOL_ATTEST_NO_USERS); lv_err we = fx.proto->withdraw_instance(fx.proto->ctx, i1.instance_id, &gg, &aa, &irx, &diag);
          gg = mk_gov(&fx, ctrl, 1u); aa = mk_att(&fx, LV_PROTOCOL_ATTEST_NO_USERS); lv_err re = we == LV_OK ? fx.proto->retire_instance(fx.proto->ctx, i1.instance_id, &gg, &aa, &irx, &diag) : we;
          (void)lvmps_cell_core_get(fx.cells, &x, &ci);
          m10_check(&ctx, "ctrl_last_user_exit.retire_instance_does_not_destroy_cell", we == LV_OK && re == LV_OK && irx.state == LV_PROTOCOL_INSTANCE_RETIRED && ci.state == LV_CELL_RUNNING, "withdraw=%u retire=%u inst=%u cell=%u", (unsigned)we, (unsigned)re, irx.state, ci.state); }
        /* explicit lifecycle end of the now-unused Cell is a separate step */
        { lv_err te = lvmps_cell_core_transition(fx.cells, &x, LV_CELL_DRAINING); if (te == LV_OK) te = lvmps_cell_core_transition(fx.cells, &x, LV_CELL_DRAINED); if (te == LV_OK) te = lvmps_cell_core_transition(fx.cells, &x, LV_CELL_DESTROYED);
          (void)lvmps_cell_core_get(fx.cells, &x, &ci);
          m10_check(&ctx, "ctrl_last_user_exit.explicit_cell_destroy_after_all_users_released", te == LV_OK && ci.state == LV_CELL_DESTROYED, "transition=%u state=%u", (unsigned)te, ci.state); }
    }

    /* crash/restart of group exit is not part of this in-memory service slice */
    m10_blocked(&ctx, "fault_concurrent_group_exit.crash_restart_persistence", "protocol_system has no durable/restart surface in this slice; group exit across process crash/restart requires WP-17/M6b orchestration (not executed, not passed)");
    if (ddesc != NULL && dinst != NULL && ddesc->fini != NULL) (void)ddesc->fini(dinst);
    if (dl != NULL) dlclose(dl);
    return m10_finish(&ctx);
}