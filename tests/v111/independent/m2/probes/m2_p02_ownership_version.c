/* M2-P02 所有权扩展、基础目录、版本化/supersede/TypePin (EU2/EU3; MPS-41/42/45).
 *
 * Independent public-ABI probe (V lane, task-30). Oracle: O2/O3, D13 7.5/17.2/
 * 19, T5 MPS-41/42/45, frozen M2 public headers.
 */
#include "m2_helpers.h"

#include <stdio.h>
#include <string.h>

static m2_fixture g_fx;

static lv_err get_type_rec(uint64_t id, uint64_t ver, lv_type_record *out) {
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                               id, ver, out, &d);
}

/* Register a USER type with optional ownership extension and custom scope. */
typedef struct p02_spec {
    uint64_t type_id;
    uint64_t type_version;
    uint32_t tag;
    const char *name;
    const char *checker_id;
    uint64_t checker_hash;
    uint32_t checker_version;
    uint64_t member_id;
    uint64_t member_version;
    const char *scope_summary;
    const char *residual_note;
    int use_ext;
    int bad_dim_cover;      /* dim_decls omit one declared dimension */
    int bad_dim_dup;        /* duplicate dimension declaration */
    int bad_dim_unknown;    /* unknown dimension bit */
    int bad_dim_flags;      /* unknown dim flag bit */
    int bad_dim_mutex;      /* SEPARABLE|COATTACHED */
    int bad_holder_empty;   /* empty default_holder */
    int bad_action_mask;    /* action mask has undeclared dimension */
    int bad_action_dup;     /* duplicate action name */
    int bad_effect_attr;    /* empty effect attribution */
    int bad_action_empty;   /* empty action name */
    uint64_t expect_m1_hash;/* if non-zero: compare content hash to this value */
} p02_spec;

static void fill_ownership(lv_type_ownership *own, const p02_spec *sp,
                           lv_ownership_dim_decl decls[5],
                           lv_ownership_action_rule rules[4],
                           uint32_t *decl_count) {
    static const char *const tr[] = {"transfer by explicit owner grant"};
    static const char *const ends[] = {"release on END"};
    static const char *const obls[] = {"holder obligation"};
    static const char *const dr[] = {"derivation follows resource ownership"};
    static const char *const holders[] = {"resource_owner", "creating_cell",
                                          "resource_owner", "type_authority",
                                          "domain_owner"};
    static const char *const deriv[] = {"resource ownership rule",
                                        "lifecycle ownership rule",
                                        "effect attribution rule",
                                        "definition authority rule",
                                        "domain governance rule"};
    static const char *const action_names[] = {"transfer", "end"};
    memset(own, 0, sizeof(*own));
    own->dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                      LV_OWNERSHIP_DIM_LIFECYCLE | LV_OWNERSHIP_DIM_DEFINITION |
                      LV_OWNERSHIP_DIM_DOMAIN;
    own->flags = 0u;
    own->default_owner = "resource owner";
    own->transfer_rules = tr;
    own->transfer_rule_count = 1u;
    own->end_actions = ends;
    own->end_action_count = 1u;
    own->obligations = obls;
    own->obligation_count = 1u;
    own->derivation_rules = dr;
    own->derivation_rule_count = 1u;
    if (!sp->use_ext) return;
    memset(decls, 0, sizeof(*decls) * 5u);
    memset(rules, 0, sizeof(*rules) * 4u);
    {
        static const uint32_t dimbits[5] = {
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_DIM_EFFECT,
            LV_OWNERSHIP_DIM_LIFECYCLE, LV_OWNERSHIP_DIM_DEFINITION,
            LV_OWNERSHIP_DIM_DOMAIN};
        uint32_t n = 5u, i;
        if (sp->bad_dim_cover) n = 4u;
        for (i = 0u; i < n; i++) {
            decls[i].dimension = dimbits[i];
            decls[i].flags = (i == 0u) ? LV_OWNERSHIP_DIM_FLAG_SEPARABLE
                                       : LV_OWNERSHIP_DIM_FLAG_COATTACHED;
            decls[i].default_holder = holders[i];
            decls[i].derivation_rule = deriv[i];
        }
        if (sp->bad_dim_dup) {
            decls[0].dimension = dimbits[0];
            decls[1].dimension = dimbits[0];
        }
        if (sp->bad_dim_unknown) decls[0].dimension = 1u << 12;
        if (sp->bad_dim_flags) decls[0].flags = 1u << 9;
        if (sp->bad_dim_mutex) decls[0].flags = LV_OWNERSHIP_DIM_FLAG_SEPARABLE |
                                                LV_OWNERSHIP_DIM_FLAG_COATTACHED;
        if (sp->bad_holder_empty) decls[0].default_holder = "";
        *decl_count = n;
        own->dim_decls = decls;
        own->dim_decl_count = n;
    }
    rules[0].action = action_names[0];
    rules[0].dimension_mask = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE;
    rules[0].flags = 0u;
    rules[1].action = action_names[1];
    rules[1].dimension_mask = LV_OWNERSHIP_DIM_LIFECYCLE;
    rules[1].flags = 0u;
    own->action_rules = rules;
    own->action_rule_count = 2u;
    if (sp->bad_action_mask) rules[0].dimension_mask |= 1u << 14;
    if (sp->bad_action_dup) rules[1].action = action_names[0];
    if (sp->bad_action_empty) rules[0].action = "";
    own->effect_attribution_rules = sp->bad_effect_attr ? "" :
        "effect attributed to the contributing Cell and declared owner";
}

static lv_err p02_register(const p02_spec *sp, lv_type_record *out,
                           lv_diag *diag) {
    static const char *const ctors[] = {"construct"};
    static const char *const fields[] = {"field"};
    static const char *const protos[] = {"protocol"};
    static const char *const effs[] = {"effect"};
    lv_type_registration reg;
    lv_type_ref memb;
    lv_model_scope scope;
    lv_type_composition comp;
    lv_ownership_dim_decl decls[5];
    lv_ownership_action_rule rules[4];
    uint32_t dcount = 0u;
    uint8_t model[1024];
    size_t mlen;
    memset(&reg, 0, sizeof(reg));
    memset(&scope, 0, sizeof(scope));
    memset(&comp, 0, sizeof(comp));
    memset(&memb, 0, sizeof(memb));
    mlen = m2_model_minimal(model, sizeof(model),
                            sp->scope_summary ? sp->scope_summary : "m2v.p02.scope",
                            "abstraction",
                            sp->residual_note ? sp->residual_note : "residual");
    if (mlen == 0u) return LV_E_INTERNAL;
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = LV_TYPE_ORIGIN_USER;
    reg.flags = LV_TYPE_FLAG_NONE;
    reg.handle_type_tag = sp->tag;
    reg.type_id = sp->type_id;
    reg.type_version = sp->type_version;
    reg.type_id_name = sp->name;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model;
    reg.model.len = mlen;
    reg.model.content_hash = lvmps_fnv1a64(model, mlen);
    scope.summary = sp->scope_summary ? sp->scope_summary : "p02 type model";
    scope.residual_note = sp->residual_note ? sp->residual_note : "behavior residual not modeled";
    reg.scope = scope;
    reg.checker.checker_id = sp->checker_id;
    reg.checker.checker_id_hash = lvmps_fnv1a64(sp->checker_id, strlen(sp->checker_id));
    reg.checker.checker_version = sp->checker_version;
    memb.type_id = sp->member_id;
    memb.type_version = sp->member_version;
    memb.role = LV_TYPE_MEMBER_COMPONENT;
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
    fill_ownership(&reg.ownership, sp, decls, rules, &dcount);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                    &reg, out, diag);
}

static void mk_checker_ops(lv_checker_ops *ops, const char *id, uint64_t type_id,
                           uint64_t type_version, const lv_checker_dep *deps,
                           uint64_t content_hash) {
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_CHECKER_API_VERSION;
    ops->path_class = LV_CHECKER_FAST;
    ops->version = (uint32_t)type_version;
    ops->checker_id = id;
    ops->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops->type_id = type_id;
    ops->type_version = type_version;
    ops->content_hash = content_hash;
    ops->budget.steps = 200000ull;
    ops->budget.bytes = 65536ull;
    ops->budget.depth = 8u;
    ops->dependencies = deps;
    ops->dependency_count = deps != NULL ? 1u : 0u;
    ops->ctx = NULL;
    ops->check = m2_check_legal;
}

static int is_type_mismatch(lv_err err) {
    return err == LV_E_TYPE_MISMATCH || err == LV_E_OUT_OF_SCOPE ||
           err == LV_E_INTERNAL;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_checker_dep root_dep;
    lv_checker_ops ops;
    lv_checker_record crec, crec1, crec2;
    lv_type_record t1, t1_again, t1_before, t2, trec, base;
    lv_type_pin pin;
    lv_type_system_stats st0, st1;
    lv_err err;
    lv_reason rs;
    m2_init(&ctx, "M2-P02", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);
    err = m2_fx_start(&g_fx, m2_plugin_dir(), &diag);
    m2_check(&ctx, "boot_committed", err == LV_OK, "err=%u reason=%d", err, (int)diag.reason);
    if (err != LV_OK) return m2_finish(&ctx);

    /* --- base catalogue and base ownership extension --- */
    {
        const lv_base_type_entry *ents = NULL;
        uint32_t n = 0u, required = 0u, i;
        err = lvmps_base_type_catalog(&ents, &n);
        for (i = 0u; err == LV_OK && i < n; i++) required += ents[i].required ? 1u : 0u;
        m2_check(&ctx, "base_catalogue_11_entries_4_required",
                 err == LV_OK && n == LVMPS_BASE_TYPE_COUNT && required == 4u,
                 "err=%u count=%u required=%u", err, n, required);
        memset(&base, 0, sizeof(base));
        base.struct_size = (uint32_t)sizeof(base);
        err = get_type_rec(LV_BASE_TYPE_OWNERSHIP, 1u, &base);
        m2_check(&ctx, "base_ownership_type_has_M2_extension",
                 err == LV_OK && base.ownership.dim_decl_count > 0u &&
                 base.ownership.action_rule_count > 0u &&
                 base.ownership.effect_attribution_rules != NULL &&
                 base.ownership.effect_attribution_rules[0] != '\0',
                 "err=%u dim_decls=%u actions=%u attr=%s", err,
                 base.ownership.dim_decl_count, base.ownership.action_rule_count,
                 base.ownership.effect_attribution_rules ? base.ownership.effect_attribution_rules : "(null)");
    }

    m2_root_dep(&g_fx, &root_dep, NULL, NULL, &diag);

    /* --- checker + type v1 with M2 ownership extension (valid) --- */
    mk_checker_ops(&ops, "user.m2v.p02.checker", 0xA001ull, 1u, &root_dep, 0xE1E1E1E1ull);
    err = m2_register_user_checker(&g_fx, &ops, &crec1, &diag);
    m2_check(&ctx, "checker_v1_registered", err == LV_OK,
             "err=%u reason=%d", err, (int)diag.reason);
    {
        p02_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.type_id = 0xA001ull;
        sp.type_version = 1u;
        sp.tag = 0x3101u;
        sp.name = "user.m2v.p02.type";
        sp.checker_id = "user.m2v.p02.checker";
        sp.checker_version = 1u;
        sp.member_id = LV_BASE_TYPE_MEMORY;
        sp.member_version = 1u;
        sp.use_ext = 1;
        memset(&t1, 0, sizeof(t1));
        err = p02_register(&sp, &t1, &diag);
        m2_check(&ctx, "type_v1_with_full_ownership_extension_registered",
                 err == LV_OK && t1.ownership.dim_decl_count == 5u &&
                 t1.ownership.action_rule_count == 2u &&
                 t1.ownership.effect_attribution_rules != NULL &&
                 t1.ownership.dim_decls != NULL &&
                 t1.ownership.dim_decls[0].default_holder != NULL &&
                 t1.ownership.dim_decls[0].derivation_rule != NULL &&
                 t1.content_hash != 0u,
                 "err=%u (%s) reason=%d dim_decls=%u actions=%u hash=%llx", err,
                 lvmps_err_name(err), (int)diag.reason,
                 t1.ownership.dim_decl_count, t1.ownership.action_rule_count,
                 (unsigned long long)t1.content_hash);
        /* extension exposes per-dimension holder/derivation and action rules */
        int dims_ok = 0, actions_ok = 0;
        if (t1.ownership.dim_decl_count == 5u) {
            uint32_t i, mask = 0u;
            for (i = 0u; i < 5u; i++) {
                mask |= t1.ownership.dim_decls[i].dimension;
                if (t1.ownership.dim_decls[i].default_holder != NULL &&
                    t1.ownership.dim_decls[i].default_holder[0] != '\0' &&
                    t1.ownership.dim_decls[i].derivation_rule != NULL &&
                    t1.ownership.dim_decls[i].derivation_rule[0] != '\0') dims_ok++;
            }
            if (mask == LV_OWNERSHIP_DIM_MASK) dims_ok++;
        }
        if (t1.ownership.action_rule_count == 2u &&
            t1.ownership.action_rules != NULL) {
            uint32_t i;
            for (i = 0u; i < 2u; i++) {
                if (t1.ownership.action_rules[i].action != NULL &&
                    t1.ownership.action_rules[i].action[0] != '\0' &&
                    t1.ownership.action_rules[i].dimension_mask != 0u) actions_ok++;
            }
        }
        m2_check(&ctx, "ownership_extension_fields_readable",
                 dims_ok == 6 && actions_ok == 2,
                 "dims_ok=%d (6 expected) actions_ok=%d (2 expected)", dims_ok, actions_ok);
    }

    /* --- idempotent same-content registration --- */
    {
        p02_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.type_id = 0xA001ull;
        sp.type_version = 1u;
        sp.tag = 0x3101u;
        sp.name = "user.m2v.p02.type";
        sp.checker_id = "user.m2v.p02.checker";
        sp.checker_version = 1u;
        sp.member_id = LV_BASE_TYPE_MEMORY;
        sp.member_version = 1u;
        sp.use_ext = 1;
        memset(&t1_again, 0, sizeof(t1_again));
        err = p02_register(&sp, &t1_again, &diag);
        m2_check(&ctx, "same_content_same_version_idempotent",
                 err == LV_OK && t1_again.content_hash == t1.content_hash,
                 "err=%u hash %llx vs %llx", err, (unsigned long long)t1_again.content_hash,
                 (unsigned long long)t1.content_hash);
        /* same (id,version) different content (scope changed) */
        sp.scope_summary = "changed scope for conflict";
        memset(&t1_again, 0, sizeof(t1_again));
        err = p02_register(&sp, &t1_again, &diag);
        rs = diag.reason;
        m2_check(&ctx, "same_version_different_content_rejected",
                 err == LV_E_TYPE_MISMATCH &&
                 (rs == LV_REASON_TYPE_MISMATCH || rs == LV_REASON_VERSION_MISMATCH),
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- ownership extension negative matrix (all must reject, zero registration) --- */
    {
        p02_spec sp;
        struct { const char *name; int field; } neg[] = {
            {"ownership_dim_decl_missing_dimension_rejected", 1},
            {"ownership_dim_decl_duplicate_dimension_rejected", 2},
            {"ownership_dim_decl_unknown_dimension_rejected", 3},
            {"ownership_dim_flag_unknown_bit_rejected", 4},
            {"ownership_dim_separable_coattached_mutex_rejected", 5},
            {"ownership_dim_empty_holder_rejected", 6},
            {"ownership_action_mask_undeclared_dim_rejected", 7},
            {"ownership_action_duplicate_name_rejected", 8},
            {"ownership_effect_attribution_empty_rejected", 9},
            {"ownership_action_empty_name_rejected", 10},
        };
        size_t i;
        for (i = 0u; i < sizeof(neg) / sizeof(neg[0]); i++) {
            memset(&sp, 0, sizeof(sp));
            sp.type_id = 0xA010ull + (uint64_t)i;
            sp.type_version = 1u;
            sp.tag = 0x3110u + (uint32_t)i;
            sp.name = "user.m2v.p02.badown";
            sp.checker_id = "user.m2v.p02.checker";
            sp.checker_version = 1u;
            sp.member_id = LV_BASE_TYPE_MEMORY;
            sp.member_version = 1u;
            sp.use_ext = 1;
            if (neg[i].field == 1) sp.bad_dim_cover = 1;
            if (neg[i].field == 2) sp.bad_dim_dup = 1;
            if (neg[i].field == 3) sp.bad_dim_unknown = 1;
            if (neg[i].field == 4) sp.bad_dim_flags = 1;
            if (neg[i].field == 5) sp.bad_dim_mutex = 1;
            if (neg[i].field == 6) sp.bad_holder_empty = 1;
            if (neg[i].field == 7) sp.bad_action_mask = 1;
            if (neg[i].field == 8) sp.bad_action_dup = 1;
            if (neg[i].field == 9) sp.bad_effect_attr = 1;
            if (neg[i].field == 10) sp.bad_action_empty = 1;
            memset(&trec, 0, sizeof(trec));
            err = p02_register(&sp, &trec, &diag);
            rs = diag.reason;
            m2_check(&ctx, neg[i].name,
                     is_type_mismatch(err) && rs != LV_REASON_NONE,
                     "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
        }
    }

    /* --- supersede: register checker v2 + type v2; v1 remains immutable --- */
    t1_before = t1;
    mk_checker_ops(&ops, "user.m2v.p02.checker", 0xA001ull, 2u, &root_dep, 0xE2E2E2E2ull);
    err = m2_register_user_checker(&g_fx, &ops, &crec2, &diag);
    m2_check(&ctx, "checker_v2_same_id_coexists",
             err == LV_OK && crec2.checker_version == 2u,
             "err=%u version=%u", err, crec2.checker_version);
    {
        p02_spec sp;
        memset(&sp, 0, sizeof(sp));
        sp.type_id = 0xA001ull;
        sp.type_version = 2u;
        sp.tag = 0x3101u;
        sp.name = "user.m2v.p02.type";
        sp.checker_id = "user.m2v.p02.checker";
        sp.checker_version = 2u;
        sp.member_id = LV_BASE_TYPE_MEMORY;
        sp.member_version = 1u;
        sp.use_ext = 1;
        sp.scope_summary = "type v2 changed scope";
        memset(&t2, 0, sizeof(t2));
        err = p02_register(&sp, &t2, &diag);
        m2_check(&ctx, "type_v2_registered_bound_to_checker_v2",
                 err == LV_OK && t2.type_version == 2u &&
                 t2.checker.checker_version == 2u && t2.status == LV_TYPE_STATUS_REGISTERED &&
                 t2.content_hash != t1.content_hash,
                 "err=%u (%s) reason=%d checker_v=%u hash=%llx", err,
                 lvmps_err_name(err), (int)diag.reason,
                 t2.checker.checker_version, (unsigned long long)t2.content_hash);
    }
    memset(&t1_again, 0, sizeof(t1_again));
    err = get_type_rec(0xA001ull, 1u, &t1_again);
    m2_check(&ctx, "old_version_marked_superseded_but_retained_immutable",
             err == LV_OK && t1_again.status == LV_TYPE_STATUS_SUPERSEDED &&
             t1_again.content_hash == t1_before.content_hash &&
             t1_again.checker.checker_version == 1u &&
             t1_again.model.len == t1_before.model.len &&
             memcmp(t1_again.model.bytes, t1_before.model.bytes, t1_before.model.len) == 0,
             "err=%u status=%u hash=%llx old_hash=%llx checker_v=%u", err,
             t1_again.status, (unsigned long long)t1_again.content_hash,
             (unsigned long long)t1_before.content_hash, t1_again.checker.checker_version);
    {
        lv_type_record cur;
        memset(&cur, 0, sizeof(cur));
        err = g_fx.services.type_system->get_current_type(g_fx.services.type_system->ctx,
                                                          0xA001ull, &cur, &diag);
        m2_check(&ctx, "current_version_is_v2",
                 err == LV_OK && cur.type_version == 2u && cur.status == LV_TYPE_STATUS_REGISTERED,
                 "err=%u version=%llu status=%u", err,
                 (unsigned long long)cur.type_version, cur.status);
    }
    {
        lv_checker_record c1;
        memset(&c1, 0, sizeof(c1));
        c1.struct_size = (uint32_t)sizeof(c1);
        err = g_fx.services.type_system->get_checker(g_fx.services.type_system->ctx,
                                                     "user.m2v.p02.checker", 1u, &c1, &diag);
        m2_check(&ctx, "checker_v1_multi_version_record_retained",
                 err == LV_OK && c1.checker_version == 1u && c1.content_hash == 0xE1E1E1E1ull,
                 "err=%u v=%u hash=%llx", err, c1.checker_version,
                 (unsigned long long)c1.content_hash);
    }

    /* --- TypePin: exact binding, never latest --- */
    {
        lv_type_record pinned;
        memset(&pin, 0, sizeof(pin));
        pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin.type_id = 0xA001ull;
        pin.type_version = 1u;
        pin.content_hash = t1_before.content_hash;
        memset(&pinned, 0, sizeof(pinned));
        err = g_fx.services.type_system->verify_type_pin(g_fx.services.type_system->ctx,
                                                         &pin, &pinned, &diag);
        m2_check(&ctx, "type_pin_v1_verifies_exact_old_binding",
                 err == LV_OK && pinned.type_version == 1u &&
                 pinned.content_hash == t1_before.content_hash &&
                 pinned.checker.checker_version == 1u,
                 "err=%u version=%llu hash=%llx", err,
                 (unsigned long long)pinned.type_version,
                 (unsigned long long)pinned.content_hash);
        pin.content_hash ^= 1ull;
        memset(&pinned, 0, sizeof(pinned));
        err = g_fx.services.type_system->verify_type_pin(g_fx.services.type_system->ctx,
                                                         &pin, &pinned, &diag);
        rs = diag.reason;
        m2_check(&ctx, "type_pin_hash_mismatch_rejected_not_repaired",
                 err == LV_E_TYPE_MISMATCH && rs == LV_REASON_TYPE_MISMATCH &&
                 diag.detail != NULL && strcmp(diag.detail, LVMPS_DETAIL_PIN_MISMATCH) == 0,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "(null)");
        pin.content_hash = t1_before.content_hash;
        pin.type_version = 77u;
        memset(&pinned, 0, sizeof(pinned));
        err = g_fx.services.type_system->verify_type_pin(g_fx.services.type_system->ctx,
                                                         &pin, &pinned, &diag);
        rs = diag.reason;
        m2_check(&ctx, "type_pin_unknown_version_rejected_no_latest_resolution",
                 err == LV_E_OUT_OF_SCOPE && rs == LV_REASON_MISSING_COVERAGE &&
                 diag.detail != NULL && strcmp(diag.detail, LVMPS_DETAIL_PIN_MISSING) == 0,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "(null)");
        pin.type_version = 1u;
        pin.format = 99u;
        memset(&pinned, 0, sizeof(pinned));
        err = g_fx.services.type_system->verify_type_pin(g_fx.services.type_system->ctx,
                                                         &pin, &pinned, &diag);
        rs = diag.reason;
        m2_check(&ctx, "type_pin_bad_format_rejected",
                 err == LV_E_INTERNAL && rs == LV_REASON_INTERNAL,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
    }

    /* --- base type cannot be replaced by a user version --- */
    {
        lv_type_registration reg;
        lv_type_ref memb;
        lv_model_scope scope;
        lv_type_composition comp;
        lv_type_ownership own;
        static const char *const s1[] = {"x"};
        uint8_t model[512];
        size_t mlen;
        memset(&reg, 0, sizeof(reg));
        memset(&memb, 0, sizeof(memb));
        memset(&scope, 0, sizeof(scope));
        memset(&comp, 0, sizeof(comp));
        memset(&own, 0, sizeof(own));
        mlen = m2_model_minimal(model, sizeof(model), "m2v.p02.base", "a", "r");
        reg.struct_size = (uint32_t)sizeof(reg);
        reg.origin = LV_TYPE_ORIGIN_USER;
        reg.handle_type_tag = (uint32_t)LV_BASE_TYPE_MEMORY;
        reg.type_id = (uint64_t)LV_BASE_TYPE_MEMORY;
        reg.type_version = 2u;
        reg.type_id_name = LVMPS_BASE_TYPE_MEMORY_NAME;
        reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
        reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
        reg.model.bytes = model;
        reg.model.len = mlen;
        reg.model.content_hash = lvmps_fnv1a64(model, mlen);
        scope.summary = "s";
        scope.residual_note = "r";
        reg.scope = scope;
        reg.checker.checker_id = "user.m2v.p02.checker";
        reg.checker.checker_id_hash = lvmps_fnv1a64("user.m2v.p02.checker", 22u);
        reg.checker.checker_version = 1u;
        memb.type_id = LV_BASE_TYPE_MEMORY;
        memb.type_version = 1u;
        memb.role = LV_TYPE_MEMBER_COMPONENT;
        comp.members = &memb;
        comp.member_count = 1u;
        comp.constructors = s1;
        comp.constructor_count = 1u;
        reg.composition = comp;
        own.dimensions = LV_OWNERSHIP_DIM_RESOURCE;
        own.default_owner = "resource owner";
        own.transfer_rules = s1;
        own.transfer_rule_count = 1u;
        reg.ownership = own;
        memset(&trec, 0, sizeof(trec));
        err = g_fx.services.type_system->register_type(g_fx.services.type_system->ctx,
                                                        &reg, &trec, &diag);
        rs = diag.reason;
        m2_check(&ctx, "user_cannot_replace_base_type_v2",
                 err == LV_E_OUT_OF_SCOPE || err == LV_E_TYPE_MISMATCH || err == LV_E_NOT_READY,
                 "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
        /* base.memory v1 must still be the same record */
        memset(&base, 0, sizeof(base));
        base.struct_size = (uint32_t)sizeof(base);
        err = get_type_rec(LV_BASE_TYPE_MEMORY, 1u, &base);
        m2_check(&ctx, "base_memory_record_unchanged_after_user_attempt",
                 err == LV_OK && base.origin == LV_TYPE_ORIGIN_BASE_ROOT &&
                 base.status == LV_TYPE_STATUS_REGISTERED,
                 "err=%u origin=%u status=%u", err, base.origin, base.status);
    }

    /* --- final state sanity: no rejected ownership/conflict records leaked --- */
    memset(&st0, 0, sizeof(st0));
    st0.struct_size = (uint32_t)sizeof(st0);
    g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &st0, NULL);
    memset(&st1, 0, sizeof(st1));
    st1.struct_size = (uint32_t)sizeof(st1);
    g_fx.services.type_system->stats(g_fx.services.type_system->ctx, &st1, NULL);
    err = get_type_rec(0xA010ull, 1u, &trec);
    m2_check(&ctx, "rejected_ownership_types_not_registered",
             err == LV_E_OUT_OF_SCOPE && st1.rejected_types >= 10u,
             "get rejected id err=%u rejected_types=%llu", err,
             (unsigned long long)st1.rejected_types);

    (void)crec;
    (void)st0;
    return m2_finish(&ctx);
}
