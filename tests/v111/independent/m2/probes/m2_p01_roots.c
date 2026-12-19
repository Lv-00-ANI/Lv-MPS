/* M2-P01 类型注册绑定、检查链根/无环/版本/构成对应/自证拒绝 (EU1; MPS-41).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O1/O2, D13 5.4/7.1/7.3/
 * 7.4, T5 MPS-41, frozen M2 public headers. No implementation expected table.
 */
#include "m2_helpers.h"

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

static lv_err type_stats(m2_fixture *fx, lv_type_system_stats *st) {
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    if (fx->services.type_system == NULL) return LV_E_NOT_READY;
    return fx->services.type_system->stats(fx->services.type_system->ctx, st, NULL);
}

/* Build a user checker ops bound to type (type_id, type_version). */
static void mk_ops(lv_checker_ops *ops, const char *id, uint64_t type_id,
                   uint64_t type_version, uint32_t path_class,
                   const lv_checker_dep *deps, uint32_t ndeps,
                   uint64_t content_hash, uint32_t version) {
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_CHECKER_API_VERSION;
    ops->path_class = path_class;
    ops->version = version;
    ops->checker_id = id;
    ops->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops->type_id = type_id;
    ops->type_version = type_version;
    ops->content_hash = content_hash != 0u ? content_hash : (0xC0FFEE00ull + version);
    ops->budget.steps = 200000ull;
    ops->budget.bytes = 65536ull;
    ops->budget.depth = 8u;
    ops->dependencies = deps;
    ops->dependency_count = ndeps;
    ops->ctx = NULL;
    ops->check = m2_check_legal;
}

static lv_err reg_checker(m2_fixture *fx, const lv_checker_ops *ops,
                          lv_checker_record *out, lv_diag *diag) {
    return m2_register_user_checker(fx, ops, out, diag);
}

/* Register a minimal valid USER type bound to checker with one member. */
static lv_err reg_type(m2_fixture *fx, uint64_t type_id, uint64_t type_version,
                       uint32_t tag, const char *name, const char *checker_id,
                       uint64_t checker_hash, uint32_t checker_version,
                       uint64_t member_id, uint64_t member_version,
                       uint32_t member_role, lv_type_record *out,
                       lv_diag *diag) {
    static const char *const ctors[] = {"construct"};
    static const char *const fields[] = {"field"};
    static const char *const protos[] = {"protocol"};
    static const char *const effs[] = {"effect"};
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const ends[] = {"release on END"};
    static const char *const obls[] = {"holder obligation"};
    lv_type_registration reg;
    lv_type_ref memb;
    lv_model_scope scope;
    lv_type_composition comp;
    lv_type_ownership own;
    uint8_t model[1024];
    size_t mlen;
    memset(&reg, 0, sizeof(reg));
    memset(&scope, 0, sizeof(scope));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    memset(&memb, 0, sizeof(memb));
    mlen = m2_model_minimal(model, sizeof(model), "m2v.p01.scope", "abstraction",
                            "residual not modeled");
    if (mlen == 0u) return LV_E_INTERNAL;
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = LV_TYPE_FLAG_NONE;
    reg.handle_type_tag = tag;
    reg.type_id = type_id;
    reg.type_version = type_version;
    reg.type_id_name = name;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model;
    reg.model.len = mlen;
    reg.model.content_hash = lvmps_fnv1a64(model, mlen);
    scope.summary = "p01 type model";
    scope.residual_note = "behavior residual not modeled";
    scope.abstractions = &name;
    scope.abstraction_count = 1u;
    reg.scope = scope;
    reg.checker.checker_id = checker_id;
    reg.checker.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    reg.checker.checker_version = checker_version;
    reg.checker.flags = LV_CHECKER_REF_FLAG_NONE;
    memb.type_id = member_id;
    memb.type_version = member_version;
    memb.role = member_role;
    comp.constructors = ctors;
    comp.constructor_count = 1u;
    comp.fields = fields;
    comp.field_count = 1u;
    comp.protocols = protos;
    comp.protocol_count = 1u;
    comp.effect_specs = effs;
    comp.effect_spec_count = 1u;
    comp.members = &memb;
    comp.member_count = 1u;
    reg.composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = tr;
    own.transfer_rule_count = 1u;
    own.obligations = obls;
    own.obligation_count = 1u;
    own.end_actions = ends;
    own.end_action_count = 1u;
    reg.ownership = own;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return fx->services.type_system->register_type(fx->services.type_system->ctx,
                                                   &reg, out, diag);
}

static int rejected(lv_err err, lv_reason reason, lv_err e1, lv_reason r1,
                    lv_err e2, lv_reason r2) {
    if (err == LV_OK) return 0;
    if (err == e1 && (r1 == LV_REASON_NONE || reason == r1)) return 1;
    if (e2 != 0 && err == e2 && (r2 == LV_REASON_NONE || reason == r2)) return 1;
    return 0;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_type_system_stats st0, st1, st2;
    lv_checker_dep root_dep, a_dep;
    lv_checker_ops ops;
    lv_checker_record crec, crec2;
    lv_type_record trec, trec2, base_mem, base_cpu;
    lv_type_root_info root;
    lv_err err;
    lv_reason rs;
    m2_init(&ctx, "M2-P01", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_initial_group_committed", err == LV_OK,
             "m2_fx_start err=%u (%s) reason=%d detail=%s comp=%s", err, lvmps_err_name(err), (int)diag.reason, diag.detail ? diag.detail : "(null)", diag.component ? diag.component : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);

    /* --- base catalogue and base records (M2 ownership extension, O2) --- */
    memset(&base_mem, 0, sizeof(base_mem));
    base_mem.struct_size = (uint32_t)sizeof(base_mem);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              LV_BASE_TYPE_MEMORY, 1u, &base_mem, &diag);
    m2_check(&ctx, "base_memory_registered_with_ownership_ext",
             err == LV_OK && base_mem.ownership.dimensions != 0u &&
             base_mem.ownership.dim_decl_count > 0u &&
             base_mem.ownership.default_owner != NULL &&
             base_mem.ownership.default_owner[0] != '\0',
             "err=%u dims=0x%x dim_decls=%u default_owner=%s", err,
             base_mem.ownership.dimensions, base_mem.ownership.dim_decl_count,
             base_mem.ownership.default_owner ? base_mem.ownership.default_owner : "(null)");
    memset(&base_cpu, 0, sizeof(base_cpu));
    base_cpu.struct_size = (uint32_t)sizeof(base_cpu);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              LV_BASE_TYPE_CPU, 1u, &base_cpu, &diag);
    m2_check(&ctx, "base_cpu_registered_with_root_checker",
             err == LV_OK && base_cpu.checker.checker_id != NULL &&
             base_cpu.checker.checker_version != 0u,
             "err=%u checker=%s v=%u", err,
             base_cpu.checker.checker_id ? base_cpu.checker.checker_id : "(null)",
             base_cpu.checker.checker_version);

    type_stats(&g_fx, &st0);
    m2_check(&ctx, "base_stats_11_types_4_required",
             st0.base_type_count == LVMPS_BASE_TYPE_COUNT && st0.sealed == 1u &&
             st0.base_checker_count >= 1u,
             "sealed=%u base_types=%u base_checkers=%u", st0.sealed,
             st0.base_type_count, st0.base_checker_count);

    /* --- positive: user checker -> type rooted at base.memory --- */
    m2_root_dep(&g_fx, &root_dep, NULL, NULL, &diag);
    mk_ops(&ops, "user.m2v.p01.checkerA", 0x9001ull, 1u, LV_CHECKER_FAST,
           &root_dep, 1u, 0xA1A1A1A1ull, 1u);
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    err = reg_checker(&g_fx, &ops, &crec, &diag);
    m2_check(&ctx, "user_checker_rooted_at_base_registered",
             err == LV_OK && crec.checker_version == 1u &&
             crec.dependency_count == 1u && crec.path_class == LV_CHECKER_FAST,
             "err=%u (%s) reason=%d deps=%u path=%u", err, lvmps_err_name(err),
             (int)diag.reason, crec.dependency_count, crec.path_class);
    memset(&trec, 0, sizeof(trec));
    trec.struct_size = (uint32_t)sizeof(trec);
    err = reg_type(&g_fx, 0x9001ull, 1u, 0x3001u, "user.m2v.p01.typeA",
                   "user.m2v.p01.checkerA", ops.checker_id_hash, 1u,
                   LV_BASE_TYPE_MEMORY, 1u, LV_TYPE_MEMBER_COMPONENT, &trec, &diag);
    m2_check(&ctx, "user_type_bound_to_rooted_checker_registered",
             err == LV_OK && trec.type_id == 0x9001ull && trec.type_version == 1u &&
             trec.status == LV_TYPE_STATUS_REGISTERED && trec.content_hash != 0u,
             "err=%u (%s) reason=%d status=%u hash=%llx", err, lvmps_err_name(err),
             (int)diag.reason, trec.status, (unsigned long long)trec.content_hash);

    memset(&root, 0, sizeof(root));
    root.struct_size = (uint32_t)sizeof(root);
    err = g_fx.services.type_system->resolve_root(g_fx.services.type_system->ctx,
                                                  0x9001ull, 1u, &root, &diag);
    m2_check(&ctx, "resolve_root_depth1_base_memory",
             err == LV_OK && root.depth == 1u && root.root_type_id == LV_BASE_TYPE_MEMORY &&
             root.root_checker_id != NULL,
             "err=%u depth=%u root_type=%llu root_checker=%s", err, root.depth,
             (unsigned long long)root.root_type_id,
             root.root_checker_id ? root.root_checker_id : "(null)");

    memset(&trec2, 0, sizeof(trec2));
    trec2.struct_size = (uint32_t)sizeof(trec2);
    err = g_fx.services.type_system->get_current_type(g_fx.services.type_system->ctx,
                                                      0x9001ull, &trec2, &diag);
    m2_check(&ctx, "get_current_type_returns_registered_version",
             err == LV_OK && trec2.type_id == 0x9001ull && trec2.type_version == 1u,
             "err=%u id=%llu v=%llu", err, (unsigned long long)trec2.type_id,
             (unsigned long long)trec2.type_version);

    /* --- positive: multi-level user checker chain and member chain --- */
    m2_root_dep(&g_fx, &a_dep, NULL, NULL, &diag);
    a_dep.checker_id = crec.checker_id;
    a_dep.checker_id_hash = crec.checker_id_hash;
    a_dep.min_version = 1u;
    mk_ops(&ops, "user.m2v.p01.checkerB", 0x9002ull, 1u, LV_CHECKER_FAST,
           &a_dep, 1u, 0xB2B2B2B2ull, 1u);
    memset(&crec2, 0, sizeof(crec2));
    crec2.struct_size = (uint32_t)sizeof(crec2);
    err = reg_checker(&g_fx, &ops, &crec2, &diag);
    m2_check(&ctx, "user_checker_chain_two_levels_registered",
             err == LV_OK && crec2.dependency_count == 1u,
             "err=%u (%s) reason=%d deps=%u", err, lvmps_err_name(err),
             (int)diag.reason, crec2.dependency_count);
    memset(&trec2, 0, sizeof(trec2));
    trec2.struct_size = (uint32_t)sizeof(trec2);
    err = reg_type(&g_fx, 0x9002ull, 1u, 0x3002u, "user.m2v.p01.typeB",
                   "user.m2v.p01.checkerB", ops.checker_id_hash, 1u,
                   0x9001ull, 1u, LV_TYPE_MEMBER_COMPONENT, &trec2, &diag);
    m2_check(&ctx, "user_type_chain_to_base_registered",
             err == LV_OK && trec2.type_id == 0x9002ull,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)diag.reason);
    memset(&root, 0, sizeof(root));
    root.struct_size = (uint32_t)sizeof(root);
    err = g_fx.services.type_system->resolve_root(g_fx.services.type_system->ctx,
                                                  0x9002ull, 1u, &root, &diag);
    m2_check(&ctx, "resolve_root_multilevel_reaches_base",
             err == LV_OK && root.depth >= 2u && root.root_type_id == LV_BASE_TYPE_MEMORY,
             "err=%u depth=%u root_type=%llu", err, root.depth,
             (unsigned long long)root.root_type_id);

    /* --- negative: checker dependency/composition correspondence --- */
    type_stats(&g_fx, &st0); /* baseline after the two valid user pairs */
    /* dependency bound to base.cpu, but type member only base.memory */
    {
        lv_checker_dep cpu_dep;
        memset(&cpu_dep, 0, sizeof(cpu_dep));
        cpu_dep.checker_id = base_cpu.checker.checker_id;
        cpu_dep.checker_id_hash = base_cpu.checker.checker_id_hash;
        cpu_dep.min_version = base_cpu.checker.checker_version;
        mk_ops(&ops, "user.m2v.p01.checkerCpu", 0x9003ull, 1u, LV_CHECKER_FAST,
               &cpu_dep, 1u, 0xC3C3C3C3ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "checker_with_base_cpu_dep_registers",
                 err == LV_OK, "err=%u reason=%d", err, (int)rs);
        memset(&trec2, 0, sizeof(trec2));
        trec2.struct_size = (uint32_t)sizeof(trec2);
        err = reg_type(&g_fx, 0x9003ull, 1u, 0x3003u, "user.m2v.p01.typeCpu",
                       "user.m2v.p01.checkerCpu", ops.checker_id_hash, 1u,
                       LV_BASE_TYPE_MEMORY, 1u, LV_TYPE_MEMBER_COMPONENT, &trec2, &diag);
        rs = diag.reason;
        m2_check(&ctx, "composition_dependency_mismatch_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) ||
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- negative: checker dependency missing / version too high / hash bad / self --- */
    {
        lv_checker_dep bad;
        memset(&bad, 0, sizeof(bad));
        bad.checker_id = "user.m2v.p01.missing";
        bad.checker_id_hash = lvmps_fnv1a64(bad.checker_id, strlen(bad.checker_id));
        bad.min_version = 1u;
        mk_ops(&ops, "user.m2v.p01.checkerMissingDep", 0x9004ull, 1u, LV_CHECKER_FAST,
               &bad, 1u, 0xD4D4D4D4ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "checker_missing_dependency_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        memset(&bad, 0, sizeof(bad));
        bad.checker_id = crec.checker_id;
        bad.checker_id_hash = crec.checker_id_hash;
        bad.min_version = 999u;
        mk_ops(&ops, "user.m2v.p01.checkerDepVersion", 0x9005ull, 1u, LV_CHECKER_FAST,
               &bad, 1u, 0xD5D5D5D5ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "checker_dependency_version_unsatisfied_rejected",
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) ||
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        memset(&bad, 0, sizeof(bad));
        bad.checker_id = "user.m2v.p01.checkerA";
        bad.checker_id_hash = 0xDEADBEEFull; /* wrong hash */
        bad.min_version = 1u;
        mk_ops(&ops, "user.m2v.p01.checkerBadHash", 0x9006ull, 1u, LV_CHECKER_FAST,
               &bad, 1u, 0xD6D6D6D6ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "checker_dependency_hash_mismatch_rejected",
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* self dependency: checker id equals own id */
        memset(&bad, 0, sizeof(bad));
        bad.checker_id = "user.m2v.p01.checkerSelf";
        bad.checker_id_hash = lvmps_fnv1a64(bad.checker_id, strlen(bad.checker_id));
        bad.min_version = 1u;
        mk_ops(&ops, "user.m2v.p01.checkerSelf", 0x9007ull, 1u, LV_CHECKER_FAST,
               &bad, 1u, 0xD7D7D7D7ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "checker_self_dependency_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) ||
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- negative: SLOW checker rejected by M2 type hook host --- */
    {
        mk_ops(&ops, "user.m2v.p01.checkerSlow", 0x9008ull, 1u, LV_CHECKER_SLOW,
               &root_dep, 1u, 0xD8D8D8D8ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "slow_checker_registration_rejected_slow_path_disallowed",
                 (err == LV_E_OUT_OF_SCOPE && rs == LV_REASON_SLOW_PATH_DISALLOWED) ||
                 (err == LV_E_TYPE_MISMATCH && rs == LV_REASON_SLOW_PATH_DISALLOWED),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- negative: base root / self-certification misuse after seal --- */
    {
        mk_ops(&ops, "user.m2v.p01.checkerBadRoot", 0x9009ull, 1u, LV_CHECKER_FAST,
               &root_dep, 1u, 0xD9D9D9D9ull, 1u);
        err = reg_checker(&g_fx, &ops, &crec, &diag);
        rs = diag.reason;
        lv_checker_registration bcreg;
        memset(&bcreg, 0, sizeof(bcreg));
        bcreg.struct_size = (uint32_t)sizeof(bcreg);
        bcreg.origin = LV_TYPE_ORIGIN_BASE_ROOT;
        bcreg.ops = &ops;
        err = g_fx.services.type_system->register_checker(g_fx.services.type_system->ctx,
                                                          &bcreg, &crec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "base_checker_registration_after_seal_rejected",
                 err == LV_E_NOT_READY || err == LV_E_OUT_OF_SCOPE,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* user type claims BASE_ROOT flag */
        m2_user_type_spec spec;
        m2_user_type_spec_default(&spec, 0x9010ull, 0x3010u, "user.m2v.p01.checkerBadRoot",
                                  lvmps_fnv1a64("user.m2v.p01.checkerBadRoot",
                                                strlen("user.m2v.p01.checkerBadRoot")), 1u);
        spec.use_base_flag = 1;
        memset(&trec2, 0, sizeof(trec2));
        trec2.struct_size = (uint32_t)sizeof(trec2);
        err = m2_register_user_type(&g_fx, &spec, &trec2, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_type_base_root_claim_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) ||
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* user type reuses base ID */
        m2_user_type_spec_default(&spec, 0x9011ull, 0x3011u, "user.m2v.p01.checkerBadRoot",
                                  lvmps_fnv1a64("user.m2v.p01.checkerBadRoot",
                                                strlen("user.m2v.p01.checkerBadRoot")), 1u);
        spec.use_base_id = 1;
        memset(&trec2, 0, sizeof(trec2));
        err = m2_register_user_type(&g_fx, &spec, &trec2, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_type_base_id_reuse_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* user type reuses base name */
        m2_user_type_spec_default(&spec, 0x9012ull, 0x3012u, "user.m2v.p01.checkerBadRoot",
                                  lvmps_fnv1a64("user.m2v.p01.checkerBadRoot",
                                                strlen("user.m2v.p01.checkerBadRoot")), 1u);
        spec.use_base_name = 1;
        if (spec.checker_id != NULL) {
            /* spec uses base name; type member is base.memory so root is fine */
        }
        memset(&trec2, 0, sizeof(trec2));
        err = m2_register_user_type(&g_fx, &spec, &trec2, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_type_base_name_spoof_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) ||
                 err == LV_E_TYPE_MISMATCH,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* low tag (< 0x2000) rejected */
        m2_user_type_spec_default(&spec, 0x9013ull, 0x1800u, "user.m2v.p01.checkerBadRoot",
                                  lvmps_fnv1a64("user.m2v.p01.checkerBadRoot",
                                                strlen("user.m2v.p01.checkerBadRoot")), 1u);
        spec.use_low_tag = 0;
        spec.handle_type_tag = 0x1800u;
        memset(&trec2, 0, sizeof(trec2));
        err = m2_register_user_type(&g_fx, &spec, &trec2, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_type_low_tag_rejected",
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- negative: missing members, unrooted member, missing scope/ownership --- */
    {
        lv_type_record tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.struct_size = (uint32_t)sizeof(tmp);
        err = reg_type(&g_fx, 0x9020ull, 1u, 0x3020u, "user.m2v.p01.typeNoMember",
                       "user.m2v.p01.checkerA", crec.checker_id_hash, 1u,
                       0xDEAD0001ull, 1u, LV_TYPE_MEMBER_COMPONENT, &tmp, &diag);
        rs = diag.reason;
        m2_check(&ctx, "composition_member_unregistered_rejected",
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

        /* unrooted member: a user type whose member is itself (not registered) */
        err = reg_type(&g_fx, 0x9021ull, 1u, 0x3021u, "user.m2v.p01.typeSelfMember",
                       "user.m2v.p01.checkerA", crec.checker_id_hash, 1u,
                       0x9021ull, 1u, LV_TYPE_MEMBER_COMPONENT, &tmp, &diag);
        rs = diag.reason;
        m2_check(&ctx, "composition_self_member_rejected",
                 rejected(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) ||
                 rejected(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- no state change on all rejections: stats and record list --- */
    type_stats(&g_fx, &st1);
    m2_check(&ctx, "rejected_registrations_leave_no_partial_records",
             st1.type_count == st0.type_count && /* no rejected registration added a record */
             st1.rejected_types > st0.rejected_types,
             "types %u->%u rejected_types %llu->%llu (expected unchanged types)",
             st0.type_count, st1.type_count,
             (unsigned long long)st0.rejected_types,
             (unsigned long long)st1.rejected_types);

    /* --- lookup negatives --- */
    memset(&trec2, 0, sizeof(trec2));
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              0x9001ull, 99u, &trec2, &diag);
    rs = diag.reason;
    m2_check(&ctx, "get_type_unknown_version_rejected",
             err == LV_E_OUT_OF_SCOPE && rs == LV_REASON_MISSING_COVERAGE,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    memset(&trec2, 0, sizeof(trec2));
    err = g_fx.services.type_system->get_current_type(g_fx.services.type_system->ctx,
                                                      0xDEADBEEFull, &trec2, &diag);
    rs = diag.reason;
    m2_check(&ctx, "get_current_type_unknown_rejected",
             err == LV_E_OUT_OF_SCOPE && rs == LV_REASON_MISSING_COVERAGE,
             "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);

    (void)st2;
    return m2_finish(&ctx);
}
