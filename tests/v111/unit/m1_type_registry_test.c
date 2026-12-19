/* lv-MPS v1.11 unit test (M1.B): type/checker registration, roots,
 * seal phases, immutability and root resolution. Real public ABI and real
 * type-system/base-root implementations; no stubs. */
#include "unit/m1_type_test_util.h"

static lv_err register_user_checker_raw(m1ty_env *e, const lv_checker_ops *ops,
                                        lv_checker_record *out) {
    lv_checker_registration reg;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    reg.ops = ops;
    return e->ts->register_checker(e->ts->ctx, &reg, out, &e->diag);
}

static void fill_checker(m1ty_env *e, lv_checker_ops *ops, const char *id,
                         uint64_t type_id, uint32_t type_version,
                         const lv_checker_dep *deps, uint32_t ndeps) {
    lv_type_record base_rec;
    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    (void)e->ts->get_type(e->ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                          &e->diag);
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_CHECKER_API_VERSION;
    ops->path_class = (uint32_t)LV_CHECKER_FAST;
    ops->version = 1u;
    ops->flags = 0u;
    ops->checker_id = id;
    ops->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops->type_id = type_id;
    ops->type_version = type_version;
    ops->content_hash = lvmps_fnv1a64(id, strlen(id)) ^ UINT64_C(0x4D315459);
    if (ops->content_hash == 0u) {
        ops->content_hash = 1u;
    }
    ops->budget.steps = 1024u;
    ops->budget.bytes = 4096u;
    ops->budget.depth = 8u;
    ops->budget.reserved = 0u;
    ops->dependencies = deps;
    ops->dependency_count = ndeps;
    ops->reserved = 0u;
    ops->ctx = NULL;
    ops->check = m1ty_check_legal;
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    lv_err err;
    const lv_base_type_entry *cat = NULL;
    uint32_t cat_n = 0u;
    lv_type_system_stats st;
    uint32_t i;
    memset(&tc, 0, sizeof(tc));

    err = m1ty_env_start(&e, 1, 0);
    m1ty_check(&tc, "fixture_start", err == LV_OK && e.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m1_type_registry_test");
    }

    /* --- base catalogue and sealed base root ----------------------------- */
    err = lvmps_base_type_catalog(&cat, &cat_n);
    {
        int ok = err == LV_OK && cat != NULL && cat_n == LVMPS_BASE_TYPE_COUNT;
        uint32_t required = 0u;
        for (i = 0u; ok && i < cat_n; ++i) {
            if (cat[i].type_id < LVMPS_BASE_TYPE_FIRST ||
                cat[i].type_id > LVMPS_BASE_TYPE_LAST ||
                cat[i].handle_type_tag != (uint32_t)cat[i].type_id ||
                cat[i].name == NULL || cat[i].name[0] == '\0' ||
                cat[i].flags != 0u) {
                ok = 0;
            }
            if (cat[i].required != 0u) {
                required++;
            }
        }
        m1ty_check(&tc, "base_catalogue_11_with_4_required",
                   ok && required == 4u, "count=%u required=%u", cat_n,
                   required);
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ts->stats(e.ts->ctx, &st, &e.diag);
    m1ty_check(&tc, "sealed_base_root_stats",
               err == LV_OK && st.sealed == 1u && st.base_type_count == 11u &&
                   st.base_checker_count == 11u && st.type_count == 11u &&
                   st.checker_count == 11u,
               "err=%s sealed=%u bt=%u bc=%u t=%u c=%u", lvmps_err_name(err),
               st.sealed, st.base_type_count, st.base_checker_count,
               st.type_count, st.checker_count);

    /* Required base types are valid BASE_ROOT records with resolved root. */
    {
        int roots_ok = 1;
        for (i = 0u; i < cat_n; ++i) {
            lv_type_record rec;
            lv_type_root_info ri;
            if (cat[i].required == 0u) {
                continue;
            }
            memset(&rec, 0, sizeof(rec));
            rec.struct_size = (uint32_t)sizeof(rec);
            err = e.ts->get_type(e.ts->ctx, cat[i].type_id, 1u, &rec, &e.diag);
            if (err != LV_OK) {
                roots_ok = 0;
                continue;
            }
            memset(&ri, 0, sizeof(ri));
            ri.struct_size = (uint32_t)sizeof(ri);
            err = e.ts->resolve_root(e.ts->ctx, cat[i].type_id, 1u, &ri,
                                     &e.diag);
            if (rec.origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT ||
                (rec.flags & (uint32_t)LV_TYPE_FLAG_BASE_ROOT) == 0u ||
                rec.handle_type_tag != (uint32_t)cat[i].type_id ||
                rec.type_id_name == NULL ||
                strcmp(rec.type_id_name, cat[i].name) != 0 ||
                lvmps_fnv1a64(rec.model.bytes, rec.model.len) !=
                    rec.model.content_hash ||
                rec.model.content_hash == 0u ||
                rec.scope.summary == NULL || rec.scope.summary[0] == '\0' ||
                rec.scope.residual_note == NULL ||
                rec.scope.residual_note[0] == '\0' ||
                (rec.checker.flags & (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) ==
                    0u ||
                rec.checker.content_hash == 0u ||
                rec.checker.budget.steps == 0u ||
                rec.checker.budget.bytes == 0u ||
                rec.checker.budget.depth == 0u ||
                rec.ownership.dimensions == 0u ||
                (rec.ownership.dimensions &
                 ~(uint32_t)LV_OWNERSHIP_DIM_MASK) != 0u ||
                rec.ownership.default_owner == NULL ||
                err != LV_OK || ri.depth != 0u ||
                ri.root_type_id != cat[i].type_id ||
                ri.root_type_version != 1u || ri.root_checker_id == NULL ||
                strcmp(ri.root_checker_id, rec.checker.checker_id) != 0) {
                roots_ok = 0;
            }
        }
        m1ty_check(&tc, "required_base_roots_valid", roots_ok, "see loop");
    }
    {
        lv_type_record rec;
        lv_type_root_info ri;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = e.ts->get_type_by_tag(e.ts->ctx, (uint32_t)LV_BASE_TYPE_CPU, 1u,
                                    &rec, &e.diag);
        memset(&ri, 0, sizeof(ri));
        ri.struct_size = (uint32_t)sizeof(ri);
        lvmps_diag_clear(&e.diag);
        {
            lv_err e2 = e.ts->resolve_root(e.ts->ctx, LV_BASE_TYPE_GPU, 1u,
                                           &ri, &e.diag);
            m1ty_check(&tc, "base_tag_lookup_and_gpu_extension_root",
                       err == LV_OK && rec.type_id == LV_BASE_TYPE_CPU &&
                           e2 == LV_OK && ri.depth == 0u &&
                           ri.root_type_id == LV_BASE_TYPE_GPU,
                       "tag_err=%s gpu_err=%s depth=%u root=0x%llx",
                       lvmps_err_name(err), lvmps_err_name(e2), ri.depth,
                       (unsigned long long)ri.root_type_id);
        }
    }

    /* --- valid USER checker + rooted type --------------------------------- */
    m1ty_pair pair;
    m1ty_obs obs;
    memset(&obs, 0, sizeof(obs));
    err = m1ty_add_pair(&e, UINT64_C(0x3000), 0x3000u, "root1",
                        m1ty_check_legal, &obs, &pair);
    m1ty_check(&tc, "user_pair_registers", err == LV_OK &&
                   pair.type.origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
                   (pair.type.flags & (uint32_t)LV_TYPE_FLAG_BASE_ROOT) == 0u,
               "err=%s reason=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason));
    {
        lv_type_root_info ri;
        memset(&ri, 0, sizeof(ri));
        ri.struct_size = (uint32_t)sizeof(ri);
        err = e.ts->resolve_root(e.ts->ctx, UINT64_C(0x3000), 1u, &ri, &e.diag);
        m1ty_check(&tc, "user_type_rooted_depth1_at_base_memory",
                   err == LV_OK && ri.depth == 1u && ri.type_id == 0x3000u &&
                       ri.root_type_id == LV_BASE_TYPE_MEMORY &&
                       ri.root_checker_id != NULL &&
                       strcmp(ri.root_checker_id,
                              "base.checker.memory") == 0,
                   "err=%s depth=%u root=0x%llx", lvmps_err_name(err),
                   ri.depth, (unsigned long long)ri.root_type_id);
    }
    m1ty_check(&tc, "checker_binding_copies_declared_budget_and_deps",
               pair.type.checker.budget.steps == 200000u &&
                   pair.type.checker.budget.bytes == 65536u &&
                   pair.type.checker.budget.depth == 16u &&
                   pair.type.checker.dependency_count == 1u &&
                   pair.type.checker.deps != NULL &&
                   pair.type.checker.deps[0].checker_id != NULL &&
                   pair.type.checker.content_hash != 0u,
               "budget=%llu/%llu/%u deps=%u",
               (unsigned long long)pair.type.checker.budget.steps,
               (unsigned long long)pair.type.checker.budget.bytes,
               pair.type.checker.budget.depth,
               pair.type.checker.dependency_count);

    /* Idempotent same content; changed content for the same version fails. */
    {
        lv_type_record rec;
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_type_registration treg;
        lv_err e1;
        lv_err e2;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = m1ty_build_minimal_model("user.m1ty.root1", model, sizeof(model),
                                       &mlen, &mhash);
        if (err == LV_OK) {
            m1ty_fill_type_registration(&treg, UINT64_C(0x3000), 0x3000u,
                                        pair.type_name, pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            e1 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_fill_type_registration(&treg, UINT64_C(0x3000), 0x3000u,
                                        "user.m1ty.type.changed",
                                        pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            e2 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "type_version_immutable_idempotent_vs_mismatch",
                       e1 == LV_OK && e2 == LV_E_TYPE_MISMATCH &&
                           rec.content_hash != 0u,
                       "same=%s changed=%s", lvmps_err_name(e1),
                       lvmps_err_name(e2));
        } else {
            m1ty_check(&tc, "type_version_immutable_idempotent_vs_mismatch", 0,
                       "model build %s", lvmps_err_name(err));
        }
    }

    /* --- new version supersedes; old remains retrievable ----------------- */
    {
        lv_checker_ops ops2;
        lv_checker_dep dep;
        lv_checker_registration creg;
        lv_checker_record crec;
        lv_type_registration treg;
        lv_type_record old_rec;
        lv_type_record new_rec;
        lv_type_record base_rec;
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_err e2;

        memset(&base_rec, 0, sizeof(base_rec));
        base_rec.struct_size = (uint32_t)sizeof(base_rec);
        (void)e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                             &e.diag);
        memset(&dep, 0, sizeof(dep));
        dep.checker_id = base_rec.checker.checker_id;
        dep.checker_id_hash = base_rec.checker.checker_id_hash;
        dep.min_version = base_rec.checker.checker_version;
        fill_checker(&e, &ops2, "user.m1ty.checker.root1v2",
                     UINT64_C(0x3000), 2u, &dep, 1u);
        memset(&creg, 0, sizeof(creg));
        creg.struct_size = (uint32_t)sizeof(creg);
        creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
        creg.ops = &ops2;
        memset(&crec, 0, sizeof(crec));
        crec.struct_size = (uint32_t)sizeof(crec);
        err = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
        e2 = m1ty_build_minimal_model("user.m1ty.root1v2", model,
                                      sizeof(model), &mlen, &mhash);
        if (err == LV_OK && e2 == LV_OK) {
            m1ty_fill_type_registration(&treg, UINT64_C(0x3000), 0x3000u,
                                        pair.type_name, ops2.checker_id,
                                        ops2.checker_id_hash, 1u, model, mlen,
                                        mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            treg.type_version = 2u;
            treg.composition.members = NULL;
            treg.composition.member_count = 0u;
            /* keep a member chain: base.memory */
            {
                static lv_type_ref v2member;
                static lv_type_composition v2comp;
                v2member.type_id = LV_BASE_TYPE_MEMORY;
                v2member.type_version = 1u;
                v2member.role = (uint32_t)LV_TYPE_MEMBER_COMPONENT;
                v2member.flags = 0u;
                v2comp = treg.composition;
                v2comp.members = &v2member;
                v2comp.member_count = 1u;
                treg.composition = v2comp;
            }
            e2 = e.ts->register_type(e.ts->ctx, &treg, &new_rec, &e.diag);
            memset(&old_rec, 0, sizeof(old_rec));
            old_rec.struct_size = (uint32_t)sizeof(old_rec);
            {
                lv_err eo = e.ts->get_type(e.ts->ctx, UINT64_C(0x3000), 1u,
                                           &old_rec, &e.diag);
                lv_err en = e.ts->get_type(e.ts->ctx, UINT64_C(0x3000), 2u,
                                           &new_rec, &e.diag);
                m1ty_check(&tc, "new_version_supersedes_old_retrievable",
                           e2 == LV_OK && eo == LV_OK && en == LV_OK &&
                               old_rec.status ==
                                   (uint32_t)LV_TYPE_STATUS_SUPERSEDED &&
                               new_rec.status ==
                                   (uint32_t)LV_TYPE_STATUS_REGISTERED &&
                               new_rec.content_hash != old_rec.content_hash,
                           "reg=%s old=%s new=%s old_status=%u new_status=%u",
                           lvmps_err_name(e2), lvmps_err_name(eo),
                           lvmps_err_name(en), old_rec.status,
                           new_rec.status);
            }
        } else {
            m1ty_check(&tc, "new_version_supersedes_old_retrievable", 0,
                       "setup checker=%s model=%s", lvmps_err_name(err),
                       lvmps_err_name(e2));
        }
    }

    /* --- negative registration classes ------------------------------------ */
    {
        lv_type_record rec;
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_type_registration treg;
        lv_err rerr;

        err = m1ty_build_minimal_model("user.m1ty.neg", model, sizeof(model),
                                       &mlen, &mhash);
        if (err != LV_OK) {
            m1ty_check(&tc, "negative_classes_setup", 0, "model %s",
                       lvmps_err_name(err));
        } else {
            /* base ID / base tag / low tag / base name / BASE_ROOT claim */
            m1ty_fill_type_registration(&treg, LV_BASE_TYPE_MEMORY, 0x3001u,
                                        "user.m1ty.spoof.id", pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_base_id_rejected", rerr == LV_E_OUT_OF_SCOPE,
                       "err=%s", lvmps_err_name(rerr));

            m1ty_fill_type_registration(&treg, UINT64_C(0x3002),
                                        (uint32_t)LV_BASE_TYPE_MEMORY,
                                        "user.m1ty.spoof.tag", pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_base_tag_rejected", rerr == LV_E_OUT_OF_SCOPE,
                       "err=%s", lvmps_err_name(rerr));

            m1ty_fill_type_registration(&treg, UINT64_C(0x3003), 0x3003u,
                                        "user.m1ty.spoof.lowtag",
                                        pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            treg.handle_type_tag = 0x1500u;
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_low_tag_rejected", rerr == LV_E_OUT_OF_SCOPE,
                       "err=%s", lvmps_err_name(rerr));

            m1ty_fill_type_registration(&treg, UINT64_C(0x3004), 0x3004u,
                                        LVMPS_BASE_TYPE_MEMORY_NAME,
                                        pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_base_name_spoof_rejected",
                       rerr == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(rerr));

            m1ty_fill_type_registration(&treg, UINT64_C(0x3005), 0x3005u,
                                        "user.m1ty.spoof.flag",
                                        "user.m1ty.checker.missing",
                                        UINT64_C(0x1234), 1u, model, mlen,
                                        mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            treg.flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_base_root_claim_rejected",
                       rerr == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(rerr));

            /* missing checker and checker bound elsewhere */
            m1ty_fill_type_registration(&treg, UINT64_C(0x3006), 0x3006u,
                                        "user.m1ty.missing.checker",
                                        "user.m1ty.checker.missing",
                                        UINT64_C(0x1234), 1u, model, mlen,
                                        mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_missing_checker_rejected",
                       rerr == LV_E_TYPE_MISMATCH, "err=%s reason=%s",
                       lvmps_err_name(rerr), lvmps_reason_name(e.diag.reason));

            m1ty_fill_type_registration(&treg, UINT64_C(0x3007), 0x3007u,
                                        "user.m1ty.bound.elsewhere",
                                        pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_checker_bound_elsewhere_rejected",
                       rerr == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(rerr));

            /* self member and missing member (checker bound to this type) */
            {
                lv_checker_ops ck;
                lv_checker_dep dep;
                lv_checker_registration creg;
                lv_checker_record crec;
                lv_type_record base_rec;
                memset(&base_rec, 0, sizeof(base_rec));
                base_rec.struct_size = (uint32_t)sizeof(base_rec);
                (void)e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u,
                                     &base_rec, &e.diag);
                memset(&dep, 0, sizeof(dep));
                dep.checker_id = base_rec.checker.checker_id;
                dep.checker_id_hash = base_rec.checker.checker_id_hash;
                dep.min_version = base_rec.checker.checker_version;
                fill_checker(&e, &ck, "user.m1ty.checker.selfmember",
                             UINT64_C(0x3008), 1u, &dep, 1u);
                memset(&creg, 0, sizeof(creg));
                creg.struct_size = (uint32_t)sizeof(creg);
                creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
                creg.ops = &ck;
                memset(&crec, 0, sizeof(crec));
                crec.struct_size = (uint32_t)sizeof(crec);
                (void)e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);

                m1ty_fill_type_registration(&treg, UINT64_C(0x3008), 0x3008u,
                                            "user.m1ty.selfmember",
                                            ck.checker_id, ck.checker_id_hash,
                                            1u, model, mlen, mhash, NULL, NULL,
                                            UINT64_C(0x3008), 1u);
                rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
                m1ty_check(&tc, "user_self_member_rejected",
                           rerr == LV_E_OUT_OF_SCOPE, "err=%s",
                           lvmps_err_name(rerr));

                m1ty_fill_type_registration(&treg, UINT64_C(0x3008), 0x3008u,
                                            "user.m1ty.selfmember",
                                            ck.checker_id, ck.checker_id_hash,
                                            1u, model, mlen, mhash, NULL, NULL,
                                            UINT64_C(0x2FFF), 1u);
                rerr = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
                m1ty_check(&tc, "user_missing_member_rejected",
                           rerr == LV_E_OUT_OF_SCOPE, "err=%s",
                           lvmps_err_name(rerr));
            }

            /* incomplete registrations: model, scope, composition, ownership */
            {
                lv_type_record rec2;
                lv_err i1;
                lv_err i2;
                lv_err i3;
                lv_err i4;
                m1ty_fill_type_registration(&treg, UINT64_C(0x3009), 0x3009u,
                                            "user.m1ty.incomplete",
                                            pair.checker_id,
                                            pair.checker.checker_id_hash, 1u,
                                            model, mlen, mhash, NULL, NULL,
                                            LV_BASE_TYPE_MEMORY, 1u);
                treg.model.len = 0u;
                i1 = e.ts->register_type(e.ts->ctx, &treg, &rec2, &e.diag);
                m1ty_fill_type_registration(&treg, UINT64_C(0x3009), 0x3009u,
                                            "user.m1ty.incomplete",
                                            pair.checker_id,
                                            pair.checker.checker_id_hash, 1u,
                                            model, mlen, mhash, NULL, NULL,
                                            LV_BASE_TYPE_MEMORY, 1u);
                treg.scope.summary = NULL;
                i2 = e.ts->register_type(e.ts->ctx, &treg, &rec2, &e.diag);
                m1ty_fill_type_registration(&treg, UINT64_C(0x3009), 0x3009u,
                                            "user.m1ty.incomplete",
                                            pair.checker_id,
                                            pair.checker.checker_id_hash, 1u,
                                            model, mlen, mhash, NULL, NULL,
                                            LV_BASE_TYPE_MEMORY, 1u);
                treg.composition.constructors = NULL;
                treg.composition.constructor_count = 0u;
                treg.composition.fields = NULL;
                treg.composition.field_count = 0u;
                treg.composition.protocols = NULL;
                treg.composition.protocol_count = 0u;
                treg.composition.effect_specs = NULL;
                treg.composition.effect_spec_count = 0u;
                treg.composition.members = NULL;
                treg.composition.member_count = 0u;
                i3 = e.ts->register_type(e.ts->ctx, &treg, &rec2, &e.diag);
                m1ty_fill_type_registration(&treg, UINT64_C(0x3009), 0x3009u,
                                            "user.m1ty.incomplete",
                                            pair.checker_id,
                                            pair.checker.checker_id_hash, 1u,
                                            model, mlen, mhash, NULL, NULL,
                                            LV_BASE_TYPE_MEMORY, 1u);
                treg.ownership.dimensions = 0u;
                i4 = e.ts->register_type(e.ts->ctx, &treg, &rec2, &e.diag);
                m1ty_check(&tc, "incomplete_model_scope_composition_ownership",
                           i1 == LV_E_TYPE_MISMATCH &&
                               i2 == LV_E_TYPE_MISMATCH &&
                               i3 == LV_E_TYPE_MISMATCH &&
                               i4 == LV_E_TYPE_MISMATCH,
                           "model=%s scope=%s comp=%s own=%s",
                           lvmps_err_name(i1), lvmps_err_name(i2),
                           lvmps_err_name(i3), lvmps_err_name(i4));
            }
        }
    }

    /* --- checker negatives ------------------------------------------------ */
    {
        lv_checker_ops ops;
        lv_checker_dep dep;
        lv_checker_record crec;
        lv_err e1;
        lv_err e2;
        lv_err e3;
        lv_err e4;
        lv_err e5;

        /* zero budget: L0-03 requires an explicitly declared non-zero budget */
        fill_checker(&e, &ops, "user.m1ty.checker.zerobudget", 0x3100u, 1u,
                     NULL, 0u);
        ops.budget.steps = 0u;
        e1 = register_user_checker_raw(&e, &ops, &crec);

        /* unrooted (no dependencies) */
        fill_checker(&e, &ops, "user.m1ty.checker.unrooted", 0x3101u, 1u, NULL,
                     0u);
        e2 = register_user_checker_raw(&e, &ops, &crec);

        /* self dependency */
        memset(&dep, 0, sizeof(dep));
        dep.checker_id = "user.m1ty.checker.selfdep";
        dep.checker_id_hash =
            lvmps_fnv1a64(dep.checker_id, strlen(dep.checker_id));
        dep.min_version = 1u;
        fill_checker(&e, &ops, "user.m1ty.checker.selfdep", 0x3102u, 1u, &dep,
                     1u);
        e3 = register_user_checker_raw(&e, &ops, &crec);

        /* unknown dependency */
        dep.checker_id = "user.m1ty.checker.doesnotexist";
        dep.checker_id_hash =
            lvmps_fnv1a64(dep.checker_id, strlen(dep.checker_id));
        fill_checker(&e, &ops, "user.m1ty.checker.unknowndep", 0x3103u, 1u,
                     &dep, 1u);
        e4 = register_user_checker_raw(&e, &ops, &crec);

        /* SLOW path cannot be hosted by the fast M1 type hook */
        fill_checker(&e, &ops, "user.m1ty.checker.slow", 0x3104u, 1u, NULL, 0u);
        ops.path_class = (uint32_t)LV_CHECKER_SLOW;
        e5 = register_user_checker_raw(&e, &ops, &crec);

        m1ty_check(&tc, "checker_zero_budget_rejected",
                   e1 == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(e1));
        m1ty_check(&tc, "checker_unrooted_self_unknown_slow_rejected",
                   e2 == LV_E_OUT_OF_SCOPE && e3 == LV_E_OUT_OF_SCOPE &&
                       e4 == LV_E_OUT_OF_SCOPE && e5 == LV_E_OUT_OF_SCOPE,
                   "unrooted=%s self=%s unknown=%s slow=%s",
                   lvmps_err_name(e2), lvmps_err_name(e3),
                   lvmps_err_name(e4), lvmps_err_name(e5));
    }

    /* --- seal preconditions and phase rules ------------------------------- */
    {
        m1ty_env e2;
        lv_checker_ops ops;
        lv_checker_record crec;
        lv_checker_registration creg;
        lv_err s1;
        lv_err s2;
        lv_err u1;
        lv_err b1;
        lv_err s3;
        m1ty_env_zero(&e2);
        err = m1ty_env_start(&e2, 0, 0);
        if (err != LV_OK) {
            m1ty_check(&tc, "pre_seal_env_start", 0, "err=%s",
                       lvmps_err_name(err));
        } else {
            fill_checker(&e2, &ops, "user.m1ty.checker.preseal", 0x3200u, 1u,
                         NULL, 0u);
            u1 = register_user_checker_raw(&e2, &ops, &crec);
            s1 = e2.ts->seal(e2.ts->ctx, &e2.diag);
            m1ty_check(&tc, "pre_seal_rejects_user_checker_and_seal",
                       u1 == LV_E_NOT_READY && s1 == LV_E_NOT_READY &&
                           e2.diag.reason == LV_REASON_MISSING_COVERAGE,
                       "user=%s seal=%s reason=%s", lvmps_err_name(u1),
                       lvmps_err_name(s1), lvmps_reason_name(e2.diag.reason));
            /* Register the base.memory root checker but no base types. */
            memset(&ops, 0, sizeof(ops));
            fill_checker(&e2, &ops, LVMPS_BASE_CHECKER_MEMORY_ID,
                         LV_BASE_TYPE_MEMORY, 1u, NULL, 0u);
            memset(&creg, 0, sizeof(creg));
            creg.struct_size = (uint32_t)sizeof(creg);
            creg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
            creg.ops = &ops;
            memset(&crec, 0, sizeof(crec));
            crec.struct_size = (uint32_t)sizeof(crec);
            b1 = e2.ts->register_checker(e2.ts->ctx, &creg, &crec, &e2.diag);
            s2 = e2.ts->seal(e2.ts->ctx, &e2.diag);
            m1ty_check(&tc, "seal_requires_required_base_types",
                       b1 == LV_OK && s2 == LV_E_NOT_READY &&
                           e2.diag.reason == LV_REASON_MISSING_COVERAGE,
                       "checker=%s seal=%s reason=%s", lvmps_err_name(b1),
                       lvmps_err_name(s2), lvmps_reason_name(e2.diag.reason));
            /* Wrong base checker id is rejected before seal. */
            memset(&ops, 0, sizeof(ops));
            fill_checker(&e2, &ops, "base.checker.forged", LV_BASE_TYPE_CPU,
                         1u, NULL, 0u);
            creg.ops = &ops;
            s3 = e2.ts->register_checker(e2.ts->ctx, &creg, &crec, &e2.diag);
            m1ty_check(&tc, "base_checker_canonical_id_required",
                       s3 == LV_E_OUT_OF_SCOPE, "err=%s",
                       lvmps_err_name(s3));
        }
        m1ty_env_stop(&e2);
    }

    /* --- base registration after seal is rejected ------------------------- */
    {
        lv_type_registration treg;
        lv_type_record rec;
        lv_checker_ops ops;
        lv_checker_registration creg;
        lv_checker_record crec;
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_err e1;
        lv_err e2;
        memset(&ops, 0, sizeof(ops));
        fill_checker(&e, &ops, LVMPS_BASE_CHECKER_MEMORY_ID,
                     LV_BASE_TYPE_MEMORY, 1u, NULL, 0u);
        memset(&creg, 0, sizeof(creg));
        creg.struct_size = (uint32_t)sizeof(creg);
        creg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
        creg.ops = &ops;
        memset(&crec, 0, sizeof(crec));
        crec.struct_size = (uint32_t)sizeof(crec);
        e1 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
        err = m1ty_build_minimal_model("base.memory", model, sizeof(model),
                                       &mlen, &mhash);
        memset(&treg, 0, sizeof(treg));
        m1ty_fill_type_registration(&treg, LV_BASE_TYPE_MEMORY,
                                    (uint32_t)LV_BASE_TYPE_MEMORY,
                                    LVMPS_BASE_TYPE_MEMORY_NAME,
                                    LVMPS_BASE_CHECKER_MEMORY_ID,
                                    lvmps_fnv1a64(LVMPS_BASE_CHECKER_MEMORY_ID,
                                                  strlen(LVMPS_BASE_CHECKER_MEMORY_ID)),
                                    1u, model, mlen, mhash, NULL, NULL,
                                    LV_BASE_TYPE_MEMORY, 1u);
        treg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
        treg.flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
        treg.checker.flags = (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT;
        e2 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
        m1ty_check(&tc, "base_checker_and_type_after_seal_rejected",
                   e1 == LV_E_NOT_READY && e2 == LV_E_NOT_READY &&
                       e.diag.reason == LV_REASON_NOT_READY,
                   "checker=%s type=%s reason=%s", lvmps_err_name(e1),
                   lvmps_err_name(e2), lvmps_reason_name(e.diag.reason));
    }

    /* Unknown lookups are named failures. */
    {
        lv_type_record rec;
        lv_checker_record crec;
        lv_type_root_info ri;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        memset(&crec, 0, sizeof(crec));
        crec.struct_size = (uint32_t)sizeof(crec);
        memset(&ri, 0, sizeof(ri));
        ri.struct_size = (uint32_t)sizeof(ri);
        err = e.ts->get_type(e.ts->ctx, UINT64_C(0x9999), 1u, &rec, &e.diag);
        m1ty_check(&tc, "unknown_type_lookup_named",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        err = e.ts->get_checker(e.ts->ctx, "user.m1ty.no.such", 1u, &crec,
                                &e.diag);
        m1ty_check(&tc, "unknown_checker_lookup_named",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        err = e.ts->resolve_root(e.ts->ctx, UINT64_C(0x9999), 1u, &ri,
                                 &e.diag);
        m1ty_check(&tc, "unknown_root_lookup_named",
                   err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m1_type_registry_test");
}
