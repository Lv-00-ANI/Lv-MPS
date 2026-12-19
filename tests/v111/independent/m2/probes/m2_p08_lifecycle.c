/* M2-P08 生命周期/半内核角色：版本固定、多版本并存、基础材料不可替换、用户检查插件路径 (EU8; MPS-45).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O9/O3, D13 9.5/5.3/
 * 18/19, T5 MPS-45, frozen M2 public headers. M2 has no checker unregister/
 * retire/delete and no type delete; referenced-checker unload protection is
 * M3 and is recorded as uncovered by the M2 report.
 */
#include "m2_helpers.h"
#include <lvmps/plugin/plugin.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static m2_fixture g_fx;

#define T_ID 0xE001ull
#define T_TAG 0x3501u
#define T_NAME "user.m2v.p08.type"
#define C_SHARED "user.m2v.p08.checker.shared"
#define C_FIXTURE_ID "user.m2v.fixture.checker"

static lv_err p08_checker(uint64_t type_version, uint64_t content_hash,
                          lv_checker_record *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_registration reg;
    lv_err err = m2_root_dep(&g_fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = (uint32_t)type_version;
    ops.checker_id = C_SHARED;
    ops.checker_id_hash = lvmps_fnv1a64(C_SHARED, strlen(C_SHARED));
    ops.type_id = T_ID;
    ops.type_version = type_version;
    ops.content_hash = content_hash;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = type_version == 1u ? m2_check_legal : m2_check_problem;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.ops = &ops;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                       &reg, out, diag);
}

static lv_err p08_type(uint64_t type_version, uint32_t tag, const char *checker_id,
                       uint64_t checker_hash, const char *scope,
                       lv_type_record *out, lv_diag *diag) {
    static const char *const sc[] = {"construct"};
    static const char *const fl[] = {"field"};
    static const char *const pr[] = {"protocol"};
    static const char *const ef[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const en[] = {"release on END"};
    static const char *const ob[] = {"holder obligation"};
    lv_type_registration reg;
    lv_type_ref memb;
    lv_model_scope mscope;
    lv_type_composition comp;
    lv_type_ownership own;
    uint8_t model[1024];
    size_t mlen;
    memset(&reg, 0, sizeof(reg));
    memset(&memb, 0, sizeof(memb));
    memset(&mscope, 0, sizeof(mscope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    mlen = m2_model_minimal(model, sizeof(model), scope, "abstraction", "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.handle_type_tag = tag;
    reg.type_id = T_ID;
    reg.type_version = type_version;
    reg.type_id_name = T_NAME;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model;
    reg.model.len = mlen;
    reg.model.content_hash = lvmps_fnv1a64(model, mlen);
    mscope.summary = scope;
    mscope.residual_note = "behavior residual not modeled";
    reg.scope = mscope;
    reg.checker.checker_id = checker_id;
    reg.checker.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    reg.checker.checker_version = (uint32_t)type_version;
    memb.type_id = LV_BASE_TYPE_MEMORY;
    memb.type_version = 1u;
    memb.role = LV_TYPE_MEMBER_COMPONENT;
    comp.constructors = sc;
    comp.constructor_count = 1u;
    comp.fields = fl;
    comp.field_count = 1u;
    comp.protocols = pr;
    comp.protocol_count = 1u;
    comp.effect_specs = ef;
    comp.effect_spec_count = 1u;
    comp.members = &memb;
    comp.member_count = 1u;
    reg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = tr;
    own.transfer_rule_count = 1u;
    own.obligations = ob;
    own.obligation_count = 1u;
    own.end_actions = en;
    own.end_action_count = 1u;
    reg.ownership = own;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                    &reg, out, diag);
}

static lv_err p08_task(uint32_t tag, uint64_t type_version, lv_cell_id *out_task,
                       lv_handle *out_target, lv_diag *diag) {
    lv_allow_entry e;
    lv_cell_id none;
    lv_gate_versions gv;
    lv_auth_binding_record auth;
    lv_allow_binding binding;
    lv_allow_view_spec vs;
    lv_allow_view_info vi;
    lv_err err;
    memset(&none, 0, sizeof(none));
    memset(&e, 0, sizeof(e));
    e.effect_kind = LV_EFFECT_NONE;
    e.target_type = 0u;
    e.flags = LV_ALLOW_ENTRY_ALLOW;
    err = m2_fx_make_task(&g_fx, none, 100u, 4u, out_task, diag);
    if (err != LV_OK) return err;
    memset(&vs, 0, sizeof(vs));
    memset(&vi, 0, sizeof(vi));
    vs.struct_size = (uint32_t)sizeof(vs);
    vs.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vs.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vs.entry_count = 1u;
    vs.entry_size = (uint32_t)sizeof(e);
    vs.entries = &e;
    err = g_fx.services.constraint->compile(g_fx.services.constraint->ctx, &vs, &vi, diag);
    if (err != LV_OK) return err;
    memset(&binding, 0, sizeof(binding));
    err = g_fx.services.constraint->install(g_fx.services.constraint->ctx, out_task,
                                            vi.view_id, vi.view_version, &binding, diag);
    if (err != LV_OK) return err;
    memset(&auth, 0, sizeof(auth));
    auth.struct_size = (uint32_t)sizeof(auth);
    auth.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    auth.task = *out_task;
    auth.policy_version = 1u;
    auth.binding_gen = 1u;
    auth.task_gen = 1u;
    err = g_fx.services.kernel_auth->bind(g_fx.services.kernel_auth->ctx, &auth, &auth, diag);
    if (err != LV_OK) return err;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = binding.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = type_version;
    gv.auth_version = auth.auth_version;
    gv.constraint_version = binding.constraint_version;
    err = lvmps_gate_set_versions(g_fx.gate, out_task, &gv, diag);
    if (err != LV_OK) return err;
    memset(out_target, 0, sizeof(*out_target));
    return m2_fx_issue_target(&g_fx, *out_task, tag, LV_MODE_RESTRICTED, out_target, diag);
}

static lv_err p08_invoke(lv_cell_id task, lv_handle target, uint32_t tag,
                         uint64_t type_version, m2_target_obs *tobs,
                         lv_finish_report *report, lv_diag *diag) {
    lv_gate_request req;
    lv_gate_versions installed;
    lv_err err;
    memset(&installed, 0, sizeof(installed));
    err = lvmps_gate_get_versions(g_fx.gate, &task, &installed, diag);
    if (err != LV_OK) return err;
    err = m2_fx_request(&g_fx, task, target, tag, LV_EFFECT_NONE, 0u, &req, diag);
    if (err != LV_OK) return err;
    req.mode = LV_MODE_RESTRICTED;
    req.versions = installed;
    req.versions.type_version = type_version;
    return lvmps_gate_invoke(g_fx.gate, &req, m2_target_count, tobs, report, diag);
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    lv_type_record t1, t2, base_before, base_after;
    lv_checker_record c1, c2, cb, cbase_before, cbase_after;
    lv_checker_dep root_dep;
    lv_type_pin pin;
    lv_type_record pinned;
    lv_cell_id task1, task2;
    lv_handle target1, target2;
    m2_target_obs tobs;
    lv_finish_report report;
    m2_init(&ctx, "M2-P08", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* --- base material snapshot for immutability checks --- */
    memset(&base_before, 0, sizeof(base_before));
    base_before.struct_size = (uint32_t)sizeof(base_before);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              LV_BASE_TYPE_MEMORY, 1u, &base_before, &diag);
    memset(&cbase_before, 0, sizeof(cbase_before));
    cbase_before.struct_size = (uint32_t)sizeof(cbase_before);
    if (err == LV_OK && base_before.checker.checker_id != NULL) {
        err = g_fx.services.type_system->get_checker(
            g_fx.services.type_system->ctx, base_before.checker.checker_id,
            base_before.checker.checker_version, &cbase_before, &diag);
    }
    m2_check(&ctx, "base_material_snapshot_taken",
             err == LV_OK && base_before.checker.checker_id != NULL &&
             cbase_before.content_hash != 0u,
             "err=%u base_checker=%s hash=%llx", err,
             base_before.checker.checker_id ? base_before.checker.checker_id : "(null)",
             (unsigned long long)cbase_before.content_hash);

    /* --- multi-version same checker_id bound to v1/v2 type versions --- */
    err = p08_checker(1u, 0xE1E1E1E1ull, &c1, &diag);
    m2_check(&ctx, "shared_checker_v1_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p08_type(1u, T_TAG, C_SHARED, c1.content_hash, "m2v.p08.scope.v1", &t1, &diag);
    m2_check(&ctx, "type_v1_registered", err == LV_OK,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    err = p08_checker(2u, 0xE2E2E2E2ull, &c2, &diag);
    m2_check(&ctx, "shared_checker_v2_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p08_type(2u, T_TAG, C_SHARED, c2.content_hash, "m2v.p08.scope.v2", &t2, &diag);
    m2_check(&ctx, "type_v2_registered_supersedes_v1", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    memset(&cb, 0, sizeof(cb));
    cb.struct_size = (uint32_t)sizeof(cb);
    err = g_fx.services.type_system->get_checker(g_fx.services.type_system->ctx,
                                                 C_SHARED, 1u, &cb, &diag);
    m2_check(&ctx, "checker_v1_retained_after_v2_same_id",
             err == LV_OK && cb.content_hash == 0xE1E1E1E1ull &&
             cb.type_version == 1u,
             "err=%u hash=%llx type_v=%llu", err,
             (unsigned long long)cb.content_hash, (unsigned long long)cb.type_version);
    memset(&cb, 0, sizeof(cb));
    cb.struct_size = (uint32_t)sizeof(cb);
    err = g_fx.services.type_system->get_checker(g_fx.services.type_system->ctx,
                                                 C_SHARED, 2u, &cb, &diag);
    m2_check(&ctx, "checker_v2_coexists_same_id",
             err == LV_OK && cb.content_hash == 0xE2E2E2E2ull &&
             cb.type_version == 2u,
             "err=%u hash=%llx type_v=%llu", err,
             (unsigned long long)cb.content_hash, (unsigned long long)cb.type_version);

    /* --- old pinned version keeps old checker; new instance uses new --- */
    err = p08_task(T_TAG, 1u, &task1, &target1, &diag);
    m2_check(&ctx, "old_instance_task_bound_to_v1", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    err = p08_task(T_TAG, 2u, &task2, &target2, &diag);
    m2_check(&ctx, "new_instance_task_bound_to_v2", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    err = p08_invoke(task1, target1, T_TAG, 1u, &tobs, &report, &diag);
    m2_check(&ctx, "old_instance_v1_uses_old_legal_checker_passes",
             err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
             "err=%u (%s) calls=%d", err, lvmps_err_name(err), tobs.calls);
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    err = p08_invoke(task2, target2, T_TAG, 2u, &tobs, &report, &diag);
    m2_check(&ctx, "new_instance_v2_uses_new_problem_checker_rejected",
             err == LV_E_OUT_OF_SCOPE && tobs.calls == 0 &&
             report.outcome == LV_FINISH_NOT_PERFORMED,
             "err=%u (%s) calls=%d", err, lvmps_err_name(err), tobs.calls);
    memset(&tobs, 0, sizeof(tobs));
    memset(&report, 0, sizeof(report));
    err = p08_invoke(task1, target1, T_TAG, 1u, &tobs, &report, &diag);
    m2_check(&ctx, "old_instance_unaffected_by_new_version_and_new_instance",
             err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
             "err=%u (%s) calls=%d", err, lvmps_err_name(err), tobs.calls);
    /* old TypePin still verifies on old binding */
    memset(&pin, 0, sizeof(pin));
    pin.struct_size = (uint32_t)sizeof(pin);
    pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin.type_id = T_ID;
    pin.type_version = 1u;
    pin.content_hash = t1.content_hash;
    memset(&pinned, 0, sizeof(pinned));
    err = g_fx.services.type_system->verify_type_pin(g_fx.services.type_system->ctx,
                                                      &pin, &pinned, &diag);
    m2_check(&ctx, "old_pin_verifies_old_version_and_checker",
             err == LV_OK && pinned.checker.checker_version == 1u &&
             pinned.type_version == 1u,
             "err=%u v=%llu checker_v=%u", err,
             (unsigned long long)pinned.type_version, pinned.checker.checker_version);

    /* --- base material non-replaceable by user path --- */
    {
        lv_checker_registration creg;
        lv_checker_ops cops;
        lv_type_registration treg;
        uint8_t model[512];
        size_t mlen;
        memset(&cops, 0, sizeof(cops));
        memset(&creg, 0, sizeof(creg));
        creg.struct_size = (uint32_t)sizeof(creg);
        creg.origin = LV_TYPE_ORIGIN_USER;
        creg.ops = &cops;
        cops.api_version = LVMPS_CHECKER_API_VERSION;
        cops.path_class = LV_CHECKER_FAST;
        cops.version = 1u;
        cops.checker_id = cbase_before.checker_id;
        cops.checker_id_hash = cbase_before.checker_id_hash;
        cops.type_id = cbase_before.type_id;
        cops.type_version = cbase_before.type_version;
        cops.content_hash = cbase_before.content_hash;
        cops.budget = cbase_before.budget;
        cops.check = m2_check_legal;
        cops.dependencies = cbase_before.deps;
        cops.dependency_count = cbase_before.dependency_count;
        memset(&cb, 0, sizeof(cb));
        cb.struct_size = (uint32_t)sizeof(cb);
        err = g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                          &creg, &cb, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_cannot_register_base_checker_identity",
                 err != LV_OK, "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
        memset(&treg, 0, sizeof(treg));
        mlen = m2_model_minimal(model, sizeof(model), "m2v.p08.base", "a", "r");
        treg.struct_size = (uint32_t)sizeof(treg);
        treg.origin = LV_TYPE_ORIGIN_USER;
        treg.handle_type_tag = (uint32_t)LV_BASE_TYPE_MEMORY;
        treg.type_id = (uint64_t)LV_BASE_TYPE_MEMORY;
        treg.type_version = 1u;
        treg.type_id_name = LVMPS_BASE_TYPE_MEMORY_NAME;
        treg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
        treg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
        treg.model.bytes = model;
        treg.model.len = mlen;
        treg.model.content_hash = lvmps_fnv1a64(model, mlen);
        treg.type_id_name = LVMPS_BASE_TYPE_MEMORY_NAME;
        {
            lv_type_record breg_out;
            memset(&breg_out, 0, sizeof(breg_out));
            breg_out.struct_size = (uint32_t)sizeof(breg_out);
            err = g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                           &treg, &breg_out, &diag);
            rs = diag.reason;
            m2_check(&ctx, "user_cannot_register_base_type_identity",
                     err != LV_OK, "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
        }
        memset(&base_after, 0, sizeof(base_after));
        base_after.struct_size = (uint32_t)sizeof(base_after);
        g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                            LV_BASE_TYPE_MEMORY, 1u, &base_after, &diag);
        m2_check(&ctx, "base_type_record_unchanged_after_attempts",
                 base_after.content_hash == base_before.content_hash &&
                 base_after.origin == LV_TYPE_ORIGIN_BASE_ROOT &&
                 base_after.status == LV_TYPE_STATUS_REGISTERED,
                 "hash=%llx/%llx origin=%u status=%u",
                 (unsigned long long)base_after.content_hash,
                 (unsigned long long)base_before.content_hash,
                 base_after.origin, base_after.status);
        memset(&cbase_after, 0, sizeof(cbase_after));
        cbase_after.struct_size = (uint32_t)sizeof(cbase_after);
        g_fx.services.type_system->get_checker(g_fx.services.type_system->ctx,
                                               cbase_before.checker_id,
                                               cbase_before.checker_version,
                                               &cbase_after, &diag);
        m2_check(&ctx, "base_checker_record_unchanged_after_attempts",
                 cbase_after.content_hash == cbase_before.content_hash &&
                 cbase_after.budget.steps == cbase_before.budget.steps &&
                 cbase_after.origin == LV_TYPE_ORIGIN_BASE_ROOT,
                 "hash=%llx/%llx origin=%u",
                 (unsigned long long)cbase_after.content_hash,
                 (unsigned long long)cbase_before.content_hash, cbase_after.origin);
    }

    /* --- user checker through real meta_loader plugin path (same ABI, no exemption) --- */
    {
        const char *fixdir = getenv("LVMPS_M2_USER_FIXTURE_DIR");
        char path[1024];
        lv_user_plugin_record urec;
        const lv_checker_ops *uops = NULL;
        lv_checker_registration creg;
        lv_checker_record urec_c;
        m2_user_type_spec spec;
        lv_type_record utype;
        lv_cell_id utask;
        lv_handle utarget;
        char trace_path[256];
        lv_err err2;
        memset(&root_dep, 0, sizeof(root_dep));
        err2 = m2_root_dep(&g_fx, &root_dep, NULL, NULL, &diag);
        m2_check(&ctx, "fixture_dir_available",
                 fixdir != NULL && fixdir[0] != '\0' && err2 == LV_OK,
                 "fixdir=%s err=%u", fixdir ? fixdir : "(null)", err2);
        if (fixdir != NULL && fixdir[0] != '\0' && err2 == LV_OK && g_fx.services.meta_loader != NULL) {
            const char *bcid = base_before.checker.checker_id;
            char bcid_buf[128];
            snprintf(bcid_buf, sizeof(bcid_buf), "%s", bcid ? bcid : "");
            (void)snprintf(path, sizeof(path), "%s/m2_user_checker.so", fixdir);
            setenv("M2V_USER_TYPE_ID", "0xE101", 1);
            setenv("M2V_USER_TYPE_VERSION", "1", 1);
            setenv("M2V_BASE_CHECKER_ID", bcid_buf, 1);
            {
                char hbuf[32];
                snprintf(hbuf, sizeof(hbuf), "0x%llx",
                         (unsigned long long)base_before.checker.checker_id_hash);
                setenv("M2V_BASE_CHECKER_HASH", hbuf, 1);
            }
            {
                char vbuf[32];
                snprintf(vbuf, sizeof(vbuf), "%u", base_before.checker.checker_version);
                setenv("M2V_BASE_CHECKER_VERSION", vbuf, 1);
            }
            (void)snprintf(trace_path, sizeof(trace_path), "/var/tmp/m2v-p08-trace-%ld.txt",
                           (long)getpid());
            unlink(trace_path);
            setenv("M2V_USER_TRACE", trace_path, 1);
            {
                char vf[256];
                snprintf(vf, sizeof(vf), "/var/tmp/m2v-p08-verdict-%ld.txt", (long)getpid());
                setenv("M2V_USER_VERDICT_FILE", vf, 1);
                { FILE *ff = fopen(vf, "w"); if (ff) { fputs("legal\n", ff); fclose(ff); } }
            }
            memset(&urec, 0, sizeof(urec));
            urec.struct_size = (uint32_t)sizeof(urec);
            err2 = g_fx.services.meta_loader->load_user(g_fx.services.meta_loader->ctx,
                                                        &(lv_user_plugin_load){
                                                            .struct_size = (uint32_t)sizeof(lv_user_plugin_load),
                                                            .path = path,
                                                            .expected_id = C_FIXTURE_ID,
                                                            .max_inflight = 4u,
                                                            .quota_units = 100u,
                                                        }, &urec, &diag);
            m2_check(&ctx, "user_checker_plugin_loaded_through_meta_loader",
                     err2 == LV_OK && (urec.hooks & LV_PLUGIN_HOOK_CHECKER) != 0u &&
                     urec.state == LV_PLUGIN_ACTIVE,
                     "err=%u (%s) state=%u hooks=0x%x reason=%d detail=%s", err2,
                     lvmps_err_name(err2), urec.state, urec.hooks, (int)diag.reason,
                     diag.detail ? diag.detail : "(null)");
            err2 = g_fx.services.meta_loader->get_checker_ops(g_fx.services.meta_loader->ctx,
                                                              urec.load_id, &uops, &diag);
            m2_check(&ctx, "user_checker_ops_obtained", err2 == LV_OK && uops != NULL &&
                     uops->checker_id != NULL && strcmp(uops->checker_id, C_FIXTURE_ID) == 0,
                     "err=%u ops=%p", err2, (const void *)uops);
            if (err2 == LV_OK && uops != NULL) {
                memset(&urec_c, 0, sizeof(urec_c));
                urec_c.struct_size = (uint32_t)sizeof(urec_c);
                memset(&creg, 0, sizeof(creg));
                creg.struct_size = (uint32_t)sizeof(creg);
                creg.origin = LV_TYPE_ORIGIN_USER;
                creg.ops = uops;
                err2 = g_fx.services.type_system->register_checker(
                    g_fx.services.type_system->ctx, &creg, &urec_c, &diag);
                m2_check(&ctx, "user_checker_ops_registered_with_type_system",
                         err2 == LV_OK && urec_c.checker_version == 1u &&
                         urec_c.dependency_count == 1u,
                         "err=%u (%s) reason=%d deps=%u", err2,
                         lvmps_err_name(err2), (int)diag.reason,
                         urec_c.dependency_count);
                m2_user_type_spec_default(&spec, 0xE101ull, 0x3502u, C_FIXTURE_ID,
                                          urec_c.content_hash, 1u);
                spec.name = "user.m2v.p08.fixturetype";
                memset(&utype, 0, sizeof(utype));
                err2 = m2_register_user_type(&g_fx, &spec, &utype, &diag);
                m2_check(&ctx, "user_type_bound_to_fixture_checker_registered",
                         err2 == LV_OK, "err=%u (%s) reason=%d", err2,
                         lvmps_err_name(err2), (int)diag.reason);
                if (err2 == LV_OK) {
                    err2 = p08_task(0x3502u, 1u, &utask, &utarget, &diag);
                    memset(&tobs, 0, sizeof(tobs));
                    memset(&report, 0, sizeof(report));
                    if (err2 == LV_OK)
                        err2 = p08_invoke(utask, utarget, 0x3502u, 1u, &tobs, &report, &diag);
                    m2_check(&ctx, "fixture_user_checker_legal_passes_once",
                             err2 == LV_OK && tobs.calls == 1 && tobs.effects == 1,
                             "err=%u (%s) calls=%d", err2, lvmps_err_name(err2), tobs.calls);
                    /* switch verdict file to problem: rejection, zero effect */
                    {
                        const char *vf = getenv("M2V_USER_VERDICT_FILE");
                        FILE *ff = vf ? fopen(vf, "w") : NULL;
                        if (ff) { fputs("problem\n", ff); fclose(ff); }
                    }
                    memset(&tobs, 0, sizeof(tobs));
                    memset(&report, 0, sizeof(report));
                    err2 = p08_invoke(utask, utarget, 0x3502u, 1u, &tobs, &report, &diag);
                    m2_check(&ctx, "fixture_user_checker_problem_rejected_zero_effect",
                             err2 == LV_E_OUT_OF_SCOPE && tobs.calls == 0 &&
                             report.outcome == LV_FINISH_NOT_PERFORMED,
                             "err=%u (%s) calls=%d", err2, lvmps_err_name(err2), tobs.calls);
                }
            }
        }
    }

    /* --- no type/checker delete/retire API in public headers is verified by
     * M2-P10 static surface; state without those operations remains intact --- */
    memset(&base_after, 0, sizeof(base_after));
    base_after.struct_size = (uint32_t)sizeof(base_after);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              T_ID, 1u, &base_after, &diag);
    m2_check(&ctx, "old_version_remains_retrievable_no_delete",
             err == LV_OK && base_after.type_version == 1u &&
             base_after.status == LV_TYPE_STATUS_SUPERSEDED,
             "err=%u v=%llu status=%u", err,
             (unsigned long long)base_after.type_version, base_after.status);

    return m2_finish(&ctx);
}
