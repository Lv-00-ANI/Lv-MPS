/* M10 WP-07 unit test: the 9 new kplug kernel plugin wrappers are real
 * shared objects loaded through the real dlopen loader. Each wrapper exports
 * its service ops/entry symbol; manifests match their real identity; unload
 * and reload produce real loader/Cell history and fresh ops resolution.
 */
#include "unit/m10_manifest_test_util.h"

#include <lvmps/bridge.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/store.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const uint32_t k_new_ids[] = {
    LV_INIT_EFFECTS,  LV_INIT_OUTBOX,       LV_INIT_FAULTS,
    LV_INIT_STORE,    LV_INIT_RECOVERY,     LV_INIT_ARTIFACT,
    LV_INIT_DIAG,     LV_INIT_BRIDGE,       LV_INIT_BRIDGE_PYTHON};

static void *resolve_symbol(m10m_env *e, uint64_t load_id, const char *symbol,
                            lv_err *out_err)
{
    void *sym = NULL;
    lv_err err = lvmps_plugin_loader_resolve(e->loader, load_id, symbol, &sym);
    if (out_err != NULL) {
        *out_err = err;
    }
    return err == LV_OK ? sym : NULL;
}

static const lv_effect_ops *resolve_effect(m10m_env *e, uint64_t load_id,
                                           lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_EFFECT_OPS_SYMBOL, out_err);
    const lv_effect_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_revocation_ops *resolve_revocation(m10m_env *e,
                                                   uint64_t load_id,
                                                   lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_REVOCATION_OPS_SYMBOL,
                               out_err);
    const lv_revocation_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_outbox_ops *resolve_outbox(m10m_env *e, uint64_t load_id,
                                           lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_OUTBOX_OPS_SYMBOL, out_err);
    const lv_outbox_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_faults_ops *resolve_faults(m10m_env *e, uint64_t load_id,
                                           lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_FAULTS_OPS_SYMBOL, out_err);
    const lv_faults_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_store_ops *resolve_store(m10m_env *e, uint64_t load_id,
                                         lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_STORE_OPS_SYMBOL, out_err);
    const lv_store_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_recovery_ops *resolve_recovery(m10m_env *e, uint64_t load_id,
                                               lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_RECOVERY_OPS_SYMBOL, out_err);
    const lv_recovery_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_artifact_ops *resolve_artifact(m10m_env *e, uint64_t load_id,
                                               lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, LVMPS_ARTIFACT_OPS_SYMBOL, out_err);
    const lv_artifact_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static const lv_bridge_ops *resolve_bridge_named(m10m_env *e, uint64_t load_id,
                                                 const char *symbol,
                                                 lv_err *out_err)
{
    void *sym = resolve_symbol(e, load_id, symbol, out_err);
    const lv_bridge_ops *(*fn)(void) = NULL;
    if (sym == NULL) {
        return NULL;
    }
    memcpy(&fn, &sym, sizeof(fn));
    return fn();
}

static int bridge_ops_ok(const lv_bridge_ops *ops, uint32_t language,
                         uint32_t path_class)
{
    return ops != NULL && ops->api_version == LVMPS_BRIDGE_API_VERSION &&
           ops->language == language && ops->path_class == path_class &&
           ops->bridge_id != NULL && ops->bridge_id[0] != '\0' &&
           ops->bridge_id_hash ==
               lvmps_fnv1a64(ops->bridge_id, strlen(ops->bridge_id)) &&
           ops->version == 1u && ops->init != NULL && ops->invoke != NULL &&
           ops->fini != NULL;
}

static void test_nine_wrappers(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    lv_kernel_plugin_manifest_check chk;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_plugin_load_record recs[9];
    lv_diag diag;
    lv_err err;
    uint32_t mcount = 0u;
    uint32_t ident_count = 0u;
    uint32_t i;
    uint32_t j;

    T_CHECK_EQ_INT(lvmps_kernel_plugin_manifest(&manifest, &mcount), LV_OK);
    T_CHECK_EQ_INT(m10m_env_init(&e, 32u), 0);
    if (e.loader == NULL || manifest == NULL) {
        return;
    }
    for (i = 0u; i < 9u; ++i) {
        const lv_kernel_plugin_manifest_entry *ent =
            m10m_manifest_find(manifest, mcount, k_new_ids[i]);
        lv_cell_info ci;
        lv_plugin_load_record got;

        T_CHECK(ent != NULL);
        if (ent == NULL) {
            continue;
        }
        memset(&recs[i], 0, sizeof(recs[i]));
        err = m10m_load_entry(&e, ent, &recs[i], &diag);
        T_CHECK_EQ_INT(err, LV_OK);
        if (err != LV_OK) {
            fprintf(stderr, "load %s failed: %s detail=%s\n", ent->plugin_id,
                    lvmps_err_name(err),
                    diag.detail != NULL ? diag.detail : "(null)");
            continue;
        }
        T_CHECK_EQ_INT(recs[i].state, LV_PLUGIN_ACTIVE);
        T_CHECK_EQ_INT(recs[i].plugin_version, ent->expected_version);
        T_CHECK_EQ_INT(recs[i].kind, LV_KPLUG_KIND_GENERIC);
        T_CHECK(recs[i].plugin_id != NULL &&
                strcmp(recs[i].plugin_id, ent->plugin_id) == 0);
        T_CHECK_EQ_INT(recs[i].plugin_id_hash, ent->plugin_id_hash);
        T_CHECK(recs[i].load_id != 0u);
        T_CHECK(lvmps_cell_id_valid(recs[i].cell));
        memset(&ci, 0, sizeof(ci));
        T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &recs[i].cell, &ci),
                       LV_OK);
        T_CHECK_EQ_INT(ci.state, LV_CELL_READY);
        memset(&got, 0, sizeof(got));
        T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, recs[i].load_id,
                                                &got),
                       LV_OK);
        T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
        T_CHECK_EQ_INT(got.cell.instance, recs[i].cell.instance);
        for (j = 0u; j < i; ++j) {
            if (recs[j].load_id == recs[i].load_id ||
                (lvmps_cell_id_valid(recs[j].cell) &&
                 recs[j].cell.realm == recs[i].cell.realm &&
                 recs[j].cell.instance == recs[i].cell.instance)) {
                ident_count += 1u;
            }
        }
    }
    T_CHECK_EQ_INT(ident_count, 0u);

    /* Each new wrapper exports its service ops through its own .so. */
    {
        const lv_effect_ops *eo = resolve_effect(&e, recs[0].load_id, &err);
        const lv_revocation_ops *ro =
            resolve_revocation(&e, recs[0].load_id, &err);
        T_CHECK(eo != NULL && eo->api_version == LVMPS_EFFECT_API_VERSION &&
                eo->struct_size == (uint32_t)sizeof(lv_effect_ops) &&
                eo->open != NULL && eo->close != NULL &&
                eo->apply_effect != NULL && eo->dispose != NULL &&
                eo->stats != NULL);
        T_CHECK(ro != NULL && ro->api_version == LVMPS_REVOCATION_API_VERSION &&
                ro->struct_size == (uint32_t)sizeof(lv_revocation_ops) &&
                ro->configure != NULL && ro->begin != NULL &&
                ro->run != NULL && ro->get != NULL);
    }
    {
        const lv_outbox_ops *oo = resolve_outbox(&e, recs[1].load_id, &err);
        T_CHECK(oo != NULL && oo->api_version == LVMPS_OUTBOX_API_VERSION &&
                oo->struct_size == (uint32_t)sizeof(lv_outbox_ops) &&
                oo->open != NULL && oo->close != NULL &&
                oo->register_adapter != NULL && oo->submit != NULL &&
                oo->persist != NULL && oo->arm != NULL && oo->send != NULL &&
                oo->query != NULL && oo->retry != NULL &&
                oo->compensate != NULL && oo->withdraw != NULL &&
                oo->backfill != NULL && oo->handover != NULL &&
                oo->export_pending != NULL && oo->get_record != NULL &&
                oo->list_records != NULL && oo->stats != NULL);
    }
    {
        const lv_faults_ops *fo = resolve_faults(&e, recs[2].load_id, &err);
        T_CHECK(fo != NULL && fo->api_version == LVMPS_FAULTS_API_VERSION &&
                fo->struct_size == (uint32_t)sizeof(lv_faults_ops) &&
                fo->open != NULL && fo->close != NULL && fo->emit != NULL &&
                fo->append_audit != NULL && fo->get_fact != NULL &&
                fo->find_fact != NULL && fo->count_facts != NULL &&
                fo->list_audit != NULL && fo->count_audit != NULL &&
                fo->default_action != NULL && fo->report_status != NULL &&
                fo->flush_reports != NULL && fo->ingest_minimal != NULL &&
                fo->stats != NULL);
    }
    {
        const lv_store_ops *so = resolve_store(&e, recs[3].load_id, &err);
        T_CHECK(so != NULL && so->api_version == LVMPS_STORE_API_VERSION &&
                so->struct_size == (uint32_t)sizeof(lv_store_ops) &&
                so->open != NULL && so->close != NULL && so->caps != NULL &&
                so->publish_object != NULL && so->read_object != NULL &&
                so->append_log != NULL && so->scan_log != NULL &&
                so->sync != NULL && so->put_binding != NULL &&
                so->get_binding != NULL);
    }
    {
        const lv_recovery_ops *rco =
            resolve_recovery(&e, recs[4].load_id, &err);
        T_CHECK(rco != NULL && rco->api_version == LVMPS_RECOVERY_API_VERSION &&
                rco->struct_size == (uint32_t)sizeof(lv_recovery_ops) &&
                rco->open != NULL && rco->close != NULL &&
                rco->run != NULL && rco->backfill != NULL &&
                rco->transfer != NULL && rco->list_pending != NULL &&
                rco->list_reconcile != NULL);
    }
    {
        const lv_artifact_ops *ao =
            resolve_artifact(&e, recs[5].load_id, &err);
        T_CHECK(ao != NULL && ao->api_version == LVMPS_ARTIFACT_API_VERSION &&
                ao->struct_size == (uint32_t)sizeof(lv_artifact_ops) &&
                ao->put != NULL && ao->verify != NULL && ao->locate != NULL &&
                ao->verify_image_artifacts != NULL &&
                ao->encode_release_manifest != NULL &&
                ao->verify_release != NULL &&
                ao->check_reproducible != NULL &&
                ao->publish_release != NULL);
    }
    {
        lv_err derr = LV_OK;
        void *dsym = resolve_symbol(&e, recs[6].load_id,
                                    "lvmps_effect_ops_v1", &derr);
        T_CHECK(dsym == NULL && derr == LV_E_OUT_OF_SCOPE);
    }
    {
        const lv_bridge_ops *bo =
            resolve_bridge_named(&e, recs[7].load_id, LVMPS_BRIDGE_SYMBOL,
                                 &err);
        const lv_bridge_ops *co =
            resolve_bridge_named(&e, recs[7].load_id,
                                 "lvmps_bridge_c_identity_v1", &err);
        T_CHECK(bridge_ops_ok(bo, (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON,
                              (uint32_t)LV_BRIDGE_SLOW));
        T_CHECK(bridge_ops_ok(co, (uint32_t)LV_BRIDGE_LANGUAGE_C,
                              (uint32_t)LV_BRIDGE_FAST));
    }
    {
        const lv_bridge_ops *py =
            resolve_bridge_named(&e, recs[8].load_id, LVMPS_BRIDGE_SYMBOL,
                                 &err);
        const lv_bridge_ops *svc =
            resolve_bridge_named(&e, recs[8].load_id,
                                 "lvmps_bridge_python_service_v1", &err);
        T_CHECK(bridge_ops_ok(py, (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON,
                              (uint32_t)LV_BRIDGE_SLOW));
        T_CHECK(svc == py);
    }

    /* The 9 new wrappers match the declared manifest identity/version/kind. */
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 9u);
    T_CHECK_EQ_INT(chk.matched, 9u);
    T_CHECK_EQ_INT(chk.missing, 13u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.mismatched, 0u);
    T_CHECK_EQ_INT(chk.unlisted, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);

    /* Real unload of kplug.faults: UNLOADED record, Cell destroyed. */
    err = lvmps_plugin_loader_unload(e.loader, recs[2].load_id, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    memset(snap, 0, sizeof(snap));
    {
        uint32_t n = 0u;
        T_CHECK_EQ_INT(lvmps_kernel_plugin_loaded_snapshot(e.loader, snap,
                                                           32u, &n, &diag),
                       LV_OK);
        T_CHECK_EQ_INT(n, 9u);
        for (i = 0u; i < n; ++i) {
            if (snap[i].load_id == recs[2].load_id) {
                lv_cell_info ci;
                T_CHECK_EQ_INT(snap[i].state, LV_PLUGIN_UNLOADED);
                memset(&ci, 0, sizeof(ci));
                T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &snap[i].cell,
                                                    &ci),
                               LV_OK);
                T_CHECK_EQ_INT(ci.state, LV_CELL_DESTROYED);
            }
        }
    }
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.matched, 8u);
    T_CHECK_EQ_INT(chk.missing, 13u);
    T_CHECK_EQ_INT(chk.not_active, 1u);
    T_CHECK_EQ_INT(chk.duplicate, 0u);

    /* Reload kplug.faults: fresh ACTIVE record + ops resolution, and the old
     * record remains observable as a duplicate manifest id. */
    {
        const lv_kernel_plugin_manifest_entry *fent =
            m10m_manifest_find(manifest, mcount, LV_INIT_FAULTS);
        lv_plugin_load_record newrec;
        const lv_faults_ops *fo;
        memset(&newrec, 0, sizeof(newrec));
        err = m10m_load_entry(&e, fent, &newrec, &diag);
        T_CHECK_EQ_INT(err, LV_OK);
        T_CHECK_EQ_INT(newrec.state, LV_PLUGIN_ACTIVE);
        T_CHECK(newrec.load_id > recs[2].load_id);
        fo = resolve_faults(&e, newrec.load_id, &err);
        T_CHECK(fo != NULL && fo->api_version == LVMPS_FAULTS_API_VERSION);
        recs[2] = newrec;
    }
    memset(&chk, 0, sizeof(chk));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(chk.manifest_ok, 0u);
    T_CHECK_EQ_INT(chk.loaded_count, 10u);
    T_CHECK_EQ_INT(chk.matched, 9u);
    T_CHECK_EQ_INT(chk.missing, 13u);
    T_CHECK_EQ_INT(chk.not_active, 0u);
    T_CHECK_EQ_INT(chk.duplicate, 1u);
    T_CHECK_EQ_INT(chk.first_error, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(chk.reason, LV_REASON_MISSING_COVERAGE);
    T_CHECK(chk.diag.detail != NULL &&
            strcmp(chk.diag.detail, "kplug.meta_loader") == 0);

    T_CHECK_EQ_INT(m10m_unload_all(&e), LV_OK);
    m10m_env_fini(&e);
}

int main(void)
{
    test_nine_wrappers();
    return t_finish("m10_kplug_wrappers_test");
}
