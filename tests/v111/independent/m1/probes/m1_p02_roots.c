/* M1-P02 base type/checker roots, chain closure, cycle/self-certification
 * rejection. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_model.h"
#include "m1_probe_common.h"

#include <stdio.h>
#include <string.h>

static lv_err reg_checker_raw(m1_fixture *fx, const lv_checker_ops *ops,
                              lv_checker_record *rec, lv_diag *diag) {
    return m1_register_user_checker(fx, ops, rec, diag);
}

static void fill_checker_ops(lv_checker_ops *ops, const char *id,
                             uint64_t type_id, const lv_checker_dep *deps,
                             uint32_t ndeps, void *ctx) {
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_CHECKER_API_VERSION;
    ops->path_class = LV_CHECKER_FAST;
    ops->version = 1u;
    ops->checker_id = id;
    ops->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops->type_id = type_id;
    ops->type_version = 1u;
    ops->content_hash = lvmps_fnv1a64(id, strlen(id)) ^ 0x1234567890ABCDEFull;
    if (ops->content_hash == 0u) ops->content_hash = 1u;
    ops->budget.steps = 200000ull;
    ops->budget.bytes = 65536ull;
    ops->budget.depth = 8u;
    ops->budget.reserved = 0u;
    ops->dependencies = deps;
    ops->dependency_count = ndeps;
    ops->ctx = ctx;
    ops->check = m1_check_legal;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P02", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.type_system != NULL &&
             fx.services.kernel_auth != NULL && fx.services.constraint != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);
    const lv_type_system_ops *ts = fx.services.type_system;

    /* --- base catalogue and base root set -------------------------------- */
    const lv_base_type_entry *cat = NULL;
    uint32_t cat_n = 0u;
    err = lvmps_base_type_catalog(&cat, &cat_n);
    int cat_ok = (err == LV_OK && cat != NULL && cat_n == LVMPS_BASE_TYPE_COUNT);
    uint32_t required_n = 0u;
    for (uint32_t i = 0; cat_ok && i < cat_n; i++) {
        if (cat[i].type_id < LVMPS_BASE_TYPE_FIRST || cat[i].type_id > LVMPS_BASE_TYPE_LAST ||
            cat[i].handle_type_tag != (uint32_t)cat[i].type_id || cat[i].name == NULL ||
            cat[i].name[0] == '\0') {
            cat_ok = 0;
        }
        if (cat[i].required) required_n++;
    }
    m1_check(&tc, "base_catalogue_complete", cat_ok && required_n == 4u,
             "err=%s count=%u required=%u", lvmps_err_name(err), cat_n, required_n);

    lv_type_system_stats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = ts->stats(ts->ctx, &st, &diag);
    m1_check(&tc, "type_system_sealed_with_base_root",
             err == LV_OK && st.sealed == 1u && st.base_checker_count >= 1u &&
             st.base_type_count >= 4u,
             "err=%s sealed=%u base_checkers=%u base_types=%u", lvmps_err_name(err),
             st.sealed, st.base_checker_count, st.base_type_count);

    int base_ok = 1;
    uint32_t base_registered = 0u;
    lv_checker_dep mem_dep;
    memset(&mem_dep, 0, sizeof(mem_dep));
    err = m1_root_dep(&fx, &mem_dep, NULL, NULL, &diag);
    m1_check(&tc, "base_memory_root_resolvable", err == LV_OK &&
             mem_dep.checker_id != NULL && mem_dep.checker_id_hash != 0u &&
             mem_dep.min_version != 0u,
             "err=%s checker=%s", lvmps_err_name(err),
             mem_dep.checker_id ? mem_dep.checker_id : "?");

    for (uint32_t i = 0; i < cat_n; i++) {
        lv_type_record rec;
        lv_type_root_info ri;
        if (!cat[i].required) continue;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = ts->get_type(ts->ctx, cat[i].type_id, 1u, &rec, &diag);
        if (err != LV_OK) { base_ok = 0; continue; }
        base_registered++;
        memset(&ri, 0, sizeof(ri));
        ri.struct_size = (uint32_t)sizeof(ri);
        lv_err rerr = ts->resolve_root(ts->ctx, cat[i].type_id, 1u, &ri, &diag);
        if (rec.origin != LV_TYPE_ORIGIN_BASE_ROOT ||
            (rec.flags & LV_TYPE_FLAG_BASE_ROOT) == 0u ||
            rec.handle_type_tag != (uint32_t)cat[i].type_id ||
            rec.type_id_name == NULL || strcmp(rec.type_id_name, cat[i].name) != 0 ||
            rec.model.len == 0u || rec.model.content_hash == 0u ||
            rec.model.content_hash != lvmps_fnv1a64(rec.model.bytes, rec.model.len) ||
            rec.scope.summary == NULL || rec.scope.summary[0] == '\0' ||
            rec.scope.residual_note == NULL || rec.scope.residual_note[0] == '\0' ||
            rec.checker.checker_id == NULL || rec.checker.checker_id[0] == '\0' ||
            (rec.checker.flags & LV_CHECKER_REF_FLAG_BASE_ROOT) == 0u ||
            rec.checker.content_hash == 0u || rec.checker.budget.steps == 0u ||
            rec.checker.budget.bytes == 0u || rec.checker.budget.depth == 0u ||
            rec.ownership.dimensions == 0u ||
            (rec.ownership.dimensions & ~LV_OWNERSHIP_DIM_MASK) != 0u ||
            rec.ownership.default_owner == NULL || rec.ownership.default_owner[0] == '\0' ||
            (rec.ownership.transfer_rule_count + rec.ownership.end_action_count +
             rec.ownership.obligation_count + rec.ownership.derivation_rule_count) == 0u ||
            rerr != LV_OK || ri.depth != 0u || ri.root_type_id != cat[i].type_id ||
            ri.root_checker_id == NULL || ri.root_checker_id[0] == '\0') {
            base_ok = 0;
        }
        err = ts->get_type_by_tag(ts->ctx, (uint32_t)cat[i].type_id, 1u, &rec, &diag);
        if (err != LV_OK) base_ok = 0;
    }
    m1_check(&tc, "base_required_root_records_valid", base_ok && base_registered == 4u,
             "registered_required=%u", base_registered);

    /* --- base registration after seal is rejected ------------------------ */
    {
        m1_user_type_spec spec;
        lv_type_record rec;
        m1_user_type_spec_default(&spec, LV_BASE_TYPE_MEMORY, LV_BASE_TYPE_MEMORY,
                                  mem_dep.checker_id, mem_dep.checker_id_hash, 1u);
        spec.use_base_flag = 1;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "base_id_after_seal_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    }
    {
        lv_checker_ops ops;
        lv_checker_record rec;
        lv_checker_dep dep = mem_dep;
        fill_checker_ops(&ops, "user.m1v.base_checker_claim", 0x2000u, &dep, 1u, NULL);
        lv_checker_registration reg;
        memset(&reg, 0, sizeof(reg));
        reg.struct_size = (uint32_t)sizeof(reg);
        reg.origin = LV_TYPE_ORIGIN_BASE_ROOT;
        reg.ops = &ops;
        err = ts->register_checker(ts->ctx, &reg, &rec, &diag);
        m1_check(&tc, "base_checker_after_seal_rejected", err == LV_E_NOT_READY,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    }

    /* --- valid USER checker + type rooted at base.memory ----------------- */
    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2000u, 0x2000u, "p02", m1_check_legal, NULL, &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK,
             "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));
    if (err == LV_OK) {
        lv_type_root_info ri;
        memset(&ri, 0, sizeof(ri));
        ri.struct_size = (uint32_t)sizeof(ri);
        lv_err rerr = ts->resolve_root(ts->ctx, pair.type_id, 1u, &ri, &diag);
        m1_check(&tc, "user_type_rooted_at_base",
                 pair.type.origin == LV_TYPE_ORIGIN_USER &&
                 (pair.type.flags & LV_TYPE_FLAG_BASE_ROOT) == 0u &&
                 pair.type.checker.checker_id != NULL &&
                 (pair.type.checker.flags & LV_CHECKER_REF_FLAG_BASE_ROOT) == 0u &&
                 pair.type.checker.dependency_count >= 1u &&
                 pair.type.checker.content_hash != 0u &&
                 pair.type.model.len > 0u && pair.type.ownership.dimensions != 0u &&
                 rerr == LV_OK && ri.depth >= 1u &&
                 ri.root_type_id == LV_BASE_TYPE_MEMORY &&
                 ri.root_checker_id != NULL &&
                 strcmp(ri.root_checker_id, mem_dep.checker_id) == 0,
                 "resolve_err=%s depth=%u root_type=0x%llx root_checker=%s",
                 lvmps_err_name(rerr), ri.depth, (unsigned long long)ri.root_type_id,
                 ri.root_checker_id ? ri.root_checker_id : "?");
    }

    /* --- user type negatives --------------------------------------------- */
    {
        m1_user_type_spec spec;
        lv_type_record rec;
        /* base ID misuse by user origin */
        m1_user_type_spec_default(&spec, LV_BASE_TYPE_MEMORY, 0x2001u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.spoof.baseid";
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_base_id_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* base tag misuse by user */
        m1_user_type_spec_default(&spec, 0x2002u, LV_BASE_TYPE_MEMORY,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.spoof.basetag";
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_base_tag_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* low user tag (< 0x2000) */
        m1_user_type_spec_default(&spec, 0x2003u, 0x2003u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.badtag";
        spec.use_low_tag = 1;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_low_tag_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* base name spoofing */
        m1_user_type_spec_default(&spec, 0x2004u, 0x2004u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.spoof.basename";
        spec.use_base_name = 1;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_base_name_spoof_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* BASE_ROOT claim by user */
        m1_user_type_spec_default(&spec, 0x2005u, 0x2005u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.spoof.baseroot";
        spec.use_base_flag = 1;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_base_root_claim_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    {
        /* missing/unregistered checker */
        m1_user_type_spec spec;
        lv_type_record rec;
        m1_user_type_spec_default(&spec, 0x2006u, 0x2006u,
                                  "user.m1v.checker.missing", 0xABC123ull, 1u);
        spec.name = "user.m1v.missing.checker";
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_missing_checker_rejected", err == LV_E_TYPE_MISMATCH,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));

        /* checker bound to another type */
        spec.checker_id = pair.checker_id;
        spec.checker_hash = pair.checker.checker_id_hash;
        spec.name = "user.m1v.checker.bound.elsewhere";
        spec.type_id = 0x2007u;
        spec.handle_type_tag = 0x2007u;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_checker_type_mismatch_rejected",
                 err == LV_E_TYPE_MISMATCH || err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }
    {
        /* incomplete registrations: model/scope/composition/ownership */
        m1_user_type_spec spec;
        lv_type_record rec;
        lv_err e1, e2, e3, e4;
        m1_user_type_spec_default(&spec, 0x2008u, 0x2008u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.incomplete";
        spec.omit_model = 1;
        e1 = m1_register_user_type(&fx, &spec, &rec, &diag);
        spec.omit_model = 0; spec.omit_scope = 1;
        e2 = m1_register_user_type(&fx, &spec, &rec, &diag);
        spec.omit_scope = 0; spec.omit_composition = 1;
        e3 = m1_register_user_type(&fx, &spec, &rec, &diag);
        spec.omit_composition = 0; spec.omit_ownership = 1;
        e4 = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_incomplete_registration_rejected",
                 e1 == LV_E_TYPE_MISMATCH && e2 == LV_E_TYPE_MISMATCH &&
                 e3 == LV_E_TYPE_MISMATCH && e4 == LV_E_TYPE_MISMATCH,
                 "model=%s scope=%s composition=%s ownership=%s",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4));

        /* self member reference: member type is the candidate itself */
        m1_user_type_spec_default(&spec, 0x2009u, 0x2009u,
                                  pair.checker_id, pair.checker.checker_id_hash, 1u);
        spec.name = "user.m1v.selfref";
        spec.member_type_id = 0x2009u;
        spec.member_type_version = 1u;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_self_member_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* missing member type */
        spec.member_type_id = 0x2FFFu;
        err = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "user_missing_member_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));
    }

    /* --- checker chain negatives: unrooted / unknown dep / self / cycle --- */
    {
        lv_checker_ops ops;
        lv_checker_record rec;
        lv_checker_dep dep;
        /* unrooted: no dependencies */
        fill_checker_ops(&ops, "user.m1v.checker.unrooted", 0x2010u, NULL, 0u, NULL);
        err = reg_checker_raw(&fx, &ops, &rec, &diag);
        m1_check(&tc, "user_checker_unrooted_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s reason=%s", lvmps_err_name(err), lvmps_reason_name(diag.reason));

        /* unknown dependency */
        dep.checker_id = "user.m1v.checker.does.not.exist";
        dep.checker_id_hash = lvmps_fnv1a64(dep.checker_id, strlen(dep.checker_id));
        dep.min_version = 1u;
        dep.reserved = 0u;
        fill_checker_ops(&ops, "user.m1v.checker.unknowndep", 0x2011u, &dep, 1u, NULL);
        err = reg_checker_raw(&fx, &ops, &rec, &diag);
        m1_check(&tc, "user_checker_unknown_dep_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* self dependency (also unregistered) */
        dep.checker_id = "user.m1v.checker.selfdep";
        dep.checker_id_hash = lvmps_fnv1a64(dep.checker_id, strlen(dep.checker_id));
        dep.min_version = 1u;
        fill_checker_ops(&ops, "user.m1v.checker.selfdep", 0x2012u, &dep, 1u, NULL);
        err = reg_checker_raw(&fx, &ops, &rec, &diag);
        m1_check(&tc, "user_checker_self_dep_rejected", err == LV_E_OUT_OF_SCOPE,
                 "err=%s", lvmps_err_name(err));

        /* mutual cycle attempt: A->B (B unregistered) then B->A (A unregistered) */
        lv_checker_dep dep_b, dep_a;
        dep_b.checker_id = "user.m1v.checker.cycleB";
        dep_b.checker_id_hash = lvmps_fnv1a64(dep_b.checker_id, strlen(dep_b.checker_id));
        dep_b.min_version = 1u;
        dep_b.reserved = 0u;
        fill_checker_ops(&ops, "user.m1v.checker.cycleA", 0x2013u, &dep_b, 1u, NULL);
        lv_err ea = reg_checker_raw(&fx, &ops, &rec, &diag);
        dep_a.checker_id = "user.m1v.checker.cycleA";
        dep_a.checker_id_hash = lvmps_fnv1a64(dep_a.checker_id, strlen(dep_a.checker_id));
        dep_a.min_version = 1u;
        dep_a.reserved = 0u;
        fill_checker_ops(&ops, "user.m1v.checker.cycleB", 0x2014u, &dep_a, 1u, NULL);
        lv_err eb = reg_checker_raw(&fx, &ops, &rec, &diag);
        m1_check(&tc, "user_checker_mutual_cycle_unrepresentable",
                 ea == LV_E_OUT_OF_SCOPE && eb == LV_E_OUT_OF_SCOPE,
                 "A->B=%s B->A=%s", lvmps_err_name(ea), lvmps_err_name(eb));

        /* positive control: user checker depending on another registered user
         * checker (chain rooted at base) */
        lv_checker_dep dep_pair = mem_dep;
        fill_checker_ops(&ops, "user.m1v.checker.second", 0x2015u, &dep_pair, 1u, NULL);
        lv_err es = reg_checker_raw(&fx, &ops, &rec, &diag);
        m1_check(&tc, "user_checker_rooted_chain_accepted", es == LV_OK,
                 "err=%s", lvmps_err_name(es));
    }

    /* --- instance immutability: same version identical vs changed --------- */
    if (pair.type_id != 0u) {
        m1_user_type_spec spec;
        lv_type_record rec;
        lv_err e_same, e_changed;
        m1_user_type_spec_default(&spec, 0x2000u, 0x2000u, pair.checker_id,
                                  pair.checker.checker_id_hash, 1u);
        spec.name = pair.type_name;
        e_same = m1_register_user_type(&fx, &spec, &rec, &diag);
        spec.name = "user.m1v.probe.type.changed";
        e_changed = m1_register_user_type(&fx, &spec, &rec, &diag);
        m1_check(&tc, "type_version_immutable_same_content_idempotent",
                 e_same == LV_OK && e_changed == LV_E_TYPE_MISMATCH,
                 "same=%s changed=%s", lvmps_err_name(e_same), lvmps_err_name(e_changed));
    }

    /* rejected counters are observable */
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = ts->stats(ts->ctx, &st, &diag);
    m1_check(&tc, "rejected_counters_nonzero",
             err == LV_OK && st.rejected_types >= 8u && st.rejected_checkers >= 6u,
             "rejected_types=%llu rejected_checkers=%llu",
             (unsigned long long)st.rejected_types,
             (unsigned long long)st.rejected_checkers);

    return m1_finish(&tc);
}