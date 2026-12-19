/* M2 type-system test utility (implementation-side tests).
 *
 * Extends the M1 type test fixture (real arena/handle/CellCore/fault/judge/
 * gate + real type/base/CIC decider) with M2 helpers: ownership extension
 * builders, versioned user checker/type registration, wrapper decider with a
 * configurable evidence version/digest, and canonical snapshot tamper helpers.
 * No mechanism is stubbed.
 */
#ifndef M2_TYPE_TEST_UTIL_H
#define M2_TYPE_TEST_UTIL_H

#include "unit/m1_type_test_util.h"

#include <lvmps/kernel/cic.h>

#define M2TY_DETAIL_IS(d, tok) \
    ((d).detail != NULL && strcmp((d).detail, (tok)) == 0)

/* Ownership extension scratch storage. */
typedef struct m2ty_own_ext {
    lv_ownership_dim_decl dims[5];
    lv_ownership_action_rule actions[3];
    char holders[5][64];
    char rules[5][128];
} m2ty_own_ext;

/* Build a complete M2 ownership extension for the declared dimensions.
 * include_actions/include_effect allow tests to construct partial extensions
 * (for negative tests) while keeping the dimension coverage complete. */
static inline void m2ty_own_build(m2ty_own_ext *x, lv_type_ownership *own,
                                  uint32_t dims, int include_actions,
                                  int include_effect)
{
    static const uint32_t bits[5] = {
        LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_DIM_EFFECT,
        LV_OWNERSHIP_DIM_LIFECYCLE, LV_OWNERSHIP_DIM_DEFINITION,
        LV_OWNERSHIP_DIM_DOMAIN
    };
    static const char *const holder_names[5] = {
        "resource owner", "producing cell", "creating parent cell",
        "type authority", "domain owner"
    };
    static const char *const rules[5] = {
        "resource ownership derives from the resource owner",
        "effect ownership follows the producing cell",
        "lifecycle ownership stays with the creator until handover",
        "definition authority derives from the registration authority",
        "domain ownership belongs to the logical domain owner"
    };
    static const uint32_t flags[5] = {
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE |
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED |
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED |
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE,
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE |
            (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED
    };
    uint32_t n = 0u;
    uint32_t d;
    uint32_t mask_transfer = 0u;
    uint32_t mask_end = 0u;
    uint32_t mask_delegate = 0u;
    uint32_t act = 0u;
    static const char *const m1_transfer[] = {"explicit handover"};
    static const char *const m1_end[] = {"release on END"};
    static const char *const m1_obligation[] = {"holder keeps the object in scope"};
    static const char *const m1_derivation[] = {
        "ownership derives from the type declaration"
    };

    memset(x, 0, sizeof(*x));
    own->dimensions = dims;
    own->flags = 0u;
    own->default_owner = "cell holding the typed rights";
    own->transfer_rules = m1_transfer;
    own->transfer_rule_count = 1u;
    own->end_actions = m1_end;
    own->end_action_count = 1u;
    own->obligations = m1_obligation;
    own->obligation_count = 1u;
    own->derivation_rules = m1_derivation;
    own->derivation_rule_count = 1u;
    for (d = 0u; d < 5u; ++d) {
        if ((dims & bits[d]) == 0u) {
            continue;
        }
        (void)snprintf(x->holders[n], sizeof(x->holders[n]), "%s",
                       holder_names[d]);
        (void)snprintf(x->rules[n], sizeof(x->rules[n]), "%s", rules[d]);
        x->dims[n].dimension = bits[d];
        x->dims[n].flags = flags[d];
        x->dims[n].default_holder = x->holders[n];
        x->dims[n].derivation_rule = x->rules[n];
        n += 1u;
        mask_end |= bits[d];
        if ((flags[d] & (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE) ==
            0u) {
            mask_transfer |= bits[d];
        }
        if ((flags[d] & (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE) != 0u) {
            mask_delegate |= bits[d];
        }
    }
    if (include_actions != 0) {
        if (mask_transfer != 0u) {
            x->actions[act].action = "transfer";
            x->actions[act].dimension_mask = mask_transfer;
            x->actions[act].flags = 0u;
            act += 1u;
        }
        if (mask_end != 0u) {
            x->actions[act].action = "end";
            x->actions[act].dimension_mask = mask_end;
            x->actions[act].flags = 0u;
            act += 1u;
        }
        if (mask_delegate != 0u) {
            x->actions[act].action = "delegate";
            x->actions[act].dimension_mask = mask_delegate;
            x->actions[act].flags = 0u;
            act += 1u;
        }
    }
    own->dim_decls = n > 0u ? x->dims : NULL;
    own->dim_decl_count = n;
    own->action_rules = act > 0u ? x->actions : NULL;
    own->action_rule_count = act;
    own->effect_attribution_rules =
        include_effect != 0
            ? "effects are attributed to the producing cell; resource and "
              "lifecycle ownership derive from the type declaration"
            : NULL;
}

static inline lv_err m2ty_base_dep(m1ty_env *e, lv_checker_dep *dep)
{
    lv_type_record base_rec;
    lv_err err;
    memset(&base_rec, 0, sizeof(base_rec));
    base_rec.struct_size = (uint32_t)sizeof(base_rec);
    err = e->ts->get_type(e->ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                          &e->diag);
    if (err != LV_OK) {
        return err;
    }
    memset(dep, 0, sizeof(*dep));
    dep->checker_id = base_rec.checker.checker_id;
    dep->checker_id_hash = base_rec.checker.checker_id_hash;
    dep->min_version = base_rec.checker.checker_version;
    return LV_OK;
}

/* Register a USER checker bound to (type_id, type_version) depending on the
 * base.memory root checker. version is the checker version. */
static inline lv_err m2ty_register_checker(m1ty_env *e, const char *checker_id,
                                           uint32_t version, uint64_t type_id,
                                           uint64_t type_version,
                                           uint64_t content_hash,
                                           lv_err (*check)(void *,
                                                           const lv_checker_query *,
                                                           lv_verdict *),
                                           void *check_ctx,
                                           lv_checker_record *out)
{
    lv_checker_ops ops;
    lv_checker_dep dep;
    lv_checker_registration creg;
    lv_err err;

    err = m2ty_base_dep(e, &dep);
    if (err != LV_OK) {
        return err;
    }
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = (uint32_t)LV_CHECKER_FAST;
    ops.version = version;
    ops.flags = 0u;
    ops.checker_id = checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(checker_id, strlen(checker_id));
    ops.type_id = type_id;
    ops.type_version = type_version;
    ops.content_hash = content_hash != 0u ? content_hash : 1u;
    ops.budget.steps = 200000u;
    ops.budget.bytes = 65536u;
    ops.budget.depth = 16u;
    ops.budget.reserved = 0u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.reserved = 0u;
    ops.ctx = check_ctx;
    ops.check = check != NULL ? check : m1ty_check_legal;

    memset(&creg, 0, sizeof(creg));
    creg.struct_size = (uint32_t)sizeof(creg);
    creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    creg.flags = 0u;
    creg.reserved = 0u;
    creg.ops = &ops;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    return e->ts->register_checker(e->ts->ctx, &creg, out, &e->diag);
}

/* Register a USER checker and its bound USER type (type_version = version,
 * member = base.memory v1, optional ownership extension). The checker content
 * hash is derived from checker_id/type name unless content_hash != 0. */
static inline lv_err m2ty_add_versioned_pair(m1ty_env *e, uint64_t type_id,
                                             uint32_t tag, const char *tag_name,
                                             uint32_t version,
                                             uint64_t content_hash,
                                             const lv_type_ownership *own_ext,
                                             const uint8_t *model,
                                             size_t model_len,
                                             uint64_t model_hash,
                                             lv_err (*check)(void *,
                                                             const lv_checker_query *,
                                                             lv_verdict *),
                                             void *check_ctx,
                                             lv_type_record *out_type)
{
    lv_checker_record ckrec;
    lv_type_registration treg;
    lv_type_ownership built;
    m2ty_own_ext ext;
    char checker_id[96];
    char type_name[96];
    char summary[96];
    lv_err err;

    memset(&ckrec, 0, sizeof(ckrec));
    memset(&treg, 0, sizeof(treg));
    memset(&built, 0, sizeof(built));
    (void)snprintf(checker_id, sizeof(checker_id), "user.m2ty.checker.%s.v%u",
                   tag_name, version);
    (void)snprintf(type_name, sizeof(type_name), "user.m2ty.type.%s", tag_name);
    (void)snprintf(summary, sizeof(summary), "m2ty %s v%u", tag_name, version);
    err = m2ty_register_checker(e, checker_id, version, type_id,
                                (uint64_t)version, content_hash, check,
                                check_ctx, &ckrec);
    if (err != LV_OK) {
        return err;
    }
    m1ty_fill_type_registration(&treg, type_id, tag, type_name, checker_id,
                                ckrec.checker_id_hash, version, model,
                                model_len, model_hash, summary, NULL,
                                LV_BASE_TYPE_MEMORY, 1u);
    treg.type_version = (uint64_t)version;
    if (own_ext != NULL) {
        treg.ownership = *own_ext;
    } else {
        m2ty_own_build(&ext, &built,
                       LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                           LV_OWNERSHIP_DIM_LIFECYCLE |
                           LV_OWNERSHIP_DIM_DEFINITION |
                           LV_OWNERSHIP_DIM_DOMAIN,
                       1, 1);
        treg.ownership = built;
    }
    memset(out_type, 0, sizeof(*out_type));
    out_type->struct_size = (uint32_t)sizeof(*out_type);
    return e->ts->register_type(e->ts->ctx, &treg, out_type, &e->diag);
}

/* Build a minimal model scoped to tag_name. */
static inline lv_err m2ty_model(const char *tag_name, uint8_t *bytes,
                                size_t cap, size_t *out_len,
                                uint64_t *out_hash)
{
    char scope[96];
    (void)snprintf(scope, sizeof(scope), "m2ty.%s", tag_name);
    return m1ty_build_minimal_model(scope, bytes, cap, out_len, out_hash);
}

/* ------------------------------------------------------- wrapper decider */

typedef struct m2ty_ev_decider {
    lv_decider decider;
    const lv_decider *inner;
    uint32_t version;
    uint64_t digest;
    int override_evidence;
} m2ty_ev_decider;

static inline lv_err m2ty_ev_decide(void *ctx, const lv_judge_request *request,
                                    lv_verdict *out)
{
    m2ty_ev_decider *d = (m2ty_ev_decider *)ctx;
    lv_err err = d->inner->decide(d->inner->ctx, request, out);
    if (d->override_evidence != 0 && out->verdict == LV_TRI_LEGAL &&
        out->status == LV_OK) {
        out->evidence.kind = (uint32_t)LV_EVIDENCE_CIC;
        out->evidence.version = d->version;
        out->evidence.digest = d->digest;
    }
    return err;
}

static inline void m2ty_ev_decider_init(m2ty_ev_decider *w,
                                        const lv_decider *inner)
{
    memset(w, 0, sizeof(*w));
    w->decider.api_version = LVMPS_DECIDER_API_VERSION;
    w->decider.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    w->decider.version = inner->version;
    w->decider.flags = 0u;
    w->decider.id = "test.m2ty.evidence-wrapper";
    w->decider.id_hash =
        lvmps_fnv1a64(w->decider.id, strlen(w->decider.id));
    w->decider.ctx = w;
    w->decider.decide = m2ty_ev_decide;
    w->inner = inner;
    w->version = inner->version;
    w->digest = 0u;
    w->override_evidence = 0;
}

/* ------------------------------------------------- snapshot test helpers */

static inline void m2ty_put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint32_t m2ty_get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t m2ty_get_u64le(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static inline void m2ty_put_u64le(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

/* Recompute payload_hash (header+48) and snapshot_hash (header+56) for a
 * crafted container. */
static inline void m2ty_fix_snapshot_hashes(uint8_t *buf, size_t len)
{
    uint64_t ph;
    uint64_t sh;
    uint64_t h;
    size_t i;
    size_t payload_len = len - LVMPS_TYPE_SNAPSHOT_HEADER_BYTES;
    ph = lvmps_fnv1a64(buf + LVMPS_TYPE_SNAPSHOT_HEADER_BYTES, payload_len);
    m2ty_put_u64le(buf + 48, ph);
    h = UINT64_C(14695981039346656037);
    for (i = 0u; i < 56u; ++i) {
        h ^= (uint64_t)buf[i];
        h *= UINT64_C(1099511628211);
    }
    for (i = 0u; i < payload_len; ++i) {
        h ^= (uint64_t)buf[LVMPS_TYPE_SNAPSHOT_HEADER_BYTES + i];
        h *= UINT64_C(1099511628211);
    }
    sh = h;
    m2ty_put_u64le(buf + 56, sh);
}

/* Find needle in buf[from..len). Returns offset or (size_t)-1. */
static inline size_t m2ty_find(const uint8_t *buf, size_t len,
                               const void *needle, size_t nlen, size_t from)
{
    size_t i;
    if (nlen == 0u || from > len || nlen > len - from) {
        return (size_t)-1;
    }
    for (i = from; i + nlen <= len; ++i) {
        if (memcmp(buf + i, needle, nlen) == 0) {
            return i;
        }
    }
    return (size_t)-1;
}

/* Allocate, poison and free heap blocks so stale pointers into freed scratch
 * storage are exposed deterministically in regression tests. */
static inline void m2ty_churn(int n, size_t sz)
{
    int i;
    void *p[64];
    if (n > 64) {
        n = 64;
    }
    for (i = 0; i < n; ++i) {
        p[i] = malloc(sz);
        if (p[i] != NULL) {
            memset(p[i], 0xEE, sz);
        }
    }
    for (i = 0; i < n; ++i) {
        free(p[i]);
    }
}

/* Verify the canonical container header and FNV hashes independently. */
static inline int m2ty_verify_container(const uint8_t *buf, size_t len)
{
    uint8_t hdr56[56];
    uint64_t ph;
    uint64_t sh;
    uint64_t h;
    size_t i;
    size_t plen;

    if (len < 64u || memcmp(buf, "LVMPS-TS", 8u) != 0) {
        return 0;
    }
    if (m2ty_get_u32le(buf + 8) != 1u || m2ty_get_u32le(buf + 12) != 1u ||
        m2ty_get_u32le(buf + 16) != 1u || m2ty_get_u32le(buf + 20) != 0u) {
        return 0;
    }
    plen = len - 64u;
    if (m2ty_get_u64le(buf + 40) != (uint64_t)plen) {
        return 0;
    }
    ph = lvmps_fnv1a64(buf + 64, plen);
    if (m2ty_get_u64le(buf + 48) != ph) {
        return 0;
    }
    memcpy(hdr56, buf, 56u);
    h = UINT64_C(14695981039346656037);
    for (i = 0u; i < 56u; ++i) {
        h ^= (uint64_t)hdr56[i];
        h *= UINT64_C(1099511628211);
    }
    for (i = 0u; i < plen; ++i) {
        h ^= (uint64_t)buf[64u + i];
        h *= UINT64_C(1099511628211);
    }
    sh = h;
    return m2ty_get_u64le(buf + 56) == sh;
}

/* Export the current snapshot into a malloc'd buffer. */
static inline lv_err m2ty_export(m1ty_env *e, uint8_t **out_buf,
                                 size_t *out_len, lv_type_snapshot_info *info)
{
    lv_bytes_out out;
    lv_err err;
    uint8_t *buf;
    size_t need;

    memset(&out, 0, sizeof(out));
    err = e->ts->export_snapshot(e->ts->ctx, &out, info, &e->diag);
    if (err != LV_E_ARENA_FULL) {
        return err;
    }
    need = out.len;
    buf = (uint8_t *)malloc(need);
    if (buf == NULL) {
        return LV_E_ARENA_FULL;
    }
    out.buf = buf;
    out.cap = need;
    out.len = 0u;
    err = e->ts->export_snapshot(e->ts->ctx, &out, info, &e->diag);
    if (err != LV_OK) {
        free(buf);
        return err;
    }
    *out_buf = buf;
    *out_len = out.len;
    return LV_OK;
}

static inline lv_err m2ty_import(m1ty_env *e, const uint8_t *buf, size_t len,
                                 uint32_t flags,
                                 lv_type_snapshot_import_result *res)
{
    lv_type_snapshot_import opts;
    lv_type_snapshot_import_result local;
    lv_err err;
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.flags = flags;
    memset(&local, 0, sizeof(local));
    local.struct_size = (uint32_t)sizeof(local);
    err = e->ts->import_snapshot(e->ts->ctx, (lv_bytes_in){buf, len}, &opts,
                                 res != NULL ? res : &local, &e->diag);
    if (err == LV_OK && res == NULL) {
        (void)local;
    }
    return err;
}

#endif /* M2_TYPE_TEST_UTIL_H */
