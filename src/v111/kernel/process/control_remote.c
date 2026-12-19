/* lv-MPS v1.11 implementation: remote faces, minimal authorization proofs,
 * four-state remote outcomes, shared-memory grants on kplug.control (M6c
 * process.h). ASCII-only. C17 / Linux. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "internal/process/control_internal.h"
#include "internal/process/process_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static void rmt_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void rmt_wr64(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static uint32_t rmt_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rmt_rd64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static int rmt_cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static int rmt_op_eq(lv_op_id a, lv_op_id b)
{
    return a.issuance_domain == b.issuance_domain &&
           a.boot_generation == b.boot_generation && a.sequence == b.sequence;
}

static int rmt_proc_eq(const lv_process_identity *a,
                       const lv_process_identity *b)
{
    return a->role == b->role && a->issuance_domain == b->issuance_domain &&
           a->boot_generation == b->boot_generation && a->pid == b->pid &&
           a->start_time == b->start_time &&
           a->control_generation == b->control_generation &&
           a->instance_generation == b->instance_generation;
}

static lv_err rmt_diag(lv_diag *diag, lv_err status, lv_reason reason,
                       const char *detail)
{
    return ctl_fail(diag, status, reason, detail);
}

/* ---------------------------------------------------------------- faces */

lv_err lvmps_control_register_face(lv_control *h, const lv_remote_face_spec *spec,
                                   lv_remote_face_record *out, lv_diag *diag)
{
    ctl_face *f = NULL;
    uint32_t i;
    if (h == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (spec == NULL || spec->struct_size != (uint32_t)sizeof(*spec) ||
        (spec->flags & ~(uint32_t)LV_FACE_FLAG_REQUIRE_PROOF) != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u ||
        spec->face_id == 0u || spec->realm != h->realm ||
        !lvmps_cell_id_valid(spec->target) || spec->target_generation == 0u ||
        spec->protocol_content_hash == 0u || spec->op_kinds == NULL ||
        spec->op_count == 0u || spec->op_count > LVMPS_CONTROL_MAX_OP_KINDS ||
        spec->max_payload == 0u || spec->max_payload > LVMPS_XPROC_MAX_PAYLOAD ||
        spec->default_deadline_ns == 0u ||
        spec->path_class != (uint32_t)LVMPS_REMOTE_PATH_CLASS_SLOW) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_FACES; ++i) {
        if (h->faces[i].used && h->faces[i].rec.face_id == spec->face_id) {
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_FACE_DETAIL_DUPLICATE);
        }
        if (!h->faces[i].used && f == NULL) {
            f = &h->faces[i];
        }
    }
    if (f == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_FACE_DETAIL_CAPACITY);
    }
    memset(f, 0, sizeof(*f));
    f->used = 1;
    memcpy(f->op_kinds, spec->op_kinds,
           (size_t)spec->op_count * sizeof(uint32_t));
    f->rec.struct_size = (uint32_t)sizeof(f->rec);
    f->rec.flags = (uint32_t)LV_FACE_FLAG_REQUIRE_PROOF;
    f->rec.registered = 1u;
    f->rec.path_class = (uint32_t)LVMPS_REMOTE_PATH_CLASS_SLOW;
    f->rec.face_id = spec->face_id;
    f->rec.realm = spec->realm;
    f->rec.target = spec->target;
    f->rec.target_generation = spec->target_generation;
    f->rec.protocol_content_hash = spec->protocol_content_hash;
    f->rec.endpoint_id = h->rec.endpoint_id;
    f->rec.control = h->rec.control;
    f->rec.op_count = spec->op_count;
    f->rec.max_payload = spec->max_payload;
    f->rec.default_deadline_ns = spec->default_deadline_ns;
    f->rec.op_kinds = f->op_kinds;
    ctl_ev_copy(&f->rec.evidence, f->ev, sizeof(f->ev), &spec->evidence);
    h->stats.faces += 1u;
    if (out != NULL) {
        *out = f->rec;
        out->struct_size = (uint32_t)sizeof(*out);
    }
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

static ctl_face *rmt_find_face(lv_control *h, uint64_t face_id)
{
    uint32_t i;
    for (i = 0u; i < LVMPS_CONTROL_MAX_FACES; ++i) {
        if (h->faces[i].used && h->faces[i].rec.face_id == face_id) {
            return &h->faces[i];
        }
    }
    return NULL;
}

lv_err lvmps_control_unregister_face(lv_control *h, uint64_t face_id,
                                     lv_diag *diag)
{
    ctl_face *f;
    if (h == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    f = rmt_find_face(h, face_id);
    if (f == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_FACE_DETAIL_UNKNOWN);
    }
    memset(f, 0, sizeof(*f));
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_resolve_face(const lv_control *control, uint64_t face_id,
                                  lv_remote_face_record *out, lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    ctl_face *f;
    if (h == NULL || out == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    f = rmt_find_face(h, face_id);
    if (f == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_FACE_DETAIL_UNKNOWN);
    }
    *out = f->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

/* --------------------------------------------------------------- proofs */

static void rmt_proof_init(lv_min_auth_proof_result *out, uint64_t now_ns)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->must_revalidate_gate = 1u;
    out->flags = (uint32_t)LV_MIN_PROOF_RESULT_FLAG_REVALIDATE_GATE;
    out->checked_at.ns = now_ns;
    out->checked_at.boot_generation = 0u;
}

static lv_err rmt_proof_invalid(lv_min_auth_proof_result *out, lv_err status,
                                lv_reason reason, const char *detail,
                                lv_control *h, uint32_t extra_flags)
{
    uint64_t now_ns = 0u;
    (void)ctl_now_ns(h, &now_ns);
    rmt_proof_init(out, now_ns);
    out->valid = 0u;
    out->status = status;
    out->reason = reason;
    out->detail = detail;
    out->flags |= extra_flags;
    out->checked_at.boot_generation = h->boot_generation;
    h->stats.proof_rejections += 1u;
    return LV_OK;
}

lv_err lvmps_control_issue_proof(lv_control *h, const lv_min_auth_proof *request,
                                 lv_min_auth_proof *out, lv_diag *diag)
{
    ctl_proof *pr = NULL;
    lv_min_auth_proof p;
    uint32_t i;
    uint64_t now_ns = 0u;
    if (h == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (request == NULL || request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & ~(uint32_t)(LV_MIN_PROOF_FLAG_BOUND_DEADLINE |
                                      LV_MIN_PROOF_FLAG_SINGLE_OP)) != 0u ||
        request->auth_ref == 0u ||
        !lvmps_cell_id_valid(request->issuer) ||
        !lvmps_cell_id_valid(request->subject) ||
        request->subject_process.struct_size != (uint32_t)sizeof(lv_process_identity) ||
        request->subject_process.pid <= 0 ||
        request->subject_process.start_time == 0u ||
        request->subject_process.issuance_domain == 0u ||
        request->subject_process.boot_generation == 0u ||
        !lvmps_cell_id_valid(request->target_instance) ||
        request->target_generation == 0u || !lvmps_op_id_valid(request->op) ||
        (request->mode != (uint32_t)LV_MODE_RESTRICTED &&
         request->mode != (uint32_t)LV_MODE_UNRESTRICTED) ||
        request->policy_version == 0u || request->binding_generation == 0u ||
        request->expires_at.ns <= request->issued_at.ns ||
        request->issued_at.boot_generation != h->boot_generation ||
        request->expires_at.boot_generation != h->boot_generation ||
        request->evidence.len > LVMPS_PROOF_EVIDENCE_MAX) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    if (!ctl_now_ns(h, &now_ns) || now_ns >= request->expires_at.ns) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        LVMPS_PROOF_DETAIL_EXPIRED);
    }
    if (request->control_generation != 0u) {
        if (!h->have_published) {
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_CONTROL_DETAIL_NOT_PUBLISHED);
        }
        if (request->control_generation != h->rec.control.generation) {
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_CONTROL_DETAIL_OLD_GENERATION);
        }
    }
    p = *request;
    p.struct_size = (uint32_t)sizeof(p);
    p.flags |= (uint32_t)(LV_MIN_PROOF_FLAG_BOUND_DEADLINE |
                          LV_MIN_PROOF_FLAG_SINGLE_OP);
    if (p.proof_id == 0u) {
        p.proof_id = h->next_proof_id + 1u;
        if (p.proof_id == 0u) {
            p.proof_id = 1u;
        }
        h->next_proof_id = p.proof_id;
    } else if (ctl_find_proof(h, p.proof_id) != NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_PROOFS; ++i) {
        if (!h->proofs[i].used) {
            pr = &h->proofs[i];
            break;
        }
    }
    if (pr == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_PROOF_DETAIL_CAPACITY);
    }
    memset(pr, 0, sizeof(*pr));
    pr->used = 1;
    pr->p = p;
    ctl_ev_copy(&pr->p.evidence, pr->ev, sizeof(pr->ev), &request->evidence);
    h->current_policy_version = request->policy_version;
    h->current_binding_version = request->binding_generation;
    h->stats.proofs_issued += 1u;
    if (out != NULL) {
        *out = pr->p;
        out->struct_size = (uint32_t)sizeof(*out);
        out->evidence.data = pr->ev;
        out->evidence.len = pr->p.evidence.len;
    }
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_verify_proof(lv_control *h, const lv_min_auth_proof *proof,
                                  const lv_channel_frame *frame,
                                  const lv_process_identity *sender,
                                  lv_min_auth_proof_result *out, lv_diag *diag)
{
    ctl_proof *pr;
    uint64_t now_ns = 0u;
    uint32_t i;
    int have_call = 0;
    if (h == NULL || out == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (proof == NULL || frame == NULL || sender == NULL ||
        proof->struct_size != (uint32_t)sizeof(*proof) ||
        sender->struct_size != (uint32_t)sizeof(*sender)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_PROOF_DETAIL_ARGS);
    }
    pr = ctl_find_proof(h, proof->proof_id);
    if (pr == NULL) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_MISSING,
                                LVMPS_PROOF_DETAIL_UNKNOWN, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (proof->flags != pr->p.flags || proof->auth_ref != pr->p.auth_ref ||
        !rmt_cell_eq(proof->issuer, pr->p.issuer) ||
        !rmt_cell_eq(proof->subject, pr->p.subject) ||
        !rmt_proc_eq(&proof->subject_process, &pr->p.subject_process) ||
        !rmt_cell_eq(proof->target_instance, pr->p.target_instance) ||
        proof->target_generation != pr->p.target_generation ||
        !rmt_op_eq(proof->op, pr->p.op) || proof->op_kind != pr->p.op_kind ||
        proof->mode != pr->p.mode ||
        proof->control_generation != pr->p.control_generation ||
        proof->policy_version != pr->p.policy_version ||
        proof->binding_generation != pr->p.binding_generation ||
        proof->issued_at.ns != pr->p.issued_at.ns ||
        proof->expires_at.ns != pr->p.expires_at.ns) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                LVMPS_PROOF_DETAIL_SUBJECT_MISMATCH, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (now_ns >= pr->p.expires_at.ns ||
        now_ns >= frame->deadline.ns ||
        frame->deadline.boot_generation != h->boot_generation) {
        (void)rmt_proof_invalid(out, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                                LVMPS_PROOF_DETAIL_EXPIRED, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (!rmt_proc_eq(&pr->p.subject_process, sender)) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                                LVMPS_PROOF_DETAIL_PROCESS_MISMATCH, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (!rmt_op_eq(frame->op, pr->p.op) || frame->auth_ref != pr->p.proof_id) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                LVMPS_PROOF_DETAIL_UNAUTHORIZED, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (!rmt_cell_eq(frame->target, pr->p.target_instance)) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                LVMPS_PROOF_DETAIL_TARGET_MISMATCH, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (frame->target_generation != pr->p.target_generation) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                LVMPS_PROOF_DETAIL_GENERATION_MISMATCH, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (pr->p.policy_version != h->current_policy_version) {
        (void)rmt_proof_invalid(out, LV_E_CONSTRAINT_CHANGED,
                                LV_REASON_CONSTRAINT_CHANGED,
                                LVMPS_PROOF_DETAIL_POLICY_STALE, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (pr->p.binding_generation != h->current_binding_version) {
        (void)rmt_proof_invalid(out, LV_E_CONSTRAINT_CHANGED,
                                LV_REASON_CONSTRAINT_CHANGED,
                                LVMPS_PROOF_DETAIL_BINDING_STALE, h, 0u);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (pr->p.control_generation != 0u) {
        if (!h->have_published || h->fenced != 0 ||
            pr->p.control_generation != h->rec.control.generation) {
            (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                    LVMPS_PROOF_DETAIL_GENERATION_MISMATCH, h, 0u);
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
    }
    for (i = 0u; i < CTL_MAX_CALLS; ++i) {
        if (h->calls[i].used && rmt_op_eq(h->calls[i].op, pr->p.op) &&
            (h->calls[i].state == (uint32_t)LV_DELIVERY_EXECUTED ||
             h->calls[i].state == (uint32_t)LV_DELIVERY_UNKNOWN)) {
            have_call = 1;
            break;
        }
    }
    if (have_call) {
        (void)rmt_proof_invalid(out, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                                LVMPS_PROOF_DETAIL_REPLAY, h,
                                (uint32_t)LV_MIN_PROOF_RESULT_FLAG_REPLAY);
        out->replay = 1u;
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    rmt_proof_init(out, now_ns);
    out->checked_at.boot_generation = h->boot_generation;
    out->flags |= (uint32_t)LV_MIN_PROOF_RESULT_FLAG_VALID;
    out->valid = 1u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->detail = NULL;
    out->evidence = pr->p.evidence;
    h->stats.proofs_verified += 1u;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

/* ---------------------------------------------------- remote call/reply */

static void rmt_not_delivered(lv_remote_result *out, const lv_remote_call *call,
                             lv_err status, lv_reason reason,
                             const char *detail, uint64_t now_ns)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_DELIVERY_NOT_DELIVERED;
    out->effect_state = 0u;
    out->op = call->op;
    out->target = call->target;
    out->target_generation = call->target_generation;
    out->status = status;
    out->reason = reason;
    out->detail = detail;
    out->observed_at.ns = now_ns;
}

lv_err lvmps_control_face_call(lv_control *h, lv_xproc_channel *channel,
                               const lv_remote_call *call,
                               lv_remote_result *out, lv_diag *diag)
{
    ctl_face *f;
    ctl_call *c;
    ctl_call *ex;
    lv_min_auth_proof_result vres;
    lv_process_identity local;
    lv_channel_frame frame;
    uint8_t *body;
    uint64_t now_ns = 0u;
    uint64_t message_id = 0u;
    lv_err err;
    uint32_t i;
    int allowed = 0;
    if (h == NULL || channel == NULL || out == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_lock(&h->lock);
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    if (call == NULL || call->struct_size != (uint32_t)sizeof(*call) ||
        call->flags != 0u || call->reserved != 0u ||
        !lvmps_op_id_valid(call->op) || call->face_id == 0u ||
        !lvmps_cell_id_valid(call->target) || call->target_generation == 0u ||
        call->deadline.boot_generation != h->boot_generation ||
        call->auth_ref == 0u || call->proof == NULL ||
        (call->payload.len > 0u && call->payload.ptr == NULL)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    f = rmt_find_face(h, call->face_id);
    if (f == NULL) {
        rmt_not_delivered(out, call, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_FACE_DETAIL_UNKNOWN, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_FACE_DETAIL_UNKNOWN);
    }
    if (!rmt_cell_eq(call->target, f->rec.target) ||
        call->target_generation != f->rec.target_generation) {
        rmt_not_delivered(out, call, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_FACE_DETAIL_TARGET_MISMATCH, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_FACE_DETAIL_TARGET_MISMATCH);
    }
    for (i = 0u; i < f->rec.op_count; ++i) {
        if (f->op_kinds[i] == call->op_kind) {
            allowed = 1;
            break;
        }
    }
    if (allowed == 0) {
        rmt_not_delivered(out, call, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_FACE_DETAIL_OP_DENIED, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_FACE_DETAIL_OP_DENIED);
    }
    if (call->payload.len > f->rec.max_payload ||
        call->payload.len > (size_t)LVMPS_XPROC_MAX_PAYLOAD -
                                 LVMPS_CONTROL_CALL_BODY_HEADER) {
        rmt_not_delivered(out, call, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_FACE_DETAIL_ARGS, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    if (now_ns >= call->deadline.ns) {
        rmt_not_delivered(out, call, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          LVMPS_FACE_DETAIL_DEADLINE, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        LVMPS_FACE_DETAIL_DEADLINE);
    }
    ex = ctl_find_call(h, call->op);
    if (ex != NULL) {
        int same = ex->face_id == call->face_id && ex->op_kind == call->op_kind &&
                   ex->target_generation == call->target_generation &&
                   rmt_cell_eq(ex->target, call->target);
        if (!same) {
            rmt_not_delivered(out, call, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                              LVMPS_FACE_DETAIL_CONFLICT, now_ns);
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_FACE_DETAIL_CONFLICT);
        }
        ctl_fill_result(ex, out);
        out->flags |= (uint32_t)LV_REMOTE_RESULT_FLAG_REPLAY_REJECTED;
        out->observed_at = ex->observed_at;
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (lvmps_xproc_local_identity(channel, &local) != LV_OK) {
        rmt_not_delivered(out, call, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          LVMPS_FACE_DETAIL_ARGS, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    memset(&frame, 0, sizeof(frame));
    frame.frame_version = (uint32_t)LVMPS_CHANNEL_FRAME_VERSION;
    frame.codec_version = (uint32_t)LVMPS_CODEC_VERSION;
    frame.kind = (uint32_t)LVMPS_CONTROL_FRAME_CALL;
    frame.op = call->op;
    frame.target = call->target;
    frame.target_generation = call->target_generation;
    frame.auth_ref = call->auth_ref;
    frame.deadline = call->deadline;
    frame.sender_issuance_domain = local.issuance_domain;
    frame.sender_boot_generation = local.boot_generation;
    frame.payload_kind = call->payload_kind;
    body = (uint8_t *)malloc(LVMPS_CONTROL_CALL_BODY_HEADER + call->payload.len);
    if (body == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_FACE_DETAIL_CAPACITY);
    }
    rmt_wr64(body, call->face_id);
    rmt_wr32(body + 8, call->op_kind);
    rmt_wr32(body + 12, 0u);
    if (call->payload.len > 0u) {
        memcpy(body + LVMPS_CONTROL_CALL_BODY_HEADER, call->payload.ptr,
               call->payload.len);
    }
    frame.payload.ptr = body;
    frame.payload.len = LVMPS_CONTROL_CALL_BODY_HEADER + call->payload.len;
    memset(&vres, 0, sizeof(vres));
    vres.struct_size = (uint32_t)sizeof(vres);
    err = lvmps_control_verify_proof(h, call->proof, &frame, &local, &vres, NULL);
    if (err != LV_OK) {
        free(body);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, err, LV_REASON_INTERNAL, LVMPS_PROOF_DETAIL_ARGS);
    }
    if (vres.valid == 0u) {
        rmt_not_delivered(out, call, vres.status,
                          vres.reason != LV_REASON_NONE ? vres.reason : LV_REASON_AUTH_DENIED,
                          vres.detail != NULL ? vres.detail : LVMPS_PROOF_DETAIL_UNAUTHORIZED,
                          now_ns);
        free(body);
        (void)pthread_mutex_unlock(&h->lock);
        return vres.status != LV_OK ? vres.status : LV_E_OUT_OF_SCOPE;
    }
    err = lvmps_xproc_send(channel, &frame, NULL, 0u, &message_id, NULL);
    free(body);
    if (err != LV_OK) {
        rmt_not_delivered(out, call, err, LV_REASON_NOT_READY,
                          LVMPS_XPROC_DETAIL_IO, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, err, LV_REASON_NOT_READY, LVMPS_XPROC_DETAIL_IO);
    }
    c = ctl_new_call(h);
    if (c == NULL) {
        rmt_not_delivered(out, call, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          LVMPS_FACE_DETAIL_CAPACITY, now_ns);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_FACE_DETAIL_CAPACITY);
    }
    c->op = call->op;
    c->face_id = call->face_id;
    c->op_kind = call->op_kind;
    c->target = call->target;
    c->target_generation = call->target_generation;
    c->state = (uint32_t)LV_DELIVERY_ACCEPTED;
    c->effect_state = 2u;
    c->message_id = message_id;
    c->receipt_id = h->next_receipt_id + 1u;
    h->next_receipt_id = c->receipt_id;
    c->proof_id = call->auth_ref;
    c->status = LV_OK;
    c->reason = LV_REASON_NONE;
    c->observed_at.ns = now_ns;
    c->observed_at.boot_generation = h->boot_generation;
    h->stats.remote_calls += 1u;
    ctl_fill_result(c, out);
    out->message_id = message_id;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

static void rmt_accept_reject(lv_remote_accept *out, lv_err status,
                              lv_reason reason, const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->accepted = 0u;
    out->must_revalidate_gate = 1u;
    out->status = status;
    out->reason = reason;
    out->detail = detail;
}

lv_err lvmps_control_face_receive(lv_control *h, lv_xproc_channel *channel,
                                  lv_remote_call *out_call,
                                  lv_process_identity *out_sender,
                                  lv_remote_accept *out_accept, lv_diag *diag)
{
    const lv_channel_frame *frame = NULL;
    lv_process_identity sender;
    ctl_face *f;
    ctl_call *ex;
    ctl_call *c;
    ctl_proof *pr;
    lv_min_auth_proof_result vres;
    uint64_t now_ns = 0u;
    uint64_t face_id;
    uint32_t op_kind;
    uint32_t i;
    int allowed = 0;
    lv_err err;
    if (h == NULL || channel == NULL || out_call == NULL || out_sender == NULL ||
        out_accept == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    memset(out_call, 0, sizeof(*out_call));
    out_call->struct_size = (uint32_t)sizeof(*out_call);
    memset(out_sender, 0, sizeof(*out_sender));
    memset(&sender, 0, sizeof(sender));
    err = lvmps_xproc_receive(channel, &frame, NULL, 0u, NULL, &sender, diag);
    if (err != LV_OK) {
        return err;
    }
    (void)pthread_mutex_lock(&h->lock);
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    *out_sender = sender;
    if (frame->kind != (uint32_t)LVMPS_CONTROL_FRAME_CALL ||
        frame->payload.len < LVMPS_CONTROL_CALL_BODY_HEADER ||
        !lvmps_op_id_valid(frame->op) || !lvmps_cell_id_valid(frame->target) ||
        frame->target_generation == 0u || frame->auth_ref == 0u) {
        rmt_accept_reject(out_accept, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_FACE_DETAIL_ARGS);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    face_id = rmt_rd64(frame->payload.ptr);
    op_kind = rmt_rd32(frame->payload.ptr + 8);
    if (rmt_rd32(frame->payload.ptr + 12) != 0u) {
        rmt_accept_reject(out_accept, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_FACE_DETAIL_ARGS);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    out_call->op = frame->op;
    out_call->face_id = face_id;
    out_call->target = frame->target;
    out_call->target_generation = frame->target_generation;
    out_call->op_kind = op_kind;
    out_call->payload_kind = frame->payload_kind;
    out_call->deadline = frame->deadline;
    out_call->auth_ref = frame->auth_ref;
    out_call->payload.ptr = frame->payload.ptr + LVMPS_CONTROL_CALL_BODY_HEADER;
    out_call->payload.len = frame->payload.len - LVMPS_CONTROL_CALL_BODY_HEADER;
    f = rmt_find_face(h, face_id);
    if (f == NULL) {
        rmt_accept_reject(out_accept, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_FACE_DETAIL_UNKNOWN);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    for (i = 0u; i < f->rec.op_count; ++i) {
        if (f->op_kinds[i] == op_kind) {
            allowed = 1;
            break;
        }
    }
    if (allowed == 0) {
        rmt_accept_reject(out_accept, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_FACE_DETAIL_OP_DENIED);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (!rmt_cell_eq(frame->target, f->rec.target) ||
        frame->target_generation != f->rec.target_generation) {
        rmt_accept_reject(out_accept, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_FACE_DETAIL_TARGET_MISMATCH);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (out_call->payload.len > f->rec.max_payload) {
        rmt_accept_reject(out_accept, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          LVMPS_FACE_DETAIL_ARGS);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (now_ns >= frame->deadline.ns) {
        rmt_accept_reject(out_accept, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          LVMPS_FACE_DETAIL_DEADLINE);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    pr = ctl_find_proof(h, frame->auth_ref);
    if (pr == NULL) {
        rmt_accept_reject(out_accept, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_MISSING,
                          LVMPS_PROOF_DETAIL_UNKNOWN);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    out_call->proof = &pr->p;
    memset(&vres, 0, sizeof(vres));
    vres.struct_size = (uint32_t)sizeof(vres);
    (void)lvmps_control_verify_proof(h, &pr->p, frame, &sender, &vres, NULL);
    if (vres.valid == 0u) {
        rmt_accept_reject(out_accept, vres.status,
                          vres.reason != LV_REASON_NONE ? vres.reason : LV_REASON_AUTH_DENIED,
                          vres.detail != NULL ? vres.detail : LVMPS_PROOF_DETAIL_UNAUTHORIZED);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    ex = ctl_find_call(h, frame->op);
    if (ex != NULL) {
        int same = ex->face_id == face_id && ex->op_kind == op_kind &&
                   ex->target_generation == frame->target_generation &&
                   rmt_cell_eq(ex->target, frame->target);
        if (same && ex->state == (uint32_t)LV_DELIVERY_ACCEPTED &&
            ex->message_id == frame->message_id) {
            /* Same transport message already accepted: report the existing
             * receipt, never execute a second time. */
            memset(out_accept, 0, sizeof(*out_accept));
            out_accept->struct_size = (uint32_t)sizeof(*out_accept);
            out_accept->accepted = 1u;
            out_accept->must_revalidate_gate = 1u;
            out_accept->receipt_id = ex->receipt_id;
            out_accept->status = LV_OK;
            out_accept->reason = LV_REASON_NONE;
            out_accept->detail = NULL;
            out_accept->evidence = pr->p.evidence;
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
        rmt_accept_reject(out_accept, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          same ? LVMPS_FACE_DETAIL_DUPLICATE
                               : LVMPS_FACE_DETAIL_CONFLICT);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    c = ctl_new_call(h);
    if (c == NULL) {
        rmt_accept_reject(out_accept, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          LVMPS_FACE_DETAIL_CAPACITY);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    c->op = frame->op;
    c->face_id = face_id;
    c->op_kind = op_kind;
    c->target = frame->target;
    c->target_generation = frame->target_generation;
    c->state = (uint32_t)LV_DELIVERY_ACCEPTED;
    c->effect_state = 2u;
    c->message_id = frame->message_id;
    c->receipt_id = h->next_receipt_id + 1u;
    h->next_receipt_id = c->receipt_id;
    c->proof_id = frame->auth_ref;
    c->status = LV_OK;
    c->reason = LV_REASON_NONE;
    c->observed_at.ns = now_ns;
    c->observed_at.boot_generation = h->boot_generation;
    h->stats.remote_calls += 1u;
    memset(out_accept, 0, sizeof(*out_accept));
    out_accept->struct_size = (uint32_t)sizeof(*out_accept);
    out_accept->accepted = 1u;
    out_accept->must_revalidate_gate = 1u;
    out_accept->receipt_id = c->receipt_id;
    out_accept->status = LV_OK;
    out_accept->reason = LV_REASON_NONE;
    out_accept->detail = NULL;
    out_accept->evidence = pr->p.evidence;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_face_reply(lv_control *h, lv_xproc_channel *channel,
                                const lv_remote_result *result, lv_diag *diag)
{
    ctl_call *c;
    lv_channel_frame frame;
    uint8_t *body;
    uint64_t now_ns = 0u;
    uint64_t message_id = 0u;
    size_t dlen;
    lv_err err;
    if (h == NULL || channel == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    if (result == NULL || result->struct_size != (uint32_t)sizeof(*result) ||
        (result->flags & (uint32_t)LV_REMOTE_RESULT_FLAG_RESERVED_MASK) != 0u ||
        (result->state != (uint32_t)LV_DELIVERY_EXECUTED &&
         result->state != (uint32_t)LV_DELIVERY_UNKNOWN) ||
        !lvmps_op_id_valid(result->op) || !lvmps_cell_id_valid(result->target) ||
        result->target_generation == 0u) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    if (result->state == (uint32_t)LV_DELIVERY_EXECUTED) {
        if (result->receipt_id == 0u || result->effect_state > 1u) {
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_FACE_DETAIL_ARGS);
        }
    } else if (result->effect_state != 2u) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    c = ctl_find_call(h, result->op);
    if (c == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_FACE_DETAIL_UNKNOWN);
    }
    dlen = result->detail != NULL ? strnlen(result->detail, 127u) : 0u;
    body = (uint8_t *)calloc(1u, 32u + dlen + 1u);
    if (body == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_FACE_DETAIL_CAPACITY);
    }
    rmt_wr32(body + 0, result->state);
    rmt_wr32(body + 4, result->effect_state);
    rmt_wr64(body + 8, result->receipt_id);
    rmt_wr32(body + 16, (uint32_t)result->status);
    rmt_wr32(body + 20, (uint32_t)result->reason);
    rmt_wr32(body + 24, (uint32_t)dlen);
    if (dlen > 0u) {
        memcpy(body + 32, result->detail, dlen);
    }
    memset(&frame, 0, sizeof(frame));
    frame.frame_version = (uint32_t)LVMPS_CHANNEL_FRAME_VERSION;
    frame.codec_version = (uint32_t)LVMPS_CODEC_VERSION;
    frame.kind = (uint32_t)LVMPS_CONTROL_FRAME_REPLY;
    frame.reply_to = c->message_id;
    frame.op = c->op;
    frame.target = c->target;
    frame.target_generation = c->target_generation;
    frame.deadline.ns = now_ns + UINT64_C(60000000000);
    frame.deadline.boot_generation = h->boot_generation;
    frame.payload_kind = 1u;
    frame.payload.ptr = body;
    frame.payload.len = 32u + dlen;
    err = lvmps_xproc_send(channel, &frame, NULL, 0u, &message_id, NULL);
    free(body);
    if (err != LV_OK) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, err, LV_REASON_NOT_READY, LVMPS_XPROC_DETAIL_IO);
    }
    c->state = result->state;
    c->effect_state = result->effect_state;
    c->receipt_id = result->receipt_id != 0u ? result->receipt_id : c->receipt_id;
    c->status = result->status;
    c->reason = result->reason;
    c->detail[0] = '\0';
    if (dlen > 0u && result->detail != NULL) {
        if (dlen > sizeof(c->detail) - 1u) {
            dlen = sizeof(c->detail) - 1u;
        }
        memcpy(c->detail, result->detail, dlen);
        c->detail[dlen] = '\0';
    }
    c->reply_message_id = message_id;
    c->observed_at.ns = now_ns;
    c->observed_at.boot_generation = h->boot_generation;
    {
        lv_evidence ev;
        ctl_ev_copy(&ev, c->ev, sizeof(c->ev), &result->evidence);
        c->ev_len = ev.len;
    }
    c->flags = 0u;
    if (result->state == (uint32_t)LV_DELIVERY_UNKNOWN) {
        c->flags |= (uint32_t)LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED;
        h->stats.remote_unknown += 1u;
    }
    if (result->state == (uint32_t)LV_DELIVERY_EXECUTED) {
        c->flags |= (uint32_t)LV_REMOTE_RESULT_FLAG_RECEIPT_CONFIRMED;
    }
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_query_call(const lv_control *control, lv_op_id op,
                                lv_remote_result *out, lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    ctl_call *c;
    if (h == NULL || out == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_FACE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    c = ctl_find_call(h, op);
    if (c == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_FACE_DETAIL_UNKNOWN);
    }
    ctl_fill_result(c, out);
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

/* --------------------------------------------------------- shared memory */

static int rmt_shm_perm_ok(const lv_shm_grant *req)
{
    uint32_t p = req->permissions;
    if (p == 0u || (p & ~(uint32_t)LV_SHM_PERM_MASK) != 0u) {
        return 0;
    }
    if ((p & (uint32_t)LV_SHM_PERM_WRITE) != 0u &&
        (p & (uint32_t)LV_SHM_PERM_READ) == 0u) {
        return 0;
    }
    return 1;
}

lv_err lvmps_control_shm_create(lv_control *h, const lv_shm_grant *request,
                                lv_shm_grant *out, int32_t *out_fd, lv_diag *diag)
{
    ctl_shm *s = NULL;
    uint32_t i;
    int fd;
    int32_t dupfd;
    uint64_t now_ns = 0u;
    if (h == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (request == NULL || request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & ~(uint32_t)LV_SHM_FLAG_CREATE) != 0u ||
        request->shm_id == 0u || request->grant_id == 0u ||
        request->generation == 0u || request->size == 0u ||
        request->offset != 0u || !rmt_shm_perm_ok(request) ||
        (request->revoke_on & ~(uint32_t)LV_SHM_REVOKE_ON_MASK) != 0u ||
        !lvmps_cell_id_valid(request->owner_cell) ||
        !lvmps_cell_id_valid(request->target_cell) ||
        request->creator_id == 0u || request->descriptor_owner == 0u ||
        request->target_process.pid <= 0 ||
        request->target_process.start_time == 0u ||
        !lvmps_op_id_valid(request->op) || request->auth_ref == 0u || out_fd == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    if (request->expires_at.ns != 0u &&
        (request->expires_at.boot_generation != h->boot_generation ||
         now_ns >= request->expires_at.ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        LVMPS_SHM_DETAIL_EXPIRED);
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_SHM; ++i) {
        if (h->shms[i].used && h->shms[i].g.shm_id == request->shm_id) {
            (void)pthread_mutex_unlock(&h->lock);
            return rmt_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_SHM_DETAIL_GENERATION);
        }
        if (!h->shms[i].used && s == NULL) {
            s = &h->shms[i];
        }
    }
    if (s == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_SHM_DETAIL_CAPACITY);
    }
    fd = (int)syscall(SYS_memfd_create, "lvmps-shm", 1u);
    if (fd < 0 || ftruncate(fd, (off_t)request->size) != 0) {
        if (fd >= 0) {
            (void)close(fd);
        }
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_SHM_DETAIL_CAPACITY);
    }
    dupfd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (dupfd < 0) {
        (void)close(fd);
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_SHM_DETAIL_CAPACITY);
    }
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->fd = fd;
    s->g = *request;
    s->g.struct_size = (uint32_t)sizeof(s->g);
    s->g.flags = request->flags & ~(uint32_t)LV_SHM_FLAG_CREATE;
    h->stats.shm_grants += 1u;
    if (out != NULL) {
        *out = s->g;
        out->struct_size = (uint32_t)sizeof(*out);
    }
    *out_fd = dupfd;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_shm_attach(lv_control *h, const lv_shm_grant *grant,
                                int32_t fd, lv_shm_grant *out, lv_diag *diag)
{
    ctl_shm *s = NULL;
    uint32_t i;
    uint64_t now_ns = 0u;
    struct stat a;
    struct stat b;
    if (h == NULL || grant == NULL || out == NULL || fd < 0) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    for (i = 0u; i < LVMPS_CONTROL_MAX_SHM; ++i) {
        if (h->shms[i].used && h->shms[i].g.shm_id == grant->shm_id &&
            h->shms[i].g.grant_id == grant->grant_id) {
            s = &h->shms[i];
            break;
        }
    }
    if (s == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_SHM_DETAIL_MISSING);
    }
    if (s->revoked != 0) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_CONSTRAINT_CHANGED,
                        LVMPS_SHM_DETAIL_REVOKED);
    }
    if (grant->generation != s->g.generation) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_CONSTRAINT_CHANGED,
                        LV_REASON_CONSTRAINT_CHANGED, LVMPS_SHM_DETAIL_GENERATION);
    }
    if (!ctl_now_ns(h, &now_ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    if (s->g.expires_at.ns != 0u &&
        (s->g.expires_at.boot_generation != h->boot_generation ||
         now_ns >= s->g.expires_at.ns)) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                        LVMPS_SHM_DETAIL_EXPIRED);
    }
    if (grant->owner_cell.realm != s->g.owner_cell.realm ||
        grant->owner_cell.instance != s->g.owner_cell.instance ||
        grant->owner_cell.generation != s->g.owner_cell.generation ||
        grant->descriptor_owner != s->g.descriptor_owner) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                        LVMPS_SHM_DETAIL_OWNER_MISMATCH);
    }
    if (grant->target_cell.realm != s->g.target_cell.realm ||
        grant->target_cell.instance != s->g.target_cell.instance ||
        grant->target_cell.generation != s->g.target_cell.generation ||
        grant->target_process.pid != s->g.target_process.pid ||
        grant->target_process.start_time != s->g.target_process.start_time) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                        LVMPS_SHM_DETAIL_TARGET_MISMATCH);
    }
    if ((grant->permissions & ~s->g.permissions) != 0u ||
        grant->permissions == 0u ||
        (grant->permissions & ~(uint32_t)LV_SHM_PERM_MASK) != 0u) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_SHM_DETAIL_PERMISSION);
    }
    if (fstat((int)fd, &a) != 0 || fstat(s->fd, &b) != 0 ||
        a.st_dev != b.st_dev || a.st_ino != b.st_ino ||
        (uint64_t)a.st_size < s->g.size + s->g.offset) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_SHM_DETAIL_MISSING);
    }
    s->attached = 1;
    *out = s->g;
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_shm_revoke(lv_control *h, const lv_shm_grant *grant,
                                lv_diag *diag)
{
    ctl_shm *s = NULL;
    uint32_t i;
    if (h == NULL || grant == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    for (i = 0u; i < LVMPS_CONTROL_MAX_SHM; ++i) {
        if (h->shms[i].used && h->shms[i].g.shm_id == grant->shm_id &&
            h->shms[i].g.grant_id == grant->grant_id) {
            s = &h->shms[i];
            break;
        }
    }
    if (s == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_SHM_DETAIL_MISSING);
    }
    if (grant->generation != s->g.generation) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_CONSTRAINT_CHANGED,
                        LV_REASON_CONSTRAINT_CHANGED, LVMPS_SHM_DETAIL_GENERATION);
    }
    if (s->revoked == 0) {
        s->revoked = 1;
        s->g.flags |= (uint32_t)LV_SHM_FLAG_REVOKED;
        s->g.generation += 1u;
        h->stats.shm_revoked += 1u;
    }
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_shm_close(lv_control *h, const lv_shm_grant *grant,
                               lv_diag *diag)
{
    ctl_shm *s = NULL;
    uint32_t i;
    if (h == NULL || grant == NULL) {
        return rmt_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_SHM_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    for (i = 0u; i < LVMPS_CONTROL_MAX_SHM; ++i) {
        if (h->shms[i].used && h->shms[i].g.shm_id == grant->shm_id &&
            h->shms[i].g.grant_id == grant->grant_id) {
            s = &h->shms[i];
            break;
        }
    }
    if (s == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return rmt_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_SHM_DETAIL_MISSING);
    }
    if (s->fd >= 0) {
        (void)close(s->fd);
    }
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}