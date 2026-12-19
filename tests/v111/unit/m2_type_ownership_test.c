/* M2 type-system unit test: ownership M1 profile vs M2 extension, base
 * catalogue ownership completeness, content-hash binding and extension
 * validation (partial/invalid declarations rejected). */
#include "unit/m2_type_test_util.h"

#define OW_BASE_ID UINT64_C(0x4401)
#define OW_BASE_TAG 0x4401u

static lv_err try_register_type(m1ty_env *e, uint64_t type_id, uint32_t tag,
                                const char *name,
                                const lv_type_ownership *own,
                                lv_type_record *out)
{
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    char cid[96];
    char summary[96];
    lv_checker_record ck;
    lv_type_registration treg;
    lv_err err;

    (void)snprintf(cid, sizeof(cid), "user.m2ty.ow.checker.%s", name);
    (void)snprintf(summary, sizeof(summary), "m2ty ow %s", name);
    err = m2ty_model(name, model, sizeof(model), &mlen, &mhash);
    if (err != LV_OK) {
        return err;
    }
    err = m2ty_register_checker(e, cid, 1u, type_id, 1u,
                                lvmps_fnv1a64(cid, strlen(cid)) ^
                                    UINT64_C(0xABCD),
                                m1ty_check_legal, NULL, &ck);
    if (err != LV_OK) {
        return err;
    }
    m1ty_fill_type_registration(&treg, type_id, tag, name, cid,
                                ck.checker_id_hash, 1u, model, mlen, mhash,
                                summary, NULL, LV_BASE_TYPE_MEMORY, 1u);
    if (own != NULL) {
        treg.ownership = *own;
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    } else {
        static lv_type_record tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.struct_size = (uint32_t)sizeof(tmp);
        out = &tmp;
    }
    return e->ts->register_type(e->ts->ctx, &treg, out, &e->diag);
}

static int ext_complete(const lv_type_ownership *own)
{
    uint32_t seen = 0u;
    uint32_t i;
    if (own->dim_decl_count != (uint32_t)__builtin_popcount(own->dimensions) ||
        own->dim_decl_count == 0u || own->dim_decls == NULL) {
        return 0;
    }
    for (i = 0u; i < own->dim_decl_count; ++i) {
        const lv_ownership_dim_decl *d = &own->dim_decls[i];
        if (d->dimension == 0u ||
            (d->dimension & (d->dimension - 1u)) != 0u ||
            (d->dimension & own->dimensions) == 0u || (seen & d->dimension) != 0u ||
            (d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_RESERVED_MASK) != 0u ||
            ((d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE) != 0u &&
             (d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED) != 0u) ||
            d->default_holder == NULL || d->default_holder[0] == '\0' ||
            d->derivation_rule == NULL || d->derivation_rule[0] == '\0') {
            return 0;
        }
        seen |= d->dimension;
    }
    if (seen != own->dimensions) {
        return 0;
    }
    if (own->effect_attribution_rules == NULL ||
        own->effect_attribution_rules[0] == '\0') {
        return 0;
    }
    for (i = 0u; i < own->action_rule_count; ++i) {
        const lv_ownership_action_rule *a = &own->action_rules[i];
        uint32_t j;
        if (a->action == NULL || a->action[0] == '\0' || a->flags != 0u ||
            a->dimension_mask == 0u ||
            (a->dimension_mask & ~own->dimensions) != 0u) {
            return 0;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(own->action_rules[j].action, a->action) == 0) {
                return 0;
            }
        }
    }
    return 1;
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e;
    const lv_base_type_entry *cat = NULL;
    uint32_t cat_n = 0u;
    uint32_t i;
    lv_err err;
    m2ty_own_ext ext;
    lv_type_ownership own;
    lv_type_record rec_m1;
    lv_type_record rec_ext;
    lv_type_record rec_noact;
    lv_type_record tmp;
    lv_type_system_stats before;
    lv_type_system_stats after;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&rec_m1, 0, sizeof(rec_m1));
    memset(&rec_ext, 0, sizeof(rec_ext));
    memset(&rec_noact, 0, sizeof(rec_noact));
    memset(&ext, 0, sizeof(ext));
    memset(&own, 0, sizeof(own));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "env_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_ownership_test");
    }

    /* A. all 11 base types carry a complete M2 ownership extension. */
    err = lvmps_base_type_catalog(&cat, &cat_n);
    m1ty_check(&tc, "catalog", err == LV_OK && cat_n == 11u, "n=%u", cat_n);
    for (i = 0u; i < cat_n; ++i) {
        lv_type_record br;
        char label[64];
        memset(&br, 0, sizeof(br));
        br.struct_size = (uint32_t)sizeof(br);
        err = e.ts->get_type(e.ts->ctx, cat[i].type_id, 1u, &br, &e.diag);
        (void)snprintf(label, sizeof(label), "base_own_%s", cat[i].name);
        m1ty_check(&tc, label,
                   err == LV_OK && br.origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
                       br.ownership.dimensions != 0u &&
                       ext_complete(&br.ownership) &&
                       br.ownership.action_rule_count >= 1u &&
                       br.content_hash != 0u &&
                       br.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                   "err=%s dims=%u decls=%u act=%u", lvmps_err_name(err),
                   br.ownership.dimensions, br.ownership.dim_decl_count,
                   br.ownership.action_rule_count);
    }

    /* B. M1-profile user type: no extension, registered; same (id,version)
     *    with extension is a content conflict; new version with extension is
     *    a distinct hash. */
    err = m2ty_model("owbase", model, sizeof(model), &mlen, &mhash);
    {
        char cid[96];
        lv_checker_record ck;
        lv_type_registration treg;
        (void)snprintf(cid, sizeof(cid), "user.m2ty.ow.checker.m1profile");
        err = m2ty_register_checker(&e, cid, 1u, OW_BASE_ID, 1u,
                                    UINT64_C(0x1234567890), m1ty_check_legal,
                                    NULL, &ck);
        m1ty_check(&tc, "m1profile_checker", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        m1ty_fill_type_registration(&treg, OW_BASE_ID, OW_BASE_TAG, "user.m2ty.ow.m1",
                                    cid, ck.checker_id_hash, 1u, model, mlen,
                                    mhash, NULL, NULL, LV_BASE_TYPE_MEMORY, 1u);
        memset(&rec_m1, 0, sizeof(rec_m1));
        rec_m1.struct_size = (uint32_t)sizeof(rec_m1);
        err = e.ts->register_type(e.ts->ctx, &treg, &rec_m1, &e.diag);
        m1ty_check(&tc, "m1profile_registers",
                   err == LV_OK && rec_m1.ownership.dim_decl_count == 0u &&
                       rec_m1.ownership.action_rule_count == 0u &&
                       rec_m1.ownership.effect_attribution_rules == NULL &&
                       rec_m1.content_hash != 0u,
                   "err=%s cls=%u", lvmps_err_name(err),
                   rec_m1.ownership.dim_decl_count);
        /* Same version, same id, extension present: content differs. */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                           LV_OWNERSHIP_DIM_LIFECYCLE,
                       1, 1);
        treg.ownership = own;
        err = e.ts->register_type(e.ts->ctx, &treg, &tmp, &e.diag);
        m1ty_check(&tc, "extension_changes_content_hash_same_version",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_TYPE_MISMATCH,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        /* New version with extension registers with a different hash. */
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x4402), 0x4402u, "owext",
                                      1u, UINT64_C(0x5555), &own, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &rec_ext);
        m1ty_check(&tc, "extension_new_version_registers",
                   err == LV_OK && rec_ext.content_hash != rec_m1.content_hash &&
                       rec_ext.ownership.dim_decl_count == 3u &&
                       rec_ext.ownership.action_rule_count == 3u &&
                       strcmp(rec_ext.ownership.effect_attribution_rules,
                              own.effect_attribution_rules) == 0,
                   "err=%s hash=%llx/%llx", lvmps_err_name(err),
                   (unsigned long long)rec_ext.content_hash,
                   (unsigned long long)rec_m1.content_hash);
    }

    /* C. complete extension with zero action rules is valid. */
    m2ty_own_build(&ext, &own,
                   LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_DOMAIN, 0, 1);
    err = try_register_type(&e, UINT64_C(0x4410), 0x4410u, "ow.noactions",
                            &own, &rec_noact);
    m1ty_check(&tc, "actions_may_be_empty",
               err == LV_OK && rec_noact.ownership.dim_decl_count == 2u &&
                   rec_noact.ownership.action_rule_count == 0u &&
                   rec_noact.ownership.action_rules == NULL,
               "err=%s", lvmps_err_name(err));

    /* D. invalid extensions are rejected with named errors and no side
     *    effects. */
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);
    {
        struct case_s {
            const char *label;
            lv_err want_err;
            lv_reason want_reason;
        };
        uint64_t id = UINT64_C(0x4500);
        uint32_t tag = 0x4500u;
        int all_ok = 1;

        /* 1. partial: one dimension declaration missing */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                           LV_OWNERSHIP_DIM_LIFECYCLE,
                       1, 1);
        own.dim_decl_count = 2u;
        err = try_register_type(&e, id++, tag++, "ow.partial", &own, NULL);
        m1ty_check(&tc, "partial_dims_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 2. partial: dims complete but effect attribution absent */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT, 1,
                       0);
        err = try_register_type(&e, id++, tag++, "ow.noeffect", &own, NULL);
        m1ty_check(&tc, "missing_effect_attr_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 3. partial: action rules present but dim declarations absent */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT, 1,
                       1);
        own.dim_decls = NULL;
        own.dim_decl_count = 0u;
        err = try_register_type(&e, id++, tag++, "ow.nodecls", &own, NULL);
        m1ty_check(&tc, "missing_dim_decls_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 4. separable + coattached */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.dims[0].flags |=
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE |
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED;
        err = try_register_type(&e, id++, tag++, "ow.bothflags", &own, NULL);
        m1ty_check(&tc, "separable_coattached_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 5. duplicate dimension */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT, 1,
                       1);
        ext.dims[1].dimension = LV_OWNERSHIP_DIM_RESOURCE;
        err = try_register_type(&e, id++, tag++, "ow.dupdim", &own, NULL);
        m1ty_check(&tc, "duplicate_dimension_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 6. unknown dimension flag bit -> E_INTERNAL */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.dims[0].flags |= 0x80u;
        err = try_register_type(&e, id++, tag++, "ow.badflag", &own, NULL);
        m1ty_check(&tc, "unknown_dim_flag_rejected",
                   err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_INTERNAL;

        /* 7. empty holder */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.dims[0].default_holder = "";
        err = try_register_type(&e, id++, tag++, "ow.emptyholder", &own, NULL);
        m1ty_check(&tc, "empty_holder_rejected",
                   err == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(err));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 8. action mask zero */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.actions[0].dimension_mask = 0u;
        err = try_register_type(&e, id++, tag++, "ow.zeromask", &own, NULL);
        m1ty_check(&tc, "zero_action_mask_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 9. action mask with undeclared dimension */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.actions[0].dimension_mask |= LV_OWNERSHIP_DIM_DOMAIN;
        err = try_register_type(&e, id++, tag++, "ow.maskout", &own, NULL);
        m1ty_check(&tc, "action_mask_subset_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 10. duplicate action name */
        m2ty_own_build(&ext, &own,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT, 1,
                       1);
        ext.actions[1].action = ext.actions[0].action;
        err = try_register_type(&e, id++, tag++, "ow.dupaction", &own, NULL);
        m1ty_check(&tc, "duplicate_action_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_TYPE_MISMATCH;

        /* 11. action flags non-zero -> E_INTERNAL */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        ext.actions[0].flags = 1u;
        err = try_register_type(&e, id++, tag++, "ow.actionflag", &own, NULL);
        m1ty_check(&tc, "action_flags_rejected",
                   err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_INTERNAL;

        /* 12. effect attribution too long -> E_INTERNAL */
        m2ty_own_build(&ext, &own, LV_OWNERSHIP_DIM_RESOURCE, 1, 1);
        {
            static char long_attr[300];
            memset(long_attr, 'x', sizeof(long_attr) - 1u);
            long_attr[sizeof(long_attr) - 1u] = '\0';
            own.effect_attribution_rules = long_attr;
        }
        err = try_register_type(&e, id++, tag++, "ow.longeffect", &own, NULL);
        m1ty_check(&tc, "too_long_effect_attr_rejected",
                   err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        all_ok = all_ok && err == LV_E_INTERNAL;

        memset(&after, 0, sizeof(after));
        after.struct_size = (uint32_t)sizeof(after);
        (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
        m1ty_check(&tc, "invalid_extensions_zero_registration",
                   all_ok && after.type_count == before.type_count &&
                       after.rejected_types ==
                           before.rejected_types + 12u,
                   "types=%u/%u rejected=%llu/%llu", after.type_count,
                   before.type_count,
                   (unsigned long long)after.rejected_types,
                   (unsigned long long)before.rejected_types);
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m2_type_ownership_test");
}
