/* lv-MPS v1.11 M10 WP-09 shared test helper (implementation-side tests).
 * Builds governed derived-type registration requests and compares canonical
 * exports through the real type system. No mechanism is stubbed. */
#ifndef M10_TYPE_TEST_UTIL_H
#define M10_TYPE_TEST_UTIL_H

#include "unit/m2_type_test_util.h"

static const char *const M10TY_CTOR[] = {"construct"};
static const char *const M10TY_FIELD[] = {"field"};
static const char *const M10TY_XFER[] = {"transfer by explicit owner grant"};
static const char *const M10TY_END[] = {"release on END"};
static const char *const M10TY_OBL[] = {"resource owner"};

typedef struct m10ty_derived_args {
    uint64_t parent_id;
    uint64_t parent_version;
    uint64_t type_id;
    uint64_t type_version;
    uint32_t tag;
    uint32_t inherit;
    const char *name;
    const char *summary;
    const char *checker_id;
    uint64_t checker_hash;
    uint32_t checker_version;
    uint64_t member_id;
    uint64_t member_version;
} m10ty_derived_args;

static inline void m10ty_fill_derived(lv_type_derived_registration *r,
                                      const m10ty_derived_args *a)
{
    static lv_type_ref member;
    static lv_type_composition comp;
    static lv_type_ownership own;
    static lv_model_scope scope;
    memset(r, 0, sizeof(*r));
    memset(&member, 0, sizeof(member));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    memset(&scope, 0, sizeof(scope));
    r->struct_size = (uint32_t)sizeof(*r);
    r->parent_type_id = a->parent_id;
    r->parent_type_version = a->parent_version;
    r->type_id = a->type_id;
    r->type_version = a->type_version;
    r->handle_type_tag = a->tag;
    r->inherit_checker = a->inherit;
    r->type_id_name = a->name;
    scope.summary = a->summary;
    scope.residual_note = "behavioral correctness is not modeled";
    r->scope = scope;
    if (a->inherit == 0u) {
        r->checker.checker_id = a->checker_id;
        r->checker.checker_id_hash = a->checker_hash;
        r->checker.checker_version = a->checker_version;
    }
    member.type_id = a->member_id;
    member.type_version = a->member_version;
    member.role = (uint32_t)LV_TYPE_MEMBER_COMPONENT;
    comp.constructors = M10TY_CTOR;
    comp.constructor_count = 1u;
    comp.fields = M10TY_FIELD;
    comp.field_count = 1u;
    comp.members = &member;
    comp.member_count = 1u;
    r->composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                     LV_OWNERSHIP_DIM_LIFECYCLE;
    own.default_owner = "resource owner";
    own.transfer_rules = M10TY_XFER;
    own.transfer_rule_count = 1u;
    own.end_actions = M10TY_END;
    own.end_action_count = 1u;
    own.obligations = M10TY_OBL;
    own.obligation_count = 1u;
    r->ownership = own;
}

static inline int m10ty_export_equal(m1ty_env *e, const uint8_t *buf,
                                     size_t len)
{
    uint8_t *cur = NULL;
    size_t cur_len = 0u;
    lv_err err = m2ty_export(e, &cur, &cur_len, NULL);
    int ok = err == LV_OK && cur != NULL && cur_len == len &&
             memcmp(cur, buf, len) == 0;
    free(cur);
    return ok;
}

static inline void m10ty_stats(m1ty_env *e, lv_type_system_stats *out)
{
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    /* Local diag: stats observation must not clobber the operation diag. */
    (void)e->ts->stats(e->ts->ctx, out, &d);
}

#endif /* M10_TYPE_TEST_UTIL_H */
