/* M10 WP-08 assembly stage-8 real verification tests (implementation side). */
#include "unit/m10_assembly_test_util.h"

static int g_pass;
static int g_fail;
#define OK(cond, ...) \
    do { \
        if (cond) { \
            g_pass += 1; \
        } else { \
            g_fail += 1; \
            (void)printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)printf(__VA_ARGS__); \
            (void)printf("\n"); \
        } \
    } while (0)

static lv_err begin_bundle(m10a_env *e, m10a_bundle *b, uint64_t *out_id) {
    lv_assembly_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = e->as->begin(e->as->ctx, &b->req, &info, &e->diag);
    if (err == LV_OK && out_id != NULL) {
        *out_id = info.assembly_id;
    }
    return err;
}

static int run_stage8_ok(m10a_env *e, m10a_bundle *b, uint64_t *out_id) {
    lv_assembly_stage_record sr;
    lv_err err;
    err = begin_bundle(e, b, out_id);
    if (err != LV_OK) {
        (void)printf("begin failed err=%u detail=%s\n", err,
                     e->diag.detail != NULL ? e->diag.detail : "-");
        return 0;
    }
    err = m10a_advance_all(e, *out_id, 7u, &sr);
    if (err != LV_OK) {
        (void)printf("advance to 7 failed err=%u detail=%s loc=%s\n", err,
                     sr.diag.detail != NULL ? sr.diag.detail : "-",
                     sr.diag.location != NULL ? sr.diag.location : "-");
        return 0;
    }
    return 1;
}

static int install_old_version(m10a_env *e, lv_cell_id cell,
                               uint64_t auth_version, lv_allow_binding *outb,
                               lv_gate_versions *outv) {
    lv_allow_entry ent;
    lv_allow_view_spec view;
    lv_allow_view_info vi;
    lv_allow_binding ab;
    lv_gate_versions gv;
    memset(&ent, 0, sizeof(ent));
    ent.effect_kind = LVMPS_ALLOW_ANY;
    memset(&view, 0, sizeof(view));
    view.struct_size = (uint32_t)sizeof(view);
    view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    view.entry_count = 1u;
    view.entry_size = (uint32_t)sizeof(lv_allow_entry);
    view.entries = &ent;
    memset(&vi, 0, sizeof(vi));
    vi.struct_size = (uint32_t)sizeof(vi);
    if (e->cops->compile(e->cops->ctx, &view, &vi, NULL) != LV_OK) {
        return 0;
    }
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    if (e->cops->install(e->cops->ctx, &cell, vi.view_id, vi.view_version,
                         &ab, NULL) != LV_OK) {
        return 0;
    }
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = ab.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 0u;
    gv.auth_version = auth_version;
    gv.constraint_version = ab.constraint_version;
    gv.disposal_version = 0u;
    if (lvmps_gate_set_versions(e->ty.gate, &cell, &gv, NULL) != LV_OK) {
        return 0;
    }
    if (outb != NULL) {
        *outb = ab;
    }
    if (outv != NULL) {
        *outv = gv;
    }
    return 1;
}

static void test_positive_default(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_assembly_info info;
    lv_gate_versions gv;
    lv_allow_binding ab;
    lv_type_pin pin;
    lv_err err;
    uint64_t id = 0u;
    uint64_t dh_hash = 0u;

    if (!m10a_start(&e, 1)) {
        OK(0, "setup failed");
        return;
    }
    OK(m10a_pin_memory(&e, &pin) == LV_OK, "memory pin");
    OK(m10a_store_add(&e, e.prov0, 1u,
                      (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT, 0, 0, 0,
                      &dh_hash) != 0, "disposal binding insert");
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;
    b.adm[0].disposal_version = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = e.as->verify_admission(e.as->ctx, &b.adm[0], &rep, NULL);
    OK(err == LV_OK && rep.all_ready == 1u,
       "verify_admission ready err=%u all=%u first=%u/%u", err,
       rep.all_ready, rep.first_status, rep.first_reason);
    OK(rep.auth_version == e.auth_prov0 && rep.auth_version != 0u,
       "observed real auth version %llu vs %llu",
       (unsigned long long)rep.auth_version,
       (unsigned long long)e.auth_prov0);
    OK(rep.type_version == pin.type_version &&
       rep.type_version == rep.items[0].observed_version,
       "type version observed");
    OK(rep.disposal_version == 1u && rep.items[2].state ==
       (uint32_t)LV_ASSEMBLY_VERIFY_READY,
       "disposal ready");
    OK(rep.items[1].flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING,
       "auth default flag");
    OK((rep.items[2].flags & ((uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
                              (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT)) ==
           ((uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING |
            (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT),
       "disposal default/fallback flags %u", rep.items[2].flags);
    OK(rep.items[3].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
       rep.mode == (uint32_t)LV_MODE_RESTRICTED, "mode ready");
    OK(rep.constraint_version != 0u &&
       rep.items[4].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY,
       "constraint ready version=%llu",
       (unsigned long long)rep.constraint_version);
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    OK(e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) != LV_OK,
       "verify_admission must not install a view");
    OK(run_stage8_ok(&e, &b, &id), "begin + advance to 7");
    err = m10a_advance_all(&e, id, 8u, &sr);
    OK(err == LV_OK && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED,
       "stage 8 ready err=%u outcome=%u detail=%s", err, sr.outcome,
       sr.diag.detail != NULL ? sr.diag.detail : "-");
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL);
    OK(err == LV_OK && rep.all_ready == 1u &&
       rep.first_failed_dimension == 0u,
       "stored report ready err=%u all=%u", err, rep.all_ready);
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    memset(&gv, 0, sizeof(gv));
    OK(e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) == LV_OK &&
       lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) == LV_OK,
       "installed binding + gate tuple");
    OK(gv.view_epoch == ab.view_epoch &&
       gv.constraint_version == ab.constraint_version &&
       gv.constraint_version == rep.constraint_version &&
       gv.view_epoch == rep.view_epoch,
       "constraint tuple/report match gv.ve=%llu b.ve=%llu",
       (unsigned long long)gv.view_epoch,
       (unsigned long long)ab.view_epoch);
    OK(gv.auth_version == e.auth_prov0 && gv.auth_version != 1u,
       "gate auth_version real=%llu (obs=%llu)",
       (unsigned long long)gv.auth_version,
       (unsigned long long)e.auth_prov0);
    OK(gv.type_version == pin.type_version && gv.disposal_version == 1u,
       "gate type/disposal real");
    OK(rep.items[1].observed_version == gv.auth_version &&
       rep.items[0].observed_version == gv.type_version &&
       rep.items[2].observed_version == gv.disposal_version &&
       rep.items[4].observed_version == gv.constraint_version,
       "report item observations match tuple");
    err = m10a_advance_all(&e, id, 9u, &sr);
    OK(err == LV_OK && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED,
       "stage 9 publish err=%u outcome=%u detail=%s", err, sr.outcome,
       sr.diag.detail != NULL ? sr.diag.detail : "-");
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    OK(e.as->get(e.as->ctx, id, &info, NULL) == LV_OK &&
       info.state == (uint32_t)LV_ASSEMBLY_STATE_COMPLETED,
       "assembly completed state=%u", info.state);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.all_ready == 1u, "report persists after completion");
    m10a_stop(&e);
}

static void test_auth_failures(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_allow_binding before;
    lv_allow_binding after;
    lv_gate_versions bv;
    lv_gate_versions av;
    lv_err err;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0)) {
        OK(0, "auth setup failed");
        return;
    }
    OK(install_old_version(&e, e.prov0, e.auth_prov0, &before, &bv),
       "install old view/tuple");
    m10a_build(&e, &b, e.prov0);
    b.adm[0].auth_version = e.auth_prov0 + 5u;
    OK(run_stage8_ok(&e, &b, &id), "bad-auth attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_CONSTRAINT_CHANGED &&
       sr.reason == (uint32_t)LV_REASON_VERSION_MISMATCH &&
       sr.diag.detail != NULL &&
       strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0,
       "auth mismatch err=%u reason=%u detail=%s", err, sr.reason,
       sr.diag.detail != NULL ? sr.diag.detail : "-");
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.all_ready == 0u &&
       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
       rep.first_status == LV_E_CONSTRAINT_CHANGED &&
       rep.first_reason == LV_REASON_VERSION_MISMATCH &&
       rep.items[1].state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
       "stored auth mismatch report all=%u dim=%u st=%u rs=%u",
       rep.all_ready, rep.first_failed_dimension, rep.first_status,
       rep.first_reason);
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    memset(&av, 0, sizeof(av));
    OK(e.cops->get_binding(e.cops->ctx, &e.prov0, &after, NULL) == LV_OK &&
       lvmps_gate_get_versions(e.ty.gate, &e.prov0, &av, NULL) == LV_OK &&
       after.view_id == before.view_id &&
       after.view_version == before.view_version &&
       after.view_epoch == before.view_epoch &&
       av.auth_version == bv.auth_version &&
       av.type_version == bv.type_version &&
       av.constraint_version == bv.constraint_version,
       "old view and tuple retained after failed stage 8");
    m10a_stop(&e);

    /* Missing authorization binding -> ABSENT/AUTH_MISSING. */
    if (!m10a_start(&e, 0)) {
        OK(0, "auth-missing setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    OK(e.aops->unbind(e.aops->ctx, &e.prov0, NULL) == LV_OK,
       "unbind prov0");
    OK(run_stage8_ok(&e, &b, &id), "missing-auth attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_NOT_READY && sr.reason == (uint32_t)LV_REASON_AUTH_MISSING,
       "auth missing err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.all_ready == 0u &&
       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
       rep.items[1].state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
       "auth absent report dim=%u state=%u", rep.first_failed_dimension,
       rep.items[1].state);
    m10a_stop(&e);

    /* Generation mismatch -> BINDING_STALE. */
    if (!m10a_start(&e, 0)) {
        OK(0, "auth-gen setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    b.adm[0].binding_gen = 2u;
    OK(run_stage8_ok(&e, &b, &id), "auth-gen attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_CONSTRAINT_CHANGED &&
       sr.reason == (uint32_t)LV_REASON_BINDING_STALE,
       "auth gen mismatch err=%u reason=%u", err, sr.reason);
    m10a_stop(&e);
}

static void test_type_pin_failures(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_type_pin pin;
    lv_err err;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0) || m10a_pin_memory(&e, &pin) != LV_OK) {
        OK(0, "type setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    pin.content_hash ^= 0x55u;
    b.adm[0].type_pin = pin;
    OK(run_stage8_ok(&e, &b, &id), "type mismatch attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_TYPE_MISMATCH &&
       sr.reason == (uint32_t)LV_REASON_TYPE_MISMATCH,
       "type pin hash mismatch err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.all_ready == 0u &&
       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
       rep.items[0].state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
       "type mismatch report dim=%u state=%u", rep.first_failed_dimension,
       rep.items[0].state);
    m10a_stop(&e);

    if (!m10a_start(&e, 0) || m10a_pin_memory(&e, &pin) != LV_OK) {
        OK(0, "type absent setup failed");
        return;
    }
    pin.type_version = 999u;
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;
    OK(run_stage8_ok(&e, &b, &id), "type absent attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_OUT_OF_SCOPE &&
       sr.reason == (uint32_t)LV_REASON_MISSING_COVERAGE,
       "type pin absent err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.items[0].state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
       "type absent state=%u", rep.items[0].state);
    m10a_stop(&e);
}

static void test_disposal_and_mode(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_err err;
    uint64_t id = 0u;
    uint64_t h = 0u;

    /* disposal_version declared but no binding exists. */
    if (!m10a_start(&e, 1)) {
        OK(0, "disposal setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    b.adm[0].disposal_version = 1u;
    OK(run_stage8_ok(&e, &b, &id), "disposal absent attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_NOT_READY &&
       sr.reason == (uint32_t)LV_REASON_DISPOSAL_UNAVAILABLE,
       "disposal absent err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
       rep.items[2].state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT,
       "disposal absent report dim=%u state=%u",
       rep.first_failed_dimension, rep.items[2].state);
    m10a_stop(&e);

    /* Generation differs. */
    if (!m10a_start(&e, 1)) {
        OK(0, "disposal-mismatch setup failed");
        return;
    }
    OK(m10a_store_add(&e, e.prov0, 2u,
                      (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT, 0, 0, 0,
                      &h) != 0, "insert generation 2");
    m10a_build(&e, &b, e.prov0);
    b.adm[0].disposal_version = 1u;
    OK(run_stage8_ok(&e, &b, &id), "disposal mismatch attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_CONSTRAINT_CHANGED &&
       sr.reason == (uint32_t)LV_REASON_VERSION_MISMATCH,
       "disposal gen mismatch err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.items[2].state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
       rep.items[2].expected_version == 1u &&
       rep.items[2].observed_version == 2u,
       "disposal mismatch item exp=%llu obs=%llu",
       (unsigned long long)rep.items[2].expected_version,
       (unsigned long long)rep.items[2].observed_version);
    m10a_stop(&e);

    /* Mode mismatch: unrestricted admission on a restricted Cell. */
    if (!m10a_start(&e, 0)) {
        OK(0, "mode setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    b.adm[0].mode = (uint32_t)LV_MODE_UNRESTRICTED;
    OK(run_stage8_ok(&e, &b, &id), "mode mismatch attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    OK(err == LV_E_OUT_OF_SCOPE &&
       sr.reason == (uint32_t)LV_REASON_MODE_VIOLATION,
       "mode mismatch err=%u reason=%u", err, sr.reason);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
       rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE &&
       rep.items[3].state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
       "mode mismatch report dim=%u state=%u",
       rep.first_failed_dimension, rep.items[3].state);
    m10a_stop(&e);
}

static void test_partial_rollback(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report r0;
    lv_assembly_verify_report r1;
    lv_allow_binding oldb;
    lv_allow_binding nowb;
    lv_gate_versions oldv;
    lv_gate_versions nowv;
    lv_diag dd;
    lv_err err;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0)) {
        OK(0, "rollback setup failed");
        return;
    }
    OK(install_old_version(&e, e.prov0, e.auth_prov0, &oldb, &oldv),
       "install old view/tuple");
    /* New attempt: first admission (prov0) installs, second (prov1) fails
     * verification. Reverse withdrawal must restore the old prov0 version. */
    m10a_build(&e, &b, e.prov0);
    b.req.admission_count = 2u;
    b.adm[1].auth_version = e.auth_prov1 + 9u;
    OK(run_stage8_ok(&e, &b, &id), "two-admission attempt to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    lvmps_diag_clear(&dd);
    err = e.as->advance(e.as->ctx, id, &sr, &dd);
    if (err != LV_E_CONSTRAINT_CHANGED) {
        (void)printf("rollback advance diag: status=%u reason=%u detail=%s loc=%s\n",
                     dd.status, dd.reason,
                     dd.detail != NULL ? dd.detail : "-",
                     dd.location != NULL ? dd.location : "-");
    }
    OK(err == LV_E_CONSTRAINT_CHANGED,
       "second admission failure err=%u", err);
    memset(&nowb, 0, sizeof(nowb));
    nowb.struct_size = (uint32_t)sizeof(nowb);
    memset(&nowv, 0, sizeof(nowv));
    OK(e.cops->get_binding(e.cops->ctx, &e.prov0, &nowb, NULL) == LV_OK &&
       lvmps_gate_get_versions(e.ty.gate, &e.prov0, &nowv, NULL) == LV_OK,
       "current binding/tuple after rollback");
    OK(nowb.view_id == oldb.view_id && nowb.view_version == oldb.view_version &&
       nowv.auth_version == oldv.auth_version &&
       nowv.type_version == oldv.type_version &&
       nowv.constraint_version == oldv.constraint_version,
       "old version restored: view %llu/%llu vs %llu/%llu auth %llu/%llu",
       (unsigned long long)nowb.view_id,
       (unsigned long long)nowb.view_version,
       (unsigned long long)oldb.view_id,
       (unsigned long long)oldb.view_version,
       (unsigned long long)nowv.auth_version,
       (unsigned long long)oldv.auth_version);
    memset(&r0, 0, sizeof(r0));
    r0.struct_size = (uint32_t)sizeof(r0);
    memset(&r1, 0, sizeof(r1));
    r1.struct_size = (uint32_t)sizeof(r1);
    OK(e.as->get_verification(e.as->ctx, id, &e.prov0, &r0, NULL) == LV_OK &&
       r0.all_ready == 1u, "first admission report retained");
    OK(e.as->get_verification(e.as->ctx, id, &e.prov1, &r1, NULL) == LV_OK &&
       r1.all_ready == 0u && r1.first_failed_dimension ==
           (uint32_t)LV_ASSEMBLY_VERIFY_AUTH,
       "second admission failure report retained");
    m10a_stop(&e);
}

static void test_unrestricted_mode_grant(void) {
    m10a_env e;
    lv_mode_authority_record arec;
    lv_binding_record req;
    lv_binding_record gout;
    lv_cell_spec sp;
    lv_cell_id unres;
    lv_cell_id p1;
    lv_assembly_admission adm;
    lv_allow_entry ent;
    lv_assembly_verify_report rep;
    lv_diag d;
    lv_err err;

    if (!m10a_start(&e, 0)) {
        OK(0, "unrestricted setup failed");
        return;
    }
    OK(m10a_add_cell(&e, e.root, (uint32_t)LVMPS_ROLE_BUSINESS, &p1) == LV_OK,
       "add restricted parent p1");
    memset(&arec, 0, sizeof(arec));
    arec.struct_size = (uint32_t)sizeof(arec);
    arec.kind = (uint32_t)LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER;
    arec.boot_generation = lvmps_boot_generation();
    arec.realm = M10A_REALM;
    arec.domain = e.root.instance;
    arec.authority_id_hash = 0x1234u;
    arec.authority_cell = e.root;
    lvmps_diag_clear(&d);
    OK(lvmps_mode_service_register_authority(e.mstate, &arec, &d) == LV_OK,
       "register mode authority err=%u detail=%s", d.status,
       d.detail != NULL ? d.detail : "-");
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    req.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    req.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    req.key.realm = M10A_REALM;
    req.key.domain = e.root.instance;
    req.u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    req.u.mode.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    req.u.mode.grantor_id_hash = 0x1234u;
    req.u.mode.grantor_cell = e.root;
    req.u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    req.u.mode.authority_proof.version = 1u;
    memset(&gout, 0, sizeof(gout));
    lvmps_diag_clear(&d);
    err = e.mops->grant_issue(e.mops->ctx, &req, &gout, &d);
    OK(err == LV_OK && gout.record_generation != 0u,
       "issue mode grant err=%u reason=%u detail=%s", err, d.reason,
       d.detail != NULL ? d.detail : "-");
    memset(&sp, 0, sizeof(sp));
    sp.parent = p1;
    sp.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    sp.roles = (uint32_t)LVMPS_ROLE_BUSINESS;
    sp.max_inflight = 4u;
    sp.quota_units = 1000u;
    lvmps_diag_clear(&d);
    err = e.mops->cell_add(e.mops->ctx, e.ty.cells, &sp, &req.key, 0u,
                           &unres, &d);
    OK(err == LV_OK, "unrestricted cell add err=%u reason=%u detail=%s",
       err, d.reason, d.detail != NULL ? d.detail : "-");
    if (err == LV_OK) {
        (void)lvmps_cell_core_transition(e.ty.cells, &unres,
                                         (uint32_t)LV_CELL_LOADING);
        (void)lvmps_cell_core_transition(e.ty.cells, &unres,
                                         (uint32_t)LV_CELL_READY);
        (void)lvmps_cell_core_transition(e.ty.cells, &unres,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    memset(&adm, 0, sizeof(adm));
    adm.struct_size = (uint32_t)sizeof(adm);
    adm.cell = unres;
    memset(&ent, 0, sizeof(ent));
    ent.effect_kind = LVMPS_ALLOW_ANY;
    adm.view.struct_size = (uint32_t)sizeof(adm.view);
    adm.view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    adm.view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    adm.view.entry_count = 1u;
    adm.view.entry_size = (uint32_t)sizeof(lv_allow_entry);
    adm.view.entries = &ent;
    adm.binding_gen = 1u;
    adm.task_gen = 1u;
    adm.service_gen = 1u;
    adm.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = e.as->verify_admission(e.as->ctx, &adm, &rep, NULL);
    OK(err == LV_OK &&
       rep.items[3].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
       rep.items[3].observed_version == gout.record_generation &&
       rep.mode == (uint32_t)LV_MODE_UNRESTRICTED,
       "unrestricted MODE ready err=%u state=%u obs=%llu gen=%llu", err,
       rep.items[3].state,
       (unsigned long long)rep.items[3].observed_version,
       (unsigned long long)gout.record_generation);
    m10a_stop(&e);
}

int main(void) {
    test_positive_default();
    test_auth_failures();
    test_type_pin_failures();
    test_disposal_and_mode();
    test_partial_rollback();
    test_unrestricted_mode_grant();
    (void)printf("m10_assembly_stage8_test: passed=%d failed=%d\n", g_pass,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}
