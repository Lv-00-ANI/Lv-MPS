/* M5-P03 independent probe: plugin/dependencies.h extension host boundary
 * (untrusted declarations -> deps edges, exposure bridge, fail-closed ABI
 * validation, compensation adapter routing). Host symbols are non-public
 * integration surface declared locally in m5_deps_host_api.h (O3). */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_deps_fixture.h"
#include "m5_deps_host_api.h"

#include <lvmps/kernel/fixed_point.h>
#include <lvmps/plugin/dependencies.h>
#include <lvmps/plugin/plugin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H1 UINT64_C(0x1111222233334444)
#define PLUG_ID "m5v.plug"
#define REALM UINT64_C(505)

typedef struct p03_comp {
    int mode;
    int query_mode;
    int verify_ok;
    int comp_calls;
    int query_calls;
    int verify_calls;
    int reentrant_called;
    lv_err reentrant_err;
    lv_reason reentrant_reason;
    lv_deps_host *host;
    uint64_t load_id;
} p03_comp;

typedef struct p03_env {
    uint64_t load_id;
    lv_cell_id cell;
    uint32_t hooks;
    const lv_dependencies_desc *ext;
    int absent_ext;
    int force_resolve_err;
    p03_comp comp;
} p03_env;

static p03_env g;
static lv_user_plugin_desc g_base;
static lv_user_plugin_record g_rec;
static lv_dependencies_desc g_ext;
static lv_compensation_ops g_cops;

static lv_err dummy_call(void *s, const lv_user_call *c, lv_user_call_result *o) {
    (void)s; (void)c; (void)o; return LV_E_NOT_READY;
}
static lv_err dummy_init(const lv_user_plugin_env *e, void **s) {
    (void)e; if (s != NULL) { *s = NULL; } return LV_OK;
}
static lv_err dummy_fini(void *s) { (void)s; return LV_OK; }

static void base_init(uint32_t hooks) {
    memset(&g_base, 0, sizeof(g_base));
    g_base.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    g_base.struct_size = (uint32_t)sizeof(g_base);
    g_base.hooks = hooks;
    g_base.version = 1u;
    g_base.flags = 0u;
    g_base.abi_major = LVMPS_ABI_MAJOR;
    g_base.abi_minor = LVMPS_ABI_MINOR;
    g_base.plugin_id = PLUG_ID;
    g_base.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
    g_base.language = "c";
    g_base.build_id = "m5v-build";
    g_base.init = dummy_init;
    g_base.fini = dummy_fini;
    g_base.call = dummy_call;
}

static void rec_init(uint64_t load_id, lv_cell_id cell, uint32_t hooks) {
    memset(&g_rec, 0, sizeof(g_rec));
    g_rec.struct_size = (uint32_t)sizeof(g_rec);
    g_rec.hooks = hooks;
    g_rec.state = (uint32_t)LV_PLUGIN_ACTIVE;
    g_rec.load_id = load_id;
    g_rec.cell = cell;
    g_rec.plugin_id = PLUG_ID;
    g_rec.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
    g_rec.plugin_version = 1u;
    g_rec.last_error = LV_OK;
}

static lv_err p03_resolve(void *ctx, uint64_t load_id,
                          lv_user_plugin_record *out_record,
                          const lv_user_plugin_desc **out_base,
                          const lv_dependencies_desc **out_ext,
                          void **out_instance_state, lv_diag *diag) {
    p03_env *e = (p03_env *)ctx;
    lvmps_diag_clear(diag);
    if (e->load_id != load_id) {
        if (diag != NULL) {
            diag->status = LV_E_STALE_HANDLE;
            diag->reason = LV_REASON_HANDLE_STALE;
            diag->detail = "m5v.load.unknown";
        }
        return LV_E_STALE_HANDLE;
    }
    if (e->force_resolve_err != 0) {
        return LV_E_NOT_READY;
    }
    *out_record = g_rec;
    if (out_record->load_id != load_id) {
        out_record->load_id = load_id;
    }
    *out_base = &g_base;
    if (e->absent_ext != 0) {
        *out_ext = NULL;
        *out_instance_state = &e->comp;
        if (diag != NULL) {
            diag->status = LV_E_OUT_OF_SCOPE;
            diag->reason = LV_REASON_MISSING_COVERAGE;
            diag->detail = "m5v.ext.absent";
        }
        return LV_E_OUT_OF_SCOPE;
    }
    *out_ext = e->ext;
    *out_instance_state = &e->comp;
    return LV_OK;
}

static lv_err comp_cb(void *s, const lv_compensation_request *req,
                      lv_compensation_result *out, lv_diag *diag) {
    p03_comp *c = (p03_comp *)s;
    lv_compensation_result tmp;
    (void)diag;
    c->comp_calls += 1;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN;
    if (c->mode == 0) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = req->expected_version + 1u;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-compensated");
    } else if (c->mode == 1) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
    } else if (c->mode == 2) {
        out->status = LV_E_NOT_READY;
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-claims-done");
        return LV_E_NOT_READY;
    } else if (c->mode == 3) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
    } else if (c->mode == 4) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    } else if (c->mode == 5) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_FAILED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    } else if (c->mode == 6) {
        lv_diag d2;
        lvmps_diag_clear(&d2);
        memset(&tmp, 0, sizeof(tmp));
        tmp.struct_size = (uint32_t)sizeof(tmp);
        c->reentrant_called += 1;
        c->reentrant_err = lvmps_deps_host_compensate(c->host, c->load_id, req, &tmp, &d2);
        c->reentrant_reason = d2.reason;
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
    }
    return LV_OK;
}

static lv_err query_cb(void *s, const lv_compensation_request *req,
                       lv_compensation_query_result *out, lv_diag *diag) {
    p03_comp *c = (p03_comp *)s;
    (void)req; (void)diag;
    c->query_calls += 1;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    if (c->query_mode == 1) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = 9u;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-query-compensated");
    } else if (c->query_mode == 2) {
        out->status = LV_E_NOT_READY;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-query-nonok");
        return LV_E_NOT_READY;
    } else if (c->query_mode == 3) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    }
    return LV_OK;
}

static lv_err verify_cb(void *s, const lv_compensation_request *req,
                        lv_compensation_verify_result *out, lv_diag *diag) {
    p03_comp *c = (p03_comp *)s;
    (void)req; (void)diag;
    c->verify_calls += 1;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = c->verify_ok ? LV_OK : LV_E_NOT_READY;
    out->verified = c->verify_ok ? 1u : 0u;
    out->state = (uint32_t)(c->verify_ok ? LV_COMPENSATION_STATE_COMPENSATED
                                          : LV_COMPENSATION_STATE_UNKNOWN);
    return c->verify_ok ? LV_OK : LV_E_NOT_READY;
}

static lv_dep_plugin_decl mk_decl(const char *role, const char *key) {
    static const char *caps[1] = {"cap.x"};
    lv_dep_plugin_decl d;
    memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d);
    d.flags = LV_DEP_PLUGIN_DECL_REQUIRED;
    d.role = role;
    d.realm = REALM;
    d.service_key = key;
    d.protocol = m5_proto("p1", 1u, H1, 0u);
    d.required_capabilities = caps;
    d.required_capability_count = 1u;
    return d;
}

static size_t idx_count(m5_deps_fx *fx, uint64_t realm, const char *key) {
    lv_dep_edge arr[8];
    size_t cnt = 0u;
    lvmps_diag_clear(&fx->diag);
    (void)fx->ops->candidate_index(fx->ops->ctx, realm, key, arr, 8u, &cnt, &fx->diag);
    return cnt;
}

static lv_compensation_request mk_comp_req(void) {
    static const uint8_t tgt[4] = {'t', 'g', 't', '1'};
    static const uint8_t idem[4] = {'i', 'd', 'e', 'm'};
    lv_compensation_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.contribution_ref = 77u;
    r.effect_domain_ref = 88u;
    r.owner = m5_cell(REALM, 900u, 1u);
    r.op = m5_op(UINT64_C(0x4d355607), 1u);
    r.actor = m5_cell(REALM, 901u, 1u);
    r.auth_version = 1u;
    r.domain_owner = m5_cell(REALM, 902u, 1u);
    r.target.ptr = tgt;
    r.target.len = sizeof(tgt);
    r.target_codec = 1u;
    r.idempotency_key.ptr = idem;
    r.idempotency_key.len = sizeof(idem);
    r.idempotency_codec = 1u;
    r.expected_version = 3u;
    r.evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-comp-req");
    r.budget_steps = 16u;
    r.now.ns = UINT64_C(1000000000);
    r.now.boot_generation = lvmps_boot_generation();
    return r;
}

static bool not_reported_compensated(lv_err err, const lv_compensation_result *r) {
    if (r == NULL) {
        return true;
    }
    if (r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED ||
        r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED) {
        return false;
    }
    if (r->state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED) {
        return false;
    }
    return err != LV_OK || r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_PENDING ||
           r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN ||
           r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED ||
           r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_FAILED ||
           r->outcome == (uint32_t)LV_COMPENSATION_OUTCOME_NONE;
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_deps_fx fx;
    lv_deps_host *host = NULL;
    lv_diag hd;
    lv_deps_host_config hcfg;
    const lv_cell_id C1 = m5_cell(REALM, 1u, 1u);
    const lv_cell_id C2 = m5_cell(REALM, 2u, 1u);
    const lv_cell_id C3 = m5_cell(REALM, 3u, 1u);
    const lv_cell_id C4 = m5_cell(REALM, 4u, 1u);
    lv_err err;
    lv_deps_host_plugin_info info;
    lv_deps_host_plugin_info list[8];
    size_t cnt = 0u;

    m5_init(&c, "M5-P03", backend != NULL ? backend : "real-abi");
    if (m5_deps_open(&fx, 128u, 64u, 64u) != 0) {
        m5_blocked(&c, "p03.fixture", "cannot load kplug_deps.so");
        return m5_finish(&c);
    }
    lvmps_diag_clear(&hd);
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.resolve = p03_resolve;
    hcfg.resolve_ctx = &g;
    hcfg.deps = fx.ops;
    hcfg.deps_ctx = fx.ops->ctx;
    hcfg.max_extensions = 8u;
    err = lvmps_deps_host_create(&hcfg, &host, &hd);
    m5_check(&c, "host.create", err == LV_OK && host != NULL, "err=%u detail=%s", err,
             hd.detail != NULL ? hd.detail : "");
    if (host == NULL) {
        m5_deps_close(&fx);
        return m5_finish(&c);
    }

    /* 1. ext symbol absent -> registers nothing, no implicit defaults */
    memset(&g, 0, sizeof(g));
    g.load_id = 1001u;
    g.cell = C1;
    g.absent_ext = 1;
    base_init(LV_PLUGIN_HOOK_BUSINESS);
    rec_init(1001u, C1, LV_PLUGIN_HOOK_BUSINESS);
    lvmps_diag_clear(&hd);
    err = lvmps_deps_host_register(host, 1001u, &hd);
    memset(&info, 0, sizeof(info));
    {
        lv_err gerr = lvmps_deps_host_get_plugin(host, 1001u, &info, &hd);
        m5_check(&c, "host.absent_extension_registers_nothing",
                 err == LV_OK && gerr == LV_OK && info.dependency_decl_count == 0u &&
                     info.service_exposure_count == 0u && info.has_compensation == 0u &&
                     info.mapped_edge_count == 0u,
                 "err=%u gerr=%u decl=%u exp=%u comp=%u mapped=%u", err, gerr,
                 info.dependency_decl_count, info.service_exposure_count,
                 info.has_compensation, info.mapped_edge_count);
    }

    /* 2. non-ACTIVE record, invalid ext ABI, identity mismatch all fail closed */
    {
        static lv_dep_plugin_decl d1[1];
        static lv_dependencies_desc ext;
        d1[0] = mk_decl("r1", "svc");
        memset(&ext, 0, sizeof(ext));
        ext.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        ext.struct_size = (uint32_t)sizeof(ext);
        ext.plugin_id = PLUG_ID;
        ext.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
        ext.plugin_version = 1u;
        ext.dependency_decl_count = 1u;
        ext.dependency_decls = d1;
        g.absent_ext = 0;
        g.ext = &ext;
        g.load_id = 1010u;
        g.cell = C2;
        base_init(LV_PLUGIN_HOOK_BUSINESS);
        rec_init(1010u, C2, LV_PLUGIN_HOOK_BUSINESS);
        g_rec.state = (uint32_t)LV_PLUGIN_UNLOADED;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1010u, &hd);
        m5_check(&c, "host.non_active_record_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        g_rec.state = (uint32_t)LV_PLUGIN_ACTIVE;
        ext.api_version = 99u;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1010u, &hd);
        m5_check(&c, "host.ext_api_version_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        ext.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        ext.plugin_id = "other.plug";
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1010u, &hd);
        m5_check(&c, "host.ext_identity_mismatch_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        ext.plugin_id = PLUG_ID;
        ext.dependency_decl_count = 0u;
        ext.dependency_decls = NULL;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1010u, &hd);
        m5_check(&c, "host.failed_registrations_not_registered",
                 err == LV_OK, "control register err=%u", err);
        if (err == LV_OK) {
            (void)lvmps_deps_host_unregister(host, 1010u, &hd);
        }
    }

    /* 3. valid declaration + exposure registration and mapping */
    {
        static lv_dep_plugin_decl d1[1];
        static const char *exp_caps[1] = {"cap.x"};
        static lv_service_exposure ex1[1];
        static lv_dependencies_desc ext;
        d1[0] = mk_decl("role-a", "svc");
        memset(&ex1[0], 0, sizeof(ex1[0]));
        ex1[0].struct_size = (uint32_t)sizeof(ex1[0]);
        ex1[0].realm = REALM;
        ex1[0].service_key = "exp";
        ex1[0].protocol = m5_proto("p1", 1u, H1, 0u);
        ex1[0].provider_kind = LV_DEP_PLUGIN_PROVIDER_DIRECT;
        ex1[0].capability_count = 1u;
        ex1[0].capabilities = exp_caps;
        memset(&ext, 0, sizeof(ext));
        ext.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        ext.struct_size = (uint32_t)sizeof(ext);
        ext.plugin_id = PLUG_ID;
        ext.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
        ext.plugin_version = 1u;
        ext.dependency_decl_count = 1u;
        ext.dependency_decls = d1;
        ext.service_exposure_count = 1u;
        ext.service_exposures = ex1;
        g.load_id = 1002u;
        g.cell = C2;
        g.absent_ext = 0;
        g.ext = &ext;
        base_init(LV_PLUGIN_HOOK_BUSINESS);
        rec_init(1002u, C2, LV_PLUGIN_HOOK_BUSINESS);
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1002u, &hd);
        memset(&info, 0, sizeof(info));
        (void)lvmps_deps_host_get_plugin(host, 1002u, &info, &hd);
        m5_check(&c, "host.valid_register_maps_declaration",
                 err == LV_OK && info.dependency_decl_count == 1u &&
                     info.service_exposure_count == 1u && info.mapped_edge_count == 1u,
                 "err=%u decl=%u exp=%u mapped=%u detail=%s", err,
                 info.dependency_decl_count, info.service_exposure_count,
                 info.mapped_edge_count, hd.detail != NULL ? hd.detail : "");
        {
            lv_dep_edge arr[4];
            size_t n = 0u;
            lvmps_diag_clear(&fx.diag);
            err = fx.ops->candidate_index(fx.ops->ctx, REALM, "svc", arr, 4u, &n, &fx.diag);
            m5_check(&c, "host.declaration_maps_to_deps_edge_1to1",
                     err == LV_OK && n == 1u && m5_cell_eq(arr[0].consumer, C2) &&
                         arr[0].realm == REALM && arr[0].role != NULL &&
                         strcmp(arr[0].role, "role-a") == 0 &&
                         arr[0].service_key != NULL &&
                         strcmp(arr[0].service_key, "svc") == 0 &&
                         (arr[0].flags & LV_DEP_EDGE_FLAG_REQUIRED) != 0u &&
                         arr[0].required_capability_count == 1u &&
                         arr[0].required_capabilities != NULL &&
                         strcmp(arr[0].required_capabilities[0], "cap.x") == 0 &&
                         arr[0].protocol.content_hash == H1,
                     "err=%u n=%zu flags=%u caps=%u", err, n,
                     n ? arr[0].flags : 0u,
                     n ? arr[0].required_capability_count : 0u);
        }
        {
            lv_view_info vi;
            memset(&vi, 0, sizeof(vi));
            vi.struct_size = (uint32_t)sizeof(vi);
            err = m5_deps_get_view(&fx, C2, &vi);
            m5_check(&c, "host.plugin_cell_declared_edge_visible",
                     err == LV_OK && vi.declared_edges == 1u && vi.epoch == 0u,
                     "err=%u declared=%u", err, vi.declared_edges);
        }
        /* duplicate registration rejected */
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1002u, &hd);
        m5_check(&c, "host.duplicate_registration_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        /* exposure publication bridge: no self publication, no invented gen */
        {
            lv_deps_exposure_binding b;
            lv_dep_provider_publication pub;
            memset(&b, 0, sizeof(b));
            b.struct_size = (uint32_t)sizeof(b);
            b.provider_gen = 0u;
            b.op = m5_op(UINT64_C(0x4d355608), 1u);
            b.actor = C2;
            memset(&pub, 0, sizeof(pub));
            pub.struct_size = (uint32_t)sizeof(pub);
            lvmps_diag_clear(&hd);
            err = lvmps_deps_host_exposure_publication(host, 1002u, 0u, &b, &pub, &hd);
            m5_check(&c, "host.exposure_binding_without_provider_gen_rejected",
                     err != LV_OK, "err=%u detail=%s", err,
                     hd.detail != NULL ? hd.detail : "");
            b.provider_gen = 7u;
            b.slot_id = 11u;
            b.slot_epoch = 2u;
            b.evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-bind");
            lvmps_diag_clear(&hd);
            err = lvmps_deps_host_exposure_publication(host, 1002u, 0u, &b, &pub, &hd);
            m5_check(&c, "host.exposure_publication_uses_authoritative_binding",
                     err == LV_OK && pub.realm == REALM && pub.service_key != NULL &&
                         strcmp(pub.service_key, "exp") == 0 &&
                         m5_cell_eq(pub.provider, C2) && pub.provider_gen == 7u &&
                         pub.slot_id == 11u && pub.slot_epoch == 2u &&
                         pub.provider_kind == (uint32_t)LV_DEP_PROVIDER_DIRECT &&
                         pub.capability_count == 1u &&
                         pub.protocol.content_hash == H1,
                     "err=%u pgen=%llu kind=%u caps=%u detail=%s", err,
                     (unsigned long long)pub.provider_gen, pub.provider_kind,
                     pub.capability_count, hd.detail != NULL ? hd.detail : "");
            {
                lv_dep_provider_publication gp;
                memset(&gp, 0, sizeof(gp));
                gp.struct_size = (uint32_t)sizeof(gp);
                lvmps_diag_clear(&fx.diag);
                err = fx.ops->get_provider(fx.ops->ctx, REALM, "exp", &gp, &fx.diag);
                m5_check(&c, "host.exposure_bridge_does_not_self_publish",
                         err == LV_E_NOT_READY,
                         "err=%u detail=%s", err,
                         fx.diag.detail != NULL ? fx.diag.detail : "");
            }
            b.backend = m5_cell(REALM, 55u, 1u);
            lvmps_diag_clear(&hd);
            err = lvmps_deps_host_exposure_publication(host, 1002u, 0u, &b, &pub, &hd);
            m5_check(&c, "host.direct_exposure_rejects_backend_fields",
                     err != LV_OK, "err=%u detail=%s", err,
                     hd.detail != NULL ? hd.detail : "");
        }
        /* unregister withdraws mapped edge */
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_unregister(host, 1002u, &hd);
        m5_check(&c, "host.unregister_withdraws_mapped_edge",
                 err == LV_OK && idx_count(&fx, REALM, "svc") == 0u,
                 "err=%u remaining=%zu", err, idx_count(&fx, REALM, "svc"));
    }

    /* 4. atomic rollback when second declaration collides with an existing edge */
    {
        static lv_dep_plugin_decl d2[2];
        static lv_dependencies_desc ext;
        lv_dep_edge existing = m5_edge(C3, REALM, "svc2", "r2", "p1", H1,
                                       LV_DEP_EDGE_FLAG_REQUIRED);
        lv_dep_edge eo;
        err = m5_deps_declare(&fx, &existing, &eo);
        d2[0] = mk_decl("r1", "svc3");
        d2[1] = mk_decl("r2", "svc2");
        memset(&ext, 0, sizeof(ext));
        ext.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        ext.struct_size = (uint32_t)sizeof(ext);
        ext.plugin_id = PLUG_ID;
        ext.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
        ext.plugin_version = 1u;
        ext.dependency_decl_count = 2u;
        ext.dependency_decls = d2;
        g.load_id = 1003u;
        g.cell = C3;
        g.ext = &ext;
        base_init(LV_PLUGIN_HOOK_BUSINESS);
        rec_init(1003u, C3, LV_PLUGIN_HOOK_BUSINESS);
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1003u, &hd);
        m5_check(&c, "host.partial_map_failure_rolls_back",
                 err != LV_OK && idx_count(&fx, REALM, "svc3") == 0u &&
                     idx_count(&fx, REALM, "svc2") == 1u,
                 "err=%u svc3=%zu svc2=%zu detail=%s", err,
                 idx_count(&fx, REALM, "svc3"), idx_count(&fx, REALM, "svc2"),
                 hd.detail != NULL ? hd.detail : "");
    }

    /* 5. compensation adapter: outbound hook required and fail-closed semantics */
    {
        memset(&g_ext, 0, sizeof(g_ext));
        g_ext.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        g_ext.struct_size = (uint32_t)sizeof(g_ext);
        g_ext.plugin_id = PLUG_ID;
        g_ext.plugin_id_hash = m5v_fnv1a64(PLUG_ID, strlen(PLUG_ID));
        g_ext.plugin_version = 1u;
        memset(&g_cops, 0, sizeof(g_cops));
        g_cops.api_version = LVMPS_DEPENDENCY_PLUGIN_API_VERSION;
        g_cops.struct_size = (uint32_t)sizeof(g_cops);
        g_cops.max_retries = 2u;
        g_cops.query = query_cb;
        g_cops.compensate = comp_cb;
        g_cops.verify = verify_cb;
        g_ext.compensation = &g_cops;
        g.load_id = 1020u;
        g.cell = C4;
        g.absent_ext = 0;
        g.ext = &g_ext;
        /* WITHOUT OUTBOUND hook -> registration rejected */
        base_init(LV_PLUGIN_HOOK_BUSINESS);
        rec_init(1020u, C4, LV_PLUGIN_HOOK_BUSINESS);
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1020u, &hd);
        m5_check(&c, "host.compensation_requires_outbound_hook", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        /* invalid adapter: verify present without CAP_VERIFY -> rejected */
        base_init(LV_PLUGIN_HOOK_BUSINESS | LV_PLUGIN_HOOK_OUTBOUND);
        rec_init(1020u, C4, LV_PLUGIN_HOOK_BUSINESS | LV_PLUGIN_HOOK_OUTBOUND);
        g_cops.caps = 0u;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1020u, &hd);
        m5_check(&c, "host.compensation_cap_verify_mismatch_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        g_cops.verify = NULL;
        g_cops.max_retries = 2u;
        g.comp = (p03_comp){0};
        g.comp.host = host;
        g.comp.load_id = 1020u;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1020u, &hd);
        memset(&info, 0, sizeof(info));
        (void)lvmps_deps_host_get_plugin(host, 1020u, &info, &hd);
        m5_check(&c, "host.valid_compensation_registers",
                 err == LV_OK && info.has_compensation == 1u,
                 "err=%u has_comp=%u detail=%s", err, info.has_compensation,
                 hd.detail != NULL ? hd.detail : "");

        lv_compensation_request creq = mk_comp_req();
        lv_compensation_result res;
        lv_diag cd;
        lv_err rerr;
        /* helper: re-register 1020 after changing copied adapter config */
        #define P03_REREG(do_unreg) do { \
            if (do_unreg) { lvmps_diag_clear(&hd); (void)lvmps_deps_host_unregister(host, 1020u, &hd); } \
            lvmps_diag_clear(&hd); \
            rerr = lvmps_deps_host_register(host, 1020u, &hd); \
        } while (0)
        /* (a) OK + COMPENSATED + evidence, query NOT_APPLIED */
        P03_REREG(1);
        g_cops.caps = LV_COMPENSATION_CAP_IDEMPOTENT;
        g_cops.max_retries = 2u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 0;
        g.comp.query_mode = 0;
        g.comp.comp_calls = 0;
        g.comp.query_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.compensate_success_with_evidence",
                 rerr == LV_OK && err == LV_OK &&
                     (res.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED ||
                      res.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED) &&
                     res.evidence.len > 0u && g.comp.comp_calls == 1,
                 "reg=%u err=%u outcome=%u state=%u ev=%zu comp_calls=%d query_calls=%d",
                 rerr, err, res.outcome, res.state, res.evidence.len, g.comp.comp_calls,
                 g.comp.query_calls);
        /* (b) PENDING: bounded retry, never completion */
        g.comp.mode = 1;
        g.comp.query_mode = 0;
        g.comp.comp_calls = 0;
        g.comp.query_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.pending_never_compensated_and_bounded",
                 not_reported_compensated(err, &res) && g.comp.comp_calls >= 1 &&
                     g.comp.comp_calls <= 3,
                 "err=%u outcome=%u state=%u comp_calls=%d (max 1+2)", err,
                 res.outcome, res.state, g.comp.comp_calls);
        /* (c) non-OK compensate status claiming COMPENSATED is never success */
        g_cops.caps = 0u;
        g_cops.max_retries = 2u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 2;
        g.comp.query_mode = 0;
        g.comp.comp_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.nonok_compensate_never_reported_compensated",
                 rerr == LV_OK && not_reported_compensated(err, &res),
                 "reg=%u err=%u outcome=%u state=%u", rerr, err, res.outcome, res.state);
        /* (d) OK outcome without evidence is never compensated */
        g_cops.caps = 0u;
        g_cops.max_retries = 0u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 3;
        g.comp.query_mode = 0;
        g.comp.comp_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.compensated_without_evidence_never_success",
                 rerr == LV_OK && not_reported_compensated(err, &res),
                 "reg=%u err=%u outcome=%u state=%u", rerr, err, res.outcome, res.state);
        /* (e) query first: reliable COMPENSATED query + evidence completes without compensate */
        g_cops.caps = LV_COMPENSATION_CAP_QUERYABLE;
        g_cops.max_retries = 0u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 0;
        g.comp.query_mode = 1;
        g.comp.comp_calls = 0;
        g.comp.query_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.query_first_can_complete_without_compensate",
                 rerr == LV_OK && err == LV_OK &&
                     (res.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED ||
                      res.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED) &&
                     res.evidence.len > 0u && g.comp.query_calls >= 1 &&
                     g.comp.comp_calls == 0,
                 "reg=%u err=%u outcome=%u ev=%zu q=%d comp=%d", rerr, err, res.outcome,
                 res.evidence.len, g.comp.query_calls, g.comp.comp_calls);
        /* (f) non-OK query claiming COMPENSATED is not reliable */
        g_cops.caps = LV_COMPENSATION_CAP_QUERYABLE;
        g_cops.max_retries = 0u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 1;
        g.comp.query_mode = 2;
        g.comp.comp_calls = 0;
        g.comp.query_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.nonok_query_never_reported_compensated",
                 rerr == LV_OK && not_reported_compensated(err, &res),
                 "reg=%u err=%u outcome=%u state=%u q=%d", rerr, err, res.outcome,
                 res.state, g.comp.query_calls);
        /* (g) CAP_VERIFY with failing verify is never compensated */
        g_cops.caps = LV_COMPENSATION_CAP_QUERYABLE | LV_COMPENSATION_CAP_VERIFY;
        g_cops.verify = verify_cb;
        g_cops.max_retries = 0u;
        P03_REREG(1);
        g.comp.mode = 0;
        g.comp.query_mode = 1;
        g.comp.verify_ok = 0;
        g.comp.comp_calls = 0;
        g.comp.verify_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.failed_verify_never_reported_compensated",
                 rerr == LV_OK && not_reported_compensated(err, &res),
                 "reg=%u err=%u outcome=%u state=%u verify_calls=%d", rerr, err,
                 res.outcome, res.state, g.comp.verify_calls);
        /* (h) REFUSED / FAILED from adapter never completion */
        g_cops.caps = 0u;
        g_cops.max_retries = 0u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.query_mode = 0;
        g.comp.mode = 4;
        g.comp.comp_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.refused_adapter_not_compensated",
                 rerr == LV_OK && not_reported_compensated(err, &res),
                 "reg=%u err=%u outcome=%u state=%u", rerr, err, res.outcome, res.state);
        g.comp.mode = 5;
        g.comp.comp_calls = 0;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.failed_adapter_not_compensated",
                 not_reported_compensated(err, &res),
                 "err=%u outcome=%u state=%u", err, res.outcome, res.state);
        /* (i) reentrant compensate from inside callback is rejected */
        g_cops.caps = 0u;
        g_cops.max_retries = 0u;
        g_cops.verify = NULL;
        P03_REREG(1);
        g.comp.mode = 6;
        g.comp.query_mode = 0;
        g.comp.comp_calls = 0;
        g.comp.reentrant_called = 0;
        g.comp.reentrant_err = LV_OK;
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        err = lvmps_deps_host_compensate(host, 1020u, &creq, &res, &cd);
        m5_check(&c, "host.reentrant_compensate_rejected",
                 rerr == LV_OK && g.comp.reentrant_called == 1 &&
                     g.comp.reentrant_err != LV_OK && g.comp.comp_calls == 1,
                 "reg=%u reentrant_called=%d inner_err=%u comp_calls=%d",
                 rerr, g.comp.reentrant_called, g.comp.reentrant_err, g.comp.comp_calls);
        #undef P03_REREG
        /* missing adapter on registered plugin without compensation */
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_unregister(host, 1020u, &hd);
        m5_check(&c, "host.unregister_compensation_plugin", err == LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
        g.absent_ext = 1;
        g.load_id = 1030u;
        g.cell = C4;
        base_init(LV_PLUGIN_HOOK_BUSINESS);
        rec_init(1030u, C4, LV_PLUGIN_HOOK_BUSINESS);
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_register(host, 1030u, &hd);
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        lvmps_diag_clear(&cd);
        {
            lv_err cerr = lvmps_deps_host_compensate(host, 1030u, &creq, &res, &cd);
            m5_check(&c, "host.missing_adapter_fails_closed",
                     err == LV_OK && cerr != LV_OK &&
                         not_reported_compensated(cerr, &res),
                     "reg=%u cerr=%u outcome=%u state=%u", err, cerr, res.outcome,
                     res.state);
        }
        (void)lvmps_deps_host_unregister(host, 1030u, &hd);
    }

    /* 6. listing count and non-public args checks */
    {
        memset(list, 0, sizeof(list));
        cnt = 0u;
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_list_plugins(host, list, 8u, &cnt, &hd);
        m5_check(&c, "host.list_plugins_contains_live_registration",
                 err == LV_OK && cnt == 1u && list[0].load_id == 1001u,
                 "err=%u count=%zu first=%llu", err, cnt,
                 (unsigned long long)(cnt > 0u ? list[0].load_id : 0u));
        lvmps_diag_clear(&hd);
        err = lvmps_deps_host_unregister(host, 99999u, &hd);
        m5_check(&c, "host.unregister_unknown_rejected", err != LV_OK,
                 "err=%u detail=%s", err, hd.detail != NULL ? hd.detail : "");
    }

    lvmps_deps_host_destroy(host);
    m5_deps_close(&fx);
    return m5_finish(&c);
}
