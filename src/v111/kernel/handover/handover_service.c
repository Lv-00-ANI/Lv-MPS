/* lv-MPS v1.11 kernel service: slot handover state machine (M3).
 *
 * Implements include/lvmps/kernel/handover.h on the shared slots registry of
 * the same kplug.slots_handover instance. See handover_internal.h for the
 * shared layout and the callback conventions. All public mutations validate
 * the governance control record, the phase and the slot binding generation.
 * Callbacks (revalidate/probe/state_export/state_restore) always run outside
 * both the handover and slots locks; a per-record busy flag serialises the
 * in-flight callback window so concurrent mutations fail closed.
 */
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>

#include "../../internal/handover/handover_internal.h"

#include <stdlib.h>
#include <string.h>

#define HO_STEP_PREPARE 0
#define HO_STEP_DRAIN 1
#define HO_STEP_FENCE 2
#define HO_STEP_COMMIT 3
#define HO_STEP_ABORT 4
#define HO_STEP_RETIRE 5

/* ------------------------------------------------------------- utilities */

static lv_err ho_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *location, const char *detail) {
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_HANDOVER_COMPONENT;
        diag->component_version = 1u;
        diag->location = location;
        diag->detail = detail;
    }
    return err;
}

static lv_mono_time ho_now(void) {
    lv_mono_time t;
    memset(&t, 0, sizeof(t));
    (void)lvmps_clock_mono(&t);
    return t;
}

static int ho_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static int ho_op_eq(lv_op_id a, lv_op_id b) {
    return a.issuance_domain == b.issuance_domain &&
           a.boot_generation == b.boot_generation && a.sequence == b.sequence;
}

static int ho_ev_present(const lv_evidence *ev) {
    return ev->kind != (uint32_t)LV_EVIDENCE_NONE || ev->data != NULL ||
           ev->len > 0u || ev->digest != 0u;
}

static void ho_ev_copy(lv_evidence *dst, lv_handover_evbuf *buf,
                       const lv_evidence *src) {
    memset(buf, 0, sizeof(*buf));
    *dst = *src;
    if (src->data != NULL && src->len > 0u) {
        size_t n = src->len > (size_t)LVMPS_HANDOVER_EVIDENCE_MAX
                       ? (size_t)LVMPS_HANDOVER_EVIDENCE_MAX
                       : src->len;
        memcpy(buf->bytes, src->data, n);
        dst->data = buf->bytes;
        dst->len = n;
    } else {
        dst->data = NULL;
        dst->len = 0u;
    }
}

static void ho_ctl_copy(lv_handover_control *dst, lv_handover_evbuf *buf,
                        const lv_handover_control *src) {
    *dst = *src;
    ho_ev_copy(&dst->evidence, buf, &src->evidence);
}

static lv_err ho_ctl_check_struct(const lv_handover_control *ctl,
                                  lv_diag *diag) {
    if (ctl == NULL || ctl->struct_size != (uint32_t)sizeof(*ctl) ||
        ctl->flags != 0u || ctl->auth_version == 0u ||
        !lvmps_op_id_valid(ctl->op) || !lvmps_cell_id_valid(ctl->actor)) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.control", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    return LV_OK;
}

static lv_err ho_ctl_actor_live(lv_handover_service *st,
                                const lv_handover_control *ctl, lv_diag *diag) {
    lv_cell_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    err = lvmps_cell_core_get(st->cells, &ctl->actor, &info);
    if (err != LV_OK || (info.state != (uint32_t)LV_CELL_READY &&
                         info.state != (uint32_t)LV_CELL_RUNNING)) {
        return ho_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "handover.control", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    return LV_OK;
}

static lv_err ho_cell_live(lv_handover_service *st, lv_cell_id id,
                           lv_cell_info *out) {
    lv_cell_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    err = lvmps_cell_core_get(st->cells, &id, &info);
    if (err != LV_OK || (info.state != (uint32_t)LV_CELL_READY &&
                         info.state != (uint32_t)LV_CELL_RUNNING)) {
        return LV_E_STALE_HANDLE;
    }
    if (out != NULL) {
        *out = info;
    }
    return LV_OK;
}

/* ---------------------------------------------------- compatibility checks */

static int ho_pin_validate(const lv_type_pin *pin, int *out_present) {
    int present;
    present = pin->struct_size != 0u || pin->format != 0u ||
              pin->type_id != 0u || pin->type_version != 0u ||
              pin->content_hash != 0u || pin->reserved != 0u;
    *out_present = present;
    if (!present) {
        return 1; /* all-zero = absent pin, valid */
    }
    return pin->struct_size == (uint32_t)sizeof(*pin) &&
           pin->format == LVMPS_TYPE_PIN_FORMAT_V1 && pin->reserved == 0u &&
           pin->type_id != 0u && pin->type_version != 0u &&
           pin->content_hash != 0u;
}

static int ho_pin_equal(const lv_type_pin *a, const lv_type_pin *b) {
    int pa = 0;
    int pb = 0;
    if (!ho_pin_validate(a, &pa) || !ho_pin_validate(b, &pb)) {
        return 0;
    }
    if (pa != pb) {
        return 0;
    }
    if (!pa) {
        return 1;
    }
    return a->type_id == b->type_id && a->type_version == b->type_version &&
           a->content_hash == b->content_hash;
}

static lv_err ho_check_baseline(lv_handover_service *st,
                                const lv_handover_prepare *spec,
                                uint32_t old_class, lv_diag *diag) {
    const lv_handover_baseline_decl *b = &spec->baseline;
    size_t excl_len;

    if (b->struct_size != (uint32_t)sizeof(*b) || b->flags != 0u ||
        b->reserved != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (b->exclusions == NULL) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    excl_len = strnlen(b->exclusions, (size_t)LVMPS_HANDOVER_TEXT_MAX + 1u);
    if (excl_len == 0u || excl_len > (size_t)LVMPS_HANDOVER_TEXT_MAX) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if ((b->scope & ~(uint32_t)LV_HANDOVER_BASELINE_MASK) != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (b->digest_algo > (uint32_t)LVMPS_HANDOVER_DIGEST_FNV1A64) {
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_BASELINE);
    }
    if (old_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        if (st->state_export == NULL || st->state_restore == NULL) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_BASELINE);
        }
        if (b->format == 0u ||
            b->digest_algo != (uint32_t)LVMPS_HANDOVER_DIGEST_FNV1A64 ||
            b->scope == 0u) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_VERSION_MISMATCH, "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_BASELINE);
        }
    } else {
        if (b->digest_algo != (uint32_t)LVMPS_HANDOVER_DIGEST_NONE) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_VERSION_MISMATCH, "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_BASELINE);
        }
    }
    return LV_OK;
}

static lv_err ho_check_compat(lv_handover_service *st,
                              const lv_slot_entry *slot,
                              const lv_handover_prepare *spec,
                              lv_diag *diag) {
    const lv_handover_compat *c = &spec->compat;
    uint32_t old_class = slot->handover_class;
    uint32_t new_class = c->new_handover_class;
    uint32_t flags = c->flags;
    int old_present = 0;
    int new_present = 0;
    int changed_type;
    int changed_auth;
    int changed_constraint;
    int changed_disposal;
    int changed_mode;
    int controlled;

    if (c->struct_size != (uint32_t)sizeof(*c) ||
        (flags & ~(uint32_t)LV_HANDOVER_COMPAT_MASK) != 0u ||
        c->reserved != 0u || c->reserved2 != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (spec->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        c->old_handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        c->new_handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (slot->handover_class == (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN ||
        spec->handover_class == (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN ||
        new_class == (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_CLASS);
    }
    if (spec->handover_class != slot->handover_class ||
        c->old_handover_class != slot->handover_class) {
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
    }
    if (c->old_mode != (uint32_t)LV_MODE_RESTRICTED &&
        c->old_mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (c->new_mode != (uint32_t)LV_MODE_RESTRICTED &&
        c->new_mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (c->old_protocol_version != slot->protocol_version ||
        c->old_protocol_content_hash != slot->content_hash ||
        c->old_protocol_interface_hash != slot->interface_hash) {
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    if (c->new_protocol_version == 0u || c->new_protocol_content_hash == 0u ||
        c->new_protocol_interface_hash == 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (!ho_pin_validate(&c->old_type_pin, &old_present) ||
        !ho_pin_validate(&c->new_type_pin, &new_present)) {
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
    }
    /* A changed required interface can never be crossed by a handover. */
    if (c->new_protocol_interface_hash != c->old_protocol_interface_hash) {
        return ho_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
    }
    if (c->new_protocol_content_hash != c->old_protocol_content_hash) {
        if ((flags & (uint32_t)LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE) == 0u) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
        }
        if (!ho_ev_present(&c->definition_additive_evidence)) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_CONTROL);
        }
        if (c->new_protocol_version == c->old_protocol_version) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
        }
    } else {
        if ((flags & (uint32_t)LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE) != 0u &&
            !ho_ev_present(&c->definition_additive_evidence)) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_CONTROL);
        }
        if (c->new_protocol_version != c->old_protocol_version) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
        }
    }
    changed_type = !ho_pin_equal(&c->old_type_pin, &c->new_type_pin);
    changed_auth = c->old_auth_version != c->new_auth_version;
    changed_constraint =
        c->old_constraint_version != c->new_constraint_version;
    changed_disposal = c->old_disposal_version != c->new_disposal_version;
    changed_mode = c->old_mode != c->new_mode;
    controlled = (flags & (uint32_t)LV_HANDOVER_COMPAT_CONTROLLED_UPDATE) != 0u;
    if (changed_type || changed_auth || changed_constraint || changed_disposal ||
        changed_mode) {
        if (!controlled) {
            if (changed_type) {
                return ho_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH, "handover.prepare",
                               LVMPS_DETAIL_HANDOVER_COMPAT);
            }
            return ho_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_CONSTRAINT_CHANGED, "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_COMPAT);
        }
        if (!lvmps_op_id_valid(c->controlled_update_op) ||
            !ho_ev_present(&c->controlled_update_evidence)) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_CONTROL);
        }
    } else if (controlled) {
        if (!lvmps_op_id_valid(c->controlled_update_op) ||
            !ho_ev_present(&c->controlled_update_evidence)) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_CONTROL);
        }
    }
    /* Handover class rules. */
    if (new_class == (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        (old_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE &&
         new_class != (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE)) {
        if ((flags & (uint32_t)LV_HANDOVER_COMPAT_STATE_LOSS_ACK) == 0u) {
            return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "handover.prepare", LVMPS_DETAIL_HANDOVER_COMPAT);
        }
    }
    if (old_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE &&
        (st->state_export == NULL || st->state_restore == NULL)) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_BASELINE);
    }
    if (new_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE &&
        st->state_restore == NULL) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_BASELINE);
    }
    return ho_check_baseline(st, spec, old_class, diag);
}

static lv_err ho_check_candidate(lv_handover_service *st,
                                 const lv_slot_entry *slot,
                                 lv_cell_id candidate, uint32_t candidate_kind,
                                 lv_cell_id old_provider, uint64_t pv,
                                 uint64_t ch, lv_diag *diag) {
    lv_cell_info info;
    lv_err err;
    if (candidate_kind != (uint32_t)LV_PROVIDER_DIRECT &&
        candidate_kind != (uint32_t)LV_PROVIDER_BROKER) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_cell_live(st, candidate, &info);
    if (err != LV_OK) {
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_PROVIDER);
    }
    if (ho_cell_eq(candidate, old_provider)) {
        return ho_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_PROVIDER);
    }
    if (candidate.realm != slot->realm) {
        return ho_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_PROVIDER);
    }
    if (candidate_kind == (uint32_t)LV_PROVIDER_BROKER) {
        lv_cell_id backend;
        uint64_t bgen;
        err = lvmps_slots_internal_broker_current_locked(
            st->slots, candidate, pv, ch, &backend, &bgen);
        if (err == LV_E_NOT_READY) {
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_PROVIDER);
        }
        if (err != LV_OK) {
            return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_PROVIDER);
        }
        err = ho_cell_live(st, backend, &info);
        if (err != LV_OK || backend.realm != slot->realm) {
            return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           "handover.prepare",
                           LVMPS_DETAIL_HANDOVER_PROVIDER);
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------------ record ops */

static lv_handover_record *ho_find_record_locked(lv_handover_service *st,
                                                 uint64_t handover_id) {
    uint32_t i;
    for (i = 0u; i < st->cap_handovers; ++i) {
        if (st->records[i].used != 0u &&
            st->records[i].handover_id == handover_id) {
            return &st->records[i];
        }
    }
    return NULL;
}

static lv_handover_record *ho_find_free_locked(lv_handover_service *st) {
    uint32_t i;
    for (i = 0u; i < st->cap_handovers; ++i) {
        if (st->records[i].used == 0u) {
            return &st->records[i];
        }
    }
    return NULL;
}

/* Returns the record and step owning an operation id, or NULL when unused. */
static lv_handover_record *ho_op_owner_locked(lv_handover_service *st,
                                              lv_op_id op, int *out_step) {
    uint32_t i;
    for (i = 0u; i < st->cap_handovers; ++i) {
        lv_handover_record *r = &st->records[i];
        if (r->used == 0u) {
            continue;
        }
        if (ho_op_eq(r->prepare_ctl.op, op)) {
            *out_step = HO_STEP_PREPARE;
            return r;
        }
        if (ho_op_eq(r->drain_ctl.op, op)) {
            *out_step = HO_STEP_DRAIN;
            return r;
        }
        if (ho_op_eq(r->fence_ctl.op, op)) {
            *out_step = HO_STEP_FENCE;
            return r;
        }
        if (ho_op_eq(r->commit_ctl.op, op)) {
            *out_step = HO_STEP_COMMIT;
            return r;
        }
        if (ho_op_eq(r->abort_ctl.op, op)) {
            *out_step = HO_STEP_ABORT;
            return r;
        }
        if (ho_op_eq(r->retire_ctl.op, op)) {
            *out_step = HO_STEP_RETIRE;
            return r;
        }
    }
    *out_step = -1;
    return NULL;
}

static void ho_fill_info(const lv_handover_service *st,
                         const lv_handover_record *r,
                         lv_handover_info *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->phase = r->phase;
    out->handover_class = r->handover_class;
    out->handover_id = r->handover_id;
    out->slot_id = r->slot_id;
    out->slot_epoch = r->slot_epoch;
    out->old_binding_gen = r->old_binding_gen;
    out->new_binding_gen = r->new_binding_gen;
    out->restored_binding_gen = r->restored_binding_gen;
    out->old_provider_kind = r->old_provider_kind;
    out->new_provider_kind = r->new_provider_kind;
    out->old_provider = r->old_provider;
    out->candidate = r->candidate;
    out->compat = r->compat;
    out->baseline = r->baseline_decl;
    out->baseline.exclusions = r->exclusions;
    out->baseline_format = r->baseline_format;
    out->baseline_digest_algo = r->baseline_digest_algo;
    out->baseline_len = r->baseline_len;
    out->baseline_digest = r->baseline_digest;
    out->prepare_ctl = r->prepare_ctl;
    out->drain_ctl = r->drain_ctl;
    out->fence_ctl = r->fence_ctl;
    out->commit_ctl = r->commit_ctl;
    out->abort_ctl = r->abort_ctl;
    out->retire_ctl = r->retire_ctl;
    out->decision_op = r->decision_op;
    out->takeover_evidence = r->takeover_evidence;
    out->abort_evidence = r->abort_evidence;
    out->retire_evidence = r->retire_evidence;
    out->last_counts = r->last_counts;
    out->last_revalidate = r->last_revalidate;
    out->last_error = r->last_error;
    out->last_reason = r->last_reason;
    out->retire_pending = r->retire_pending;
    out->residual_items = r->residual_items;
    out->cleanup_ref = r->cleanup_ref;
    out->created_at = r->created_at;
    out->drained_at = r->drained_at;
    out->fenced_at = r->fenced_at;
    out->committed_at = r->committed_at;
    out->retired_at = r->retired_at;
    out->aborted_at = r->aborted_at;
    out->updated_at = r->updated_at;
    (void)st;
}

static int ho_out_ok(const void *out, size_t size) {
    uint32_t declared;
    if (out == NULL) {
        return 0;
    }
    memcpy(&declared, out, sizeof(declared));
    return declared == 0u || declared == (uint32_t)size;
}

static lv_err ho_run_revalidate(lv_handover_service *st,
                                const lv_handover_info *info, uint32_t point,
                                lv_hook_decision *out_dec,
                                lv_reason *out_reason) {
    lv_hook_decision dec;
    lv_err err;
    memset(&dec, 0, sizeof(dec));
    lvmps_diag_clear(&dec.diag);
    err = st->revalidate(st->revalidate_ctx, info, &info->compat, point, &dec);
    if (err != LV_OK) {
        if (dec.status == LV_OK) {
            dec.status = err;
        }
        *out_dec = dec;
        *out_reason =
            dec.reason != LV_REASON_NONE ? dec.reason : LV_REASON_NOT_READY;
        return err;
    }
    if (dec.status != LV_OK) {
        *out_dec = dec;
        *out_reason =
            dec.reason != LV_REASON_NONE ? dec.reason : LV_REASON_NOT_READY;
        return dec.status;
    }
    if (dec.verdict == (lv_tri)LV_TRI_LEGAL) {
        *out_dec = dec;
        *out_reason = dec.reason;
        return LV_OK;
    }
    if (dec.verdict == (lv_tri)LV_TRI_PROBLEM) {
        *out_dec = dec;
        *out_reason = LV_REASON_OUT_OF_SCOPE;
        return LV_E_OUT_OF_SCOPE;
    }
    *out_dec = dec;
    *out_reason = LV_REASON_UNDECIDABLE;
    return LV_E_UNJUDGED;
}

static lv_err ho_run_probe(lv_handover_service *st,
                           const lv_handover_info *info,
                           lv_handover_counts *out_counts,
                           lv_reason *out_reason) {
    lv_handover_counts c;
    lv_err err;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    err = st->probe(st->probe_ctx, info, &c);
    if (err != LV_OK) {
        *out_reason = LV_REASON_NOT_READY;
        return err;
    }
    if (c.struct_size != 0u && c.struct_size != (uint32_t)sizeof(c)) {
        *out_reason = LV_REASON_VERSION_MISMATCH;
        return LV_E_TYPE_MISMATCH;
    }
    c.struct_size = (uint32_t)sizeof(c);
    c.flags = 0u;
    *out_counts = c;
    *out_reason = LV_REASON_NONE;
    return LV_OK;
}

static lv_err ho_slot_lease_count(lv_handover_service *st, uint64_t slot_id,
                                  uint64_t gen, int all_gens, int before_gen,
                                  uint64_t *out_count) {
    lv_err err = LV_OK;
    *out_count = 0u;
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (all_gens) {
        *out_count = lvmps_slots_internal_live_leases_locked(
            st->slots, slot_id, 0u, 1);
    } else if (before_gen) {
        *out_count = lvmps_slots_internal_live_leases_before_locked(
            st->slots, slot_id, gen);
    } else {
        *out_count = lvmps_slots_internal_live_leases_locked(
            st->slots, slot_id, gen, 0);
    }
    pthread_mutex_unlock(&st->slots->lock);
    return err;
}

static uint64_t ho_max_u64(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}

/* Prepare callback snapshot (record does not exist yet). */
static void ho_prepare_info(const lv_slots_service *slots,
                            const lv_slot_entry *slot,
                            const lv_handover_prepare *spec,
                            lv_handover_info *info) {
    memset(info, 0, sizeof(*info));
    info->struct_size = (uint32_t)sizeof(*info);
    info->phase = (uint32_t)LV_HANDOVER_PHASE_DRAINING;
    info->handover_class = slot->handover_class;
    info->handover_id = 0u;
    info->slot_id = slot->slot_id;
    info->slot_epoch = slot->slot_epoch;
    info->old_binding_gen = slot->binding_gen;
    info->new_binding_gen = 0u;
    info->restored_binding_gen = 0u;
    info->old_provider_kind = slot->provider_kind;
    info->new_provider_kind = spec->candidate_kind;
    info->old_provider = slot->provider;
    info->candidate = spec->candidate;
    info->compat = spec->compat;
    info->baseline = spec->baseline;
    info->baseline_format = spec->baseline.format;
    info->baseline_digest_algo = spec->baseline.digest_algo;
    info->prepare_ctl = spec->control;
    info->created_at = ho_now();
    info->updated_at = info->created_at;
    (void)slots;
}

/* ----------------------------------------------------------- prepare impl */

static lv_err handover_prepare_impl(lv_handover_service *st,
                                    const lv_handover_prepare *spec,
                                    lv_handover_info *out, lv_diag *diag) {
    lv_slot_entry *slot = NULL;
    lv_handover_record *rec = NULL;
    lv_handover_record *owner = NULL;
    int owner_step = -1;
    lv_handover_info tmp;
    lv_hook_decision dec;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;

    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->slot_id == 0u || spec->expected_binding_gen == 0u ||
        !lvmps_cell_id_valid(spec->candidate) ||
        (spec->candidate_kind != (uint32_t)LV_PROVIDER_DIRECT &&
         spec->candidate_kind != (uint32_t)LV_PROVIDER_BROKER) ||
        spec->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (spec->compat.struct_size != (uint32_t)sizeof(spec->compat) ||
        spec->baseline.struct_size != (uint32_t)sizeof(spec->baseline)) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_ctl_check_struct(&spec->control, diag);
    if (err != LV_OK) {
        return err;
    }

    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u || st->slots->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    owner = ho_op_owner_locked(st, spec->control.op, &owner_step);
    if (owner != NULL) {
        if (owner_step == HO_STEP_PREPARE && owner->slot_id == spec->slot_id &&
            ho_cell_eq(owner->candidate, spec->candidate) &&
            owner->old_binding_gen == spec->expected_binding_gen &&
            ho_cell_eq(owner->prepare_ctl.actor, spec->control.actor)) {
            ho_fill_info(st, owner, out);
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    if (ho_find_free_locked(st) == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_CAPACITY);
    }
    err = ho_ctl_actor_live(st, &spec->control, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, spec->slot_id, &slot);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    if (slot->state != (uint32_t)LV_SLOT_STATE_BOUND) {
        lv_err serr =
            (slot->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
             slot->state == (uint32_t)LV_SLOT_STATE_DRAINED)
                ? LV_E_DRAINING
                : LV_E_NOT_READY;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, serr, LV_REASON_NOT_READY, "handover.prepare",
                       LVMPS_DETAIL_HANDOVER_SLOT);
    }
    if (slot->binding_gen != spec->expected_binding_gen) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    {
        /* Only one in-flight handover per slot. A COMMITTED record no longer
         * blocks a new handover (new handover after commit), but DRAINING /
         * DRAINED / FENCED do even though FENCED keeps the slot BOUND. */
        uint32_t ri;
        for (ri = 0u; ri < st->cap_handovers; ++ri) {
            const lv_handover_record *other = &st->records[ri];
            if (other->used != 0u && other->slot_id == slot->slot_id &&
                (other->phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING ||
                 other->phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED ||
                 other->phase == (uint32_t)LV_HANDOVER_PHASE_FENCED)) {
                pthread_mutex_unlock(&st->slots->lock);
                pthread_mutex_unlock(&st->lock);
                return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                               "handover.prepare",
                               LVMPS_DETAIL_HANDOVER_PHASE);
            }
        }
    }
    err = ho_check_compat(st, slot, spec, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    err = ho_check_candidate(st, slot, spec->candidate, spec->candidate_kind,
                             slot->provider, spec->compat.new_protocol_version,
                             spec->compat.new_protocol_content_hash, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    ho_prepare_info(st->slots, slot, spec, &tmp);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);

    memset(&dec, 0, sizeof(dec));
    err = ho_run_revalidate(st, &tmp, (uint32_t)LV_HANDOVER_POINT_PREPARE, &dec,
                            &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->revalidate_rejects++;
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, err, reason, "handover.prepare",
                       LVMPS_DETAIL_HANDOVER_REVALIDATE);
    }

    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, spec->slot_id, &slot);
    if (err != LV_OK || slot->state != (uint32_t)LV_SLOT_STATE_BOUND ||
        slot->binding_gen != spec->expected_binding_gen ||
        !ho_cell_eq(slot->provider, tmp.old_provider) ||
        slot->provider_kind != tmp.old_provider_kind) {
        int drained = (slot != NULL &&
                       (slot->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
                        slot->state == (uint32_t)LV_SLOT_STATE_DRAINED));
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, drained ? LV_E_DRAINING : LV_E_STALE_HANDLE,
                       drained ? LV_REASON_NOT_READY : LV_REASON_BINDING_STALE,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    rec = ho_find_free_locked(st);
    if (rec == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       "handover.capacity", LVMPS_DETAIL_HANDOVER_CAPACITY);
    }
    memset(rec, 0, sizeof(*rec));
    rec->used = 1u;
    rec->busy = 0u;
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_DRAINING;
    rec->handover_class = slot->handover_class;
    rec->handover_id = st->next_handover_id + 1u;
    if (rec->handover_id == 0u) {
        rec->handover_id = 1u;
    }
    st->next_handover_id = rec->handover_id;
    rec->slot_id = slot->slot_id;
    rec->slot_epoch = slot->slot_epoch;
    rec->old_binding_gen = slot->binding_gen;
    rec->new_binding_gen = 0u;
    rec->restored_binding_gen = 0u;
    rec->old_provider_kind = slot->provider_kind;
    rec->new_provider_kind = spec->candidate_kind;
    rec->old_provider = slot->provider;
    rec->candidate = spec->candidate;
    rec->compat = spec->compat;
    ho_ev_copy(&rec->compat.controlled_update_evidence, &rec->compat_ctrl_ev,
               &spec->compat.controlled_update_evidence);
    ho_ev_copy(&rec->compat.definition_additive_evidence, &rec->compat_add_ev,
               &spec->compat.definition_additive_evidence);
    rec->baseline_decl = spec->baseline;
    memcpy(rec->exclusions, spec->baseline.exclusions,
           strnlen(spec->baseline.exclusions,
                   (size_t)LVMPS_HANDOVER_TEXT_MAX + 1u) +
               1u);
    rec->baseline_decl.exclusions = rec->exclusions;
    ho_ctl_copy(&rec->prepare_ctl, &rec->prepare_ctl_ev, &spec->control);
    rec->baseline_format = spec->baseline.format;
    rec->baseline_digest_algo = spec->baseline.digest_algo;
    rec->created_at = ho_now();
    rec->updated_at = rec->created_at;
    slot->state = (uint32_t)LV_SLOT_STATE_DRAINING;
    st->prepared++;
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);
    ho_fill_info(st, rec, out);
    return LV_OK;
}

static lv_err handover_op_prepare(void *ctx, const lv_handover_prepare *spec,
                                  lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    lv_err err;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.prepare", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = handover_prepare_impl(st, spec, out, diag);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->prepare_rejects++;
            pthread_mutex_unlock(&st->lock);
        }
    }
    return err;
}

/* ------------------------------------------------------------- drain impl */

static lv_err handover_drain_impl(lv_handover_service *st, uint64_t handover_id,
                                  const lv_handover_control *control,
                                  lv_handover_info *out, lv_diag *diag) {
    lv_handover_record *rec;
    lv_handover_info info;
    lv_handover_counts counts;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;
    uint64_t old_leases = 0u;
    uint64_t new_leases = 0u;
    uint64_t old_inflight;
    int owner_step = -1;
    lv_handover_record *owner;

    err = ho_ctl_check_struct(control, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    owner = ho_op_owner_locked(st, control->op, &owner_step);
    if (owner != NULL) {
        if (owner == rec && owner_step == HO_STEP_DRAIN &&
            ho_cell_eq(rec->drain_ctl.actor, control->actor) &&
            rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINING) {
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    if (rec->busy != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_DRAIN);
    }
    if (rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINING) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (ho_ctl_actor_live(st, control, diag) != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    rec->busy = 1u;
    ho_fill_info(st, rec, &info);
    pthread_mutex_unlock(&st->lock);

    err = ho_run_probe(st, &info, &counts, &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_error = err;
            rec->last_reason = reason;
            rec->updated_at = ho_now();
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, err, reason, "handover.drain",
                       LVMPS_DETAIL_HANDOVER_DRAIN);
    }
    (void)ho_slot_lease_count(st, rec->slot_id, 0u, 1, 0, &old_leases);
    (void)ho_slot_lease_count(st, rec->slot_id, rec->new_binding_gen, 0, 0,
                              &new_leases);
    old_inflight = ho_max_u64(counts.old_in_flight, old_leases);
    counts.old_in_flight = old_inflight;
    counts.new_in_flight = ho_max_u64(counts.new_in_flight, new_leases);

    if (old_inflight != 0u || counts.old_pending_writes != 0u ||
        counts.old_background != 0u) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_counts = counts;
            st->drain_pending_observations++;
            rec->updated_at = ho_now();
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
        }
        return LV_OK; /* still DRAINING; caller polls again */
    }

    if (rec->handover_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        lv_bytes_out bout;
        uint8_t *buf = NULL;
        lv_diag sdiag;
        size_t got = 0u;
        memset(&bout, 0, sizeof(bout));
        lvmps_diag_clear(&sdiag);
        err = st->state_export(st->state_ctx, &info, &bout, &sdiag);
        if (err == LV_E_ARENA_FULL && bout.len > 0u) {
            got = bout.len;
        } else if (err == LV_OK) {
            got = bout.len;
        } else if (err != LV_OK) {
            if (pthread_mutex_lock(&st->lock) == 0) {
                rec->busy = 0u;
                rec->last_error = err;
                rec->last_reason = sdiag.reason;
                rec->last_counts = counts;
                rec->updated_at = ho_now();
                ho_fill_info(st, rec, out);
                pthread_mutex_unlock(&st->lock);
            }
            return ho_fail(diag, err, sdiag.reason, "handover.drain",
                           LVMPS_DETAIL_HANDOVER_BASELINE);
        }
        if (got > 0u) {
            buf = (uint8_t *)malloc(got);
            if (buf == NULL) {
                if (pthread_mutex_lock(&st->lock) == 0) {
                    rec->busy = 0u;
                    rec->last_error = LV_E_ARENA_FULL;
                    rec->last_reason = LV_REASON_CAPACITY;
                    rec->last_counts = counts;
                    rec->updated_at = ho_now();
                    ho_fill_info(st, rec, out);
                    pthread_mutex_unlock(&st->lock);
                }
                return ho_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                               "handover.drain",
                               LVMPS_DETAIL_HANDOVER_BASELINE);
            }
            memset(&bout, 0, sizeof(bout));
            bout.buf = buf;
            bout.cap = got;
            lvmps_diag_clear(&sdiag);
            err = st->state_export(st->state_ctx, &info, &bout, &sdiag);
            if (err != LV_OK || bout.len != got) {
                lv_err e2 = err != LV_OK ? err : LV_E_ARENA_FULL;
                free(buf);
                if (pthread_mutex_lock(&st->lock) == 0) {
                    rec->busy = 0u;
                    rec->last_error = e2;
                    rec->last_reason =
                        sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                                       : LV_REASON_INTERNAL;
                    rec->last_counts = counts;
                    rec->updated_at = ho_now();
                    ho_fill_info(st, rec, out);
                    pthread_mutex_unlock(&st->lock);
                }
                return ho_fail(diag, e2,
                               sdiag.reason != LV_REASON_NONE
                                   ? sdiag.reason
                                   : LV_REASON_INTERNAL,
                               "handover.drain",
                               LVMPS_DETAIL_HANDOVER_BASELINE);
            }
        }
        if (pthread_mutex_lock(&st->lock) != 0) {
            free(buf);
            return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "handover.drain", LVMPS_DETAIL_HANDOVER_ARGS);
        }
        if (rec->busy == 0u ||
            rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINING) {
            free(buf);
            pthread_mutex_unlock(&st->lock);
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.drain", LVMPS_DETAIL_HANDOVER_PHASE);
        }
        rec->baseline = buf;
        rec->baseline_len = (uint64_t)got;
        rec->baseline_format = rec->baseline_decl.format;
        rec->baseline_digest_algo = rec->baseline_decl.digest_algo;
        rec->baseline_digest =
            (uint64_t)lvmps_fnv1a64(buf, got);
        rec->baseline_frozen = 1u;
        if (pthread_mutex_lock(&st->slots->lock) == 0) {
            lv_slot_entry *slot = NULL;
            if (lvmps_slots_internal_find_locked(st->slots, rec->slot_id,
                                                 &slot) == LV_OK &&
                slot->state == (uint32_t)LV_SLOT_STATE_DRAINING) {
                slot->state = (uint32_t)LV_SLOT_STATE_DRAINED;
            }
            pthread_mutex_unlock(&st->slots->lock);
        }
    } else {
        if (pthread_mutex_lock(&st->lock) != 0) {
            return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           "handover.drain", LVMPS_DETAIL_HANDOVER_ARGS);
        }
        if (rec->busy == 0u ||
            rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINING) {
            pthread_mutex_unlock(&st->lock);
            return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           "handover.drain", LVMPS_DETAIL_HANDOVER_PHASE);
        }
        rec->baseline = NULL;
        rec->baseline_len = 0u;
        rec->baseline_format = rec->baseline_decl.format;
        rec->baseline_digest_algo = rec->baseline_decl.digest_algo;
        rec->baseline_digest = 0u;
        rec->baseline_frozen = 1u;
        if (pthread_mutex_lock(&st->slots->lock) == 0) {
            lv_slot_entry *slot = NULL;
            if (lvmps_slots_internal_find_locked(st->slots, rec->slot_id,
                                                 &slot) == LV_OK &&
                slot->state == (uint32_t)LV_SLOT_STATE_DRAINING) {
                slot->state = (uint32_t)LV_SLOT_STATE_DRAINED;
            }
            pthread_mutex_unlock(&st->slots->lock);
        }
    }
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_DRAINED;
    rec->drained_at = ho_now();
    rec->updated_at = rec->drained_at;
    rec->last_counts = counts;
    rec->last_error = LV_OK;
    rec->last_reason = LV_REASON_NONE;
    ho_ctl_copy(&rec->drain_ctl, &rec->drain_ctl_ev, control);
    rec->busy = 0u;
    st->drained++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_drain(void *ctx, uint64_t handover_id,
                                const lv_handover_control *control,
                                lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || control == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.drain", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    return handover_drain_impl(st, handover_id, control, out, diag);
}

/* ------------------------------------------------------------- fence impl */

static lv_err handover_fence_impl(lv_handover_service *st, uint64_t handover_id,
                                  const lv_handover_fence *spec,
                                  lv_handover_info *out, lv_diag *diag) {
    lv_handover_record *rec;
    lv_handover_info info;
    lv_hook_decision dec;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;
    int owner_step = -1;
    lv_handover_record *owner;
    lv_slot_entry *slot = NULL;
    uint64_t new_gen;

    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_ctl_check_struct(&spec->control, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!ho_ev_present(&spec->takeover_evidence)) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_STATE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    owner = ho_op_owner_locked(st, spec->control.op, &owner_step);
    if (owner != NULL) {
        if (owner == rec && owner_step == HO_STEP_FENCE &&
            ho_cell_eq(rec->fence_ctl.actor, spec->control.actor) &&
            (rec->phase == (uint32_t)LV_HANDOVER_PHASE_FENCED ||
             rec->phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED ||
             rec->phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED)) {
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    if (rec->busy != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (rec->phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_DRAIN);
    }
    if (rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINED) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    err = ho_ctl_actor_live(st, &spec->control, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot);
    if (err != LV_OK || slot->state != (uint32_t)LV_SLOT_STATE_DRAINED ||
        slot->binding_gen != rec->old_binding_gen) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    err = ho_check_candidate(st, slot, rec->candidate, rec->new_provider_kind,
                             rec->old_provider,
                             rec->compat.new_protocol_version,
                             rec->compat.new_protocol_content_hash, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    rec->busy = 1u;
    ho_fill_info(st, rec, &info);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);

    memset(&dec, 0, sizeof(dec));
    err = ho_run_revalidate(st, &info, (uint32_t)LV_HANDOVER_POINT_FENCE, &dec,
                            &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_revalidate = dec;
            ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
                       &dec.evidence);
            rec->last_error = err;
            rec->last_reason = reason;
            st->revalidate_rejects++;
            rec->updated_at = ho_now();
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, err, reason, "handover.fence",
                       LVMPS_DETAIL_HANDOVER_REVALIDATE);
    }
    if (rec->compat.new_handover_class ==
        (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        lv_bytes_in state;
        lv_diag sdiag;
        state.ptr = rec->baseline;
        state.len = (size_t)rec->baseline_len;
        lvmps_diag_clear(&sdiag);
        err = st->state_restore(st->state_ctx, &info, state, &sdiag);
        if (err != LV_OK) {
            if (pthread_mutex_lock(&st->lock) == 0) {
                rec->busy = 0u;
                rec->last_error = err;
                rec->last_reason = sdiag.reason;
                rec->updated_at = ho_now();
                pthread_mutex_unlock(&st->lock);
            }
            return ho_fail(diag, err,
                           sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                                          : LV_REASON_INTERNAL,
                           "handover.fence",
                           LVMPS_DETAIL_HANDOVER_BASELINE);
        }
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (rec->busy == 0u ||
        rec->phase != (uint32_t)LV_HANDOVER_PHASE_DRAINED) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot);
    if (err != LV_OK || slot->state != (uint32_t)LV_SLOT_STATE_DRAINED ||
        slot->binding_gen != rec->old_binding_gen) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    err = ho_check_candidate(st, slot, rec->candidate, rec->new_provider_kind,
                             rec->old_provider,
                             rec->compat.new_protocol_version,
                             rec->compat.new_protocol_content_hash, diag);
    if (err != LV_OK) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    /* Single atomic publish point. */
    new_gen = slot->binding_gen + 1u;
    if (new_gen == 0u) {
        new_gen = 1u;
    }
    slot->state = (uint32_t)LV_SLOT_STATE_BOUND;
    slot->provider = rec->candidate;
    slot->provider_kind = rec->new_provider_kind;
    slot->binding_gen = new_gen;
    slot->binding_flags = (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY;
    slot->protocol_version = rec->compat.new_protocol_version;
    slot->content_hash = rec->compat.new_protocol_content_hash;
    slot->interface_hash = rec->compat.new_protocol_interface_hash;
    slot->handover_class = rec->compat.new_handover_class;
    slot->bind_op = spec->control.op;
    slot->published_at = ho_now();

    rec->new_binding_gen = new_gen;
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_FENCED;
    rec->fenced_at = slot->published_at;
    rec->updated_at = rec->fenced_at;
    rec->last_revalidate = dec;
    ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
               &dec.evidence);
    ho_ev_copy(&rec->takeover_evidence, &rec->takeover_ev,
               &spec->takeover_evidence);
    ho_ctl_copy(&rec->fence_ctl, &rec->fence_ctl_ev, &spec->control);
    rec->last_error = LV_OK;
    rec->last_reason = LV_REASON_NONE;
    rec->busy = 0u;
    st->fenced_total++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_fence(void *ctx, uint64_t handover_id,
                                const lv_handover_fence *spec,
                                lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.fence", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    return handover_fence_impl(st, handover_id, spec, out, diag);
}

/* ------------------------------------------------------------ commit impl */

static lv_err handover_commit_impl(lv_handover_service *st,
                                   uint64_t handover_id,
                                   const lv_handover_commit *spec,
                                   lv_handover_info *out, lv_diag *diag) {
    lv_handover_record *rec;
    lv_handover_info info;
    lv_hook_decision dec;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;
    int owner_step = -1;
    lv_handover_record *owner;
    lv_slot_entry *slot = NULL;

    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_ctl_check_struct(&spec->control, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!lvmps_op_id_valid(spec->decision_op) ||
        !ho_ev_present(&spec->decision_evidence)) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_DECISION);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    owner = ho_op_owner_locked(st, spec->control.op, &owner_step);
    if (owner != NULL) {
        if (owner == rec && owner_step == HO_STEP_COMMIT &&
            ho_cell_eq(rec->commit_ctl.actor, spec->control.actor) &&
            (rec->phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED ||
             rec->phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED)) {
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    if (rec->busy != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (rec->phase != (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    err = ho_ctl_actor_live(st, &spec->control, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot);
    if (err != LV_OK || slot->state != (uint32_t)LV_SLOT_STATE_BOUND ||
        slot->binding_gen != rec->new_binding_gen ||
        !ho_cell_eq(slot->provider, rec->candidate)) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_SLOT);
    }
    err = ho_check_candidate(st, slot, rec->candidate, rec->new_provider_kind,
                             rec->old_provider,
                             rec->compat.new_protocol_version,
                             rec->compat.new_protocol_content_hash, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    rec->busy = 1u;
    ho_fill_info(st, rec, &info);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);

    memset(&dec, 0, sizeof(dec));
    err = ho_run_revalidate(st, &info, (uint32_t)LV_HANDOVER_POINT_COMMIT,
                            &dec, &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_revalidate = dec;
            ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
                       &dec.evidence);
            rec->last_error = err;
            rec->last_reason = reason;
            st->revalidate_rejects++;
            rec->updated_at = ho_now();
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, err, reason, "handover.commit",
                       LVMPS_DETAIL_HANDOVER_REVALIDATE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (rec->busy == 0u ||
        rec->phase != (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot);
    if (err != LV_OK || slot->state != (uint32_t)LV_SLOT_STATE_BOUND ||
        slot->binding_gen != rec->new_binding_gen ||
        !ho_cell_eq(slot->provider, rec->candidate)) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    err = ho_check_candidate(st, slot, rec->candidate, rec->new_provider_kind,
                             rec->old_provider,
                             rec->compat.new_protocol_version,
                             rec->compat.new_protocol_content_hash, diag);
    if (err != LV_OK) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    /* Commit: external effects become allowed; TRIAL_ONLY clears. */
    slot->binding_flags = 0u;
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_COMMITTED;
    rec->committed_at = ho_now();
    rec->updated_at = rec->committed_at;
    rec->decision_op = spec->decision_op;
    rec->last_revalidate = dec;
    ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
               &dec.evidence);
    ho_ev_copy(&rec->decision_evidence, &rec->decision_ev,
               &spec->decision_evidence);
    ho_ctl_copy(&rec->commit_ctl, &rec->commit_ctl_ev, &spec->control);
    rec->last_error = LV_OK;
    rec->last_reason = LV_REASON_NONE;
    rec->busy = 0u;
    st->committed_total++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_commit(void *ctx, uint64_t handover_id,
                                 const lv_handover_commit *spec,
                                 lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.commit", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    return handover_commit_impl(st, handover_id, spec, out, diag);
}

/* ------------------------------------------------------------- abort impl */

static lv_err ho_isolate(lv_handover_service *st, lv_handover_record *rec,
                         const lv_handover_abort *spec, lv_err err,
                         lv_reason reason, const lv_hook_decision *dec,
                         int have_dec, lv_handover_info *out, lv_diag *diag) {
    lv_slot_entry *slot = NULL;
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot) ==
        LV_OK) {
        slot->state = (uint32_t)LV_SLOT_STATE_DRAINED;
    }
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_ISOLATED;
    rec->last_error = err;
    rec->last_reason = reason;
    if (have_dec) {
        rec->last_revalidate = *dec;
        ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
                   &dec->evidence);
    }
    rec->aborted_at = ho_now();
    rec->updated_at = rec->aborted_at;
    rec->residual_items = 1u;
    rec->cleanup_ref = rec->handover_id;
    ho_ctl_copy(&rec->abort_ctl, &rec->abort_ctl_ev, &spec->control);
    ho_ev_copy(&rec->abort_evidence, &rec->abort_ev,
               ho_ev_present(&spec->cleanup_evidence)
                   ? &spec->cleanup_evidence
                   : &spec->candidate_stopped_evidence);
    if (ho_ev_present(&spec->candidate_stopped_evidence)) {
        ho_ev_copy(&rec->candidate_stopped_evidence,
                   &rec->candidate_stopped_ev,
                   &spec->candidate_stopped_evidence);
    }
    rec->busy = 0u;
    st->isolated_total++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);
    return ho_fail(diag, err, reason, "handover.abort",
                   LVMPS_DETAIL_HANDOVER_ABORT);
}

static lv_err handover_abort_impl(lv_handover_service *st,
                                  uint64_t handover_id,
                                  const lv_handover_abort *spec,
                                  lv_handover_info *out, lv_diag *diag) {
    lv_handover_record *rec;
    lv_handover_info info;
    lv_hook_decision dec;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;
    int owner_step = -1;
    lv_handover_record *owner;
    lv_slot_entry *slot = NULL;
    uint32_t start_phase;
    uint64_t restored_gen;

    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u ||
        spec->reason > (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_ctl_check_struct(&spec->control, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    owner = ho_op_owner_locked(st, spec->control.op, &owner_step);
    if (owner != NULL) {
        if (owner == rec && owner_step == HO_STEP_ABORT &&
            ho_cell_eq(rec->abort_ctl.actor, spec->control.actor)) {
            if (rec->phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED) {
                ho_fill_info(st, rec, out);
                pthread_mutex_unlock(&st->lock);
                return LV_OK;
            }
            if (rec->phase == (uint32_t)LV_HANDOVER_PHASE_ISOLATED) {
                lv_err last = rec->last_error != LV_OK ? rec->last_error
                                                        : LV_E_NOT_READY;
                lv_reason lr = rec->last_reason != LV_REASON_NONE
                                   ? rec->last_reason
                                   : LV_REASON_NOT_READY;
                ho_fill_info(st, rec, out);
                pthread_mutex_unlock(&st->lock);
                return ho_fail(diag, last, lr, "handover.abort",
                               LVMPS_DETAIL_HANDOVER_ABORT);
            }
        }
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_CONTROL);
    }
    if (rec->busy != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    start_phase = rec->phase;
    if (start_phase != (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
        start_phase != (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
        start_phase != (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    err = ho_ctl_actor_live(st, &spec->control, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (start_phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
        !ho_ev_present(&spec->candidate_stopped_evidence)) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_STATE);
    }
    rec->busy = 1u;
    if (start_phase == (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        if (pthread_mutex_lock(&st->slots->lock) == 0) {
            if (lvmps_slots_internal_find_locked(st->slots, rec->slot_id,
                                                 &slot) == LV_OK &&
                slot->state == (uint32_t)LV_SLOT_STATE_BOUND) {
                slot->state = (uint32_t)LV_SLOT_STATE_DRAINING;
            }
            pthread_mutex_unlock(&st->slots->lock);
        }
    }
    ho_fill_info(st, rec, &info);
    pthread_mutex_unlock(&st->lock);

    if (start_phase == (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        lv_handover_counts counts;
        uint64_t new_leases = 0u;
        uint64_t new_inflight;
        err = ho_run_probe(st, &info, &counts, &reason);
        if (err != LV_OK) {
            if (pthread_mutex_lock(&st->lock) == 0) {
                rec->busy = 0u;
                rec->last_error = err;
                rec->last_reason = reason;
                rec->updated_at = ho_now();
                pthread_mutex_unlock(&st->lock);
            }
            return ho_fail(diag, err, reason, "handover.abort",
                           LVMPS_DETAIL_HANDOVER_DRAIN);
        }
        (void)ho_slot_lease_count(st, rec->slot_id, rec->new_binding_gen, 0,
                                  0, &new_leases);
        new_inflight = ho_max_u64(counts.new_in_flight, new_leases);
        counts.new_in_flight = new_inflight;
        if (new_inflight != 0u || counts.new_pending_writes != 0u ||
            counts.new_background != 0u) {
            if (pthread_mutex_lock(&st->lock) == 0) {
                rec->busy = 0u;
                rec->last_counts = counts;
                rec->last_error = LV_E_DRAINING;
                rec->last_reason = LV_REASON_NOT_READY;
                st->drain_pending_observations++;
                rec->updated_at = ho_now();
                ho_fill_info(st, rec, out);
                pthread_mutex_unlock(&st->lock);
            }
            return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                           "handover.abort", LVMPS_DETAIL_HANDOVER_DRAIN);
        }
    }

    memset(&dec, 0, sizeof(dec));
    err = ho_run_revalidate(st, &info, (uint32_t)LV_HANDOVER_POINT_ABORT,
                            &dec, &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->revalidate_rejects++;
            pthread_mutex_unlock(&st->lock);
        }
        return ho_isolate(st, rec, spec, err, reason, &dec, 1, out, diag);
    }

    if (rec->baseline_frozen != 0u &&
        rec->handover_class ==
            (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        lv_bytes_in state;
        lv_diag sdiag;
        info.abort_ctl = spec->control;
        info.abort_ctl.evidence = spec->cleanup_evidence;
        info.abort_evidence = spec->cleanup_evidence;
        state.ptr = rec->baseline;
        state.len = (size_t)rec->baseline_len;
        lvmps_diag_clear(&sdiag);
        err = st->state_restore(st->state_ctx, &info, state, &sdiag);
        if (err != LV_OK) {
            return ho_isolate(
                st, rec, spec, err,
                sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                               : LV_REASON_INTERNAL,
                &dec, 1, out, diag);
        }
    }
    err = ho_cell_live(st, rec->old_provider, NULL);
    if (err != LV_OK) {
        return ho_isolate(st, rec, spec, err, LV_REASON_HANDLE_STALE, &dec, 1,
                          out, diag);
    }

    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (rec->busy == 0u || rec->phase != start_phase) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (pthread_mutex_lock(&st->slots->lock) != 0) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = lvmps_slots_internal_find_locked(st->slots, rec->slot_id, &slot);
    if (err != LV_OK) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_isolate(st, rec, spec, LV_E_STALE_HANDLE,
                          LV_REASON_HANDLE_STALE, &dec, 1, out, diag);
    }
    if (start_phase == (uint32_t)LV_HANDOVER_PHASE_FENCED) {
        if (slot->binding_gen != rec->new_binding_gen ||
            !ho_cell_eq(slot->provider, rec->candidate) ||
            (slot->state != (uint32_t)LV_SLOT_STATE_DRAINING &&
             slot->state != (uint32_t)LV_SLOT_STATE_BOUND)) {
            rec->busy = 0u;
            pthread_mutex_unlock(&st->slots->lock);
            pthread_mutex_unlock(&st->lock);
            return ho_isolate(st, rec, spec, LV_E_STALE_HANDLE,
                              LV_REASON_BINDING_STALE, &dec, 1, out, diag);
        }
    } else if (slot->binding_gen != rec->old_binding_gen) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->slots->lock);
        pthread_mutex_unlock(&st->lock);
        return ho_isolate(st, rec, spec, LV_E_STALE_HANDLE,
                          LV_REASON_BINDING_STALE, &dec, 1, out, diag);
    }
    /* Republish the old provider at a NEW binding generation. */
    restored_gen = slot->binding_gen + 1u;
    if (restored_gen == 0u) {
        restored_gen = 1u;
    }
    slot->state = (uint32_t)LV_SLOT_STATE_BOUND;
    slot->provider = rec->old_provider;
    slot->provider_kind = rec->old_provider_kind;
    slot->binding_gen = restored_gen;
    slot->binding_flags = 0u;
    slot->protocol_version = rec->compat.old_protocol_version;
    slot->content_hash = rec->compat.old_protocol_content_hash;
    slot->interface_hash = rec->compat.old_protocol_interface_hash;
    slot->handover_class = rec->handover_class;
    slot->bind_op = spec->control.op;
    slot->published_at = ho_now();

    rec->restored_binding_gen = restored_gen;
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_ABORTED;
    rec->aborted_at = slot->published_at;
    rec->updated_at = rec->aborted_at;
    rec->last_revalidate = dec;
    ho_ev_copy(&rec->last_revalidate.evidence, &rec->last_reval_ev,
               &dec.evidence);
    rec->last_error = LV_OK;
    rec->last_reason = spec->reason;
    rec->residual_items = 0u;
    rec->cleanup_ref = 0u;
    ho_ctl_copy(&rec->abort_ctl, &rec->abort_ctl_ev, &spec->control);
    ho_ev_copy(&rec->abort_evidence, &rec->abort_ev,
               ho_ev_present(&spec->cleanup_evidence)
                   ? &spec->cleanup_evidence
                   : &spec->candidate_stopped_evidence);
    if (ho_ev_present(&spec->candidate_stopped_evidence)) {
        ho_ev_copy(&rec->candidate_stopped_evidence,
                   &rec->candidate_stopped_ev,
                   &spec->candidate_stopped_evidence);
    }
    rec->busy = 0u;
    st->aborted_total++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->slots->lock);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_abort(void *ctx, uint64_t handover_id,
                                const lv_handover_abort *spec,
                                lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    lv_err err;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.abort", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = handover_abort_impl(st, handover_id, spec, out, diag);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->abort_rejects++;
            pthread_mutex_unlock(&st->lock);
        }
    }
    return err;
}

/* ------------------------------------------------------------ retire impl */

static lv_err handover_retire_impl(lv_handover_service *st,
                                   uint64_t handover_id,
                                   const lv_handover_retire *spec,
                                   lv_handover_info *out, lv_diag *diag) {
    lv_handover_record *rec;
    lv_handover_info info;
    lv_handover_counts counts;
    lv_reason reason = LV_REASON_NONE;
    lv_err err;
    int owner_step = -1;
    lv_handover_record *owner;
    uint64_t old_leases = 0u;
    uint64_t old_inflight;

    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    err = ho_ctl_check_struct(&spec->control, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    owner = ho_op_owner_locked(st, spec->control.op, &owner_step);
    if (owner != NULL) {
        if (owner == rec && owner_step == HO_STEP_RETIRE &&
            ho_cell_eq(rec->retire_ctl.actor, spec->control.actor) &&
            rec->phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED) {
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        if (!(owner == rec && owner_step == HO_STEP_RETIRE &&
              ho_cell_eq(rec->retire_ctl.actor, spec->control.actor) &&
              rec->phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED)) {
            pthread_mutex_unlock(&st->lock);
            return ho_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           "handover.retire", LVMPS_DETAIL_HANDOVER_CONTROL);
        }
    }
    if (rec->busy != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    if (rec->phase != (uint32_t)LV_HANDOVER_PHASE_COMMITTED) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    err = ho_ctl_actor_live(st, &spec->control, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    rec->busy = 1u;
    ho_fill_info(st, rec, &info);
    pthread_mutex_unlock(&st->lock);

    err = ho_run_probe(st, &info, &counts, &reason);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_error = err;
            rec->last_reason = reason;
            rec->updated_at = ho_now();
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, err, reason, "handover.retire",
                       LVMPS_DETAIL_HANDOVER_RETIRE);
    }
    (void)ho_slot_lease_count(st, rec->slot_id, rec->new_binding_gen, 0, 1,
                              &old_leases);
    old_inflight = ho_max_u64(counts.old_in_flight, old_leases);
    counts.old_in_flight = old_inflight;
    if (old_inflight != 0u || counts.old_pending_writes != 0u ||
        counts.old_background != 0u) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            rec->busy = 0u;
            rec->last_counts = counts;
            rec->retire_pending = 1u;
            rec->residual_items = 1u;
            rec->cleanup_ref = rec->handover_id;
            rec->last_error = LV_E_DRAINING;
            rec->last_reason = LV_REASON_NOT_READY;
            rec->updated_at = ho_now();
            ho_ctl_copy(&rec->retire_ctl, &rec->retire_ctl_ev, &spec->control);
            ho_ev_copy(&rec->retire_evidence, &rec->retire_ev,
                       &spec->cleanup_evidence);
            ho_fill_info(st, rec, out);
            pthread_mutex_unlock(&st->lock);
        }
        return ho_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_RETIRE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (rec->busy == 0u ||
        rec->phase != (uint32_t)LV_HANDOVER_PHASE_COMMITTED) {
        rec->busy = 0u;
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_PHASE);
    }
    rec->phase = (uint32_t)LV_HANDOVER_PHASE_RETIRED;
    rec->retired_at = ho_now();
    rec->updated_at = rec->retired_at;
    rec->retire_pending = 0u;
    rec->residual_items = 0u;
    rec->cleanup_ref = 0u;
    rec->last_counts = counts;
    rec->last_error = LV_OK;
    rec->last_reason = LV_REASON_NONE;
    ho_ctl_copy(&rec->retire_ctl, &rec->retire_ctl_ev, &spec->control);
    ho_ev_copy(&rec->retire_evidence, &rec->retire_ev,
               &spec->cleanup_evidence);
    rec->busy = 0u;
    st->retired_total++;
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_retire(void *ctx, uint64_t handover_id,
                                 const lv_handover_retire *spec,
                                 lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.retire", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    return handover_retire_impl(st, handover_id, spec, out, diag);
}

/* --------------------------------------------------------- get / baseline */

static lv_err handover_op_get(void *ctx, uint64_t handover_id,
                              lv_handover_info *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    lv_handover_record *rec;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || handover_id == 0u ||
        !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.get", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.get", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.get", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.get", LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    ho_fill_info(st, rec, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_export_baseline(void *ctx, uint64_t handover_id,
                                          lv_bytes_out *out, lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    lv_handover_record *rec;
    uint64_t len;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || handover_id == 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.export_baseline", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    out->len = 0u;
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.export_baseline", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.export_baseline",
                       LVMPS_DETAIL_HANDOVER_ARGS);
    }
    rec = ho_find_record_locked(st, handover_id);
    if (rec == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       "handover.export_baseline",
                       LVMPS_DETAIL_HANDOVER_UNKNOWN);
    }
    if (rec->baseline_frozen == 0u &&
        rec->handover_class ==
            (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.export_baseline",
                       LVMPS_DETAIL_HANDOVER_BASELINE);
    }
    len = rec->baseline_len;
    if (out->buf == NULL || out->cap < (size_t)len) {
        out->len = (size_t)len;
        pthread_mutex_unlock(&st->lock);
        if (len == 0u && out->buf == NULL) {
            return LV_OK;
        }
        return ho_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "handover.export_baseline",
                       LVMPS_DETAIL_HANDOVER_BASELINE);
    }
    if (len > 0u) {
        memcpy(out->buf, rec->baseline, (size_t)len);
    }
    out->len = (size_t)len;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err handover_op_stats(void *ctx, lv_handover_stats *out,
                                lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    lv_handover_stats s;
    uint32_t i;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || !ho_out_ok(out, sizeof(*out))) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.stats", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.stats", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.stats", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    for (i = 0u; i < st->cap_handovers; ++i) {
        const lv_handover_record *r = &st->records[i];
        if (r->used == 0u) {
            continue;
        }
        if (r->phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING ||
            r->phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED ||
            r->phase == (uint32_t)LV_HANDOVER_PHASE_FENCED ||
            r->phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED) {
            s.active++;
        }
        if (r->phase == (uint32_t)LV_HANDOVER_PHASE_FENCED) {
            s.fenced++;
        } else if (r->phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED) {
            s.committed++;
        } else if (r->phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED) {
            s.retired++;
        } else if (r->phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED) {
            s.aborted++;
        } else if (r->phase == (uint32_t)LV_HANDOVER_PHASE_ISOLATED) {
            s.isolated++;
        }
    }
    s.prepared = st->prepared;
    s.drained = st->drained;
    s.fenced_total = st->fenced_total;
    s.committed_total = st->committed_total;
    s.retired_total = st->retired_total;
    s.aborted_total = st->aborted_total;
    s.isolated_total = st->isolated_total;
    s.prepare_rejects = st->prepare_rejects;
    s.revalidate_rejects = st->revalidate_rejects;
    s.drain_pending_observations = st->drain_pending_observations;
    s.abort_rejects = st->abort_rejects;
    s.capacity_rejects = st->capacity_rejects;
    pthread_mutex_unlock(&st->lock);
    *out = s;
    return LV_OK;
}

/* ------------------------------------------------------------- configure */

static lv_err handover_op_configure(void *ctx,
                                    const lv_handover_config *cfg,
                                    lv_diag *diag) {
    lv_handover_service *st = (lv_handover_service *)ctx;
    uint32_t cap;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || cfg == NULL) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (cfg->cells == NULL || cfg->cells != st->cells ||
        cfg->revalidate == NULL || cfg->probe == NULL) {
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    cap = cfg->max_handovers == 0u ? LVMPS_HANDOVER_MAX : cfg->max_handovers;
    if (cap > LVMPS_HANDOVER_MAX) {
        cap = LVMPS_HANDOVER_MAX;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ho_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    if (st->configured != 0u) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_ARGS);
    }
    st->records = (lv_handover_record *)calloc(cap, sizeof(*st->records));
    if (st->records == NULL) {
        pthread_mutex_unlock(&st->lock);
        return ho_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "handover.configure", LVMPS_DETAIL_HANDOVER_CAPACITY);
    }
    st->cap_handovers = cap;
    st->arena = cfg->arena;
    st->gate = cfg->gate;
    st->faults = cfg->faults;
    st->revalidate = cfg->revalidate;
    st->revalidate_ctx = cfg->revalidate_ctx;
    st->probe = cfg->probe;
    st->probe_ctx = cfg->probe_ctx;
    st->state_export = cfg->state_export;
    st->state_restore = cfg->state_restore;
    st->state_ctx = cfg->state_ctx;
    st->configured = 1u;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* ---------------------------------------------------------- host lifecycle */

static void handover_service_destroy(lv_handover_service *st) {
    uint32_t i;
    if (st == NULL) {
        return;
    }
    if (st->records != NULL) {
        for (i = 0u; i < st->cap_handovers; ++i) {
            free(st->records[i].baseline);
            st->records[i].baseline = NULL;
        }
        free(st->records);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}

static lv_err handover_service_create(const lv_kernel_plugin_env *env,
                                      lv_slots_service *slots,
                                      lv_handover_service **out) {
    lv_handover_service *st;
    if (out == NULL || env == NULL || slots == NULL) {
        return LV_E_INTERNAL;
    }
    *out = NULL;
    st = (lv_handover_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->slots = slots;
    st->cells = env->cells;
    st->ops.api_version = LVMPS_HANDOVER_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_handover_ops);
    st->ops.ctx = st;
    st->ops.configure = handover_op_configure;
    st->ops.prepare = handover_op_prepare;
    st->ops.drain = handover_op_drain;
    st->ops.fence = handover_op_fence;
    st->ops.commit = handover_op_commit;
    st->ops.abort = handover_op_abort;
    st->ops.retire = handover_op_retire;
    st->ops.get = handover_op_get;
    st->ops.export_baseline = handover_op_export_baseline;
    st->ops.stats = handover_op_stats;
    *out = st;
    return LV_OK;
}

lv_err lvmps_slots_handover_service_init(const lv_kernel_plugin_env *env,
                                         void **out_state,
                                         lv_slots_ops **out_slots_ops,
                                         lv_handover_ops **out_handover_ops) {
    lv_slots_handover_bundle *bundle;
    lv_slots_service *slots = NULL;
    lv_handover_service *handover = NULL;
    lv_err err;

    if (out_state == NULL || out_slots_ops == NULL || out_handover_ops == NULL ||
        env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(*env) || env->cells == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_slots_ops = NULL;
    *out_handover_ops = NULL;
    bundle = (lv_slots_handover_bundle *)calloc(1u, sizeof(*bundle));
    if (bundle == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_slots_service_create(env, &slots);
    if (err != LV_OK) {
        free(bundle);
        return err;
    }
    err = handover_service_create(env, slots, &handover);
    if (err != LV_OK) {
        lvmps_slots_service_destroy(slots);
        free(bundle);
        return err;
    }
    bundle->slots = slots;
    bundle->handover = handover;
    *out_state = bundle;
    *out_slots_ops = &slots->ops;
    *out_handover_ops = &handover->ops;
    return LV_OK;
}

void lvmps_slots_handover_service_fini(void *state) {
    lv_slots_handover_bundle *bundle = (lv_slots_handover_bundle *)state;
    if (bundle == NULL) {
        return;
    }
    handover_service_destroy(bundle->handover);
    lvmps_slots_service_destroy(bundle->slots);
    free(bundle);
}
