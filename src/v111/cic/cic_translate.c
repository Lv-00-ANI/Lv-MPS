/* lv-MPS v1.11: lvcic-model -> CIC translation, declaration, kernel setup and
 * bounded check/infer execution.
 *
 * This unit owns the arena-local handle translation table and the CIC kernel
 * lifecycle inside a workspace. Handles (lz2_term / lz2_handle / cid) never
 * leave this unit through a public value; callers receive only verdicts.
 *
 * M1 translation coverage: SORT, VAR, CONST, PI, LAM, APP, LETIN. Inductive /
 * case / fix constructors are encoded and hashed by lvcic-model but are not
 * translated in v1; encountering one yields LV_E_OUT_OF_SCOPE (the decider maps
 * it to UNDECIDABLE / MISSING_COVERAGE, never LEGAL). This boundary is
 * registered in the M1 CIC report; M2 extends translation.
 */
#include "internal/cic/cic_internal.h"

#include <lvmps/common.h>

#include <stdint.h>
#include <string.h>

static void set_diag(lv_diag *out_diag, lv_err status, lv_reason reason,
                     uint32_t budget_kind, const char *detail)
{
    if (out_diag == NULL) {
        return;
    }
    lvmps_diag_clear(out_diag);
    out_diag->status = status;
    out_diag->reason = reason;
    out_diag->budget_kind = budget_kind;
    out_diag->component = "kplug.decider_cic";
    out_diag->component_version = LVCIC_DECIDER_VERSION;
    out_diag->detail = detail;
}

static lv_err map_cic_alloc_err(lz2_err e)
{
    switch ((unsigned)e) {
    case LZ_OK:
        return LV_OK;
    case LZ_E_ARENA_FULL:
    case LZ_E_ARENA_ALIGN:
        return LV_E_ARENA_FULL;
    case LZ_E_DEPTH_EXCEEDED:
        return LV_E_DEPTH_EXCEEDED;
    case LZ_E_BAD_REF:
    case LZ_E_BAD_DEBRUIJN:
        return LV_E_TYPE_MISMATCH;
    default:
        return LV_E_INTERNAL;
    }
}

/* Translation of a Const node: declaration index -> reserved-free local cid.
 * Indices beyond the model's declaration table map to a guaranteed-unbound
 * cid so CIC's environment reports MISSING (never silently "opaque"). */
static uint32_t const_cid(uint32_t decl_index)
{
    if (decl_index < LVCIC_MODEL_MAX_DECLS) {
        return LVCIC_CID_BASE + decl_index;
    }
    return LVCIC_CID_UNBOUND;
}

lv_err lvcic_ws_translate(lv_cic_workspace *ws, const lv_cic_model *model,
                          lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    uint32_t i;
    uint32_t j;
    lv_err rc;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || model == NULL) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace or model is invalid");
        return LV_E_INTERNAL;
    }
    if (model->term_count > LVCIC_MODEL_MAX_TERMS ||
        model->decl_count > LVCIC_MODEL_MAX_DECLS) {
        set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                 LV_BUDGET_NONE, "model exceeds adapter limits");
        return LV_E_TYPE_MISMATCH;
    }
    impl->term_count = model->term_count;
    impl->decl_count = model->decl_count;
    impl->translated_terms = 0u;
    for (j = 0u; j < model->decl_count; j++) {
        impl->decl_cid[j] = const_cid(j);
    }

    for (i = 0u; i < model->term_count; i++) {
        const lv_cic_term *t = &model->terms[i];
        uint32_t kind = (uint32_t)t->kind;
        uint32_t c;
        uint32_t l;
        lz2_term term = LZ2_TERM_NONE;
        lz2_err e = LZ_OK;

        /* Canonical post-order precondition: every referenced term already
         * translated. */
        for (c = 0u; c < 3u; c++) {
            if (t->child[c] >= i && t->child[c] != 0u) {
                set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LV_BUDGET_NONE, "model terms are not in post-order");
                return LV_E_TYPE_MISMATCH;
            }
        }
        for (l = 0u; l < 3u; l++) {
            for (c = 0u; c < t->list_len[l]; c++) {
                if (model->lists[t->list_off[l] + c] >= i) {
                    set_diag(out_diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LV_BUDGET_NONE,
                             "model terms are not in post-order");
                    return LV_E_TYPE_MISMATCH;
                }
            }
        }

        switch (kind) {
        case LVCIC_KIND_SORT:
            e = lz2_sort(&impl->arena, t->a, &term);
            break;
        case LVCIC_KIND_VAR:
            e = lz2_var(&impl->arena, t->a, &term);
            break;
        case LVCIC_KIND_CONST:
            e = lz2_const(&impl->arena, const_cid(t->a), &term);
            break;
        case LVCIC_KIND_PI:
            e = lz2_pi(&impl->arena, impl->term_map[t->child[0]],
                       impl->term_map[t->child[1]], 0u, &term);
            break;
        case LVCIC_KIND_LAM:
            e = lz2_lam(&impl->arena, impl->term_map[t->child[0]],
                        impl->term_map[t->child[1]], 0u, &term);
            break;
        case LVCIC_KIND_APP:
            e = lz2_app(&impl->arena, impl->term_map[t->child[0]],
                        impl->term_map[t->child[1]], &term);
            break;
        case LVCIC_KIND_LETIN:
            e = lz2_letin(&impl->arena, impl->term_map[t->child[0]],
                          impl->term_map[t->child[1]],
                          impl->term_map[t->child[2]], &term);
            break;
        case LVCIC_KIND_IND:
        case LVCIC_KIND_CONSTRUCT:
        case LVCIC_KIND_CASE:
        case LVCIC_KIND_FIX:
            set_diag(out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                     LV_BUDGET_NONE,
                     "inductive/case/fix constructors are not covered by translate v1");
            return LV_E_OUT_OF_SCOPE;
        default:
            set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     LV_BUDGET_NONE, "unknown model constructor");
            return LV_E_TYPE_MISMATCH;
        }
        if (e != LZ_OK) {
            rc = map_cic_alloc_err(e);
            set_diag(out_diag, rc,
                     rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                           : (rc == LV_E_DEPTH_EXCEEDED
                                                  ? LV_REASON_DEPTH_EXCEEDED
                                                  : LV_REASON_INTERNAL),
                     rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES : LV_BUDGET_NONE,
                     "CIC term construction failed");
            return rc;
        }
        impl->term_map[i] = term;
        impl->translated_terms = i + 1u;
    }
    return LV_OK;
}

lv_err lvcic_ws_declare(lv_cic_workspace *ws, const lv_cic_model *model,
                        lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    uint32_t i;
    lv_err rc = LV_OK;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || model == NULL || impl->translated_terms < model->term_count) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace/model not ready for declaration");
        return LV_E_INTERNAL;
    }
    impl->declared_consts = 0u;
    for (i = 0u; i < model->decl_count; i++) {
        const lv_cic_decl *d = &model->decls[i];
        uint32_t cid = const_cid(i);
        lz2_term type_term = impl->term_map[d->type];
        lz2_term body_term = LZ2_TERM_NONE;
        int transparent = 0;
        lz2_handle handle = LZ2_HANDLE_NONE;
        lz2_err e;

        if ((d->flags & LVCIC_DECL_HAS_BODY) != 0u) {
            body_term = impl->term_map[d->body];
        }
        if ((d->flags & LVCIC_DECL_TRANSPARENT) != 0u) {
            transparent = 1;
        }
        e = lz2_obj_declare(&impl->arena, impl->pool, cid, type_term, body_term,
                            transparent, 0u, 0u, &handle);
        if (e != LZ_OK) {
            rc = map_cic_alloc_err(e);
            if (rc == LV_E_TYPE_MISMATCH || rc == LV_OK) {
                rc = LV_E_TYPE_MISMATCH;
            }
            set_diag(out_diag, rc,
                     rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                           : (rc == LV_E_TYPE_MISMATCH
                                                  ? LV_REASON_TYPE_MISMATCH
                                                  : LV_REASON_INTERNAL),
                     rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES : LV_BUDGET_NONE,
                     "CIC constant declaration failed");
            return rc;
        }
        impl->decl_cid[i] = cid;
        impl->decl_handle[i] = handle;
        impl->declared_consts = i + 1u;
    }
    return LV_OK;
}

lv_err lvcic_ws_kernel_init(lv_cic_workspace *ws, lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    lz2_err e;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || impl->kernel == NULL || impl->pool == NULL) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace has no CIC kernel");
        return LV_E_INTERNAL;
    }
    e = lz2_obj_kernel_init(&impl->obj_kernel, impl->kernel, &impl->arena,
                            impl->pool, impl->theta_buf, impl->theta_types,
                            impl->theta_names, impl->limits.theta_cap);
    if (e != LZ_OK) {
        lv_err rc = map_cic_alloc_err(e);
        set_diag(out_diag, rc,
                 rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                       : LV_REASON_INTERNAL,
                 rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES : LV_BUDGET_NONE,
                 "CIC kernel initialization failed");
        return rc;
    }
    if (impl->obj_kernel.ready != 1) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "CIC kernel did not become ready");
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

lv_err lvcic_ws_install(lv_cic_workspace *ws, const lv_cic_model *model,
                        uint32_t max_cic_depth, lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    lv_err rc;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || model == NULL) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace or model is invalid");
        return LV_E_INTERNAL;
    }
    if (max_cic_depth == 0u) {
        max_cic_depth = 1u;
    }
    if (max_cic_depth > LVCIC_EFFECTIVE_MAX_DEPTH) {
        max_cic_depth = LVCIC_EFFECTIVE_MAX_DEPTH;
    }
    impl->effective_depth = max_cic_depth;
    rc = lvcic_ws_reset(ws, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_ws_translate(ws, model, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_ws_declare(ws, model, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    return lvcic_ws_kernel_init(ws, out_diag);
}


/* ====================================================================== */
/* M2 translation: IND / CONSTRUCT / CASE / FIX                           */
/* ====================================================================== */

#define LVCIC_SELF_MEMO_CAP 256u

typedef struct self_memo_ent {
    uint32_t idx;
    uint32_t depth;
    lz2_term term;
} self_memo_ent;

typedef struct self_tr_ctx {
    struct lv_cic_ws_impl *impl;
    const lv_cic_model *model;
    uint32_t self_id;
    lz2_term ind_handle;
    lv_diag *diag;
    self_memo_ent memo[LVCIC_SELF_MEMO_CAP];
    uint32_t memo_count;
} self_tr_ctx;

static lv_err self_fail(self_tr_ctx *c, lv_err rc, lv_reason reason,
                        lv_budget_kind bk, const char *detail)
{
    set_diag(c->diag, rc, reason, (uint32_t)bk, detail);
    return rc;
}

static lv_err self_alloc_fail(self_tr_ctx *c, lz2_err e, const char *what)
{
    lv_err rc = map_cic_alloc_err(e);
    lv_reason why = rc == LV_E_ARENA_FULL
                        ? LV_REASON_CAPACITY
                        : (rc == LV_E_DEPTH_EXCEEDED ? LV_REASON_DEPTH_EXCEEDED
                                                     : LV_REASON_INTERNAL);
    return self_fail(c, rc, why,
                     rc == LV_E_ARENA_FULL
                         ? LV_BUDGET_BYTES
                         : (rc == LV_E_DEPTH_EXCEEDED ? LV_BUDGET_DEPTH
                                                      : LV_BUDGET_NONE),
                     what);
}

/* M2 model-to-CIC translation with inductive self substitution.
 *
 * The model IND node's \`a\` is a self free-variable id: a free de Bruijn
 * variable with id self_id (written Var(self_id + d) at binder depth d)
 * inside a constructor type denotes the inductive being defined. It is
 * replaced by the reserved Ind handle, so the resulting Ind uses the
 * self-handle (backfilled) form CIC accepts for recursive families.
 *
 * Substitution depends on binder depth, so this traversal is keyed by
 * (model index, depth). It never writes the shared term_map: constructor
 * terms are fresh arena terms allocated after the reserved Ind handle. */
static lv_err self_tr(self_tr_ctx *c, uint32_t idx, uint32_t depth,
                      lz2_term *out)
{
    const lv_cic_model *model = c->model;
    const lv_cic_term *t;
    struct lv_cic_ws_impl *impl = c->impl;
    lz2_arena *a = &impl->arena;
    lz2_term term = LZ2_TERM_NONE;
    lz2_err e = LZ_OK;
    uint32_t kind;
    uint32_t i;

    if (out == NULL || idx >= model->term_count) {
        return self_fail(c, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LV_BUDGET_NONE, "self translation index is out of range");
    }
    if (depth > LVCIC_EFFECTIVE_MAX_DEPTH) {
        return self_fail(c, LV_E_DEPTH_EXCEEDED, LV_REASON_DEPTH_EXCEEDED,
                         LV_BUDGET_DEPTH,
                         "inductive constructor nesting exceeds the CIC depth ceiling");
    }
    for (i = 0u; i < c->memo_count; i++) {
        if (c->memo[i].idx == idx && c->memo[i].depth == depth) {
            *out = c->memo[i].term;
            return LV_OK;
        }
    }
    t = &model->terms[idx];
    kind = (uint32_t)t->kind;
    switch (kind) {
    case LVCIC_KIND_SORT:
        e = lz2_sort(a, t->a, &term);
        break;
    case LVCIC_KIND_VAR:
        if (t->a >= depth && (t->a - depth) == c->self_id) {
            term = c->ind_handle;
        } else {
            e = lz2_var(a, t->a, &term);
        }
        break;
    case LVCIC_KIND_CONST:
        e = lz2_const(a, const_cid(t->a), &term);
        break;
    case LVCIC_KIND_PI: {
        lz2_term dom = LZ2_TERM_NONE, cod = LZ2_TERM_NONE;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &dom);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[1], depth + 1u, &cod);
        if (rc != LV_OK) return rc;
        e = lz2_pi(a, dom, cod, 0u, &term);
        break;
    }
    case LVCIC_KIND_LAM: {
        lz2_term dom = LZ2_TERM_NONE, bod = LZ2_TERM_NONE;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &dom);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[1], depth + 1u, &bod);
        if (rc != LV_OK) return rc;
        e = lz2_lam(a, dom, bod, 0u, &term);
        break;
    }
    case LVCIC_KIND_APP: {
        lz2_term fn = LZ2_TERM_NONE, arg = LZ2_TERM_NONE;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &fn);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[1], depth, &arg);
        if (rc != LV_OK) return rc;
        e = lz2_app(a, fn, arg, &term);
        break;
    }
    case LVCIC_KIND_LETIN: {
        lz2_term ty = LZ2_TERM_NONE, val = LZ2_TERM_NONE, bod = LZ2_TERM_NONE;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &ty);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[1], depth, &val);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[2], depth + 1u, &bod);
        if (rc != LV_OK) return rc;
        e = lz2_letin(a, ty, val, bod, &term);
        break;
    }
    case LVCIC_KIND_CONSTRUCT: {
        lz2_term ind = LZ2_TERM_NONE, cur = LZ2_TERM_NONE;
        lz2_table empty;
        uint32_t k;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &ind);
        if (rc != LV_OK) return rc;
        e = lz2_table_new(a, &empty);
        if (e != LZ_OK) return self_alloc_fail(c, e, "cannot allocate constructor argument table");
        e = lz2_construct(a, ind, t->a, empty, &cur);
        if (e != LZ_OK) return self_alloc_fail(c, e, "cannot build CIC constructor node");
        for (k = 0u; k < t->list_len[0]; k++) {
            uint32_t arg_idx = model->lists[t->list_off[0] + k];
            lz2_term arg = LZ2_TERM_NONE;
            lz2_term next = LZ2_TERM_NONE;
            rc = self_tr(c, arg_idx, depth, &arg);
            if (rc != LV_OK) return rc;
            e = lz2_app(a, cur, arg, &next);
            if (e != LZ_OK) return self_alloc_fail(c, e, "cannot apply constructor argument");
            cur = next;
        }
        term = cur;
        break;
    }
    case LVCIC_KIND_CASE: {
        lz2_term motive = LZ2_TERM_NONE, scrut = LZ2_TERM_NONE;
        lz2_table branches;
        uint32_t k;
        lv_err rc;
        rc = self_tr(c, t->child[0], depth, &motive);
        if (rc != LV_OK) return rc;
        rc = self_tr(c, t->child[1], depth, &scrut);
        if (rc != LV_OK) return rc;
        e = lz2_table_new(a, &branches);
        if (e != LZ_OK) return self_alloc_fail(c, e, "cannot allocate case branch table");
        for (k = 0u; k < t->list_len[0]; k++) {
            uint32_t br_idx = model->lists[t->list_off[0] + k];
            lz2_term br = LZ2_TERM_NONE;
            rc = self_tr(c, br_idx, depth, &br);
            if (rc != LV_OK) return rc;
            e = lz2_fill(a, &branches, (uint32_t)br);
            if (e != LZ_OK) return self_alloc_fail(c, e, "cannot fill case branch table");
        }
        e = lz2_case(a, motive, scrut, branches, &term);
        break;
    }
    case LVCIC_KIND_FIX: {
        lz2_table refs;
        uint32_t k;
        lv_err rc;
        if (t->list_len[0] != 5u) {
            return self_fail(c, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             LV_BUDGET_NONE, "Fix node must reference exactly five terms");
        }
        e = lz2_table_new(a, &refs);
        if (e != LZ_OK) return self_alloc_fail(c, e, "cannot allocate Fix reference table");
        for (k = 0u; k < 5u; k++) {
            uint32_t ref_idx = model->lists[t->list_off[0] + k];
            lz2_term ref = LZ2_TERM_NONE;
            rc = self_tr(c, ref_idx, depth, &ref);
            if (rc != LV_OK) return rc;
            e = lz2_fill(a, &refs, (uint32_t)ref);
            if (e != LZ_OK) return self_alloc_fail(c, e, "cannot fill Fix reference table");
        }
        e = lz2_fix(a, refs, &term);
        break;
    }
    case LVCIC_KIND_IND:
        /* A nested inductive inside a constructor type is a registered
         * positivity boundary: it is not translated and never yields LEGAL. */
        return self_fail(c, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                         LV_BUDGET_NONE, LVMPS_CIC_DETAIL_NESTED_POSITIVITY);
    default:
        return self_fail(c, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LV_BUDGET_NONE, "unknown model constructor in constructor type");
    }
    if (e != LZ_OK) {
        return self_alloc_fail(c, e, "CIC term construction failed in constructor type");
    }
    if (c->memo_count < LVCIC_SELF_MEMO_CAP) {
        c->memo[c->memo_count].idx = idx;
        c->memo[c->memo_count].depth = depth;
        c->memo[c->memo_count].term = term;
        c->memo_count += 1u;
    }
    *out = term;
    return LV_OK;
}

/* Translate one IND node: reserve the handle, translate params/indices from
 * the shared map, translate constructors with self substitution, install the
 * tables, then verify well-formedness and strict positivity. */
static lv_err translate_ind(struct lv_cic_ws_impl *impl,
                            const lv_cic_model *model, uint32_t i,
                            self_tr_ctx *ctx_out, lz2_term *out,
                            lv_diag *out_diag)
{
    lz2_arena *a = &impl->arena;
    const lv_cic_term *t = &model->terms[i];
    lz2_term h = LZ2_TERM_NONE;
    lz2_table params;
    lz2_table indices;
    lz2_table ctors;
    lz2_err e;
    lz2_pos_result pr;
    uint32_t k;
    lv_err rc;

    e = lz2_ind_begin(a, &h);
    if (e != LZ_OK) {
        set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                 LV_BUDGET_BYTES, "cannot reserve CIC inductive node");
        return map_cic_alloc_err(e);
    }
    e = lz2_table_new(a, &params);
    if (e != LZ_OK) {
        set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                 LV_BUDGET_BYTES, "cannot allocate inductive parameter table");
        return map_cic_alloc_err(e);
    }
    e = lz2_table_new(a, &indices);
    if (e != LZ_OK) {
        set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                 LV_BUDGET_BYTES, "cannot allocate inductive index table");
        return map_cic_alloc_err(e);
    }
    e = lz2_table_new(a, &ctors);
    if (e != LZ_OK) {
        set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                 LV_BUDGET_BYTES, "cannot allocate inductive constructor table");
        return map_cic_alloc_err(e);
    }
    for (k = 0u; k < t->list_len[0]; k++) {
        lz2_term p = impl->term_map[model->lists[t->list_off[0] + k]];
        e = lz2_fill(a, &params, (uint32_t)p);
        if (e != LZ_OK) {
            set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                     LV_BUDGET_BYTES, "cannot fill inductive parameter table");
            return map_cic_alloc_err(e);
        }
    }
    for (k = 0u; k < t->list_len[1]; k++) {
        lz2_term x = impl->term_map[model->lists[t->list_off[1] + k]];
        e = lz2_fill(a, &indices, (uint32_t)x);
        if (e != LZ_OK) {
            set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                     LV_BUDGET_BYTES, "cannot fill inductive index table");
            return map_cic_alloc_err(e);
        }
    }

    memset(ctx_out, 0, sizeof(*ctx_out));
    ctx_out->impl = impl;
    ctx_out->model = model;
    ctx_out->self_id = t->a;
    ctx_out->ind_handle = h;
    ctx_out->diag = out_diag;

    for (k = 0u; k < t->list_len[2]; k++) {
        uint32_t ctor_idx = model->lists[t->list_off[2] + k];
        lz2_term ctor = LZ2_TERM_NONE;
        rc = self_tr(ctx_out, ctor_idx, 0u, &ctor);
        if (rc != LV_OK) {
            return rc;
        }
        e = lz2_fill(a, &ctors, (uint32_t)ctor);
        if (e != LZ_OK) {
            set_diag(out_diag, map_cic_alloc_err(e), LV_REASON_CAPACITY,
                     LV_BUDGET_BYTES, "cannot fill inductive constructor table");
            return map_cic_alloc_err(e);
        }
    }
    e = lz2_ind_set_tables(a, h, params, indices, ctors);
    if (e != LZ_OK) {
        set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                 LV_BUDGET_NONE, "inductive tables are not well-formed");
        return LV_E_TYPE_MISMATCH;
    }
    if (lz2_ind_wellformed(a, h) != LZ_OK) {
        set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                 LV_BUDGET_NONE, "inductive declaration is malformed");
        return LV_E_TYPE_MISMATCH;
    }
    if (t->list_len[1] > 0u) {
        /* Registered capability boundary (LVMPS_CIC_BOUNDARY_INDEXED_POSITIVITY):
         * the lv-MPS adapter does not judge indexed inductive families in M2.
         * The current CIC kernel has partial indexed positivity support, but
         * index dependence is not fully modelled (CIC-001); the adapter stays
         * on the conservative side and reports the boundary explicitly instead
         * of accepting a family whose indices it cannot validate. Never LEGAL. */
        set_diag(out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                 LV_BUDGET_NONE, LVMPS_CIC_DETAIL_INDEXED_POSITIVITY);
        return LV_E_OUT_OF_SCOPE;
    }
    pr = lz2_check_positivity_backfilled(a, h);
    if (pr == LZ2_POS_OK) {
        *out = h;
        return LV_OK;
    }
    if (pr == LZ2_POS_UNKNOWN) {
        /* Residual non-indexed positivity gap (e.g. nested/unmodelled shape):
         * registered boundary, never LEGAL. */
        set_diag(out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                 LV_BUDGET_NONE, LVMPS_CIC_DETAIL_NESTED_POSITIVITY);
        return LV_E_OUT_OF_SCOPE;
    }
    set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
             LV_BUDGET_NONE,
             "inductive declaration is not strictly positive");
    return LV_E_TYPE_MISMATCH;
}

lv_err lvcic_ws_translate_ext(lv_cic_workspace *ws, const lv_cic_model *model,
                              lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    uint32_t i;
    uint32_t j;
    lv_err rc;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || model == NULL) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace or model is invalid");
        return LV_E_INTERNAL;
    }
    if (model->term_count > LVCIC_MODEL_MAX_TERMS ||
        model->decl_count > LVCIC_MODEL_MAX_DECLS) {
        set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                 LV_BUDGET_NONE, "model exceeds adapter limits");
        return LV_E_TYPE_MISMATCH;
    }
    impl->term_count = model->term_count;
    impl->decl_count = model->decl_count;
    impl->translated_terms = 0u;
    for (j = 0u; j < model->decl_count; j++) {
        impl->decl_cid[j] = const_cid(j);
    }

    for (i = 0u; i < model->term_count; i++) {
        const lv_cic_term *t = &model->terms[i];
        uint32_t kind = (uint32_t)t->kind;
        uint32_t c;
        uint32_t l;
        lz2_term term = LZ2_TERM_NONE;
        lz2_err e = LZ_OK;

        for (c = 0u; c < 3u; c++) {
            if (t->child[c] >= i && t->child[c] != 0u) {
                set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LV_BUDGET_NONE, "model terms are not in post-order");
                return LV_E_TYPE_MISMATCH;
            }
        }
        for (l = 0u; l < 3u; l++) {
            for (c = 0u; c < t->list_len[l]; c++) {
                if (model->lists[t->list_off[l] + c] >= i) {
                    set_diag(out_diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LV_BUDGET_NONE,
                             "model terms are not in post-order");
                    return LV_E_TYPE_MISMATCH;
                }
            }
        }

        switch (kind) {
        case LVCIC_KIND_SORT:
            e = lz2_sort(&impl->arena, t->a, &term);
            break;
        case LVCIC_KIND_VAR:
            e = lz2_var(&impl->arena, t->a, &term);
            break;
        case LVCIC_KIND_CONST:
            e = lz2_const(&impl->arena, const_cid(t->a), &term);
            break;
        case LVCIC_KIND_PI:
            e = lz2_pi(&impl->arena, impl->term_map[t->child[0]],
                       impl->term_map[t->child[1]], 0u, &term);
            break;
        case LVCIC_KIND_LAM:
            e = lz2_lam(&impl->arena, impl->term_map[t->child[0]],
                        impl->term_map[t->child[1]], 0u, &term);
            break;
        case LVCIC_KIND_APP:
            e = lz2_app(&impl->arena, impl->term_map[t->child[0]],
                        impl->term_map[t->child[1]], &term);
            break;
        case LVCIC_KIND_LETIN:
            e = lz2_letin(&impl->arena, impl->term_map[t->child[0]],
                          impl->term_map[t->child[1]],
                          impl->term_map[t->child[2]], &term);
            break;
        case LVCIC_KIND_IND: {
            self_tr_ctx ctx;
            rc = translate_ind(impl, model, i, &ctx, &term, out_diag);
            if (rc != LV_OK) {
                return rc;
            }
            break;
        }
        case LVCIC_KIND_CONSTRUCT: {
            lz2_table empty;
            uint32_t c2;
            lz2_term cur = LZ2_TERM_NONE;
            e = lz2_table_new(&impl->arena, &empty);
            if (e != LZ_OK) {
                rc = map_cic_alloc_err(e);
                set_diag(out_diag, rc,
                         rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                               : LV_REASON_INTERNAL,
                         rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                               : LV_BUDGET_NONE,
                         "cannot allocate constructor argument table");
                return rc;
            }
            e = lz2_construct(&impl->arena, impl->term_map[t->child[0]], t->a,
                              empty, &cur);
            if (e != LZ_OK) {
                rc = map_cic_alloc_err(e);
                set_diag(out_diag, rc,
                         rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                               : LV_REASON_INTERNAL,
                         rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                               : LV_BUDGET_NONE,
                         "cannot build CIC constructor node");
                return rc;
            }
            for (c2 = 0u; c2 < t->list_len[0]; c2++) {
                uint32_t arg_idx = model->lists[t->list_off[0] + c2];
                lz2_term arg = impl->term_map[arg_idx];
                lz2_term next = LZ2_TERM_NONE;
                e = lz2_app(&impl->arena, cur, arg, &next);
                if (e != LZ_OK) {
                    rc = map_cic_alloc_err(e);
                    set_diag(out_diag, rc,
                             rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                                   : LV_REASON_INTERNAL,
                             rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                                   : LV_BUDGET_NONE,
                             "cannot apply constructor argument");
                    return rc;
                }
                cur = next;
            }
            term = cur;
            break;
        }
        case LVCIC_KIND_CASE: {
            lz2_table branches;
            uint32_t c2;
            e = lz2_table_new(&impl->arena, &branches);
            if (e != LZ_OK) {
                rc = map_cic_alloc_err(e);
                set_diag(out_diag, rc,
                         rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                               : LV_REASON_INTERNAL,
                         rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                               : LV_BUDGET_NONE,
                         "cannot allocate case branch table");
                return rc;
            }
            for (c2 = 0u; c2 < t->list_len[0]; c2++) {
                uint32_t br_idx = model->lists[t->list_off[0] + c2];
                e = lz2_fill(&impl->arena, &branches,
                             (uint32_t)impl->term_map[br_idx]);
                if (e != LZ_OK) {
                    rc = map_cic_alloc_err(e);
                    set_diag(out_diag, rc,
                             rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                                   : LV_REASON_INTERNAL,
                             rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                                   : LV_BUDGET_NONE,
                             "cannot fill case branch table");
                    return rc;
                }
            }
            e = lz2_case(&impl->arena, impl->term_map[t->child[0]],
                         impl->term_map[t->child[1]], branches, &term);
            break;
        }
        case LVCIC_KIND_FIX: {
            lz2_table refs;
            uint32_t c2;
            if (t->list_len[0] != 5u) {
                set_diag(out_diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_TYPE_MISMATCH, LV_BUDGET_NONE,
                         "Fix node must reference exactly five terms");
                return LV_E_TYPE_MISMATCH;
            }
            e = lz2_table_new(&impl->arena, &refs);
            if (e != LZ_OK) {
                rc = map_cic_alloc_err(e);
                set_diag(out_diag, rc,
                         rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                               : LV_REASON_INTERNAL,
                         rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                               : LV_BUDGET_NONE,
                         "cannot allocate Fix reference table");
                return rc;
            }
            for (c2 = 0u; c2 < 5u; c2++) {
                uint32_t ref_idx = model->lists[t->list_off[0] + c2];
                e = lz2_fill(&impl->arena, &refs,
                             (uint32_t)impl->term_map[ref_idx]);
                if (e != LZ_OK) {
                    rc = map_cic_alloc_err(e);
                    set_diag(out_diag, rc,
                             rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                                   : LV_REASON_INTERNAL,
                             rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES
                                                   : LV_BUDGET_NONE,
                             "cannot fill Fix reference table");
                    return rc;
                }
            }
            e = lz2_fix(&impl->arena, refs, &term);
            if (e == LZ_E_BAD_REF) {
                set_diag(out_diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_TYPE_MISMATCH, LV_BUDGET_NONE,
                         "Fix node violates the CIC Fix shape invariant");
                return LV_E_TYPE_MISMATCH;
            }
            break;
        }
        default:
            set_diag(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     LV_BUDGET_NONE, "unknown model constructor");
            return LV_E_TYPE_MISMATCH;
        }
        if (e != LZ_OK) {
            rc = map_cic_alloc_err(e);
            set_diag(out_diag, rc,
                     rc == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                           : (rc == LV_E_DEPTH_EXCEEDED
                                                  ? LV_REASON_DEPTH_EXCEEDED
                                                  : LV_REASON_INTERNAL),
                     rc == LV_E_ARENA_FULL ? LV_BUDGET_BYTES : LV_BUDGET_NONE,
                     "CIC term construction failed");
            return rc;
        }
        impl->term_map[i] = term;
        impl->translated_terms = i + 1u;
    }
    return LV_OK;
}

lv_err lvcic_ws_install_ext(lv_cic_workspace *ws, const lv_cic_model *model,
                            uint32_t max_cic_depth, lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;
    lv_err rc;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL || model == NULL) {
        set_diag(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LV_BUDGET_NONE,
                 "workspace or model is invalid");
        return LV_E_INTERNAL;
    }
    if (max_cic_depth == 0u) {
        max_cic_depth = 1u;
    }
    if (max_cic_depth > LVCIC_EFFECTIVE_MAX_DEPTH) {
        max_cic_depth = LVCIC_EFFECTIVE_MAX_DEPTH;
    }
    impl->effective_depth = max_cic_depth;
    rc = lvcic_ws_reset(ws, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_ws_translate_ext(ws, model, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_ws_declare(ws, model, out_diag);
    if (rc != LV_OK) {
        return rc;
    }
    return lvcic_ws_kernel_init(ws, out_diag);
}

static lz2_fuel fuel_from_remaining(uint64_t remaining, uint32_t depth)
{
    lz2_fuel f;

    f.red = remaining > (uint64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)remaining;
    f.depth = depth;
    return f;
}

static void charge_steps(uint64_t *remaining, uint32_t spent)
{
    if (*remaining <= (uint64_t)spent) {
        *remaining = 0u;
    } else {
        *remaining -= (uint64_t)spent;
    }
}

lv_err lvcic_ws_check(lv_cic_workspace *ws, lz2_term proof, lz2_term type,
                      uint64_t *remaining_steps, lz2_verdict *out_verdict,
                      uint32_t *out_spent)
{
    struct lv_cic_ws_impl *impl;
    lz2_fuel fuel;
    lz2_verdict v;
    uint32_t spent = 0u;
    lz2_err e;

    if (out_verdict == NULL || out_spent == NULL || remaining_steps == NULL) {
        return LV_E_INTERNAL;
    }
    *out_spent = 0u;
    memset(out_verdict, 0, sizeof(*out_verdict));
    out_verdict->kind = (uint8_t)LZ2_V_INC;
    out_verdict->cut = LZ2_CUT_FUEL;
    impl = lvcic_ws_impl(ws);
    if (impl == NULL) {
        return LV_E_INTERNAL;
    }
    if (*remaining_steps == 0u) {
        return LV_OK;
    }
    fuel = fuel_from_remaining(*remaining_steps, impl->effective_depth);
    e = lz2_kernel_set_fuel(impl->kernel, fuel);
    if (e != LZ_OK) {
        return LV_E_INTERNAL;
    }
    v = lz2_kernel_check(impl->kernel, proof, type);
    spent = lz2_kernel_fuel_spent(impl->kernel);
    charge_steps(remaining_steps, spent);
    *out_verdict = v;
    *out_spent = spent;
    return LV_OK;
}

lv_err lvcic_ws_infer(lv_cic_workspace *ws, lz2_term term,
                      uint64_t *remaining_steps, lz2_verdict *out_verdict,
                      uint32_t *out_spent)
{
    struct lv_cic_ws_impl *impl;
    lz2_fuel fuel;
    lz2_verdict v;
    lz2_term out_type = LZ2_TERM_NONE;
    uint32_t spent = 0u;
    lz2_err e;

    if (out_verdict == NULL || out_spent == NULL || remaining_steps == NULL) {
        return LV_E_INTERNAL;
    }
    *out_spent = 0u;
    memset(out_verdict, 0, sizeof(*out_verdict));
    out_verdict->kind = (uint8_t)LZ2_V_INC;
    out_verdict->cut = LZ2_CUT_FUEL;
    impl = lvcic_ws_impl(ws);
    if (impl == NULL) {
        return LV_E_INTERNAL;
    }
    if (*remaining_steps == 0u) {
        return LV_OK;
    }
    fuel = fuel_from_remaining(*remaining_steps, impl->effective_depth);
    e = lz2_kernel_set_fuel(impl->kernel, fuel);
    if (e != LZ_OK) {
        return LV_E_INTERNAL;
    }
    v = lz2_kernel_infer(impl->kernel, term, &out_type);
    spent = lz2_kernel_fuel_spent(impl->kernel);
    charge_steps(remaining_steps, spent);
    *out_verdict = v;
    *out_spent = spent;
    return LV_OK;
}
