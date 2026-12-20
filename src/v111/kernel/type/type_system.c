/* lv-MPS v1.11: type system service (kernel material kplug.type_system).
 *
 * Implements include/lvmps/kernel/type.h (API version 3; M2 ops preserved)
 * on top of the M1
 * frozen type contract in include/lvmps/type.h plus the additive M2
 * declarations (ownership extension, canonical snapshots, compiled check
 * views, TypePin). M1 registration/root/CIC semantics are unchanged; M2
 * behavior is documented in the public headers and the M2 report.
 *
 * Concurrency: registration/seal/stats and M2 operations serialize on a
 * per-instance mutex. Published type/checker/view slots are immutable except
 * for their atomic state/status; the fast gate hook reads them lock-free
 * (no allocation, no lock, no syscall). Each loaded wrapper mapping owns one
 * instance state (ops->ctx).
 *
 * Ownership here is a declarative type-layer description; actual ownership
 * changes are executed by kernel resource/ownership mechanisms, not by this
 * service.
 */
#include "internal/type/type_state.h"
#include "internal/type/type_service_lookup.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------- helpers */

static const char k_component[] = LVMPS_TYPE_PLUGIN_ID;

void ts_diag(lv_diag *diag, lv_err err, lv_reason reason,
             uint32_t budget_kind, const char *detail, uint32_t line)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->budget_kind = budget_kind;
    diag->component = k_component;
    diag->component_version = LVMPS_TYPE_PLUGIN_VERSION;
    diag->detail = detail;
    diag->location = "kplug.type_system";
    diag->line = line;
}

lv_err ts_fail(lv_diag *diag, lv_err err, lv_reason reason,
               uint32_t budget_kind, const char *detail, uint32_t line)
{
    ts_diag(diag, err, reason, budget_kind, detail, line);
    return err;
}

static int ts_reason_valid(lv_reason reason)
{
    return (uint32_t)reason <= (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED &&
           reason != LV_REASON_NONE;
}

lv_reason ts_pick_reason(lv_reason primary, lv_reason fallback)
{
    if (ts_reason_valid(primary)) {
        return primary;
    }
    return fallback;
}

int ts_state_active(const ts_state *state)
{
    ts_state *mutable_state = (ts_state *)state;
    return state != NULL &&
           atomic_load_explicit(&mutable_state->active,
                                memory_order_acquire) != 0u;
}

int ts_str_ok(const char *s)
{
    return s != NULL && s[0] != '\0';
}

int ts_str_fits(const char *s, size_t cap)
{
    return s != NULL && cap > 0u && strlen(s) < cap;
}

void ts_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

int ts_list_valid(const char *const *items, uint32_t count)
{
    uint32_t i;
    if (count > (uint32_t)TS_MAX_LIST) {
        return 0;
    }
    if (count == 0u) {
        return 1;
    }
    if (items == NULL) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (!ts_str_ok(items[i])) {
            return 0;
        }
    }
    return 1;
}

int ts_list_fits(const char *const *items, uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (!ts_str_fits(items[i], TS_ITEM_BUF)) {
            return 0;
        }
    }
    return 1;
}

void ts_fill_list(char items[][TS_ITEM_BUF], const char **ptrs,
                  const char *const *src, uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        ts_copy_str(items[i], TS_ITEM_BUF, src[i]);
        ptrs[i] = items[i];
    }
}

const lv_base_type_entry *ts_base_catalog_find(uint64_t base_id)
{
    const lv_base_type_entry *entries = NULL;
    uint32_t count = 0u;
    uint32_t i;
    if (lvmps_base_type_catalog(&entries, &count) != LV_OK) {
        return NULL;
    }
    for (i = 0u; i < count; ++i) {
        if (entries[i].type_id == base_id) {
            return &entries[i];
        }
    }
    return NULL;
}

const lvmps_base_root_entry *ts_base_root_find(uint64_t base_id)
{
    const lvmps_base_root_entry *entries = NULL;
    uint32_t count = 0u;
    uint32_t i;
    entries = lvmps_base_root_table(&count);
    for (i = 0u; i < count; ++i) {
        if (entries[i].type_id == base_id) {
            return &entries[i];
        }
    }
    return NULL;
}

int ts_is_base_checker_id(const char *id)
{
    return id != NULL &&
           strncmp(id, LVMPS_BASE_CHECKER_PREFIX,
                   strlen(LVMPS_BASE_CHECKER_PREFIX)) == 0;
}

int ts_is_base_name(const char *name)
{
    return name != NULL && strncmp(name, "base.", 5u) == 0;
}

/* -------------------------------------------------- incremental FNV-1a 64 */

void ts_hash_bytes(ts_hash *x, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        x->h ^= (uint64_t)p[i];
        x->h *= UINT64_C(1099511628211);
    }
}

void ts_hash_u32(ts_hash *x, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
    ts_hash_bytes(x, b, sizeof(b));
}

void ts_hash_u64(ts_hash *x, uint64_t v)
{
    uint8_t b[8];
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        b[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
    ts_hash_bytes(x, b, sizeof(b));
}

void ts_hash_str(ts_hash *x, const char *s)
{
    if (s == NULL) {
        ts_hash_u32(x, 0u);
        return;
    }
    {
        size_t n = strlen(s);
        ts_hash_u32(x, (uint32_t)n);
        ts_hash_bytes(x, s, n);
    }
}

void ts_hash_str_list(ts_hash *x, const char *const *items, uint32_t count)
{
    uint32_t i;
    ts_hash_u32(x, count);
    for (i = 0u; i < count; ++i) {
        ts_hash_str(x, items[i]);
    }
}

/* ------------------------------------------------------------ slot lookup */

ts_checker_slot *ts_find_checker_exact_locked(ts_state *state,
                                              const char *id,
                                              uint32_t version)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_CHECKERS; ++i) {
        ts_checker_slot *slot = &state->checkers[i];
        if (atomic_load_explicit(&slot->used, memory_order_acquire) != 0u &&
            slot->rec.checker_version == version &&
            strcmp(slot->checker_id, id) == 0) {
            return slot;
        }
    }
    return NULL;
}

ts_checker_slot *ts_find_checker_best_locked(ts_state *state, const char *id,
                                             uint32_t min_version)
{
    ts_checker_slot *best = NULL;
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_CHECKERS; ++i) {
        ts_checker_slot *slot = &state->checkers[i];
        if (atomic_load_explicit(&slot->used, memory_order_acquire) == 0u ||
            strcmp(slot->checker_id, id) != 0) {
            continue;
        }
        if (slot->rec.checker_version < min_version) {
            continue;
        }
        if (best == NULL ||
            slot->rec.checker_version > best->rec.checker_version) {
            best = slot;
        }
    }
    return best;
}

ts_type_slot *ts_find_type_locked(ts_state *state, uint64_t type_id,
                                  uint64_t type_version)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        ts_type_slot *slot = &state->types[i];
        if (atomic_load_explicit(&slot->used, memory_order_acquire) != 0u &&
            slot->type_id == type_id && slot->type_version == type_version) {
            return slot;
        }
    }
    return NULL;
}

ts_type_slot *ts_find_type_by_tag_locked(ts_state *state,
                                         uint32_t handle_type_tag,
                                         uint64_t type_version)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        ts_type_slot *slot = &state->types[i];
        if (atomic_load_explicit(&slot->used, memory_order_acquire) != 0u &&
            slot->handle_type_tag == handle_type_tag &&
            slot->type_version == type_version) {
            return slot;
        }
    }
    return NULL;
}

void ts_copy_checker_record(const ts_checker_slot *slot,
                            lv_checker_record *out)
{
    if (out == NULL) {
        return;
    }
    *out = slot->rec;
    out->struct_size = (uint32_t)sizeof(*out);
}

void ts_copy_type_record(const ts_type_slot *slot, lv_type_record *out)
{
    if (out == NULL) {
        return;
    }
    *out = slot->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = atomic_load_explicit((_Atomic uint32_t *)&slot->status,
                                       memory_order_acquire);
}

void ts_type_slot_free_model(ts_type_slot *slot)
{
    if (slot != NULL && slot->model_bytes != NULL) {
        free(slot->model_bytes);
        slot->model_bytes = NULL;
    }
}

/* Rebuild every self-referential pointer of a type slot from its scalar
 * fields/arrays and the bound checker slot. Used after filling a slot (direct
 * registration or snapshot import) and after copying a scratch slot into the
 * registry. rec.model.format/encoding/content_hash are taken from the slot's
 * scalar model fields (stored in rec.model before the call). */
void ts_type_slot_rebind(ts_type_slot *slot, ts_checker_slot *cs)
{
    uint32_t i;
    /* Rebuild every element pointer into this slot's own inline storage.
     * A slot copied from scratch (snapshot import) still carries element
     * pointers aimed at the temporary scratch slot; leave no dangling
     * pointer behind. */
    for (i = 0u; i < (uint32_t)TS_MAX_LIST; ++i) {
        slot->abs_ptrs[i] = slot->abs_items[i];
        slot->res_ptrs[i] = slot->res_items[i];
        slot->obl_ptrs[i] = slot->obl_items[i];
        slot->ctor_ptrs[i] = slot->ctor_items[i];
        slot->fld_ptrs[i] = slot->fld_items[i];
        slot->proto_ptrs[i] = slot->proto_items[i];
        slot->eff_ptrs[i] = slot->eff_items[i];
        slot->tr_ptrs[i] = slot->tr_items[i];
        slot->end_ptrs[i] = slot->end_items[i];
        slot->ob_ptrs[i] = slot->ob_items[i];
        slot->dr_ptrs[i] = slot->dr_items[i];
    }
    for (i = 0u; i < (uint32_t)TS_MAX_DIMS; ++i) {
        slot->dim_decls[i].default_holder = slot->dim_holder[i];
        slot->dim_decls[i].derivation_rule = slot->dim_rule[i];
    }
    for (i = 0u; i < (uint32_t)TS_MAX_ACTIONS; ++i) {
        slot->action_rules[i].action = slot->action_names[i];
    }
    slot->own.default_owner = slot->default_owner;
    slot->own.transfer_rules = (const char *const *)slot->tr_ptrs;
    slot->own.end_actions = (const char *const *)slot->end_ptrs;
    slot->own.obligations = (const char *const *)slot->ob_ptrs;
    slot->own.derivation_rules = (const char *const *)slot->dr_ptrs;
    for (i = 0u; i < slot->dim_decl_count && i < TS_MAX_DIMS; ++i) {
        slot->dim_decls[i].default_holder = slot->dim_holder[i];
        slot->dim_decls[i].derivation_rule = slot->dim_rule[i];
    }
    slot->own.dim_decls = slot->dim_decl_count > 0u ? slot->dim_decls : NULL;
    slot->own.dim_decl_count = slot->dim_decl_count;
    for (i = 0u; i < slot->action_rule_count && i < TS_MAX_ACTIONS; ++i) {
        slot->action_rules[i].action = slot->action_names[i];
    }
    slot->own.action_rules =
        slot->action_rule_count > 0u ? slot->action_rules : NULL;
    slot->own.action_rule_count = slot->action_rule_count;
    slot->own.effect_attribution_rules =
        slot->has_effect_attr != 0u ? slot->effect_attr : NULL;

    slot->comp.constructors = (const char *const *)slot->ctor_ptrs;
    slot->comp.fields = (const char *const *)slot->fld_ptrs;
    slot->comp.protocols = (const char *const *)slot->proto_ptrs;
    slot->comp.effect_specs = (const char *const *)slot->eff_ptrs;
    slot->comp.members = slot->members;
    slot->comp.member_count = slot->member_count;
    slot->comp.flags = 0u;
    slot->comp.reserved = 0u;

    memset(&slot->binding, 0, sizeof(slot->binding));
    slot->binding.checker_id = cs->checker_id;
    slot->binding.checker_id_hash = cs->rec.checker_id_hash;
    slot->binding.checker_version = cs->rec.checker_version;
    slot->binding.path_class = cs->rec.path_class;
    slot->binding.content_hash = cs->rec.content_hash;
    slot->binding.budget = cs->rec.budget;
    slot->binding.budget.reserved = 0u;
    slot->binding.deps = cs->rec.dependency_count > 0u ? cs->deps : NULL;
    slot->binding.dependency_count = cs->rec.dependency_count;
    slot->binding.flags =
        slot->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT
            ? (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT
            : 0u;

    slot->rec.struct_size = (uint32_t)sizeof(slot->rec);
    slot->rec.origin = slot->origin;
    slot->rec.flags = slot->flags;
    slot->rec.handle_type_tag = slot->handle_type_tag;
    slot->rec.type_id = slot->type_id;
    slot->rec.type_version = slot->type_version;
    slot->rec.content_hash = slot->content_hash;
    slot->rec.type_id_name = slot->name;
    slot->rec.model.bytes = slot->model_bytes;
    slot->rec.model.len = (size_t)slot->model_len;
    slot->rec.scope.abstractions = (const char *const *)slot->abs_ptrs;
    slot->rec.scope.residuals = (const char *const *)slot->res_ptrs;
    slot->rec.scope.obligations = (const char *const *)slot->obl_ptrs;
    slot->rec.scope.summary = slot->summary;
    slot->rec.scope.residual_note = slot->residual_note;
    slot->rec.scope.flags = 0u;
    slot->rec.scope.reserved = 0u;
    slot->rec.checker = slot->binding;
    slot->rec.composition = slot->comp;
    slot->rec.ownership = slot->own;
}

/* --------------------------------------------------- validation helpers */

lv_err ts_validate_scope(const lv_model_scope *scope, lv_diag *diag)
{
    if (scope->flags != 0u || scope->reserved != 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero model scope reserved fields", __LINE__);
    }
    if (!ts_str_ok(scope->summary) || !ts_str_ok(scope->residual_note)) {
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "model scope summary and residual_note are required",
                       __LINE__);
    }
    if (!ts_str_fits(scope->summary, TS_TEXT_BUF) ||
        !ts_str_fits(scope->residual_note, TS_TEXT_BUF)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "model scope text is too long", __LINE__);
    }
    if (!ts_list_valid(scope->abstractions, scope->abstraction_count) ||
        !ts_list_valid(scope->residuals, scope->residual_count) ||
        !ts_list_valid(scope->obligations, scope->obligation_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "malformed model scope list", __LINE__);
    }
    if (!ts_list_fits(scope->abstractions, scope->abstraction_count) ||
        !ts_list_fits(scope->residuals, scope->residual_count) ||
        !ts_list_fits(scope->obligations, scope->obligation_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "model scope item is too long", __LINE__);
    }
    return LV_OK;
}

lv_err ts_validate_composition(const lv_type_composition *comp,
                               lv_diag *diag)
{
    uint32_t total;
    uint32_t i;
    if (comp->flags != 0u || comp->reserved != 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero composition reserved fields", __LINE__);
    }
    if (!ts_list_valid(comp->constructors, comp->constructor_count) ||
        !ts_list_valid(comp->fields, comp->field_count) ||
        !ts_list_valid(comp->protocols, comp->protocol_count) ||
        !ts_list_valid(comp->effect_specs, comp->effect_spec_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "malformed composition list", __LINE__);
    }
    if (!ts_list_fits(comp->constructors, comp->constructor_count) ||
        !ts_list_fits(comp->fields, comp->field_count) ||
        !ts_list_fits(comp->protocols, comp->protocol_count) ||
        !ts_list_fits(comp->effect_specs, comp->effect_spec_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "composition entry is too long", __LINE__);
    }
    if (comp->member_count > (uint32_t)TS_MAX_MEMBERS ||
        (comp->member_count > 0u && comp->members == NULL)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid composition member list", __LINE__);
    }
    for (i = 0u; i < comp->member_count; ++i) {
        const lv_type_ref *m = &comp->members[i];
        if (m->flags != 0u || m->type_id == 0u || m->type_version == 0u ||
            m->role < (uint32_t)LV_TYPE_MEMBER_COMPONENT ||
            m->role > (uint32_t)LV_TYPE_MEMBER_EFFECT) {
            return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                           "invalid composition member entry", __LINE__);
        }
    }
    total = comp->constructor_count + comp->field_count +
            comp->protocol_count + comp->effect_spec_count +
            comp->member_count;
    if (total == 0u) {
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "type composition is empty", __LINE__);
    }
    return LV_OK;
}

static int ts_ownership_ext_present(const lv_type_ownership *own)
{
    return own->dim_decl_count > 0u || own->action_rule_count > 0u ||
           own->effect_attribution_rules != NULL;
}

lv_err ts_validate_ownership(const lv_type_ownership *own, lv_diag *diag)
{
    uint32_t total;
    uint32_t i;
    if (own->flags != 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero ownership flags", __LINE__);
    }
    if (own->dimensions == 0u ||
        (own->dimensions & ~(uint32_t)LV_OWNERSHIP_DIM_MASK) != 0u) {
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "ownership dimensions are missing or invalid",
                       __LINE__);
    }
    if (!ts_str_ok(own->default_owner)) {
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "ownership default_owner is required", __LINE__);
    }
    if (!ts_str_fits(own->default_owner, TS_TEXT_BUF)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "ownership default_owner is too long", __LINE__);
    }
    if (!ts_list_valid(own->transfer_rules, own->transfer_rule_count) ||
        !ts_list_valid(own->end_actions, own->end_action_count) ||
        !ts_list_valid(own->obligations, own->obligation_count) ||
        !ts_list_valid(own->derivation_rules, own->derivation_rule_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "malformed ownership rule list", __LINE__);
    }
    if (!ts_list_fits(own->transfer_rules, own->transfer_rule_count) ||
        !ts_list_fits(own->end_actions, own->end_action_count) ||
        !ts_list_fits(own->obligations, own->obligation_count) ||
        !ts_list_fits(own->derivation_rules, own->derivation_rule_count)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "ownership rule entry is too long", __LINE__);
    }
    total = own->transfer_rule_count + own->end_action_count +
            own->obligation_count + own->derivation_rule_count;
    if (total == 0u) {
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "ownership declares no transfer/END/obligation/"
                           "derivation rule", __LINE__);
    }

    /* M2 ownership extension: all-zero = M1 profile; otherwise complete. */
    if (ts_ownership_ext_present(own)) {
        uint32_t seen = 0u;
        if (own->dim_decl_count > TS_MAX_DIMS ||
            own->dim_decl_count != (uint32_t)__builtin_popcount(
                                        (unsigned int)own->dimensions) ||
            own->dim_decls == NULL) {
            return ts_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_MISSING_COVERAGE, 0u,
                           "ownership M2 extension must declare every "
                           "declared dimension exactly once", __LINE__);
        }
        if (own->action_rule_count > TS_MAX_ACTIONS ||
            (own->action_rule_count > 0u && own->action_rules == NULL)) {
            return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                           "ownership M2 action rule list is malformed",
                           __LINE__);
        }
        if (own->effect_attribution_rules == NULL ||
            own->effect_attribution_rules[0] == '\0') {
            return ts_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_MISSING_COVERAGE, 0u,
                           "ownership M2 extension requires non-empty "
                           "effect_attribution_rules", __LINE__);
        }
        if (!ts_str_fits(own->effect_attribution_rules, TS_TEXT_BUF)) {
            return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                           "ownership effect_attribution_rules is too long",
                           __LINE__);
        }
        for (i = 0u; i < own->dim_decl_count; ++i) {
            const lv_ownership_dim_decl *d = &own->dim_decls[i];
            if ((d->dimension & (d->dimension - 1u)) != 0u ||
                d->dimension == 0u ||
                (d->dimension & own->dimensions) == 0u) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "ownership dimension declaration is not a "
                               "declared single dimension bit", __LINE__);
            }
            if ((d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_RESERVED_MASK) !=
                0u) {
                return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                               "unknown ownership dimension flag bits",
                               __LINE__);
            }
            if ((d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE) != 0u &&
                (d->flags & (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED) != 0u) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "ownership dimension cannot be both separable "
                               "and co-attached", __LINE__);
            }
            if ((seen & d->dimension) != 0u) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "duplicate ownership dimension declaration",
                               __LINE__);
            }
            if (!ts_str_ok(d->default_holder) ||
                !ts_str_fits(d->default_holder, TS_TEXT_BUF) ||
                !ts_str_ok(d->derivation_rule) ||
                !ts_str_fits(d->derivation_rule, TS_TEXT_BUF)) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "ownership dimension holder/rule must be "
                               "non-empty and bounded", __LINE__);
            }
            seen |= d->dimension;
        }
        if (seen != own->dimensions) {
            return ts_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_MISSING_COVERAGE, 0u,
                           "ownership dimension declarations do not cover all "
                           "declared dimensions", __LINE__);
        }
        for (i = 0u; i < own->action_rule_count; ++i) {
            const lv_ownership_action_rule *a = &own->action_rules[i];
            uint32_t j;
            if (!ts_str_ok(a->action) ||
                !ts_str_fits(a->action, TS_ITEM_BUF)) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "ownership action name must be non-empty and "
                               "bounded", __LINE__);
            }
            if (a->flags != 0u) {
                return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                               "non-zero ownership action rule flags",
                               __LINE__);
            }
            if (a->dimension_mask == 0u ||
                (a->dimension_mask & ~own->dimensions) != 0u) {
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "ownership action dimension mask must be a "
                               "non-zero subset of declared dimensions",
                               __LINE__);
            }
            for (j = 0u; j < i; ++j) {
                if (strcmp(own->action_rules[j].action, a->action) == 0) {
                    return ts_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_MISSING_COVERAGE, 0u,
                                   "duplicate ownership action rule name",
                                   __LINE__);
                }
            }
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------------ reach set */

typedef struct ts_pair {
    uint64_t id;
    uint64_t ver;
} ts_pair;

static int ts_pair_seen(const ts_pair *seen, uint32_t n, uint64_t id,
                        uint64_t ver)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (seen[i].id == id && seen[i].ver == ver) {
            return 1;
        }
    }
    return 0;
}

/* Recursively collect the member chain of a candidate composition. Every
 * member must already be registered; cycles are unrepresentable because a
 * member is always registered before the candidate. */
static int ts_reach_add(ts_state *state, uint64_t id, uint64_t ver,
                        ts_pair *seen, uint32_t *n)
{
    ts_type_slot *member;
    uint32_t i;
    if (ts_pair_seen(seen, *n, id, ver)) {
        return 1;
    }
    if (*n >= TS_REACH_MAX) {
        return 0;
    }
    member = ts_find_type_locked(state, id, ver);
    if (member == NULL) {
        return 0;
    }
    seen[*n].id = id;
    seen[*n].ver = ver;
    (*n) += 1u;
    for (i = 0u; i < member->member_count; ++i) {
        if (!ts_reach_add(state, member->members[i].type_id,
                          member->members[i].type_version, seen, n)) {
            return 0;
        }
    }
    return 1;
}

/* --------------------------------------------------------- content hash */

uint64_t ts_type_content_hash(const lv_type_registration *reg,
                              const ts_checker_slot *cs,
                              const lv_checker_binding *binding)
{
    ts_hash x;
    uint32_t i;

    x.h = UINT64_C(14695981039346656037);
    ts_hash_u32(&x, (uint32_t)LVMPS_TYPE_CONTRACT_VERSION);
    ts_hash_u32(&x, reg->origin);
    ts_hash_u32(&x, reg->flags);
    ts_hash_u32(&x, reg->handle_type_tag);
    ts_hash_u64(&x, reg->type_id);
    ts_hash_u64(&x, reg->type_version);
    ts_hash_str(&x, reg->type_id_name);
    ts_hash_u32(&x, reg->model.format);
    ts_hash_u32(&x, reg->model.encoding_version);
    ts_hash_u64(&x, (uint64_t)reg->model.len);
    ts_hash_bytes(&x, reg->model.bytes, reg->model.len);
    ts_hash_u32(&x, reg->scope.flags);
    ts_hash_u32(&x, reg->scope.reserved);
    ts_hash_str(&x, reg->scope.summary);
    ts_hash_str(&x, reg->scope.residual_note);
    ts_hash_str_list(&x, reg->scope.abstractions, reg->scope.abstraction_count);
    ts_hash_str_list(&x, reg->scope.residuals, reg->scope.residual_count);
    ts_hash_str_list(&x, reg->scope.obligations, reg->scope.obligation_count);
    ts_hash_u32(&x, binding->flags);
    ts_hash_u32(&x, binding->path_class);
    ts_hash_u32(&x, binding->checker_version);
    ts_hash_str(&x, binding->checker_id);
    ts_hash_u64(&x, binding->checker_id_hash);
    ts_hash_u64(&x, binding->content_hash);
    ts_hash_u64(&x, binding->budget.steps);
    ts_hash_u64(&x, binding->budget.bytes);
    ts_hash_u32(&x, binding->budget.depth);
    ts_hash_u32(&x, binding->budget.reserved);
    ts_hash_u32(&x, binding->dependency_count);
    for (i = 0u; i < binding->dependency_count; ++i) {
        ts_hash_str(&x, binding->deps[i].checker_id);
        ts_hash_u64(&x, binding->deps[i].checker_id_hash);
        ts_hash_u32(&x, binding->deps[i].min_version);
        ts_hash_u32(&x, binding->deps[i].reserved);
    }
    ts_hash_u32(&x, reg->composition.flags);
    ts_hash_u32(&x, reg->composition.reserved);
    ts_hash_str_list(&x, reg->composition.constructors,
                     reg->composition.constructor_count);
    ts_hash_str_list(&x, reg->composition.fields, reg->composition.field_count);
    ts_hash_str_list(&x, reg->composition.protocols,
                     reg->composition.protocol_count);
    ts_hash_str_list(&x, reg->composition.effect_specs,
                     reg->composition.effect_spec_count);
    ts_hash_u32(&x, reg->composition.member_count);
    for (i = 0u; i < reg->composition.member_count; ++i) {
        ts_hash_u64(&x, reg->composition.members[i].type_id);
        ts_hash_u64(&x, reg->composition.members[i].type_version);
        ts_hash_u32(&x, reg->composition.members[i].role);
        ts_hash_u32(&x, reg->composition.members[i].flags);
    }
    ts_hash_u32(&x, reg->ownership.dimensions);
    ts_hash_u32(&x, reg->ownership.flags);
    ts_hash_str(&x, reg->ownership.default_owner);
    ts_hash_str_list(&x, reg->ownership.transfer_rules,
                     reg->ownership.transfer_rule_count);
    ts_hash_str_list(&x, reg->ownership.end_actions,
                     reg->ownership.end_action_count);
    ts_hash_str_list(&x, reg->ownership.obligations,
                     reg->ownership.obligation_count);
    ts_hash_str_list(&x, reg->ownership.derivation_rules,
                     reg->ownership.derivation_rule_count);
    /* M2 extension: only when present, after the marker; an absent extension
     * keeps the exact M1 hash input. */
    if (ts_ownership_ext_present(&reg->ownership)) {
        ts_hash_u32(&x, (uint32_t)LVMPS_TYPE_OWNERSHIP_HASH_MARKER);
        ts_hash_u32(&x, reg->ownership.dim_decl_count);
        for (i = 0u; i < reg->ownership.dim_decl_count; ++i) {
            const lv_ownership_dim_decl *d = &reg->ownership.dim_decls[i];
            ts_hash_u32(&x, d->dimension);
            ts_hash_u32(&x, d->flags);
            ts_hash_str(&x, d->default_holder);
            ts_hash_str(&x, d->derivation_rule);
        }
        ts_hash_u32(&x, reg->ownership.action_rule_count);
        for (i = 0u; i < reg->ownership.action_rule_count; ++i) {
            const lv_ownership_action_rule *a = &reg->ownership.action_rules[i];
            ts_hash_str(&x, a->action);
            ts_hash_u32(&x, a->dimension_mask);
            ts_hash_u32(&x, a->flags);
        }
        ts_hash_str(&x, reg->ownership.effect_attribution_rules);
    }
    (void)cs;
    return x.h == 0u ? UINT64_C(1) : x.h;
}

/* Validate a CIC model through the fixed-point judge (LV_JUDGE_TYPE) and
 * capture the CIC evidence triple on a LEGAL verdict. M1 error mapping is
 * preserved. */
lv_err ts_judge_model_ex(ts_state *state, const lv_cic_model_ref *model,
                         uint32_t *out_ev_kind, uint32_t *out_ev_version,
                         uint64_t *out_ev_digest, lv_diag *diag)
{
    lv_judge_request req;
    lv_verdict verdict;
    lv_diag jdiag;
    lv_err err;
    lv_reason reason;

    memset(&req, 0, sizeof(req));
    memset(&verdict, 0, sizeof(verdict));
    memset(&jdiag, 0, sizeof(jdiag));
    req.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    req.view_codec = LVMPS_TYPE_MODEL_VIEW_CODEC_V1;
    req.view.ptr = model->bytes;
    req.view.len = model->len;
    req.facts_codec = 0u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.facts.ptr = NULL;
    req.facts.len = 0u;
    req.budget.steps = LVMPS_TYPE_MODEL_BUDGET_STEPS;
    req.budget.bytes = LVMPS_TYPE_MODEL_BUDGET_BYTES;
    req.budget.depth = LVMPS_TYPE_MODEL_BUDGET_DEPTH;
    req.budget.flags = 0u;
    req.flags = 0u;
    req.reserved = 0u;

    err = lvmps_judge_decide(state->judge, &req, &verdict, &jdiag);
    if (err != LV_OK) {
        reason = ts_pick_reason(jdiag.reason, LV_REASON_UNDECIDABLE);
        if (err == LV_E_UNJUDGED) {
            atomic_fetch_add(&state->cic_undecidable, 1u);
            return ts_fail(diag, LV_E_UNJUDGED, reason, jdiag.budget_kind,
                           jdiag.detail != NULL ? jdiag.detail
                                                : "CIC model is undecidable",
                           __LINE__);
        }
        return ts_fail(diag, err, reason, jdiag.budget_kind,
                       jdiag.detail != NULL ? jdiag.detail
                                            : "CIC model judgement error",
                       __LINE__);
    }
    if (verdict.verdict == LV_TRI_LEGAL) {
        if (out_ev_kind != NULL) {
            *out_ev_kind = (uint32_t)LV_EVIDENCE_CIC;
        }
        if (out_ev_version != NULL) {
            *out_ev_version = verdict.evidence.version != 0u
                                  ? verdict.evidence.version
                                  : (uint32_t)LVMPS_CIC_EVIDENCE_VERSION;
        }
        if (out_ev_digest != NULL) {
            uint64_t dg = verdict.evidence.digest;
            if (dg == 0u) {
                dg = lvmps_fnv1a64(model->bytes, model->len);
                if (dg == 0u) {
                    dg = 1u;
                }
            }
            *out_ev_digest = dg;
        }
        return LV_OK;
    }
    if (verdict.verdict == LV_TRI_PROBLEM) {
        atomic_fetch_add(&state->cic_problem, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH,
                       ts_pick_reason(verdict.reason, LV_REASON_TYPE_MISMATCH),
                       verdict.diag.budget_kind,
                       verdict.diag.detail != NULL
                           ? verdict.diag.detail
                           : "CIC model judgement is PROBLEM",
                       __LINE__);
    }
    if (verdict.verdict == LV_TRI_UNDECIDABLE) {
        atomic_fetch_add(&state->cic_undecidable, 1u);
        reason = ts_pick_reason(verdict.reason, LV_REASON_UNDECIDABLE);
        return ts_fail(diag, LV_E_UNJUDGED, reason, verdict.diag.budget_kind,
                       verdict.diag.detail != NULL
                           ? verdict.diag.detail
                           : "CIC model judgement is UNDECIDABLE",
                       __LINE__);
    }
    atomic_fetch_add(&state->cic_undecidable, 1u);
    return ts_fail(diag, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, 0u,
                   "CIC model returned an invalid verdict", __LINE__);
}

lv_err ts_judge_model(ts_state *state, const lv_model_scope *scope,
                      const lv_cic_model_ref *model, lv_diag *diag)
{
    (void)scope;
    return ts_judge_model_ex(state, model, NULL, NULL, NULL, diag);
}

/* ------------------------------------------------ checker registration */

static int ts_checker_same(const ts_checker_slot *slot,
                           const lv_checker_ops *ops, uint32_t origin,
                           uint32_t flags, const lv_checker_dep *deps,
                           uint32_t dep_count)
{
    uint32_t i;
    if (slot->origin != origin || slot->flags != flags ||
        slot->path_class != ops->path_class ||
        slot->type_id != ops->type_id ||
        slot->type_version != ops->type_version ||
        slot->rec.content_hash != ops->content_hash ||
        slot->rec.budget.steps != ops->budget.steps ||
        slot->rec.budget.bytes != ops->budget.bytes ||
        slot->rec.budget.depth != ops->budget.depth ||
        slot->rec.dependency_count != dep_count ||
        slot->ops_copy.check == NULL ||
        slot->ops_copy.check != ops->check) {
        return 0;
    }
    for (i = 0u; i < dep_count; ++i) {
        if (slot->deps[i].min_version != deps[i].min_version ||
            slot->deps[i].checker_id_hash != deps[i].checker_id_hash ||
            strcmp(slot->deps[i].checker_id, deps[i].checker_id) != 0) {
            return 0;
        }
    }
    return 1;
}

static lv_err ts_register_checker(ts_state *state,
                                  const lv_checker_registration *reg,
                                  lv_checker_record *out, lv_diag *diag)
{
    const lv_checker_ops *ops;
    const lvmps_base_root_entry *base_root = NULL;
    uint32_t origin;
    uint32_t flags;
    uint64_t root_type_id = 0u;
    uint64_t root_type_version = 0u;
    uint64_t root_checker_id_hash = 0u;
    uint32_t root_checker_version = 0u;
    uint32_t dep_count;
    uint32_t resolved_index[TS_MAX_DEPS];

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "type system is not initialized", __LINE__);
    }
    if (reg == NULL || reg->struct_size != (uint32_t)sizeof(*reg) ||
        reg->flags != 0u || reg->reserved != 0u || reg->ops == NULL) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid checker registration arguments", __LINE__);
    }
    origin = reg->origin;
    if (origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        origin != (uint32_t)LV_TYPE_ORIGIN_USER) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid checker origin", __LINE__);
    }
    ops = reg->ops;

    /* Phase rules: base checkers only before seal, user checkers only after. */
    if (origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        atomic_load_explicit(&state->sealed, memory_order_acquire) != 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "base checker registration after seal is rejected",
                       __LINE__);
    }
    if (origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
        atomic_load_explicit(&state->sealed, memory_order_acquire) == 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "user checker registration before seal is rejected",
                       __LINE__);
    }

    /* Basic ops validation (L0-03: declared non-zero budget is mandatory). */
    if (ops->api_version != LVMPS_CHECKER_API_VERSION) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE,
                       0u, "checker api_version is incompatible", __LINE__);
    }
    if (ops->flags != 0u || ops->reserved != 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero reserved checker fields", __LINE__);
    }
    if (!ts_str_ok(ops->checker_id) ||
        !ts_str_fits(ops->checker_id, TS_ID_BUF)) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "checker_id is missing or too long", __LINE__);
    }
    if (ops->checker_id_hash !=
        lvmps_fnv1a64(ops->checker_id, strlen(ops->checker_id))) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                       "checker_id_hash does not match checker_id", __LINE__);
    }
    if (ops->version == 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       0u, "checker version must be non-zero", __LINE__);
    }
    if (ops->type_id == 0u || ops->type_version == 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "checker must be bound to a type version", __LINE__);
    }
    if (ops->content_hash == 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "checker content_hash must be non-zero", __LINE__);
    }
    if (ops->budget.steps == 0u || ops->budget.bytes == 0u ||
        ops->budget.depth == 0u || ops->budget.reserved != 0u) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "checker must declare a non-zero budget", __LINE__);
    }
    if (ops->path_class != (uint32_t)LV_CHECKER_FAST) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_SLOW_PATH_DISALLOWED, 0u,
                       "M1/M2 type check hook only hosts fast checkers",
                       __LINE__);
    }
    if (ops->check == NULL) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "checker check callback is NULL", __LINE__);
    }
    dep_count = ops->dependency_count;
    if (dep_count > (uint32_t)TS_MAX_DEPS ||
        (dep_count > 0u && ops->dependencies == NULL)) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid checker dependency list", __LINE__);
    }

    /* Origin-specific identity checks. */
    if (origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        const lv_base_type_entry *cat = ts_base_catalog_find(ops->type_id);
        base_root = ts_base_root_find(ops->type_id);
        if (cat == NULL || base_root == NULL || cat->required > 1u) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "base checker must be bound to a base type id",
                           __LINE__);
        }
        if (ops->type_version != 1u) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_VERSION_MISMATCH, 0u,
                           "base checker version must match base type v1",
                           __LINE__);
        }
        if (!ts_is_base_checker_id(ops->checker_id) ||
            strcmp(ops->checker_id, base_root->checker_id) != 0) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "base checker id must be the canonical base-root id",
                           __LINE__);
        }
        if (dep_count != 0u) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "a base-root checker cannot depend on another checker",
                           __LINE__);
        }
        flags = (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT;
        root_type_id = ops->type_id;
        root_type_version = ops->type_version;
        root_checker_id_hash = ops->checker_id_hash;
        root_checker_version = ops->version;
    } else {
        uint32_t i;
        uint32_t j;
        if (LVMPS_BASE_TYPE_IS_BASE(ops->type_id) ||
            ts_base_catalog_find(ops->type_id) != NULL) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user checker cannot bind a base type id", __LINE__);
        }
        if (ts_is_base_checker_id(ops->checker_id)) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user checker cannot use the reserved base namespace",
                           __LINE__);
        }
        if (dep_count == 0u) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user checker is unrooted (no dependencies)", __LINE__);
        }
        /* Dependency structure (closure/version/root checked under lock). */
        for (i = 0u; i < dep_count; ++i) {
            const lv_checker_dep *dep = &ops->dependencies[i];
            if (!ts_str_ok(dep->checker_id) ||
                !ts_str_fits(dep->checker_id, TS_ID_BUF) ||
                dep->reserved != 0u) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                               "invalid checker dependency entry", __LINE__);
            }
            if (dep->checker_id_hash !=
                lvmps_fnv1a64(dep->checker_id, strlen(dep->checker_id))) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, 0u,
                               "dependency checker_id_hash mismatch", __LINE__);
            }
            if (strcmp(dep->checker_id, ops->checker_id) == 0) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               0u, "checker cannot depend on itself", __LINE__);
            }
            for (j = 0u; j < i; ++j) {
                if (strcmp(ops->dependencies[j].checker_id,
                           dep->checker_id) == 0) {
                    atomic_fetch_add(&state->rejected_checkers, 1u);
                    return ts_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH, 0u,
                                   "duplicate checker dependency", __LINE__);
                }
            }
        }
        flags = 0u;
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }

    /* M3 retirement tombstone: a retired (checker_id, version) is never
     * resurrected by re-registration (even with identical content). */
    if (ts_checker_is_retired_locked(state, ops->checker_id, ops->version)) {
        atomic_fetch_add(&state->rejected_checkers, 1u);
        state->resurrect_rejects += 1u;
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
    }

    /* Version immutability: same (checker_id, version) is idempotent iff the
     * content (binding, budget, dependencies, check callback) is identical. */
    {
        ts_checker_slot *existing =
            ts_find_checker_exact_locked(state, ops->checker_id, ops->version);
        if (existing != NULL) {
            if (ts_checker_same(existing, ops, origin, flags,
                                ops->dependencies, dep_count)) {
                ts_copy_checker_record(existing, out);
                pthread_mutex_unlock(&state->lock);
                ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
                return LV_OK;
            }
            atomic_fetch_add(&state->rejected_checkers, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           0u, "checker version already registered with "
                               "different content", __LINE__);
        }
    }

    /* Resolve and validate the dependency chain (user checkers). */
    if (origin == (uint32_t)LV_TYPE_ORIGIN_USER) {
        uint32_t i;
        for (i = 0u; i < dep_count; ++i) {
            const lv_checker_dep *dep = &ops->dependencies[i];
            ts_checker_slot *dep_slot =
                ts_find_checker_best_locked(state, dep->checker_id,
                                            dep->min_version);
            if (dep_slot == NULL || dep_slot->rooted == 0u) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               0u, "checker dependency is not registered with a "
                                   "sufficient version", __LINE__);
            }
            if (dep_slot->rec.checker_id_hash != dep->checker_id_hash) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, 0u,
                               "dependency checker_id_hash mismatch", __LINE__);
            }
            resolved_index[i] = (uint32_t)(dep_slot - state->checkers);
            if (i == 0u) {
                root_type_id = dep_slot->root_type_id;
                root_type_version = dep_slot->root_type_version;
                root_checker_id_hash = dep_slot->root_checker_id_hash;
                root_checker_version = dep_slot->root_checker_version;
            } else if (root_type_id != dep_slot->root_type_id ||
                       root_type_version != dep_slot->root_type_version ||
                       root_checker_id_hash != dep_slot->root_checker_id_hash ||
                       root_checker_version != dep_slot->root_checker_version) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               0u, "checker dependencies do not share one base "
                                   "root", __LINE__);
            }
        }
    }

    /* Publish a new immutable slot. */
    {
        uint32_t i;
        uint32_t slot_index = (uint32_t)TS_MAX_CHECKERS;
        ts_checker_slot *slot;
        for (i = 0u; i < (uint32_t)TS_MAX_CHECKERS; ++i) {
            if (atomic_load_explicit(&state->checkers[i].used,
                                     memory_order_acquire) == 0u) {
                slot_index = i;
                break;
            }
        }
        if (slot_index == (uint32_t)TS_MAX_CHECKERS) {
            atomic_fetch_add(&state->rejected_checkers, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                           "checker registry is full", __LINE__);
        }
        slot = &state->checkers[slot_index];
        memset(&slot->rec, 0, sizeof(slot->rec));
        ts_copy_str(slot->checker_id, sizeof(slot->checker_id), ops->checker_id);
        for (i = 0u; i < dep_count; ++i) {
            ts_copy_str(slot->dep_ids[i], sizeof(slot->dep_ids[i]),
                        ops->dependencies[i].checker_id);
            slot->deps[i].checker_id = slot->dep_ids[i];
            slot->deps[i].checker_id_hash =
                ops->dependencies[i].checker_id_hash;
            slot->deps[i].min_version = ops->dependencies[i].min_version;
            slot->deps[i].reserved = 0u;
        }
        for (i = 0u; i < (uint32_t)TS_MAX_DEPS; ++i) {
            slot->dep_resolved_index[i] = 0u;
        }
        for (i = 0u; i < dep_count; ++i) {
            slot->dep_resolved_index[i] = resolved_index[i];
        }
        slot->origin = origin;
        slot->flags = flags;
        slot->path_class = ops->path_class;
        slot->rooted = 1u;
        slot->root_type_id = root_type_id;
        slot->root_type_version = root_type_version;
        slot->root_checker_id_hash = root_checker_id_hash;
        slot->root_checker_version = root_checker_version;
        slot->ops_copy = *ops;
        slot->ops_copy.checker_id = slot->checker_id;
        slot->ops_copy.dependencies = dep_count > 0u ? slot->deps : NULL;
        slot->ops_copy.dependency_count = dep_count;
        slot->type_id = ops->type_id;
        slot->type_version = ops->type_version;
        if (origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            ts_copy_str(slot->root_checker_id, sizeof(slot->root_checker_id),
                        ops->checker_id);
        } else {
            ts_checker_slot *root_slot = NULL;
            for (i = 0u; i < (uint32_t)TS_MAX_CHECKERS; ++i) {
                ts_checker_slot *cand = &state->checkers[i];
                if (atomic_load_explicit(&cand->used,
                                         memory_order_acquire) != 0u &&
                    cand->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
                    cand->root_checker_id_hash == root_checker_id_hash &&
                    cand->rec.checker_version == root_checker_version) {
                    root_slot = cand;
                    break;
                }
            }
            if (root_slot == NULL) {
                atomic_fetch_add(&state->rejected_checkers, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "checker root cannot be resolved to a base "
                               "checker", __LINE__);
            }
            ts_copy_str(slot->root_checker_id, sizeof(slot->root_checker_id),
                        root_slot->checker_id);
        }
        slot->rec.struct_size = (uint32_t)sizeof(slot->rec);
        slot->rec.origin = origin;
        slot->rec.flags = flags;
        slot->rec.path_class = ops->path_class;
        slot->rec.checker_id = slot->checker_id;
        slot->rec.checker_id_hash = ops->checker_id_hash;
        slot->rec.checker_version = ops->version;
        slot->rec.reserved = 0u;
        slot->rec.content_hash = ops->content_hash;
        slot->rec.type_id = ops->type_id;
        slot->rec.type_version = ops->type_version;
        slot->rec.budget = ops->budget;
        slot->rec.budget.reserved = 0u;
        slot->rec.deps = dep_count > 0u ? slot->deps : NULL;
        slot->rec.dependency_count = dep_count;
        slot->rec.reserved2 = 0u;
        atomic_store_explicit(&slot->used, 1u, memory_order_release);
        state->checker_count += 1u;
        if (origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            state->base_checker_count += 1u;
        }
        atomic_fetch_add(&state->generation, 1u);
        ts_copy_checker_record(slot, out);
    }
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* --------------------------------------------------- type registration */

static void ts_build_binding(const ts_checker_slot *cs, uint32_t origin,
                             lv_checker_binding *binding)
{
    memset(binding, 0, sizeof(*binding));
    binding->checker_id = cs->checker_id;
    binding->checker_id_hash = cs->rec.checker_id_hash;
    binding->checker_version = cs->rec.checker_version;
    binding->path_class = cs->rec.path_class;
    binding->content_hash = cs->rec.content_hash;
    binding->budget = cs->rec.budget;
    binding->budget.reserved = 0u;
    binding->deps = cs->rec.dependency_count > 0u ? cs->deps : NULL;
    binding->dependency_count = cs->rec.dependency_count;
    binding->flags = origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT
                         ? (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT
                         : 0u;
}

/* derived_mode: called through register_derived_type (duplicate conflict is
 * E_TYPE_MISMATCH/VERSION_MISMATCH). inherit_checker: the bound checker is
 * the parent's registered USER checker rather than one bound to this new
 * type identity; the caller passes its registry slot index, which is
 * re-verified under the lock. The governed checks below are otherwise the
 * exact register_type path. */
static lv_err ts_register_type(ts_state *state, const lv_type_registration *reg,
                               lv_type_record *out, lv_diag *diag,
                               int derived_mode, int inherit_checker,
                               uint32_t inherited_checker_index)
{
    const lv_base_type_entry *base_cat = NULL;
    const lvmps_base_root_entry *base_root = NULL;
    ts_checker_slot *cs = NULL;
    lv_checker_binding binding;
    uint64_t content_hash;
    uint32_t checker_index = 0u;
    uint32_t depth = 0u;
    uint64_t root_type_id = 0u;
    uint64_t root_type_version = 0u;
    ts_pair seen[TS_REACH_MAX];
    uint32_t seen_n = 0u;
    lv_err err;
    uint32_t ev_kind = 0u;
    uint32_t ev_version = 0u;
    uint64_t ev_digest = 0u;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "type system is not initialized", __LINE__);
    }
    if (reg == NULL || reg->struct_size != (uint32_t)sizeof(*reg) ||
        reg->reserved != 0u || reg->reserved2 != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid type registration arguments", __LINE__);
    }
    if (reg->origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        reg->origin != (uint32_t)LV_TYPE_ORIGIN_USER) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid type origin", __LINE__);
    }
    if ((reg->flags & ~(uint32_t)LV_TYPE_FLAG_BASE_ROOT) != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero reserved type flags", __LINE__);
    }
    if (reg->type_id == 0u || reg->type_version == 0u ||
        reg->handle_type_tag == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type id/version/tag must be non-zero", __LINE__);
    }

    /* Phase rules. */
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        atomic_load_explicit(&state->sealed, memory_order_acquire) != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "base type registration after seal is rejected",
                       __LINE__);
    }
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
        atomic_load_explicit(&state->sealed, memory_order_acquire) == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "user type registration before seal is rejected",
                       __LINE__);
    }

    /* Origin-specific identity / base-claim rules (self-certification). */
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        base_cat = ts_base_catalog_find(reg->type_id);
        base_root = ts_base_root_find(reg->type_id);
        if (base_cat == NULL || base_root == NULL) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "BASE_ROOT type must use a base catalogue id",
                           __LINE__);
        }
        if (reg->type_version != 1u ||
            reg->handle_type_tag != base_cat->handle_type_tag ||
            reg->flags != (uint32_t)LV_TYPE_FLAG_BASE_ROOT ||
            !ts_str_ok(reg->type_id_name) ||
            strcmp(reg->type_id_name, base_cat->name) != 0) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "base type identity (id/tag/name/version/flags) "
                           "does not match the catalogue", __LINE__);
        }
    } else {
        if ((reg->flags & (uint32_t)LV_TYPE_FLAG_BASE_ROOT) != 0u ||
            reg->flags != 0u) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user type cannot claim BASE_ROOT", __LINE__);
        }
        if (LVMPS_BASE_TYPE_IS_BASE(reg->type_id) ||
            ts_base_catalog_find(reg->type_id) != NULL) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user type cannot reuse a base type id", __LINE__);
        }
        if (reg->handle_type_tag < 0x2000u ||
            LVMPS_BASE_TYPE_IS_BASE(reg->handle_type_tag)) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user type tag must be outside the base range and "
                           ">= 0x2000", __LINE__);
        }
        if (!ts_str_ok(reg->type_id_name) ||
            ts_is_base_name(reg->type_id_name)) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                           "user type cannot use the reserved base name "
                           "namespace", __LINE__);
        }
        if (!ts_str_fits(reg->type_id_name, TS_NAME_BUF)) {
            atomic_fetch_add(&state->rejected_types, 1u);
            return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                           "type name is missing or too long", __LINE__);
        }
    }

    /* Model / scope / composition / ownership completeness. */
    if (reg->model.format != LVMPS_CIC_MODEL_FORMAT_CANON_V1 ||
        reg->model.encoding_version != LVMPS_CIC_MODEL_ENCODING_V1) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       0u, "unsupported CIC model format or encoding version",
                       __LINE__);
    }
    if (reg->model.bytes == NULL || reg->model.len == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "CIC model bytes are required", __LINE__);
    }
    if (reg->model.content_hash == 0u ||
        reg->model.content_hash != lvmps_fnv1a64(reg->model.bytes,
                                                 reg->model.len)) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                       "CIC model content_hash does not match its bytes",
                       __LINE__);
    }
    if (reg->model.len > (size_t)LVMPS_TYPE_MODEL_BUDGET_BYTES) {
        atomic_fetch_add(&state->cic_undecidable, 1u);
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_UNJUDGED, LV_REASON_BUDGET_EXHAUSTED,
                       (uint32_t)LV_BUDGET_BYTES,
                       "CIC model exceeds the fixed M1 byte budget", __LINE__);
    }
    err = ts_validate_scope(&reg->scope, diag);
    if (err != LV_OK) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return err;
    }
    err = ts_validate_composition(&reg->composition, diag);
    if (err != LV_OK) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return err;
    }
    err = ts_validate_ownership(&reg->ownership, diag);
    if (err != LV_OK) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return err;
    }

    /* Checker reference syntax. */
    if (!ts_str_ok(reg->checker.checker_id) ||
        !ts_str_fits(reg->checker.checker_id, TS_ID_BUF)) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "type must bind a registered checker", __LINE__);
    }
    if ((reg->checker.flags & ~(uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "non-zero reserved checker ref flags", __LINE__);
    }
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT &&
        reg->checker.flags != (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       "base type must bind a base-root checker", __LINE__);
    }
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
        reg->checker.flags != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       "user type cannot claim a base-root checker", __LINE__);
    }
    if (reg->checker.checker_id_hash !=
            lvmps_fnv1a64(reg->checker.checker_id,
                          strlen(reg->checker.checker_id)) ||
        reg->checker.checker_version == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                       "checker reference id hash or version is invalid",
                       __LINE__);
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }

    /* Composition members: self reference and unregistered members are
     * rejected before checker binding is compared (M1 ordering). */
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
        reg->composition.member_count == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "user type must declare at least one member type",
                       __LINE__);
    }
    {
        uint32_t i;
        for (i = 0u; i < reg->composition.member_count; ++i) {
            const lv_type_ref *m = &reg->composition.members[i];
            ts_type_slot *member;
            if (m->type_id == reg->type_id) {
                atomic_fetch_add(&state->rejected_types, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               0u, "type cannot reference itself as a member",
                               __LINE__);
            }
            member = ts_find_type_locked(state, m->type_id, m->type_version);
            if (member == NULL) {
                atomic_fetch_add(&state->rejected_types, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "composition member type is not registered",
                               __LINE__);
            }
            if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER) {
                if (member->depth > depth) {
                    depth = member->depth;
                }
                if (!ts_reach_add(state, m->type_id, m->type_version, seen,
                                  &seen_n)) {
                    atomic_fetch_add(&state->rejected_types, 1u);
                    pthread_mutex_unlock(&state->lock);
                    return ts_fail(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE, 0u,
                                   "composition member chain cannot be "
                                   "resolved", __LINE__);
                }
            }
        }
    }

    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER) {
        depth += 1u;
    }

    pthread_mutex_unlock(&state->lock);

    /* CIC model validation through the fixed-point judge (outside the registry
     * lock), capturing the evidence triple for the compiled check view. */
    err = ts_judge_model_ex(state, &reg->model, &ev_kind, &ev_version,
                            &ev_digest, diag);
    if (err != LV_OK) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return err;
    }

    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }

    /* M3 retirement tombstone: a retired (type_id, type_version) is never
     * resurrected by re-registration (even with identical content). */
    if (ts_type_is_retired_locked(state, reg->type_id, reg->type_version)) {
        atomic_fetch_add(&state->rejected_types, 1u);
        state->resurrect_rejects += 1u;
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
    }

    /* Checker binding: must be registered, rooted, bound to exactly this
     * (type_id, type_version), and of the matching origin. */
    cs = ts_find_checker_exact_locked(state, reg->checker.checker_id,
                                      reg->checker.checker_version);
    if (cs == NULL) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "bound checker is not registered", __LINE__);
    }
    if (inherit_checker != 0) {
        if (cs->rec.checker_id_hash != reg->checker.checker_id_hash ||
            inherited_checker_index >= (uint32_t)TS_MAX_CHECKERS ||
            cs != &state->checkers[inherited_checker_index]) {
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           0u, "inherited checker binding does not match the "
                               "parent", __LINE__);
        }
        if (cs->origin != (uint32_t)LV_TYPE_ORIGIN_USER ||
            cs->rooted == 0u) {
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           0u, "user type must bind a user checker", __LINE__);
        }
        checker_index = inherited_checker_index;
        root_type_id = cs->root_type_id;
        root_type_version = cs->root_type_version;
    } else if (cs->rec.checker_id_hash != reg->checker.checker_id_hash ||
               cs->type_id != reg->type_id ||
               cs->type_version != reg->type_version ||
               cs->rooted == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                       "checker is not bound to this type version", __LINE__);
    } else if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        if (cs->origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT ||
            (cs->flags & (uint32_t)LV_CHECKER_REF_FLAG_BASE_ROOT) == 0u) {
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           0u, "base type must bind a base-root checker",
                           __LINE__);
        }
        checker_index = (uint32_t)(cs - state->checkers);
        root_type_id = reg->type_id;
        root_type_version = reg->type_version;
    } else {
        if (cs->origin != (uint32_t)LV_TYPE_ORIGIN_USER) {
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           0u, "user type must bind a user checker", __LINE__);
        }
        checker_index = (uint32_t)(cs - state->checkers);
        root_type_id = cs->root_type_id;
        root_type_version = cs->root_type_version;
    }

    ts_build_binding(cs, reg->origin, &binding);

    /* Checker dependency <-> type composition correspondence (user types):
     * each direct dependency's bound type must be reachable from the member
     * chain, and the checker's root base type must be reachable. */
    if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_USER) {
        uint32_t i;
        if (!ts_pair_seen(seen, seen_n, root_type_id, root_type_version)) {
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           0u, "checker root base type is not in the type "
                               "composition chain", __LINE__);
        }
        for (i = 0u; i < binding.dependency_count; ++i) {
            ts_checker_slot *dep_slot =
                ts_find_checker_best_locked(state, binding.deps[i].checker_id,
                                            binding.deps[i].min_version);
            if (dep_slot == NULL) {
                atomic_fetch_add(&state->rejected_types, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MISSING_COVERAGE, 0u,
                               "checker dependency is not registered", __LINE__);
            }
            if (!ts_pair_seen(seen, seen_n, dep_slot->type_id,
                              dep_slot->type_version)) {
                atomic_fetch_add(&state->rejected_types, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, 0u,
                               "checker dependency does not correspond to the "
                               "type composition", __LINE__);
            }
        }
    }

    content_hash = ts_type_content_hash(reg, cs, &binding);

    /* Version immutability: identical content is idempotent; different content
     * for an existing (type_id, type_version) is rejected. */
    {
        ts_type_slot *existing =
            ts_find_type_locked(state, reg->type_id, reg->type_version);
        if (existing != NULL) {
            if (existing->content_hash == content_hash) {
                ts_copy_type_record(existing, out);
                pthread_mutex_unlock(&state->lock);
                ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
                return LV_OK;
            }
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_TYPE_MISMATCH,
                           derived_mode != 0 ? LV_REASON_VERSION_MISMATCH
                                             : LV_REASON_TYPE_MISMATCH,
                           0u, "type version already registered with "
                               "different content", __LINE__);
        }
    }

    /* Tag uniqueness: multiple versions of one type share a tag, but a tag
     * must not identify two different type ids. */
    {
        uint32_t i;
        for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
            ts_type_slot *other = &state->types[i];
            if (atomic_load_explicit(&other->used, memory_order_acquire) != 0u &&
                other->handle_type_tag == reg->handle_type_tag &&
                other->type_id != reg->type_id) {
                atomic_fetch_add(&state->rejected_types, 1u);
                pthread_mutex_unlock(&state->lock);
                return ts_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, 0u,
                               "handle_type_tag already belongs to another "
                               "type id", __LINE__);
            }
        }
    }

    /* Publish. The compiled check view is prepared first; the type slot is
     * then published, so a lock-free hook that observes the type always
     * observes its valid view. */
    {
        uint32_t i;
        uint32_t slot_index = (uint32_t)TS_MAX_TYPES;
        ts_type_slot *slot;
        uint8_t *model_copy;
        uint64_t cur_gen;
        uint64_t new_gen;
        uint32_t j;
        for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
            if (atomic_load_explicit(&state->types[i].used,
                                     memory_order_acquire) == 0u) {
                slot_index = i;
                break;
            }
        }
        model_copy = (uint8_t *)malloc(reg->model.len);
        if (slot_index == (uint32_t)TS_MAX_TYPES || model_copy == NULL) {
            free(model_copy);
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag,
                           slot_index == (uint32_t)TS_MAX_TYPES
                               ? LV_E_POOL_FULL
                               : LV_E_ARENA_FULL,
                           LV_REASON_CAPACITY, 0u,
                           "type registry or model storage is full", __LINE__);
        }
        memcpy(model_copy, reg->model.bytes, reg->model.len);
        slot = &state->types[slot_index];
        memset(slot, 0, sizeof(*slot));

        slot->origin = reg->origin;
        slot->flags = reg->flags;
        slot->handle_type_tag = reg->handle_type_tag;
        slot->checker_index = checker_index;
        slot->depth = depth;
        slot->member_count = reg->composition.member_count;
        slot->type_id = reg->type_id;
        slot->type_version = reg->type_version;
        slot->content_hash = content_hash;
        slot->root_type_id = root_type_id;
        slot->root_type_version = root_type_version;
        slot->root_checker_id_hash = cs->root_checker_id_hash;
        slot->root_checker_version = cs->root_checker_version;
        slot->model_bytes = model_copy;
        slot->model_len = (uint32_t)reg->model.len;
        slot->cic_ev_kind = ev_kind;
        slot->cic_ev_version = ev_version;
        slot->cic_ev_digest = ev_digest;
        slot->rec.model.format = reg->model.format;
        slot->rec.model.encoding_version = reg->model.encoding_version;
        slot->rec.model.content_hash = reg->model.content_hash;

        ts_copy_str(slot->name, sizeof(slot->name), reg->type_id_name);
        ts_copy_str(slot->summary, sizeof(slot->summary), reg->scope.summary);
        ts_copy_str(slot->residual_note, sizeof(slot->residual_note),
                    reg->scope.residual_note);
        slot->rec.scope.abstraction_count = reg->scope.abstraction_count;
        slot->rec.scope.residual_count = reg->scope.residual_count;
        slot->rec.scope.obligation_count = reg->scope.obligation_count;
        ts_fill_list(slot->abs_items, slot->abs_ptrs,
                     reg->scope.abstractions, reg->scope.abstraction_count);
        ts_fill_list(slot->res_items, slot->res_ptrs, reg->scope.residuals,
                     reg->scope.residual_count);
        ts_fill_list(slot->obl_items, slot->obl_ptrs,
                     reg->scope.obligations, reg->scope.obligation_count);
        slot->comp.constructor_count = reg->composition.constructor_count;
        slot->comp.field_count = reg->composition.field_count;
        slot->comp.protocol_count = reg->composition.protocol_count;
        slot->comp.effect_spec_count = reg->composition.effect_spec_count;
        ts_fill_list(slot->ctor_items, slot->ctor_ptrs,
                     reg->composition.constructors,
                     reg->composition.constructor_count);
        ts_fill_list(slot->fld_items, slot->fld_ptrs,
                     reg->composition.fields, reg->composition.field_count);
        ts_fill_list(slot->proto_items, slot->proto_ptrs,
                     reg->composition.protocols,
                     reg->composition.protocol_count);
        ts_fill_list(slot->eff_items, slot->eff_ptrs,
                     reg->composition.effect_specs,
                     reg->composition.effect_spec_count);
        ts_copy_str(slot->default_owner, sizeof(slot->default_owner),
                    reg->ownership.default_owner);
        slot->own.dimensions = reg->ownership.dimensions;
        slot->own.flags = reg->ownership.flags;
        slot->own.transfer_rule_count = reg->ownership.transfer_rule_count;
        slot->own.end_action_count = reg->ownership.end_action_count;
        slot->own.obligation_count = reg->ownership.obligation_count;
        slot->own.derivation_rule_count = reg->ownership.derivation_rule_count;
        ts_fill_list(slot->tr_items, slot->tr_ptrs,
                     reg->ownership.transfer_rules,
                     reg->ownership.transfer_rule_count);
        ts_fill_list(slot->end_items, slot->end_ptrs,
                     reg->ownership.end_actions,
                     reg->ownership.end_action_count);
        ts_fill_list(slot->ob_items, slot->ob_ptrs,
                     reg->ownership.obligations,
                     reg->ownership.obligation_count);
        ts_fill_list(slot->dr_items, slot->dr_ptrs,
                     reg->ownership.derivation_rules,
                     reg->ownership.derivation_rule_count);
        slot->dim_decl_count = reg->ownership.dim_decl_count;
        slot->action_rule_count = reg->ownership.action_rule_count;
        slot->has_effect_attr =
            reg->ownership.effect_attribution_rules != NULL ? 1u : 0u;
        for (j = 0u; j < reg->ownership.dim_decl_count && j < TS_MAX_DIMS;
             ++j) {
            slot->dim_decls[j].dimension =
                reg->ownership.dim_decls[j].dimension;
            slot->dim_decls[j].flags = reg->ownership.dim_decls[j].flags;
            ts_copy_str(slot->dim_holder[j], sizeof(slot->dim_holder[j]),
                        reg->ownership.dim_decls[j].default_holder);
            ts_copy_str(slot->dim_rule[j], sizeof(slot->dim_rule[j]),
                        reg->ownership.dim_decls[j].derivation_rule);
        }
        for (j = 0u; j < reg->ownership.action_rule_count &&
                     j < TS_MAX_ACTIONS; ++j) {
            ts_copy_str(slot->action_names[j], sizeof(slot->action_names[j]),
                        reg->ownership.action_rules[j].action);
            slot->action_rules[j].dimension_mask =
                reg->ownership.action_rules[j].dimension_mask;
            slot->action_rules[j].flags =
                reg->ownership.action_rules[j].flags;
        }
        if (slot->has_effect_attr != 0u) {
            ts_copy_str(slot->effect_attr, sizeof(slot->effect_attr),
                        reg->ownership.effect_attribution_rules);
        }
        for (i = 0u; i < reg->composition.member_count; ++i) {
            slot->members[i] = reg->composition.members[i];
        }
        ts_type_slot_rebind(slot, cs);
        slot->rec.status = (uint32_t)LV_TYPE_STATUS_REGISTERED;

        cur_gen = atomic_load_explicit(&state->generation,
                                       memory_order_relaxed);
        new_gen = cur_gen + 1u;
        atomic_store_explicit(&state->generation, new_gen,
                              memory_order_release);
        err = ts_view_publish_locked(state, slot, ev_kind, ev_version,
                                     ev_digest, NULL, diag);
        if (err != LV_OK) {
            atomic_store_explicit(&state->generation, cur_gen,
                                  memory_order_release);
            ts_type_slot_free_model(slot);
            memset(slot, 0, sizeof(*slot));
            atomic_fetch_add(&state->rejected_types, 1u);
            pthread_mutex_unlock(&state->lock);
            return err;
        }
        atomic_store_explicit(&slot->status,
                              (uint32_t)LV_TYPE_STATUS_REGISTERED,
                              memory_order_release);

        /* Mark older versions of the same type id superseded; old records
         * remain retrievable, immutable and usable by old pins/views. */
        for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
            ts_type_slot *other = &state->types[i];
            if (atomic_load_explicit(&other->used, memory_order_acquire) != 0u &&
                other != slot && other->type_id == reg->type_id &&
                other->type_version != reg->type_version) {
                atomic_store_explicit(&other->status,
                                      (uint32_t)LV_TYPE_STATUS_SUPERSEDED,
                                      memory_order_release);
            }
        }
        atomic_store_explicit(&slot->used, 1u, memory_order_release);
        state->type_count += 1u;
        if (reg->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            state->base_type_count += 1u;
        }
        ts_copy_type_record(slot, out);
    }
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* ----------------------------------------------------- public operations */

static lv_err ts_op_register_checker(void *ctx,
                                     const lv_checker_registration *reg,
                                     lv_checker_record *out, lv_diag *diag)
{
    return ts_register_checker((ts_state *)ctx, reg, out, diag);
}

static lv_err ts_op_get_checker(void *ctx, const char *checker_id,
                                uint32_t checker_version,
                                lv_checker_record *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_checker_slot *slot;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid get_checker arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (!ts_str_ok(checker_id) || checker_version == 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "checker id and version are required", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    slot = ts_find_checker_exact_locked(state, checker_id, checker_version);
    if (slot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "checker is not registered", __LINE__);
    }
    ts_copy_checker_record(slot, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_register_type(void *ctx, const lv_type_registration *reg,
                                  lv_type_record *out, lv_diag *diag)
{
    return ts_register_type((ts_state *)ctx, reg, out, diag, 0, 0, UINT32_MAX);
}

/* M10 C3: governed derived registration. The parent's canonical CIC model
 * bytes are copied under the registry lock, then the constructed registration
 * goes through the same governed path as register_type (a new USER type, no
 * model bytes accepted from the caller, no parent/base mutation). */
static lv_err ts_op_register_derived_type(
    void *ctx, const lv_type_derived_registration *reg, lv_type_record *out,
    lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *parent;
    lv_type_registration treg;
    lv_checker_ref cref;
    uint8_t *model_copy = NULL;
    uint32_t model_len = 0u;
    uint32_t model_format = 0u;
    uint32_t model_encoding = 0u;
    uint64_t model_hash = 0u;
    uint32_t inherited_index = UINT32_MAX;
    int inherited = 0;
    lv_err err;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "type system is not initialized", __LINE__);
    }
    if (reg == NULL || reg->struct_size != (uint32_t)sizeof(*reg) ||
        reg->flags != 0u || reg->reserved != 0u || reg->reserved2 != 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid derived type registration arguments",
                       __LINE__);
    }
    if (reg->type_id == 0u || reg->type_version == 0u ||
        reg->handle_type_tag == 0u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type id/version/tag must be non-zero", __LINE__);
    }
    if (reg->inherit_checker != 0u && reg->inherit_checker != 1u) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "inherit_checker must be 0 or 1", __LINE__);
    }
    if (reg->evidence.len > 0u && reg->evidence.data == NULL) {
        atomic_fetch_add(&state->rejected_types, 1u);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "derived registration evidence is malformed",
                       __LINE__);
    }

    memset(&cref, 0, sizeof(cref));
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    parent = ts_find_type_locked(state, reg->parent_type_id,
                                 reg->parent_type_version);
    if (parent == NULL) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "derived parent type is not registered",
                       __LINE__);
    }
    if (parent->model_len == 0u || parent->model_bytes == NULL) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       0u, "derived parent type has no canonical CIC model",
                       __LINE__);
    }
    model_len = parent->model_len;
    model_format = parent->rec.model.format;
    model_encoding = parent->rec.model.encoding_version;
    model_hash = parent->rec.model.content_hash;
    model_copy = (uint8_t *)malloc((size_t)model_len);
    if (model_copy == NULL) {
        atomic_fetch_add(&state->rejected_types, 1u);
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, 0u,
                       "derived CIC model storage allocation failed",
                       __LINE__);
    }
    memcpy(model_copy, parent->model_bytes, (size_t)model_len);
    if (reg->inherit_checker != 0u) {
        inherited = 1;
        inherited_index = parent->checker_index;
        cref.checker_id = parent->binding.checker_id;
        cref.checker_id_hash = parent->binding.checker_id_hash;
        cref.checker_version = parent->binding.checker_version;
        cref.flags = parent->binding.flags;
    } else {
        cref = reg->checker;
    }
    pthread_mutex_unlock(&state->lock);

    memset(&treg, 0, sizeof(treg));
    treg.struct_size = (uint32_t)sizeof(treg);
    treg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
    treg.flags = 0u;
    treg.handle_type_tag = reg->handle_type_tag;
    treg.type_id = reg->type_id;
    treg.type_version = reg->type_version;
    treg.type_id_name = reg->type_id_name;
    treg.model.format = model_format;
    treg.model.encoding_version = model_encoding;
    treg.model.bytes = model_copy;
    treg.model.len = (size_t)model_len;
    treg.model.content_hash = model_hash;
    treg.scope = reg->scope;
    treg.checker = cref;
    treg.composition = reg->composition;
    treg.ownership = reg->ownership;
    treg.reserved = 0u;
    treg.reserved2 = 0u;
    err = ts_register_type(state, &treg, out, diag, 1, inherited,
                           inherited_index);
    free(model_copy);
    return err;
}

static lv_err ts_op_get_type(void *ctx, uint64_t type_id, uint64_t type_version,
                             lv_type_record *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *slot;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid get_type arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    slot = ts_find_type_locked(state, type_id, type_version);
    if (slot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "type is not registered", __LINE__);
    }
    ts_copy_type_record(slot, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_get_type_by_tag(void *ctx, uint32_t handle_type_tag,
                                    uint64_t type_version,
                                    lv_type_record *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *slot;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid get_type_by_tag arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (handle_type_tag == 0u || type_version == 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "tag and version are required", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    slot = ts_find_type_by_tag_locked(state, handle_type_tag, type_version);
    if (slot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "no type is registered for this tag/version",
                       __LINE__);
    }
    ts_copy_type_record(slot, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_resolve_root(void *ctx, uint64_t type_id,
                                 uint64_t type_version,
                                 lv_type_root_info *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *slot;
    ts_checker_slot *cs;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid resolve_root arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    slot = ts_find_type_locked(state, type_id, type_version);
    if (slot == NULL || slot->checker_index >= (uint32_t)TS_MAX_CHECKERS) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "type is not registered", __LINE__);
    }
    cs = &state->checkers[slot->checker_index];
    if (atomic_load_explicit(&cs->used, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "bound checker is not available", __LINE__);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->type_id = slot->type_id;
    out->type_version = slot->type_version;
    if (slot->origin == (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
        out->depth = 0u;
        out->root_type_id = slot->type_id;
        out->root_type_version = slot->type_version;
        out->root_checker_id = cs->checker_id;
        out->root_checker_id_hash = cs->rec.checker_id_hash;
        out->root_checker_version = cs->rec.checker_version;
        out->flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
    } else {
        out->depth = slot->depth;
        out->root_type_id = slot->root_type_id;
        out->root_type_version = slot->root_type_version;
        out->root_checker_id = cs->root_checker_id;
        out->root_checker_id_hash = slot->root_checker_id_hash;
        out->root_checker_version = slot->root_checker_version;
        out->flags = 0u;
    }
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_seal(void *ctx, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    const lv_base_type_entry *cat = NULL;
    uint32_t cat_n = 0u;
    uint32_t i;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "type system is not initialized", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    if (atomic_load_explicit(&state->sealed, memory_order_acquire) != 0u) {
        pthread_mutex_unlock(&state->lock);
        ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
        return LV_OK;
    }
    if (state->base_checker_count == 0u) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, 0u,
                       "seal requires at least one base-root checker", __LINE__);
    }
    if (lvmps_base_type_catalog(&cat, &cat_n) != LV_OK || cat == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "base type catalogue is unavailable", __LINE__);
    }
    for (i = 0u; i < cat_n; ++i) {
        ts_type_slot *slot;
        if (cat[i].required == 0u) {
            continue;
        }
        slot = ts_find_type_locked(state, cat[i].type_id, 1u);
        if (slot == NULL ||
            slot->origin != (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT) {
            pthread_mutex_unlock(&state->lock);
            return ts_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                           0u, "seal requires every required base type "
                               "to be registered", __LINE__);
        }
    }
    atomic_store_explicit(&state->sealed, 1u, memory_order_release);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_stats(void *ctx, lv_type_system_stats *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid stats arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->sealed = atomic_load_explicit(&state->sealed, memory_order_acquire);
    out->checker_count = state->checker_count;
    out->type_count = state->type_count;
    out->base_checker_count = state->base_checker_count;
    out->base_type_count = state->base_type_count;
    out->rejected_checkers =
        atomic_load_explicit(&state->rejected_checkers, memory_order_relaxed);
    out->rejected_types =
        atomic_load_explicit(&state->rejected_types, memory_order_relaxed);
    out->cic_problem =
        atomic_load_explicit(&state->cic_problem, memory_order_relaxed);
    out->cic_undecidable =
        atomic_load_explicit(&state->cic_undecidable, memory_order_relaxed);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_get_current_type(void *ctx, uint64_t type_id,
                                     lv_type_record *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    uint32_t i;
    ts_type_slot *found = NULL;

    if (!ts_state_active(state) || out == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid get_current_type arguments", __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "bad output struct_size", __LINE__);
    }
    if (type_id == 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type_id is required", __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        ts_type_slot *slot = &state->types[i];
        if (atomic_load_explicit(&slot->used, memory_order_acquire) != 0u &&
            slot->type_id == type_id &&
            atomic_load_explicit(&slot->status, memory_order_acquire) ==
                (uint32_t)LV_TYPE_STATUS_REGISTERED) {
            found = slot;
            break;
        }
    }
    if (found == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, "type has no current (REGISTERED) version",
                       __LINE__);
    }
    ts_copy_type_record(found, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

static lv_err ts_op_verify_type_pin(void *ctx, const lv_type_pin *pin,
                                    lv_type_record *out, lv_diag *diag)
{
    ts_state *state = (ts_state *)ctx;
    ts_type_slot *slot;

    if (!ts_state_active(state)) {
        return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                       "type system is not initialized", __LINE__);
    }
    if (pin == NULL || out == NULL ||
        pin->struct_size != (uint32_t)sizeof(*pin) ||
        pin->format != LVMPS_TYPE_PIN_FORMAT_V1 || pin->reserved != 0u ||
        pin->type_id == 0u || pin->type_version == 0u ||
        pin->content_hash == 0u) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_PIN_ARGS, __LINE__);
    }
    if (out->struct_size != 0u &&
        out->struct_size != (uint32_t)sizeof(*out)) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       LVMPS_DETAIL_PIN_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&state->lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type system lock failed", __LINE__);
    }
    slot = ts_find_type_locked(state, pin->type_id, pin->type_version);
    if (slot == NULL) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       0u, LVMPS_DETAIL_PIN_MISSING, __LINE__);
    }
    if (ts_type_is_retired_locked(state, pin->type_id, pin->type_version)) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0u,
                       LVMPS_DETAIL_RETIRE_RETIRED, __LINE__);
    }
    if (slot->content_hash != pin->content_hash) {
        pthread_mutex_unlock(&state->lock);
        return ts_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, 0u,
                       LVMPS_DETAIL_PIN_MISMATCH, __LINE__);
    }
    ts_copy_type_record(slot, out);
    pthread_mutex_unlock(&state->lock);
    ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
    return LV_OK;
}

/* ------------------------------------------- internal instance lookup */

/* Active type-system instances, keyed by the real (CellCore, gate) pair the
 * plugin was started on. Used by the assembly default stage-8 verifier; not
 * part of the public ABI. Lookup never returns an inactive/partial instance. */
static pthread_mutex_t ts_service_lock = PTHREAD_MUTEX_INITIALIZER;
static ts_state *ts_service_head = NULL;

lv_err lvmps_type_service_lookup(const lv_cell_core *cells,
                                 const lv_gate *gate,
                                 const lv_type_system_ops **out_ops,
                                 lv_diag *diag)
{
    ts_state *s;
    ts_state *found = NULL;
    uint32_t matches = 0u;

    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (cells == NULL || gate == NULL || out_ops == NULL) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "invalid type service lookup arguments", __LINE__);
    }
    if (pthread_mutex_lock(&ts_service_lock) != 0) {
        return ts_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type service lookup lock failed", __LINE__);
    }
    for (s = ts_service_head; s != NULL; s = s->service_next) {
        if (s->service_cells == cells && s->gate == gate &&
            ts_state_active(s)) {
            found = s;
            matches += 1u;
        }
    }
    if (matches == 1u && found != NULL && found->ops.ctx == (void *)found &&
        found->ops.api_version >= LVMPS_TYPE_SYSTEM_API_VERSION_M2) {
        *out_ops = &found->ops;
        pthread_mutex_unlock(&ts_service_lock);
        ts_diag(diag, LV_OK, LV_REASON_NONE, 0u, NULL, 0u);
        return LV_OK;
    }
    pthread_mutex_unlock(&ts_service_lock);
    return ts_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, 0u,
                   matches > 1u ? "multiple type service instances match"
                                : "type service instance is not registered",
                   __LINE__);
}

/* ------------------------------------------------------- plugin lifecycle */

lv_err lvmps_type_plugin_init(const lv_kernel_plugin_env *env,
                              void **out_state,
                              const lv_type_system_ops **out_ops)
{
    ts_state *state;
    lv_gate_hook hook;
    lv_diag hdiag;
    lv_err err;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size != (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->gate == NULL || env->judge == NULL) {
        return LV_E_NOT_READY;
    }
    state = (ts_state *)calloc(1u, sizeof(*state));
    if (state == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&state->lock, NULL) != 0) {
        free(state);
        return LV_E_INTERNAL;
    }
    state->judge = env->judge;
    state->gate = env->gate;
    state->service_cells = env->cells;
    state->ops.api_version = LVMPS_TYPE_SYSTEM_API_VERSION;
    state->ops.struct_size = (uint32_t)sizeof(lv_type_system_ops);
    state->ops.ctx = state;
    state->ops.register_checker = ts_op_register_checker;
    state->ops.get_checker = ts_op_get_checker;
    state->ops.register_type = ts_op_register_type;
    state->ops.get_type = ts_op_get_type;
    state->ops.get_type_by_tag = ts_op_get_type_by_tag;
    state->ops.resolve_root = ts_op_resolve_root;
    state->ops.seal = ts_op_seal;
    state->ops.stats = ts_op_stats;
    state->ops.export_snapshot = ts_export_snapshot;
    state->ops.import_snapshot = ts_import_snapshot;
    state->ops.get_current_type = ts_op_get_current_type;
    state->ops.verify_type_pin = ts_op_verify_type_pin;
    state->ops.compile_check_view = ts_op_compile_check_view;
    state->ops.get_check_view = ts_op_get_check_view;
    state->ops.invalidate_check_views = ts_op_invalidate_check_views;
    state->ops.revalidate_check_views = ts_op_revalidate_check_views;
    state->ops.check_view_stats = ts_op_check_view_stats;
    state->ops.register_derived_type = ts_op_register_derived_type;
    state->ops.compare_snapshot = ts_compare_snapshot;
    state->retire_ops.api_version = LVMPS_RETIRE_API_VERSION;
    state->retire_ops.struct_size = (uint32_t)sizeof(lv_type_retire_ops);
    state->retire_ops.ctx = state;
    state->retire_ops.retire_type = ts_op_retire_type;
    state->retire_ops.retire_checker = ts_op_retire_checker;
    state->retire_ops.get_retire_state = ts_op_get_retire_state;
    state->retire_ops.stats = ts_op_retire_stats;

    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
    hook.path_class = (uint32_t)LV_HOOK_PATH_FAST;
    hook.flags = 0u;
    hook.id = LVMPS_TYPE_CHECK_HOOK_ID;
    hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
    hook.version = LVMPS_TYPE_PLUGIN_VERSION;
    hook.reserved = 0u;
    hook.ctx = state;
    hook.evaluate = ts_type_check_evaluate;
    lvmps_diag_clear(&hdiag);
    err = lvmps_gate_add_hook(env->gate, &hook, &hdiag);
    if (err != LV_OK) {
        (void)pthread_mutex_destroy(&state->lock);
        free(state);
        return err;
    }
    atomic_store_explicit(&state->active, 1u, memory_order_release);
    if (pthread_mutex_lock(&ts_service_lock) != 0) {
        atomic_store_explicit(&state->active, 0u, memory_order_release);
        return ts_fail(&hdiag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "type service lookup lock failed", __LINE__);
    }
    state->service_next = ts_service_head;
    ts_service_head = state;
    pthread_mutex_unlock(&ts_service_lock);
    *out_state = state;
    *out_ops = &state->ops;
    return LV_OK;
}

lv_err lvmps_type_plugin_fini(void *state)
{
    ts_state *s = (ts_state *)state;
    uint32_t i;

    if (s == NULL) {
        return LV_OK;
    }
    atomic_store_explicit(&s->active, 0u, memory_order_release);
    if (pthread_mutex_lock(&ts_service_lock) == 0) {
        ts_state **link = &ts_service_head;
        while (*link != NULL && *link != s) {
            link = &(*link)->service_next;
        }
        if (*link == s) {
            *link = s->service_next;
        }
        pthread_mutex_unlock(&ts_service_lock);
    }
    for (i = 0u; i < (uint32_t)TS_MAX_TYPES; ++i) {
        ts_type_slot_free_model(&s->types[i]);
    }
    (void)pthread_mutex_destroy(&s->lock);
    free(s);
    return LV_OK;
}
