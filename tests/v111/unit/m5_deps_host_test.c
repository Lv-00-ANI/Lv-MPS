/* M5.A unit: plugin/dependencies.h user-extension host.
 *  - plain fixture loaded through the real meta loader (ACTIVE record, symbol
 *    resolution via lv_meta_loader_ext_ops.resolve_symbol), declarations mapped
 *    to deps edges, exposure publication bridge, rollback, unregister;
 *  - compensation fixture loaded directly (meta_loader currently rejects the
 *    OUTBOUND hook bit; documented integration gap): OK/ALREADY/PENDING/
 *    REFUSED/FAILED/VERIFY_FAIL/CB_ERROR flows, unavailable adapter, busy/
 *    reentrant rejection, invalid extension/no-OUTBOUND rejection.
 */
#include "unit/m5_deps_test_util.h"

#include "internal/deps/deps_plugin_host.h"
#include "kernel/protocol/meta_loader.h"
#include "../fixtures/m5_deps_ext_common.h"

#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

typedef struct direct_ctx {
    int active;
    void *dl;
    const lv_user_plugin_desc *base;
    const lv_dependencies_desc *ext;
    void *instance_state;
    uint64_t load_id;
    lv_cell_id cell;
    int bad_ext_api;
} direct_ctx;

typedef struct loaded_fixture {
    void *dl;
    const lv_user_plugin_desc *base;
    const lv_dependencies_desc *ext;
    void *instance_state;
} loaded_fixture;

static lv_err direct_resolve(void *vctx, uint64_t load_id,
                             lv_user_plugin_record *out_record,
                             const lv_user_plugin_desc **out_base,
                             const lv_dependencies_desc **out_ext,
                             void **out_instance_state, lv_diag *diag)
{
    direct_ctx *dc = (direct_ctx *)vctx;
    static lv_dependencies_desc bad;
    (void)diag;
    if (dc == NULL || load_id != dc->load_id) {
        return LV_E_STALE_HANDLE;
    }
    memset(out_record, 0, sizeof(*out_record));
    out_record->struct_size = (uint32_t)sizeof(*out_record);
    out_record->hooks = dc->base->hooks;
    out_record->state = dc->active != 0 ? (uint32_t)LV_PLUGIN_ACTIVE
                                        : (uint32_t)LV_PLUGIN_UNLOADED;
    out_record->load_id = load_id;
    out_record->cell = dc->cell;
    out_record->plugin_id = dc->base->plugin_id;
    out_record->plugin_id_hash = dc->base->plugin_id_hash;
    out_record->plugin_version = dc->base->version;
    *out_base = dc->base;
    if (dc->bad_ext_api != 0 && dc->ext != NULL) {
        bad = *dc->ext;
        bad.api_version = 99u;
        *out_ext = &bad;
    } else {
        *out_ext = dc->ext;
    }
    *out_instance_state = dc->instance_state;
    return LV_OK;
}

static int load_direct(const char *name, lv_cell_id cell, direct_ctx *dc,
                       loaded_fixture *lf)
{
    char path[512];
    void *sym;
    lv_user_plugin_env uenv;
    lv_err err;
    memset(lf, 0, sizeof(*lf));
    memset(dc, 0, sizeof(*dc));
    (void)snprintf(path, sizeof(path), "%s/%s", m5_fixture_dir(), name);
    lf->dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (lf->dl == NULL) {
        printf("dlopen %s failed: %s\n", path, dlerror());
        return 0;
    }
    sym = dlsym(lf->dl, LVMPS_USER_PLUGIN_SYMBOL);
    if (sym == NULL) {
        return 0;
    }
    {
        lv_user_plugin_entry_fn entry = NULL;
        memcpy(&entry, &sym, sizeof(entry));
        lf->base = entry();
    }
    sym = dlsym(lf->dl, LVMPS_DEPENDENCY_PLUGIN_SYMBOL);
    if (sym != NULL) {
        lv_dependencies_entry_fn entry = NULL;
        memcpy(&entry, &sym, sizeof(entry));
        lf->ext = entry();
    }
    memset(&uenv, 0, sizeof(uenv));
    uenv.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    uenv.struct_size = (uint32_t)sizeof(uenv);
    uenv.cell = cell;
    uenv.plugin_id = lf->base->plugin_id;
    uenv.plugin_id_hash = lf->base->plugin_id_hash;
    uenv.plugin_version = lf->base->version;
    err = lf->base->init(&uenv, &lf->instance_state);
    if (err != LV_OK) {
        return 0;
    }
    dc->active = 1;
    dc->dl = lf->dl;
    dc->base = lf->base;
    dc->ext = lf->ext;
    dc->instance_state = lf->instance_state;
    dc->cell = cell;
    dc->load_id = 42u;
    return 1;
}

static void unload_direct(direct_ctx *dc, loaded_fixture *lf)
{
    if (lf->base != NULL && lf->base->fini != NULL) {
        (void)lf->base->fini(lf->instance_state);
    }
    if (lf->dl != NULL) {
        (void)dlclose(lf->dl);
    }
    memset(dc, 0, sizeof(*dc));
    memset(lf, 0, sizeof(*lf));
}

static void fill_request(lv_compensation_request *req)
{
    static const uint8_t target[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static const uint8_t idem[8] = {8, 7, 6, 5, 4, 3, 2, 1};
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->contribution_ref = 0x101u;
    req->effect_domain_ref = 0x202u;
    req->owner = (lv_cell_id){1u, 2u, 3u};
    req->domain_owner = (lv_cell_id){1u, 2u, 5u};
    req->auth_version = 3u;
    req->target.ptr = target;
    req->target.len = sizeof(target);
    req->target_codec = 1u;
    req->idempotency_key.ptr = idem;
    req->idempotency_key.len = sizeof(idem);
    req->idempotency_codec = 1u;
    req->budget_steps = 10u;
}

typedef struct block_thread {
    lv_deps_host *host;
    uint64_t load_id;
    const lv_compensation_request *req;
    lv_compensation_result res;
    lv_diag diag;
    lv_err err;
} block_thread;

static void *block_worker(void *arg)
{
    block_thread *bt = (block_thread *)arg;
    lvmps_diag_clear(&bt->diag);
    memset(&bt->res, 0, sizeof(bt->res));
    bt->res.struct_size = (uint32_t)sizeof(bt->res);
    bt->err = lvmps_deps_host_compensate(bt->host, bt->load_id, bt->req,
                                         &bt->res, &bt->diag);
    return NULL;
}

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_kernel_plugin_env menv;
    void *meta_state = NULL;
    const lv_meta_loader_ops *meta_ops;
    const lv_meta_loader_ext_ops *meta_ext;
    lv_deps_meta_resolver mr;
    lv_deps_host_config hcfg;
    lv_deps_host *host = NULL;
    lv_user_plugin_load lspec;
    lv_user_plugin_record urec;
    lv_cell_id root;
    lv_deps_host_plugin_info pinfo;
    lv_dep_plugin_decl decls[4];
    lv_service_exposure expo[2];
    lv_deps_exposure_binding eb;
    lv_dep_provider_publication pub, gotp;
    lv_dep_edge edges[8];
    lv_dep_edge pre, pre_out;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_err err;
    size_t n = 0u;
    char path[512];

    if (m5_env_alloc(&e, 1) != LV_OK) {
        printf("FAIL env\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &root) != LV_OK) {
        printf("FAIL root cell\n");
        return 2;
    }
    memset(&menv, 0, sizeof(menv));
    menv.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    menv.struct_size = (uint32_t)sizeof(menv);
    menv.arena = e.arena;
    menv.handles = e.handles;
    menv.cells = e.cells;
    menv.gate = e.gate;
    menv.faults = e.faults;
    menv.mechanisms = &e.mech;
    menv.plugin_id = "kplug.meta_loader";
    menv.plugin_id_hash =
        lvmps_fnv1a64("kplug.meta_loader", strlen("kplug.meta_loader"));
    menv.plugin_version = 1u;
    err = lvmps_meta_loader_service_init(&menv, &meta_state);
    m5_check(&r, "meta_loader_init", err == LV_OK, "err=%u", err);
    if (err != LV_OK) {
        return 2;
    }
    meta_ops = lvmps_meta_loader_service_ops(meta_state);
    meta_ext = lvmps_meta_loader_service_ext_ops(meta_state);
    /* shared deps service on the same arena/cells */
    {
        lv_deps_config dcfg;
        err = lvmps_deps_service_create(&menv, &e.svc, &e.ops);
        m5_check(&r, "deps_service_create", err == LV_OK, "err=%u", err);
        memset(&dcfg, 0, sizeof(dcfg));
        dcfg.struct_size = (uint32_t)sizeof(dcfg);
        dcfg.arena = e.arena;
        dcfg.cells = e.cells;
        dcfg.faults = e.faults;
        err = e.ops->configure(e.ops->ctx, &dcfg, &e.diag);
        m5_check(&r, "deps_configure", err == LV_OK, "err=%u", err);
        e.started = 1;
    }
    /* load the plain (BUSINESS-only) fixture through the real meta loader */
    (void)snprintf(path, sizeof(path), "%s/m5_deps_ext_plain.so",
                   m5_fixture_dir());
    memset(&lspec, 0, sizeof(lspec));
    lspec.struct_size = (uint32_t)sizeof(lspec);
    lspec.path = path;
    lspec.expected_id = "user.m5.plain";
    lspec.expected_id_hash =
        lvmps_fnv1a64("user.m5.plain", strlen("user.m5.plain"));
    lspec.expected_version = 1u;
    lspec.parent = root;
    lspec.max_inflight = 4u;
    lspec.quota_units = 100u;
    memset(&urec, 0, sizeof(urec));
    urec.struct_size = (uint32_t)sizeof(urec);
    err = meta_ops->load_user(meta_ops->ctx, &lspec, &urec, &e.diag);
    m5_check(&r, "meta_load_plain",
             err == LV_OK && urec.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                 urec.plugin_id != NULL &&
                 strcmp(urec.plugin_id, "user.m5.plain") == 0,
             "err=%u state=%u detail=%s", err, urec.state, m5_detail(&e));
    memset(&mr, 0, sizeof(mr));
    mr.ops = meta_ops;
    mr.ext = meta_ext;
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.resolve = lvmps_deps_host_meta_resolver;
    hcfg.resolve_ctx = &mr;
    hcfg.deps = e.ops;
    hcfg.deps_ctx = e.ops->ctx;
    err = lvmps_deps_host_create(&hcfg, &host, &e.diag);
    m5_check(&r, "host_create", err == LV_OK && host != NULL, "err=%u detail=%s",
             err, m5_detail(&e));
    err = lvmps_deps_host_register(host, urec.load_id, &e.diag);
    m5_check(&r, "host_register_plain", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = lvmps_deps_host_get_plugin(host, urec.load_id, &pinfo, &e.diag);
    m5_check(&r, "host_plugin_info",
             err == LV_OK && m5_cell_eq(pinfo.cell, urec.cell) &&
                 pinfo.dependency_decl_count == 2u &&
                 pinfo.service_exposure_count == 1u &&
                 pinfo.mapped_edge_count == 2u &&
                 pinfo.has_compensation == 0u &&
                 strcmp(pinfo.plugin_id, "user.m5.plain") == 0,
             "err=%u decls=%u expo=%u mapped=%u comp=%u detail=%s", err,
             pinfo.dependency_decl_count, pinfo.service_exposure_count,
             pinfo.mapped_edge_count, pinfo.has_compensation, m5_detail(&e));
    err = lvmps_deps_host_list_declarations(host, urec.load_id, decls, 4u,
                                            &n, &e.diag);
    m5_check(&r, "host_list_declarations",
             err == LV_OK && n == 2u &&
                 strcmp(decls[0].service_key, "m5.svc.a") == 0 &&
                 decls[0].flags == (uint32_t)LV_DEP_PLUGIN_DECL_REQUIRED &&
                 decls[0].required_capability_count == 1u &&
                 strcmp(decls[0].required_capabilities[0], "read") == 0 &&
                 decls[0].constraint_ref == UINT64_C(0x2222) &&
                 strcmp(decls[1].service_key, "m5.svc.b") == 0 &&
                 decls[1].flags == 0u,
             "err=%u n=%zu detail=%s", err, n, m5_detail(&e));
    err = lvmps_deps_host_list_exposures(host, urec.load_id, expo, 2u, &n,
                                         &e.diag);
    m5_check(&r, "host_list_exposures",
             err == LV_OK && n == 1u &&
                 strcmp(expo[0].service_key, "m5.exposed") == 0 &&
                 expo[0].provider_kind ==
                     (uint32_t)LV_DEP_PLUGIN_PROVIDER_DIRECT &&
                 expo[0].capability_count == 1u,
             "err=%u n=%zu detail=%s", err, n, m5_detail(&e));
    err = e.ops->candidate_index(e.ops->ctx, M5_EXT_REALM, NULL, edges, 8u,
                                 &n, &e.diag);
    m5_check(&r, "host_declarations_mapped_to_edges",
             err == LV_OK && n == 2u &&
                 m5_cell_eq(edges[0].consumer, urec.cell) &&
                 edges[0].flags == (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED &&
                 strcmp(edges[0].role, "client") == 0 &&
                 strcmp(edges[0].service_key, "m5.svc.a") == 0 &&
                 edges[0].protocol.content_hash == UINT64_C(0x1111) &&
                 edges[0].constraint_ref == UINT64_C(0x2222),
             "err=%u n=%zu detail=%s", err, n, m5_detail(&e));
    /* exposure -> publication bridge (authoritative provider_gen supplied) */
    memset(&eb, 0, sizeof(eb));
    eb.struct_size = (uint32_t)sizeof(eb);
    eb.provider_gen = 7u;
    eb.slot_id = 1u;
    eb.slot_epoch = 1u;
    memset(&pub, 0, sizeof(pub));
    pub.struct_size = (uint32_t)sizeof(pub);
    err = lvmps_deps_host_exposure_publication(host, urec.load_id, 0u, &eb,
                                               &pub, &e.diag);
    m5_check(&r, "exposure_publication_built",
             err == LV_OK && m5_cell_eq(pub.provider, urec.cell) &&
                 pub.provider_gen == 7u &&
                 strcmp(pub.service_key, "m5.exposed") == 0 &&
                 pub.capability_count == 1u &&
                 strcmp(pub.capabilities[0], "serve") == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    memset(&gotp, 0, sizeof(gotp));
    gotp.struct_size = (uint32_t)sizeof(gotp);
    err = e.ops->announce_provider(e.ops->ctx, &pub, &gotp, &e.diag);
    m5_check(&r, "exposure_publication_announced",
             err == LV_OK && gotp.provider_gen == 7u, "err=%u detail=%s", err,
             m5_detail(&e));
    err = m5_refresh_all(&e, &rr);
    m5_check(&r, "host_plugin_view_built", err == LV_OK, "err=%u", err);
    err = m5_get_view(&e, urec.cell, &vi);
    m5_check(&r, "host_plugin_view_unsatisfied_by_decls",
             err == LV_OK && vi.declared_edges == 2u &&
                 vi.desired_count == 2u &&
                 vi.desired_status == (uint32_t)LV_VIEW_STATUS_UNSATISFIED,
             "err=%u decl=%u dc=%u ds=%u", err, vi.declared_edges,
             vi.desired_count, vi.desired_status);
    /* no compensation adapter on the plain plugin -> fail closed */
    {
        lv_compensation_request req;
        lv_compensation_result cres;
        fill_request(&req);
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, urec.load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "plain_compensation_unavailable",
                 err == LV_E_NOT_READY &&
                     cres.outcome ==
                         (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN &&
                     cres.state == (uint32_t)LV_COMPENSATION_STATE_UNKNOWN &&
                     e.diag.detail != NULL &&
                     strcmp(e.diag.detail,
                            LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE) == 0,
                 "err=%u outcome=%u detail=%s", err, cres.outcome,
                 m5_detail(&e));
    }
    err = lvmps_deps_host_unregister(host, urec.load_id, &e.diag);
    m5_check(&r, "host_unregister", err == LV_OK, "err=%u detail=%s", err,
             m5_detail(&e));
    err = e.ops->candidate_index(e.ops->ctx, M5_EXT_REALM, NULL, edges, 8u,
                                 &n, &e.diag);
    m5_check(&r, "unregister_withdraws_edges", err == LV_OK && n == 0u,
             "err=%u n=%zu detail=%s", err, n, m5_detail(&e));
    err = lvmps_deps_host_get_plugin(host, urec.load_id, &pinfo, &e.diag);
    m5_check(&r, "unregister_removes_plugin",
             err == LV_E_STALE_HANDLE && e.diag.detail != NULL &&
                 strcmp(e.diag.detail, LVMPS_DEPS_HOST_DETAIL_UNKNOWN) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    /* rollback: pre-declare a conflicting edge for the plugin cell on key b;
     * registration maps key a then fails on key b and must withdraw key a. */
    m5_fill_edge(&pre, urec.cell, M5_EXT_REALM, "m5.svc.b", "m5.proto",
                 UINT64_C(0x2222), 0u);
    err = m5_declare(&e, &pre, &pre_out);
    m5_check(&r, "predeclare_conflict_edge", err == LV_OK, "err=%u detail=%s",
             err, m5_detail(&e));
    err = lvmps_deps_host_register(host, urec.load_id, &e.diag);
    m5_check(&r, "register_conflict_fails",
             err == LV_E_TYPE_MISMATCH && e.diag.detail != NULL &&
                 strcmp(e.diag.detail, LVMPS_DEP_DETAIL_EDGE_DUPLICATE) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = e.ops->candidate_index(e.ops->ctx, M5_EXT_REALM, "m5.svc.a", edges,
                                 8u, &n, &e.diag);
    m5_check(&r, "failed_register_rolls_back_edges",
             err == LV_OK && n == 0u, "err=%u n=%zu", err, n);
    err = e.ops->candidate_index(e.ops->ctx, M5_EXT_REALM, "m5.svc.b", edges,
                                 8u, &n, &e.diag);
    m5_check(&r, "predeclared_edge_still_only_one", err == LV_OK && n == 1u,
             "err=%u n=%zu", err, n);
    (void)m5_withdraw_edge(&e, pre_out.edge_id, 1u, NULL, NULL);
    err = lvmps_deps_host_unregister(host, urec.load_id, &e.diag);
    m5_check(&r, "unregister_unknown_after_failed_register",
             err == LV_E_STALE_HANDLE, "err=%u", err);
    lvmps_deps_host_destroy(host);
    host = NULL;
    (void)meta_ops->unload_user(meta_ops->ctx, urec.load_id, &e.diag);
    (void)lvmps_meta_loader_service_fini(meta_state);

    /* ---------- compensation fixture (direct load, ACTIVE adapter) ---------- */
    {
        lv_cell_id fake_cell = {1u, 100u, 1u};
        direct_ctx dc;
        loaded_fixture lf;
        lv_compensation_request req;
        lv_compensation_result cres;
        lv_compensation_query_result qres;
        lv_compensation_verify_result vres;
        int (*set_mode)(int) = NULL;
        void (*set_delay)(unsigned) = NULL;
        void (*get_counts)(unsigned long long *, unsigned long long *,
                           unsigned long long *) = NULL;
        void *sym;
        uint64_t last_load_id;

        m5_check(&r, "comp_fixture_loaded",
                 load_direct("m5_deps_ext_comp.so", fake_cell, &dc, &lf) != 0,
                 "cannot load comp fixture");
        if (lf.dl == NULL) {
            m5_stop(&e);
            return m5_finish(&r, "m5_deps_host");
        }
        sym = dlsym(lf.dl, "m5_ext_set_mode");
        if (sym != NULL) {
            memcpy(&set_mode, &sym, sizeof(set_mode));
        }
        sym = dlsym(lf.dl, "m5_ext_set_delay_ms");
        if (sym != NULL) {
            memcpy(&set_delay, &sym, sizeof(set_delay));
        }
        sym = dlsym(lf.dl, "m5_ext_get_counts");
        if (sym != NULL) {
            memcpy(&get_counts, &sym, sizeof(get_counts));
        }
        m5_check(&r, "comp_fixture_exports",
                 set_mode != NULL && set_delay != NULL && get_counts != NULL,
                 "missing fixture control symbols");
        memset(&hcfg, 0, sizeof(hcfg));
        hcfg.struct_size = (uint32_t)sizeof(hcfg);
        hcfg.resolve = direct_resolve;
        hcfg.resolve_ctx = &dc;
        err = lvmps_deps_host_create(&hcfg, &host, &e.diag);
        m5_check(&r, "comp_host_create", err == LV_OK, "err=%u detail=%s",
                 err, m5_detail(&e));
        /* invalid extension API version is rejected fail-closed */
        dc.bad_ext_api = 1;
        err = lvmps_deps_host_register(host, dc.load_id, &e.diag);
        m5_check(&r, "bad_extension_api_rejected",
                 err == LV_E_TYPE_MISMATCH && e.diag.detail != NULL &&
                     strcmp(e.diag.detail,
                            LVMPS_DEPS_HOST_DETAIL_EXT_ABI) == 0,
                 "err=%u detail=%s", err, m5_detail(&e));
        dc.bad_ext_api = 0;
        /* inactive record rejected */
        dc.active = 0;
        err = lvmps_deps_host_register(host, dc.load_id, &e.diag);
        m5_check(&r, "inactive_plugin_rejected",
                 err == LV_E_NOT_READY && e.diag.detail != NULL &&
                     strcmp(e.diag.detail,
                            LVMPS_DEPS_HOST_DETAIL_NOT_ACTIVE) == 0,
                 "err=%u detail=%s", err, m5_detail(&e));
        dc.active = 1;
        err = lvmps_deps_host_register(host, dc.load_id, &e.diag);
        m5_check(&r, "comp_host_register", err == LV_OK, "err=%u detail=%s",
                 err, m5_detail(&e));
        last_load_id = dc.load_id;
        fill_request(&req);
        /* OK -> COMPENSATED with evidence + verify */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_OK);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_ok",
                 err == LV_OK &&
                     cres.outcome ==
                         (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED &&
                     cres.state ==
                         (uint32_t)LV_COMPENSATION_STATE_COMPENSATED &&
                     cres.status == LV_OK && cres.evidence.kind != 0u &&
                     cres.evidence.len > 0u,
                 "err=%u outcome=%u state=%u status=%u detail=%s", err,
                 cres.outcome, cres.state, cres.status, m5_detail(&e));
        /* query + verify direct */
        memset(&qres, 0, sizeof(qres));
        qres.struct_size = (uint32_t)sizeof(qres);
        err = lvmps_deps_host_query_compensation(host, last_load_id, &req,
                                                 &qres, &e.diag);
        m5_check(&r, "query_compensation_ok",
                 err == LV_OK && qres.state ==
                                     (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED,
                 "err=%u state=%u detail=%s", err, qres.state,
                 m5_detail(&e));
        memset(&vres, 0, sizeof(vres));
        vres.struct_size = (uint32_t)sizeof(vres);
        err = lvmps_deps_host_verify_compensation(host, last_load_id, &req,
                                                  &vres, &e.diag);
        m5_check(&r, "verify_compensation_ok",
                 err == LV_OK && vres.verified == 1u &&
                     vres.state ==
                         (uint32_t)LV_COMPENSATION_STATE_COMPENSATED,
                 "err=%u verified=%u detail=%s", err, vres.verified,
                 m5_detail(&e));
        /* ALREADY via query */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_ALREADY);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_already_via_query",
                 err == LV_OK &&
                     cres.outcome == (uint32_t)
                         LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED &&
                     cres.state ==
                         (uint32_t)LV_COMPENSATION_STATE_COMPENSATED &&
                     cres.observed_version == 5u &&
                     cres.evidence.kind != 0u,
                 "err=%u outcome=%u state=%u obs=%llu", err, cres.outcome,
                 cres.state,
                 (unsigned long long)cres.observed_version);
        /* REFUSED and FAILED pass through as residual outcomes */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_REFUSED);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_refused_passthrough",
                 err == LV_OK &&
                     cres.outcome ==
                         (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED &&
                     cres.state == (uint32_t)LV_COMPENSATION_STATE_APPLIED,
                 "err=%u outcome=%u state=%u detail=%s", err, cres.outcome,
                 cres.state, m5_detail(&e));
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_FAILED);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_failed_passthrough",
                 err == LV_OK &&
                     cres.outcome ==
                         (uint32_t)LV_COMPENSATION_OUTCOME_FAILED &&
                     cres.state == (uint32_t)LV_COMPENSATION_STATE_PARTIAL,
                 "err=%u outcome=%u state=%u", err, cres.outcome,
                 cres.state);
        /* PENDING: retries are bounded; pending is never completion */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_PENDING);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        {
            unsigned long long qc = 0u, cc = 0u, vc = 0u;
            if (get_counts != NULL) {
                get_counts(&qc, &cc, &vc);
            }
            m5_check(&r, "compensate_pending_not_complete",
                     cres.outcome ==
                             (uint32_t)LV_COMPENSATION_OUTCOME_PENDING &&
                         cres.state ==
                             (uint32_t)LV_COMPENSATION_STATE_PENDING &&
                         err != LV_OK,
                     "err=%u outcome=%u state=%u detail=%s", err,
                     cres.outcome, cres.state, m5_detail(&e));
        }
        /* VERIFY_FAIL: claimed COMPENSATED is not accepted without verify */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_VERIFY_FAIL);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_verify_fail_not_compensated",
                 err != LV_OK &&
                     cres.outcome != (uint32_t)
                         LV_COMPENSATION_OUTCOME_COMPENSATED &&
                     cres.outcome != (uint32_t)
                         LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED,
                 "err=%u outcome=%u state=%u detail=%s", err, cres.outcome,
                 cres.state, m5_detail(&e));
        /* CB_ERROR: non-OK callback status never implies compensated */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_CB_ERROR);
        }
        memset(&cres, 0, sizeof(cres));
        cres.struct_size = (uint32_t)sizeof(cres);
        err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres,
                                         &e.diag);
        m5_check(&r, "compensate_callback_error_not_compensated",
                 err != LV_OK &&
                     cres.outcome != (uint32_t)
                         LV_COMPENSATION_OUTCOME_COMPENSATED &&
                     cres.outcome != (uint32_t)
                         LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED,
                 "err=%u outcome=%u state=%u detail=%s", err, cres.outcome,
                 cres.state, m5_detail(&e));
        /* busy/reentrant rejection and unregister-while-busy */
        if (set_mode != NULL) {
            set_mode((int)M5_EXT_MODE_BLOCK);
        }
        if (set_delay != NULL) {
            set_delay(300u);
        }
        {
            block_thread bt;
            pthread_t tid;
            lv_compensation_result cres2;
            struct timespec ts = {0, 50000000L};
            memset(&bt, 0, sizeof(bt));
            bt.host = host;
            bt.load_id = last_load_id;
            bt.req = &req;
            m5_check(&r, "block_thread_start",
                     pthread_create(&tid, NULL, block_worker, &bt) == 0,
                     "pthread_create");
            (void)nanosleep(&ts, NULL);
            memset(&cres2, 0, sizeof(cres2));
            cres2.struct_size = (uint32_t)sizeof(cres2);
            err = lvmps_deps_host_compensate(host, last_load_id, &req, &cres2,
                                             &e.diag);
            m5_check(&r, "reentrant_compensation_rejected",
                     err == LV_E_NOT_READY && e.diag.detail != NULL &&
                         strcmp(e.diag.detail,
                                LVMPS_DEPS_HOST_DETAIL_REENTRANT) == 0 &&
                         cres2.outcome ==
                             (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN,
                     "err=%u detail=%s", err, m5_detail(&e));
            err = lvmps_deps_host_unregister(host, last_load_id, &e.diag);
            m5_check(&r, "unregister_while_busy_rejected",
                     err == LV_E_DRAINING && e.diag.detail != NULL &&
                         strcmp(e.diag.detail,
                                LVMPS_DEPS_HOST_DETAIL_BUSY) == 0,
                     "err=%u detail=%s", err, m5_detail(&e));
            (void)pthread_join(tid, NULL);
            m5_check(&r, "blocked_compensation_completes",
                     bt.err == LV_OK &&
                         bt.res.outcome == (uint32_t)
                             LV_COMPENSATION_OUTCOME_COMPENSATED,
                     "err=%u outcome=%u detail=%s", bt.err, bt.res.outcome,
                     bt.diag.detail ? bt.diag.detail : "-");
        }
        {
            lv_deps_host_stats hst;
            memset(&hst, 0, sizeof(hst));
            err = lvmps_deps_host_stats(host, &hst, &e.diag);
            m5_check(&r, "host_stats",
                     err == LV_OK && hst.registrations == 1u &&
                         hst.registration_rejects >= 2u &&
                         hst.compensation_calls >= 4u &&
                         hst.compensation_compensated >= 2u &&
                         hst.compensation_pending >= 1u &&
                         hst.reentrant_rejects >= 1u &&
                         hst.verify_calls >= 1u,
                     "err=%u reg=%llu rej=%llu calls=%llu comp=%llu pend=%llu reent=%llu",
                     err, (unsigned long long)hst.registrations,
                     (unsigned long long)hst.registration_rejects,
                     (unsigned long long)hst.compensation_calls,
                     (unsigned long long)hst.compensation_compensated,
                     (unsigned long long)hst.compensation_pending,
                     (unsigned long long)hst.reentrant_rejects);
        }
        if (set_delay != NULL) {
            set_delay(0u);
        }
        err = lvmps_deps_host_unregister(host, last_load_id, &e.diag);
        m5_check(&r, "comp_host_unregister", err == LV_OK, "err=%u detail=%s",
                 err, m5_detail(&e));
        unload_direct(&dc, &lf);
        lvmps_deps_host_destroy(host);
        host = NULL;
    }
    /* no-OUTBOUND plugin with compensation must be rejected */
    {
        lv_cell_id fake_cell = {1u, 101u, 1u};
        direct_ctx dc;
        loaded_fixture lf;
        m5_check(&r, "noout_fixture_loaded",
                 load_direct("m5_deps_ext_noout.so", fake_cell, &dc, &lf) != 0,
                 "cannot load noout fixture");
        if (lf.dl != NULL) {
            memset(&hcfg, 0, sizeof(hcfg));
            hcfg.struct_size = (uint32_t)sizeof(hcfg);
            hcfg.resolve = direct_resolve;
            hcfg.resolve_ctx = &dc;
            err = lvmps_deps_host_create(&hcfg, &host, &e.diag);
            m5_check(&r, "noout_host_create", err == LV_OK, "err=%u", err);
            err = lvmps_deps_host_register(host, dc.load_id, &e.diag);
            m5_check(&r, "noout_register_rejected",
                     err == LV_E_OUT_OF_SCOPE && e.diag.detail != NULL &&
                         strcmp(e.diag.detail,
                                LVMPS_DEPS_HOST_DETAIL_OUTBOUND_MISSING) == 0,
                     "err=%u detail=%s", err, m5_detail(&e));
            err = lvmps_deps_host_get_plugin(host, dc.load_id, &pinfo,
                                             &e.diag);
            m5_check(&r, "noout_nothing_registered",
                     err == LV_E_STALE_HANDLE, "err=%u", err);
            lvmps_deps_host_destroy(host);
            host = NULL;
            unload_direct(&dc, &lf);
        }
    }
    m5_stop(&e);
    return m5_finish(&r, "m5_deps_host");
}
