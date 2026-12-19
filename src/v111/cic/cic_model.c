/* lv-MPS v1.11: lvcic-model v1 canonical encoding, decoding and hashing.
 *
 * Pure data: no CIC headers, no CIC handles, no host pointers in bytes. The
 * canonical bytes are the authority for model identity; the FNV-1a 64 hash is
 * only a traceability/cache-key digest over those bytes.
 */
#include "cic/cic.h"
#include "internal/cic/cic_model_internal.h"

#include <lvmps/common.h>

#include <stdint.h>
#include <string.h>

#define LVCIC_MAGIC_LEN 8u
#define LVCIC_HEADER_FIXED 12u /* codec_version + schema_version + flags */
#define LVCIC_NODE_FIXED 32u
#define LVCIC_DECL_BYTES 12u
#define LVCIC_OBL_BYTES 8u

static const uint8_t k_lvcic_magic[LVCIC_MAGIC_LEN] = {
    'L', 'V', 'C', 'I', 'C', 'M', 'O', 'D'
};

/* ------------------------------------------------------------- byte helpers */

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int kind_uses_child(uint32_t kind, uint32_t slot)
{
    switch (kind) {
    case LVCIC_KIND_PI:
    case LVCIC_KIND_LAM:
    case LVCIC_KIND_APP:
        return slot < 2u ? 1 : 0;
    case LVCIC_KIND_CONSTRUCT:
        return slot == 0u ? 1 : 0;
    case LVCIC_KIND_CASE:
        /* CASE uses child[0] = motive and child[1] = scrutinee (see cic.h
         * and README section 1.1); M1 never encoded a CASE node, so this matches the
         * documented v1 format without changing any existing sample. */
        return slot < 2u ? 1 : 0;
    case LVCIC_KIND_LETIN:
        return slot < 3u ? 1 : 0;
    case LVCIC_KIND_SORT:
    case LVCIC_KIND_VAR:
    case LVCIC_KIND_CONST:
    case LVCIC_KIND_IND:
    case LVCIC_KIND_FIX:
    default:
        return 0;
    }
}

static int kind_uses_list(uint32_t kind, uint32_t slot)
{
    switch (kind) {
    case LVCIC_KIND_IND:
        return slot < 3u ? 1 : 0;
    case LVCIC_KIND_CONSTRUCT:
    case LVCIC_KIND_CASE:
    case LVCIC_KIND_FIX:
        return slot == 0u ? 1 : 0;
    default:
        return 0;
    }
}

/* --------------------------------------------------------------- model API */

void lvcic_model_reset(lv_cic_model *model)
{
    if (model == NULL) {
        return;
    }
    memset(model, 0, sizeof(*model));
}

static lv_err copy_meta_field(char *dst, const char *src, int *out_is_empty)
{
    size_t n;

    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    n = strlen(src);
    if (n == 0u) {
        if (out_is_empty != NULL) {
            *out_is_empty = 1;
        }
        return LV_E_TYPE_MISMATCH;
    }
    if (n > LVCIC_MODEL_MAX_STR) {
        return LV_E_ARENA_FULL;
    }
    memset(dst, 0, LVCIC_MODEL_MAX_STR + 1u);
    memcpy(dst, src, n + 1u);
    return LV_OK;
}

lv_err lvcic_model_set_meta(lv_cic_model *model, const char *scope,
                            const char *abstractions, const char *residuals)
{
    char tmp_scope[LVCIC_MODEL_MAX_STR + 1u];
    char tmp_abs[LVCIC_MODEL_MAX_STR + 1u];
    char tmp_res[LVCIC_MODEL_MAX_STR + 1u];
    lv_err rc;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    rc = copy_meta_field(tmp_scope, scope, NULL);
    if (rc != LV_OK) {
        return rc;
    }
    rc = copy_meta_field(tmp_abs, abstractions, NULL);
    if (rc != LV_OK) {
        return rc;
    }
    rc = copy_meta_field(tmp_res, residuals, NULL);
    if (rc != LV_OK) {
        return rc;
    }
    memcpy(model->scope, tmp_scope, sizeof(tmp_scope));
    memcpy(model->abstractions, tmp_abs, sizeof(tmp_abs));
    memcpy(model->residuals, tmp_res, sizeof(tmp_res));
    return LV_OK;
}

static lv_err term_new(lv_cic_model *model, uint32_t kind, uint32_t *out)
{
    uint32_t idx;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (model->term_count >= LVCIC_MODEL_MAX_TERMS) {
        return LV_E_ARENA_FULL;
    }
    idx = model->term_count;
    memset(&model->terms[idx], 0, sizeof(model->terms[idx]));
    model->terms[idx].kind = (uint8_t)kind;
    model->term_count = idx + 1u;
    *out = idx;
    return LV_OK;
}

static lv_err check_ref(const lv_cic_model *model, uint32_t ref)
{
    if (model == NULL || ref >= model->term_count) {
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

lv_err lvcic_term_sort(lv_cic_model *model, uint32_t level, uint32_t *out)
{
    lv_err rc = term_new(model, LVCIC_KIND_SORT, out);

    if (rc != LV_OK) {
        return rc;
    }
    model->terms[*out].a = level;
    return LV_OK;
}

lv_err lvcic_term_var(lv_cic_model *model, uint32_t index, uint32_t *out)
{
    lv_err rc = term_new(model, LVCIC_KIND_VAR, out);

    if (rc != LV_OK) {
        return rc;
    }
    model->terms[*out].a = index;
    return LV_OK;
}

lv_err lvcic_term_const(lv_cic_model *model, uint32_t decl_index, uint32_t *out)
{
    lv_err rc = term_new(model, LVCIC_KIND_CONST, out);

    if (rc != LV_OK) {
        return rc;
    }
    model->terms[*out].a = decl_index;
    return LV_OK;
}

static lv_err term_binary(lv_cic_model *model, uint32_t kind, uint32_t lhs,
                          uint32_t rhs, uint32_t *out)
{
    lv_err rc;
    uint32_t idx;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    rc = check_ref(model, lhs);
    if (rc != LV_OK) {
        return rc;
    }
    rc = check_ref(model, rhs);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, kind, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].child[0] = lhs;
    model->terms[idx].child[1] = rhs;
    *out = idx;
    return LV_OK;
}

lv_err lvcic_term_pi(lv_cic_model *model, uint32_t dom, uint32_t cod,
                     uint32_t *out)
{
    return term_binary(model, LVCIC_KIND_PI, dom, cod, out);
}

lv_err lvcic_term_lam(lv_cic_model *model, uint32_t dom, uint32_t body,
                      uint32_t *out)
{
    return term_binary(model, LVCIC_KIND_LAM, dom, body, out);
}

lv_err lvcic_term_app(lv_cic_model *model, uint32_t fn, uint32_t arg,
                      uint32_t *out)
{
    return term_binary(model, LVCIC_KIND_APP, fn, arg, out);
}

lv_err lvcic_term_letin(lv_cic_model *model, uint32_t ty, uint32_t val,
                        uint32_t body, uint32_t *out)
{
    lv_err rc;
    uint32_t idx;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    rc = check_ref(model, ty);
    if (rc != LV_OK) {
        return rc;
    }
    rc = check_ref(model, val);
    if (rc != LV_OK) {
        return rc;
    }
    rc = check_ref(model, body);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, LVCIC_KIND_LETIN, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].child[0] = ty;
    model->terms[idx].child[1] = val;
    model->terms[idx].child[2] = body;
    *out = idx;
    return LV_OK;
}

static lv_err append_list(lv_cic_model *model, const uint32_t *items,
                          uint32_t count, uint32_t *out_off)
{
    uint32_t i;

    if (model == NULL || out_off == NULL) {
        return LV_E_INTERNAL;
    }
    if (count > 0u && items == NULL) {
        return LV_E_INTERNAL;
    }
    if (count > LVCIC_MODEL_MAX_LISTS - model->list_count) {
        return LV_E_ARENA_FULL;
    }
    for (i = 0u; i < count; i++) {
        if (items[i] >= model->term_count) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    *out_off = model->list_count;
    for (i = 0u; i < count; i++) {
        model->lists[model->list_count + i] = items[i];
    }
    model->list_count += count;
    return LV_OK;
}

lv_err lvcic_term_ind(lv_cic_model *model, uint32_t self_var,
                      const uint32_t *params, uint32_t nparams,
                      const uint32_t *indices, uint32_t nindices,
                      const uint32_t *ctors, uint32_t nctors, uint32_t *out)
{
    lv_err rc;
    uint32_t idx;
    uint32_t off_p = 0u, off_i = 0u, off_c = 0u;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (nctors == 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    rc = append_list(model, params, nparams, &off_p);
    if (rc != LV_OK) {
        return rc;
    }
    rc = append_list(model, indices, nindices, &off_i);
    if (rc != LV_OK) {
        return rc;
    }
    rc = append_list(model, ctors, nctors, &off_c);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, LVCIC_KIND_IND, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].a = self_var;
    model->terms[idx].list_off[0] = off_p;
    model->terms[idx].list_len[0] = nparams;
    model->terms[idx].list_off[1] = off_i;
    model->terms[idx].list_len[1] = nindices;
    model->terms[idx].list_off[2] = off_c;
    model->terms[idx].list_len[2] = nctors;
    *out = idx;
    return LV_OK;
}

lv_err lvcic_term_construct(lv_cic_model *model, uint32_t ind,
                            uint32_t ctor_index, const uint32_t *args,
                            uint32_t nargs, uint32_t *out)
{
    lv_err rc;
    uint32_t idx;
    uint32_t off = 0u;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    rc = check_ref(model, ind);
    if (rc != LV_OK) {
        return rc;
    }
    rc = append_list(model, args, nargs, &off);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, LVCIC_KIND_CONSTRUCT, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].a = ctor_index;
    model->terms[idx].child[0] = ind;
    model->terms[idx].list_off[0] = off;
    model->terms[idx].list_len[0] = nargs;
    *out = idx;
    return LV_OK;
}

lv_err lvcic_term_case(lv_cic_model *model, uint32_t motive, uint32_t scrut,
                       const uint32_t *branches, uint32_t nbranches,
                       uint32_t *out)
{
    lv_err rc;
    uint32_t idx;
    uint32_t off = 0u;

    if (model == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    rc = check_ref(model, motive);
    if (rc != LV_OK) {
        return rc;
    }
    rc = check_ref(model, scrut);
    if (rc != LV_OK) {
        return rc;
    }
    rc = append_list(model, branches, nbranches, &off);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, LVCIC_KIND_CASE, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].child[0] = motive;
    model->terms[idx].child[1] = scrut;
    model->terms[idx].list_off[0] = off;
    model->terms[idx].list_len[0] = nbranches;
    *out = idx;
    return LV_OK;
}

lv_err lvcic_term_fix(lv_cic_model *model, const uint32_t refs[5],
                      uint32_t *out)
{
    lv_err rc;
    uint32_t idx;
    uint32_t off = 0u;
    uint32_t i;

    if (model == NULL || out == NULL || refs == NULL) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < 5u; i++) {
        rc = check_ref(model, refs[i]);
        if (rc != LV_OK) {
            return rc;
        }
    }
    rc = append_list(model, refs, 5u, &off);
    if (rc != LV_OK) {
        return rc;
    }
    rc = term_new(model, LVCIC_KIND_FIX, &idx);
    if (rc != LV_OK) {
        return rc;
    }
    model->terms[idx].list_off[0] = off;
    model->terms[idx].list_len[0] = 5u;
    *out = idx;
    return LV_OK;
}

lv_err lvcic_model_add_decl(lv_cic_model *model, uint32_t flags, uint32_t type,
                            uint32_t body, uint32_t *out_index)
{
    uint32_t idx;
    lv_err rc;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    if ((flags & ~(uint32_t)LVCIC_DECL_FLAGS_MASK) != 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    rc = check_ref(model, type);
    if (rc != LV_OK) {
        return rc;
    }
    if ((flags & LVCIC_DECL_HAS_BODY) != 0u) {
        if (body == LVCIC_MODEL_NONE || body >= model->term_count) {
            return LV_E_TYPE_MISMATCH;
        }
    } else {
        if (body != LVCIC_MODEL_NONE) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    if ((flags & LVCIC_DECL_TRANSPARENT) != 0u &&
        (flags & LVCIC_DECL_HAS_BODY) == 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (model->decl_count >= LVCIC_MODEL_MAX_DECLS) {
        return LV_E_ARENA_FULL;
    }
    idx = model->decl_count;
    model->decls[idx].flags = flags;
    model->decls[idx].type = type;
    model->decls[idx].body = body;
    model->decl_count = idx + 1u;
    if (out_index != NULL) {
        *out_index = idx;
    }
    return LV_OK;
}

lv_err lvcic_model_add_obligation(lv_cic_model *model, uint32_t prop,
                                  uint32_t proof, uint32_t *out_index)
{
    uint32_t idx;
    lv_err rc;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    rc = check_ref(model, prop);
    if (rc != LV_OK) {
        return rc;
    }
    rc = check_ref(model, proof);
    if (rc != LV_OK) {
        return rc;
    }
    if (model->obligation_count >= LVCIC_MODEL_MAX_OBLIGATIONS) {
        return LV_E_ARENA_FULL;
    }
    idx = model->obligation_count;
    model->obligations[idx].prop = prop;
    model->obligations[idx].proof = proof;
    model->obligation_count = idx + 1u;
    if (out_index != NULL) {
        *out_index = idx;
    }
    return LV_OK;
}

lv_err lvcic_model_build_minimal(lv_cic_model *model, const char *scope,
                                 const char *abstractions,
                                 const char *residuals)
{
    uint32_t sort0 = 0u;
    lv_err rc;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    lvcic_model_reset(model);
    rc = lvcic_model_set_meta(model, scope, abstractions, residuals);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_term_sort(model, 0u, &sort0);
    if (rc != LV_OK) {
        return rc;
    }
    /* Declaration 0: an opaque proposition constant "P : Sort 0". */
    rc = lvcic_model_add_decl(model, 0u, sort0, LVCIC_MODEL_NONE, NULL);
    if (rc != LV_OK) {
        return rc;
    }
    return LV_OK;
}

/* --------------------------------------------------------- validation core */

static lv_err validate_one_term(const lv_cic_model *model, uint32_t i)
{
    const lv_cic_term *t = &model->terms[i];
    uint32_t kind = (uint32_t)t->kind;
    uint32_t c;
    uint32_t l;

    if (t->flags != 0u || t->reserved != 0u || kind > (uint32_t)LVCIC_KIND_LETIN) {
        return LV_E_TYPE_MISMATCH;
    }
    for (c = 0u; c < 3u; c++) {
        if (kind_uses_child(kind, c)) {
            if (t->child[c] >= model->term_count) {
                return LV_E_TYPE_MISMATCH;
            }
        } else if (t->child[c] != 0u) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    for (l = 0u; l < 3u; l++) {
        if (kind_uses_list(kind, l)) {
            if (t->list_len[l] > 0u) {
                if (t->list_off[l] > model->list_count ||
                    t->list_len[l] > model->list_count - t->list_off[l]) {
                    return LV_E_TYPE_MISMATCH;
                }
                for (c = 0u; c < t->list_len[l]; c++) {
                    if (model->lists[t->list_off[l] + c] >= model->term_count) {
                        return LV_E_TYPE_MISMATCH;
                    }
                }
            }
        } else if (t->list_len[l] != 0u || t->list_off[l] != 0u) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    switch (kind) {
    case LVCIC_KIND_SORT:
    case LVCIC_KIND_VAR:
    case LVCIC_KIND_CONST:
        /* a is the payload; no further constraint. */
        break;
    case LVCIC_KIND_PI:
    case LVCIC_KIND_LAM:
    case LVCIC_KIND_APP:
    case LVCIC_KIND_CASE:
    case LVCIC_KIND_LETIN:
        if (t->a != 0u) {
            return LV_E_TYPE_MISMATCH;
        }
        break;
    case LVCIC_KIND_IND:
        if (t->list_len[2] == 0u) {
            return LV_E_TYPE_MISMATCH;
        }
        break;
    case LVCIC_KIND_CONSTRUCT:
        /* a = constructor index; any value accepted by the model. */
        break;
    case LVCIC_KIND_FIX:
        if (t->a != 0u || t->list_len[0] != 5u) {
            return LV_E_TYPE_MISMATCH;
        }
        break;
    default:
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

lv_err lvcic_internal_validate_terms(const lv_cic_model *model)
{
    uint32_t i;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    if (model->term_count > LVCIC_MODEL_MAX_TERMS ||
        model->list_count > LVCIC_MODEL_MAX_LISTS ||
        model->decl_count > LVCIC_MODEL_MAX_DECLS ||
        model->obligation_count > LVCIC_MODEL_MAX_OBLIGATIONS) {
        return LV_E_TYPE_MISMATCH;
    }
    for (i = 0u; i < model->term_count; i++) {
        lv_err rc = validate_one_term(model, i);
        if (rc != LV_OK) {
            return rc;
        }
    }
    for (i = 0u; i < model->decl_count; i++) {
        const lv_cic_decl *d = &model->decls[i];
        if ((d->flags & ~(uint32_t)LVCIC_DECL_FLAGS_MASK) != 0u) {
            return LV_E_TYPE_MISMATCH;
        }
        if (d->type >= model->term_count) {
            return LV_E_TYPE_MISMATCH;
        }
        if ((d->flags & LVCIC_DECL_HAS_BODY) != 0u) {
            if (d->body == LVCIC_MODEL_NONE || d->body >= model->term_count) {
                return LV_E_TYPE_MISMATCH;
            }
        } else if (d->body != LVCIC_MODEL_NONE) {
            return LV_E_TYPE_MISMATCH;
        }
        if ((d->flags & LVCIC_DECL_TRANSPARENT) != 0u &&
            (d->flags & LVCIC_DECL_HAS_BODY) == 0u) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    for (i = 0u; i < model->obligation_count; i++) {
        const lv_cic_obligation *o = &model->obligations[i];
        if (o->prop >= model->term_count || o->proof >= model->term_count) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    return LV_OK;
}

static lv_err meta_valid(const lv_cic_model *model)
{
    size_t n;

    n = strlen(model->scope);
    if (n == 0u || n > LVCIC_MODEL_MAX_STR) {
        return LV_E_TYPE_MISMATCH;
    }
    n = strlen(model->abstractions);
    if (n == 0u || n > LVCIC_MODEL_MAX_STR) {
        return LV_E_TYPE_MISMATCH;
    }
    n = strlen(model->residuals);
    if (n == 0u || n > LVCIC_MODEL_MAX_STR) {
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

/* Depth computation also detects cycles. state: 0 unvisited, 1 visiting,
 * 2 done; depth_memo holds computed depth. */
static lv_err term_depth_rec(const lv_cic_model *model, uint32_t i,
                             uint8_t *state, uint32_t *depth_memo,
                             uint32_t *out_depth)
{
    const lv_cic_term *t = &model->terms[i];
    uint32_t kind = (uint32_t)t->kind;
    uint32_t best = 0u;
    uint32_t c;
    uint32_t l;

    if (state[i] == 1u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (state[i] == 2u) {
        *out_depth = depth_memo[i];
        return LV_OK;
    }
    state[i] = 1u;
    for (c = 0u; c < 3u; c++) {
        if (kind_uses_child(kind, c)) {
            uint32_t d = 0u;
            lv_err rc = term_depth_rec(model, t->child[c], state, depth_memo, &d);
            if (rc != LV_OK) {
                return rc;
            }
            if (d > best) {
                best = d;
            }
        }
    }
    for (l = 0u; l < 3u; l++) {
        if (kind_uses_list(kind, l)) {
            for (c = 0u; c < t->list_len[l]; c++) {
                uint32_t d = 0u;
                lv_err rc = term_depth_rec(model, model->lists[t->list_off[l] + c],
                                           state, depth_memo, &d);
                if (rc != LV_OK) {
                    return rc;
                }
                if (d > best) {
                    best = d;
                }
            }
        }
    }
    state[i] = 2u;
    depth_memo[i] = best + 1u;
    *out_depth = depth_memo[i];
    return LV_OK;
}

lv_err lvcic_model_max_depth(const lv_cic_model *model, uint32_t *out_depth)
{
    uint8_t state[LVCIC_MODEL_MAX_TERMS];
    uint32_t depth_memo[LVCIC_MODEL_MAX_TERMS];
    uint32_t i;
    uint32_t best = 0u;
    lv_err rc;

    if (model == NULL || out_depth == NULL) {
        return LV_E_INTERNAL;
    }
    rc = lvcic_internal_validate_terms(model);
    if (rc != LV_OK) {
        return rc;
    }
    memset(state, 0, sizeof(state));
    memset(depth_memo, 0, sizeof(depth_memo));
    for (i = 0u; i < model->term_count; i++) {
        uint32_t d = 0u;
        rc = term_depth_rec(model, i, state, depth_memo, &d);
        if (rc != LV_OK) {
            return rc;
        }
        if (d > best) {
            best = d;
        }
    }
    *out_depth = best;
    return LV_OK;
}

lv_err lvcic_model_validate(const lv_cic_model *model)
{
    lv_err rc;
    uint32_t depth = 0u;

    if (model == NULL) {
        return LV_E_INTERNAL;
    }
    rc = meta_valid(model);
    if (rc != LV_OK) {
        return rc;
    }
    rc = lvcic_internal_validate_terms(model);
    if (rc != LV_OK) {
        return rc;
    }
    return lvcic_model_max_depth(model, &depth);
}

/* ------------------------------------------------------------- canonical map */

typedef struct enc_node {
    uint8_t kind;
    uint8_t flags;
    uint16_t reserved;
    uint32_t a;
    uint32_t child[3];
    uint32_t list_len[3];
    uint32_t list_off[3];
} enc_node;

typedef struct enc_ctx {
    const lv_cic_model *model;
    uint8_t state[LVCIC_MODEL_MAX_TERMS];
    uint32_t emitted[LVCIC_MODEL_MAX_TERMS];
    enc_node nodes[LVCIC_MODEL_MAX_TERMS];
    uint32_t node_count;
    uint32_t list_entries[LVCIC_MODEL_MAX_LISTS];
    uint32_t list_count;
} enc_ctx;

static lv_err enc_emit(enc_ctx *ctx, uint32_t idx, uint32_t *out_emitted)
{
    const lv_cic_model *model = ctx->model;
    const lv_cic_term *t = &model->terms[idx];
    uint32_t kind = (uint32_t)t->kind;
    enc_node cand;
    uint32_t mapped_child[3] = {0u, 0u, 0u};
    uint32_t mapped_lists[LVCIC_MODEL_MAX_LISTS];
    uint32_t list_off[3] = {0u, 0u, 0u};
    uint32_t total = 0u;
    uint32_t c;
    uint32_t l;
    uint32_t i;
    lv_err rc;

    if (ctx->state[idx] == 1u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (ctx->state[idx] == 2u) {
        *out_emitted = ctx->emitted[idx];
        return LV_OK;
    }
    ctx->state[idx] = 1u;
    memset(&cand, 0, sizeof(cand));
    cand.kind = t->kind;
    cand.a = t->a;
    for (c = 0u; c < 3u; c++) {
        if (kind_uses_child(kind, c)) {
            rc = enc_emit(ctx, t->child[c], &mapped_child[c]);
            if (rc != LV_OK) {
                return rc;
            }
        }
    }
    for (l = 0u; l < 3u; l++) {
        if (kind_uses_list(kind, l)) {
            list_off[l] = total;
            for (c = 0u; c < t->list_len[l]; c++) {
                uint32_t m = 0u;
                rc = enc_emit(ctx, model->lists[t->list_off[l] + c], &m);
                if (rc != LV_OK) {
                    return rc;
                }
                mapped_lists[total + c] = m;
            }
            total += t->list_len[l];
        }
    }
    if (ctx->list_count + total > LVCIC_MODEL_MAX_LISTS) {
        return LV_E_ARENA_FULL;
    }
    for (c = 0u; c < 3u; c++) {
        cand.child[c] = mapped_child[c];
    }
    for (l = 0u; l < 3u; l++) {
        cand.list_len[l] = kind_uses_list(kind, l) ? t->list_len[l] : 0u;
        cand.list_off[l] = 0u;
    }
    /* Materialize list entries into a temporary view for comparison: the
     * candidate entries are mapped_lists; append only if the node is new. */
    for (i = 0u; i < ctx->node_count; i++) {
        const enc_node *e = &ctx->nodes[i];
        int eq = (e->kind == cand.kind && e->a == cand.a);
        if (eq) {
            for (c = 0u; c < 3u && eq; c++) {
                if (e->child[c] != cand.child[c]) {
                    eq = 0;
                }
            }
            for (l = 0u; l < 3u && eq; l++) {
                if (e->list_len[l] != cand.list_len[l]) {
                    eq = 0;
                }
                for (c = 0u; c < cand.list_len[l] && eq; c++) {
                    if (ctx->list_entries[e->list_off[l] + c] !=
                        mapped_lists[list_off[l] + c]) {
                        eq = 0;
                    }
                }
            }
        }
        if (eq) {
            ctx->state[idx] = 2u;
            ctx->emitted[idx] = i;
            *out_emitted = i;
            return LV_OK;
        }
    }
    if (ctx->node_count >= LVCIC_MODEL_MAX_TERMS) {
        return LV_E_ARENA_FULL;
    }
    {
        uint32_t new_index = ctx->node_count;
        enc_node *dst = &ctx->nodes[new_index];
        *dst = cand;
        for (l = 0u; l < 3u; l++) {
            dst->list_off[l] = ctx->list_count;
            for (c = 0u; c < cand.list_len[l]; c++) {
                ctx->list_entries[ctx->list_count + c] =
                    mapped_lists[list_off[l] + c];
            }
            ctx->list_count += cand.list_len[l];
        }
        ctx->node_count = new_index + 1u;
        ctx->state[idx] = 2u;
        ctx->emitted[idx] = new_index;
        *out_emitted = new_index;
    }
    return LV_OK;
}

lv_err lvcic_internal_encode_canonical(const lv_cic_model *model,
                                       uint8_t *out, size_t cap,
                                       size_t *out_len)
{
    enc_ctx ctx;
    uint32_t emitted_decl_type[LVCIC_MODEL_MAX_DECLS];
    uint32_t emitted_decl_body[LVCIC_MODEL_MAX_DECLS];
    uint32_t emitted_prop[LVCIC_MODEL_MAX_OBLIGATIONS];
    uint32_t emitted_proof[LVCIC_MODEL_MAX_OBLIGATIONS];
    size_t need;
    size_t pos = 0u;
    uint32_t i;
    uint32_t l;
    lv_err rc;

    if (model == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    rc = lvcic_model_validate(model);
    if (rc != LV_OK) {
        return rc;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.model = model;
    for (i = 0u; i < model->decl_count; i++) {
        rc = enc_emit(&ctx, model->decls[i].type, &emitted_decl_type[i]);
        if (rc != LV_OK) {
            return rc;
        }
        if ((model->decls[i].flags & LVCIC_DECL_HAS_BODY) != 0u) {
            rc = enc_emit(&ctx, model->decls[i].body, &emitted_decl_body[i]);
            if (rc != LV_OK) {
                return rc;
            }
        } else {
            emitted_decl_body[i] = LVCIC_MODEL_NONE;
        }
    }
    for (i = 0u; i < model->obligation_count; i++) {
        rc = enc_emit(&ctx, model->obligations[i].prop, &emitted_prop[i]);
        if (rc != LV_OK) {
            return rc;
        }
        rc = enc_emit(&ctx, model->obligations[i].proof, &emitted_proof[i]);
        if (rc != LV_OK) {
            return rc;
        }
    }

    need = LVCIC_MAGIC_LEN + LVCIC_HEADER_FIXED;
    need += 4u + strlen(model->scope);
    need += 4u + strlen(model->abstractions);
    need += 4u + strlen(model->residuals);
    need += 12u; /* decl_count, node_count, obligation_count */
    need += (size_t)ctx.node_count * LVCIC_NODE_FIXED;
    need += (size_t)ctx.list_count * 4u;
    need += (size_t)model->decl_count * LVCIC_DECL_BYTES;
    need += (size_t)model->obligation_count * LVCIC_OBL_BYTES;
    if (need > LVCIC_MODEL_MAX_BYTES) {
        return LV_E_ARENA_FULL;
    }
    *out_len = need;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    if (cap < need) {
        return LV_E_ARENA_FULL;
    }

    memcpy(out + pos, k_lvcic_magic, LVCIC_MAGIC_LEN);
    pos += LVCIC_MAGIC_LEN;
    put_u32(out + pos, LVCIC_MODEL_CODEC_VERSION);
    pos += 4u;
    put_u32(out + pos, (uint32_t)LVMPS_TYPE_SCHEMA_VERSION);
    pos += 4u;
    put_u32(out + pos, 0u); /* flags */
    pos += 4u;
    for (l = 0u; l < 3u; l++) {
        const char *s = l == 0u ? model->scope
                                : (l == 1u ? model->abstractions : model->residuals);
        uint32_t n = (uint32_t)strlen(s);
        put_u32(out + pos, n);
        pos += 4u;
        memcpy(out + pos, s, n);
        pos += n;
    }
    put_u32(out + pos, model->decl_count);
    pos += 4u;
    put_u32(out + pos, ctx.node_count);
    pos += 4u;
    put_u32(out + pos, model->obligation_count);
    pos += 4u;
    for (i = 0u; i < ctx.node_count; i++) {
        const enc_node *n = &ctx.nodes[i];
        out[pos + 0u] = n->kind;
        out[pos + 1u] = n->flags;
        out[pos + 2u] = 0u;
        out[pos + 3u] = 0u;
        put_u32(out + pos + 4u, n->a);
        put_u32(out + pos + 8u, n->child[0]);
        put_u32(out + pos + 12u, n->child[1]);
        put_u32(out + pos + 16u, n->child[2]);
        put_u32(out + pos + 20u, n->list_len[0]);
        put_u32(out + pos + 24u, n->list_len[1]);
        put_u32(out + pos + 28u, n->list_len[2]);
        pos += LVCIC_NODE_FIXED;
        for (l = 0u; l < 3u; l++) {
            uint32_t c;
            for (c = 0u; c < n->list_len[l]; c++) {
                put_u32(out + pos, ctx.list_entries[n->list_off[l] + c]);
                pos += 4u;
            }
        }
    }
    for (i = 0u; i < model->decl_count; i++) {
        put_u32(out + pos, model->decls[i].flags);
        put_u32(out + pos + 4u, emitted_decl_type[i]);
        put_u32(out + pos + 8u, emitted_decl_body[i]);
        pos += LVCIC_DECL_BYTES;
    }
    for (i = 0u; i < model->obligation_count; i++) {
        put_u32(out + pos, emitted_prop[i]);
        put_u32(out + pos + 4u, emitted_proof[i]);
        pos += LVCIC_OBL_BYTES;
    }
    if (pos != need) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

lv_err lvcic_model_encode(const lv_cic_model *model, uint8_t *out, size_t cap,
                          size_t *out_len)
{
    return lvcic_internal_encode_canonical(model, out, cap, out_len);
}

lv_err lvcic_model_hash(const lv_cic_model *model, uint64_t *out_hash)
{
    uint8_t buf[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_err rc;

    if (out_hash == NULL) {
        return LV_E_INTERNAL;
    }
    rc = lvcic_internal_encode_canonical(model, buf, sizeof(buf), &len);
    if (rc != LV_OK) {
        return rc;
    }
    *out_hash = lvmps_fnv1a64(buf, len);
    return LV_OK;
}

/* ----------------------------------------------------------------- decoder */

typedef struct dec_ctx {
    const uint8_t *p;
    size_t len;
    size_t pos;
} dec_ctx;

static int dec_u32(dec_ctx *c, uint32_t *out)
{
    if (c->len - c->pos < 4u) {
        return 0;
    }
    *out = get_u32(c->p + c->pos);
    c->pos += 4u;
    return 1;
}

static lv_err dec_string(dec_ctx *c, char *dst)
{
    uint32_t n;
    uint32_t i;

    if (!dec_u32(c, &n)) {
        return LV_E_TYPE_MISMATCH;
    }
    if (n == 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (n > LVCIC_MODEL_MAX_STR) {
        return LV_E_ARENA_FULL;
    }
    if (c->len - c->pos < (size_t)n) {
        return LV_E_TYPE_MISMATCH;
    }
    for (i = 0u; i < n; i++) {
        if (c->p[c->pos + i] == 0u) {
            return LV_E_TYPE_MISMATCH;
        }
    }
    memcpy(dst, c->p + c->pos, n);
    dst[n] = '\0';
    c->pos += n;
    return LV_OK;
}

lv_err lvcic_model_decode(lv_cic_model *model, const uint8_t *bytes,
                          size_t len)
{
    dec_ctx c;
    uint32_t codec_version = 0u;
    uint32_t schema_version = 0u;
    uint32_t flags = 0u;
    uint32_t decl_count = 0u;
    uint32_t node_count = 0u;
    uint32_t obl_count = 0u;
    uint32_t i;
    uint32_t l;
    uint32_t cc;
    lv_err rc;
    uint8_t reenc[LVCIC_MODEL_MAX_BYTES];
    size_t reenc_len = 0u;

    if (model == NULL || bytes == NULL) {
        return LV_E_INTERNAL;
    }
    if (len < LVCIC_MAGIC_LEN + LVCIC_HEADER_FIXED) {
        return LV_E_TYPE_MISMATCH;
    }
    if (memcmp(bytes, k_lvcic_magic, LVCIC_MAGIC_LEN) != 0) {
        return LV_E_TYPE_MISMATCH;
    }
    lvcic_model_reset(model);
    c.p = bytes;
    c.len = len;
    c.pos = LVCIC_MAGIC_LEN;
    if (!dec_u32(&c, &codec_version) || !dec_u32(&c, &schema_version) ||
        !dec_u32(&c, &flags)) {
        return LV_E_TYPE_MISMATCH;
    }
    if (codec_version != LVCIC_MODEL_CODEC_VERSION ||
        schema_version != (uint32_t)LVMPS_TYPE_SCHEMA_VERSION || flags != 0u) {
        return LV_E_TYPE_MISMATCH;
    }
    rc = dec_string(&c, model->scope);
    if (rc != LV_OK) {
        return rc;
    }
    rc = dec_string(&c, model->abstractions);
    if (rc != LV_OK) {
        return rc;
    }
    rc = dec_string(&c, model->residuals);
    if (rc != LV_OK) {
        return rc;
    }
    if (!dec_u32(&c, &decl_count) || !dec_u32(&c, &node_count) ||
        !dec_u32(&c, &obl_count)) {
        return LV_E_TYPE_MISMATCH;
    }
    if (decl_count > LVCIC_MODEL_MAX_DECLS ||
        obl_count > LVCIC_MODEL_MAX_OBLIGATIONS) {
        return LV_E_ARENA_FULL;
    }
    if (node_count > LVCIC_MODEL_MAX_TERMS) {
        return LV_E_ARENA_FULL;
    }

    for (i = 0u; i < node_count; i++) {
        lv_cic_term *t = &model->terms[i];
        uint32_t kind;
        uint32_t a;
        uint32_t child[3];
        uint32_t list_len[3];

        if (c.len - c.pos < LVCIC_NODE_FIXED) {
            return LV_E_TYPE_MISMATCH;
        }
        kind = (uint32_t)c.p[c.pos + 0u];
        if (c.p[c.pos + 1u] != 0u || c.p[c.pos + 2u] != 0u ||
            c.p[c.pos + 3u] != 0u || kind > (uint32_t)LVCIC_KIND_LETIN) {
            return LV_E_TYPE_MISMATCH;
        }
        a = get_u32(c.p + c.pos + 4u);
        child[0] = get_u32(c.p + c.pos + 8u);
        child[1] = get_u32(c.p + c.pos + 12u);
        child[2] = get_u32(c.p + c.pos + 16u);
        list_len[0] = get_u32(c.p + c.pos + 20u);
        list_len[1] = get_u32(c.p + c.pos + 24u);
        list_len[2] = get_u32(c.p + c.pos + 28u);
        c.pos += LVCIC_NODE_FIXED;

        memset(t, 0, sizeof(*t));
        t->kind = (uint8_t)kind;
        t->a = a;
        for (cc = 0u; cc < 3u; cc++) {
            if (kind_uses_child(kind, cc)) {
                if (child[cc] >= i) {
                    return LV_E_TYPE_MISMATCH;
                }
                t->child[cc] = child[cc];
            } else if (child[cc] != 0u) {
                return LV_E_TYPE_MISMATCH;
            }
        }
        for (l = 0u; l < 3u; l++) {
            if (!kind_uses_list(kind, l)) {
                if (list_len[l] != 0u) {
                    return LV_E_TYPE_MISMATCH;
                }
                continue;
            }
            if (list_len[l] > LVCIC_MODEL_MAX_LISTS - model->list_count) {
                return LV_E_ARENA_FULL;
            }
            if (c.len - c.pos < (size_t)list_len[l] * 4u) {
                return LV_E_TYPE_MISMATCH;
            }
            if (list_len[l] > 0u) {
                t->list_off[l] = model->list_count;
            }
            for (cc = 0u; cc < list_len[l]; cc++) {
                uint32_t e = get_u32(c.p + c.pos);
                c.pos += 4u;
                if (e >= i) {
                    return LV_E_TYPE_MISMATCH;
                }
                model->lists[model->list_count + cc] = e;
            }
            t->list_len[l] = list_len[l];
            model->list_count += list_len[l];
        }
        model->term_count = i + 1u;
    }

    for (i = 0u; i < decl_count; i++) {
        lv_cic_decl *d = &model->decls[i];
        uint32_t dflags;
        uint32_t dtype;
        uint32_t dbody;

        if (c.len - c.pos < LVCIC_DECL_BYTES) {
            return LV_E_TYPE_MISMATCH;
        }
        dflags = get_u32(c.p + c.pos);
        dtype = get_u32(c.p + c.pos + 4u);
        dbody = get_u32(c.p + c.pos + 8u);
        c.pos += LVCIC_DECL_BYTES;
        if ((dflags & ~(uint32_t)LVCIC_DECL_FLAGS_MASK) != 0u) {
            return LV_E_TYPE_MISMATCH;
        }
        if (dtype >= node_count) {
            return LV_E_TYPE_MISMATCH;
        }
        if ((dflags & LVCIC_DECL_HAS_BODY) != 0u) {
            if (dbody == LVCIC_MODEL_NONE || dbody >= node_count) {
                return LV_E_TYPE_MISMATCH;
            }
        } else if (dbody != LVCIC_MODEL_NONE) {
            return LV_E_TYPE_MISMATCH;
        }
        if ((dflags & LVCIC_DECL_TRANSPARENT) != 0u &&
            (dflags & LVCIC_DECL_HAS_BODY) == 0u) {
            return LV_E_TYPE_MISMATCH;
        }
        d->flags = dflags;
        d->type = dtype;
        d->body = dbody;
        model->decl_count = i + 1u;
    }
    for (i = 0u; i < obl_count; i++) {
        uint32_t prop;
        uint32_t proof;
        if (c.len - c.pos < LVCIC_OBL_BYTES) {
            return LV_E_TYPE_MISMATCH;
        }
        prop = get_u32(c.p + c.pos);
        proof = get_u32(c.p + c.pos + 4u);
        c.pos += LVCIC_OBL_BYTES;
        if (prop >= node_count || proof >= node_count) {
            return LV_E_TYPE_MISMATCH;
        }
        model->obligations[i].prop = prop;
        model->obligations[i].proof = proof;
        model->obligation_count = i + 1u;
    }
    if (c.pos != len) {
        return LV_E_TYPE_MISMATCH;
    }
    /* Strict canonicality: the decoded model must re-encode to the same bytes
     * (post-order, deduplicated, no unreachable nodes, no aliasing). */
    rc = lvcic_internal_encode_canonical(model, reenc, sizeof(reenc), &reenc_len);
    if (rc != LV_OK) {
        return rc == LV_E_ARENA_FULL ? LV_E_TYPE_MISMATCH : rc;
    }
    if (reenc_len != len || memcmp(reenc, bytes, len) != 0) {
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}
