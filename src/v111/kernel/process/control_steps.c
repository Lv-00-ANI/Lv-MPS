/* lv-MPS v1.11 implementation: control endpoint handover (6 steps) and
 * meta-process rebuild (6 steps) on the kplug.control core (M6c process.h).
 * ASCII-only. C17. */
#include "internal/process/control_internal.h"
#include "internal/process/process_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t ctl_digest_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static lv_err ctl_step_basic(const lv_control_step *step, lv_diag *diag)
{
    if (step == NULL || step->struct_size != (uint32_t)sizeof(*step)) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    if ((step->flags & ~(uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED) != 0u ||
        step->reserved0 != 0u || step->reserved1 != 0u ||
        step->reserved2 != 0u || step->reserved3 != 0u ||
        step->reserved4 != 0u || step->reserved5 != 0u ||
        step->reserved6 != 0u || step->reserved7 != 0u) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    if (step->gov.struct_size != (uint32_t)sizeof(step->gov) ||
        step->gov.flags != 0u || !lvmps_op_id_valid(step->gov.op) ||
        !lvmps_cell_id_valid(step->gov.actor) || step->gov.auth_version == 0u ||
        step->gov.control_gen == 0u) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    return LV_OK;
}

static lv_err ctl_gov_check(const lv_control_governance *gov, uint64_t a,
                            uint64_t b, lv_diag *diag)
{
    if (gov->control_gen != a && (b == 0u || gov->control_gen != b)) {
        return ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_CONTROL_DETAIL_OLD_GENERATION);
    }
    return LV_OK;
}

static ctl_txn *ctl_find_active_txn(lv_control *h)
{
    uint32_t i;
    for (i = 0u; i < LVMPS_CONTROL_MAX_TXNS; ++i) {
        ctl_txn *t = &h->txns[i];
        if (!t->used) {
            continue;
        }
        if (t->t.phase != (uint32_t)LV_CONTROL_PHASE_HANDOVER_RELEASED &&
            t->t.phase != (uint32_t)LV_CONTROL_PHASE_HANDOVER_ABORTED &&
            t->t.phase != (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
            t->t.phase != (uint32_t)LV_CONTROL_PHASE_REBUILD_ABORTED) {
            return t;
        }
    }
    return NULL;
}

static int ctl_holder_valid(const lv_process_identity *id)
{
    if (id == NULL || id->struct_size != (uint32_t)sizeof(*id)) {
        return 0;
    }
    if (id->role < (uint32_t)LV_PROCESS_ROLE_STAGE0 ||
        id->role > (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER) {
        return 0;
    }
    return id->issuance_domain != 0u && id->boot_generation != 0u &&
           id->pid > 0 && id->start_time != 0u && id->flags == 0u;
}

static int ctl_holder_equal(const lv_process_identity *a,
                            const lv_process_identity *b)
{
    return a->role == b->role && a->issuance_domain == b->issuance_domain &&
           a->boot_generation == b->boot_generation && a->pid == b->pid &&
           a->start_time == b->start_time &&
           a->control_generation == b->control_generation &&
           a->instance_generation == b->instance_generation;
}

static lv_err ctl_insts_validate(const lv_control_instance *in, uint32_t count,
                                 lv_diag *diag)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < count; ++i) {
        const lv_control_instance *v = &in[i];
        if (v->struct_size != (uint32_t)sizeof(*v) || v->flags != 0u ||
            v->reserved != 0u || v->reserved2 != 0u) {
            return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_REBUILD_DETAIL_ARGS);
        }
        if (!lvmps_cell_id_valid(v->cell) || v->instance_generation == 0u ||
            v->execution_generation == 0u ||
            !ctl_str_ok(v->image_commit, CTL_STR_IMAGE - 1u)) {
            return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                            LVMPS_REBUILD_DETAIL_EVIDENCE);
        }
        if (v->liveness > (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE) {
            return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_REBUILD_DETAIL_EVIDENCE);
        }
        for (j = 0u; j < i; ++j) {
            if (in[j].cell.realm == v->cell.realm &&
                in[j].cell.instance == v->cell.instance &&
                in[j].cell.generation == v->cell.generation) {
                return ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_REBUILD_DETAIL_DUPLICATE_TASK);
            }
        }
    }
    return LV_OK;
}

lv_err lvmps_control_takeover_digest(const lv_control_instance *instances,
                                     uint32_t count, uint64_t *out_digest)
{
    const lv_control_instance *sorted = instances;
    lv_control_instance *copy = NULL;
    uint64_t h;
    uint32_t i;
    uint8_t tmp[256];
    if (out_digest == NULL || (count > 0u && instances == NULL)) {
        return LV_E_INTERNAL;
    }
    *out_digest = 0u;
    if (count > 0u) {
        copy = (lv_control_instance *)malloc((size_t)count * sizeof(*copy));
        if (copy == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(copy, instances, (size_t)count * sizeof(*copy));
        for (i = 1u; i < count; ++i) {
            lv_control_instance key = copy[i];
            uint32_t j = i;
            while (j > 0u && (copy[j - 1u].cell.realm > key.cell.realm ||
                              (copy[j - 1u].cell.realm == key.cell.realm &&
                               (copy[j - 1u].cell.instance > key.cell.instance ||
                                (copy[j - 1u].cell.instance == key.cell.instance &&
                                 copy[j - 1u].cell.generation > key.cell.generation))))) {
                copy[j] = copy[j - 1u];
                j -= 1u;
            }
            copy[j] = key;
        }
        sorted = copy;
    }
    h = 14695981039346656037ULL;
    {
        uint8_t c[4];
        c[0] = (uint8_t)(count & 0xffu);
        c[1] = (uint8_t)((count >> 8) & 0xffu);
        c[2] = (uint8_t)((count >> 16) & 0xffu);
        c[3] = (uint8_t)((count >> 24) & 0xffu);
        h = ctl_digest_update(h, c, 4u);
    }
    for (i = 0u; i < count; ++i) {
        const lv_control_instance *v = &sorted[i];
        size_t o = 0u;
        uint32_t n;
        uint32_t k;
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->cell.realm >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->cell.instance >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->cell.generation >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->instance_generation >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->execution_generation >> (8u * k)) & 0xffu);
        }
        n = (uint32_t)strlen(v->image_commit);
        for (k = 0u; k < 4u; ++k) {
            tmp[o++] = (uint8_t)((n >> (8u * k)) & 0xffu);
        }
        memcpy(tmp + o, v->image_commit, n);
        o += n;
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)(((uint64_t)v->process.pid >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->process.start_time >> (8u * k)) & 0xffu);
        }
        for (k = 0u; k < 8u; ++k) {
            tmp[o++] = (uint8_t)((v->process.boot_generation >> (8u * k)) & 0xffu);
        }
        h = ctl_digest_update(h, tmp, o);
    }
    free(copy);
    *out_digest = h;
    return LV_OK;
}

static lv_err ctl_txn_create(lv_control *h, const lv_control_step *step,
                             uint32_t kind, uint32_t phase, ctl_txn **out,
                             lv_diag *diag)
{
    uint32_t i;
    uint64_t now_ns = 0u;
    ctl_txn *t = NULL;
    for (i = 0u; i < LVMPS_CONTROL_MAX_TXNS; ++i) {
        if (!h->txns[i].used) {
            t = &h->txns[i];
            break;
        }
    }
    if (t == NULL) {
        return ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_CONTROL_DETAIL_CAPACITY);
    }
    memset(t, 0, sizeof(*t));
    if (step->instance_count > 0u) {
        t->insts = (ctl_inst *)calloc(step->instance_count, sizeof(ctl_inst));
        if (t->insts == NULL) {
            return ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_CONTROL_DETAIL_CAPACITY);
        }
        for (i = 0u; i < step->instance_count; ++i) {
            t->insts[i].v = step->instances[i];
            if (!ctl_str_ok(step->instances[i].image_commit, CTL_STR_IMAGE - 1u) ||
                strnlen(step->instances[i].image_commit, CTL_STR_IMAGE) >= CTL_STR_IMAGE) {
                free(t->insts);
                memset(t, 0, sizeof(*t));
                return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_REBUILD_DETAIL_ARGS);
            }
            (void)snprintf(t->insts[i].image_commit, sizeof(t->insts[i].image_commit),
                           "%s", step->instances[i].image_commit);
            ctl_ev_copy(&t->insts[i].v.evidence, t->insts[i].ev,
                        sizeof(t->insts[i].ev), &step->instances[i].evidence);
            t->insts[i].v.image_commit = t->insts[i].image_commit;
        }
        t->inst_count = step->instance_count;
    }
    t->t.struct_size = (uint32_t)sizeof(t->t);
    t->t.txn_id = h->next_txn_id + 1u;
    t->t.kind = kind;
    t->t.phase = phase;
    t->t.domain = step->domain;
    t->t.execution_generation = step->execution_generation;
    t->t.old_control_generation = step->old_control_generation;
    t->t.new_control_generation = step->new_control_generation;
    if (!ctl_str_ok(step->old_image_commit, CTL_STR_IMAGE - 1u) ||
        !ctl_str_ok(step->new_image_commit, CTL_STR_IMAGE - 1u)) {
        ctl_txn_free(t);
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)snprintf(t->old_image, sizeof(t->old_image), "%s", step->old_image_commit);
    (void)snprintf(t->new_image, sizeof(t->new_image), "%s", step->new_image_commit);
    t->t.old_image_commit = t->old_image;
    t->t.new_image_commit = t->new_image;
    if (step->takeover_list_ref != NULL) {
        (void)snprintf(t->list_ref, sizeof(t->list_ref), "%s", step->takeover_list_ref);
    }
    t->t.takeover_list_ref = t->list_ref;
    t->t.takeover_list_digest = step->takeover_list_digest;
    t->t.old_endpoint_id = step->old_endpoint_id;
    t->t.new_endpoint_id = step->new_endpoint_id;
    t->t.old_holder = step->old_holder;
    t->t.new_holder = step->new_holder;
    if (step->isolation_ref != NULL) {
        (void)snprintf(t->isolation_ref, sizeof(t->isolation_ref), "%s", step->isolation_ref);
        t->t.isolation_ref = t->isolation_ref;
    }
    ctl_ev_copy(&t->t.isolation_evidence, t->is_ev, sizeof(t->is_ev),
                &step->isolation_evidence);
    t->t.instance_count = step->instance_count;
    for (i = 0u; i < step->instance_count; ++i) {
        uint32_t lv = step->instances[i].liveness;
        if (lv == (uint32_t)LV_RECOVERY_INSTANCE_ALIVE) {
            t->t.alive_instances += 1u;
        } else if (lv == (uint32_t)LV_RECOVERY_INSTANCE_LOST) {
            t->t.lost_instances += 1u;
        } else if (lv == (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE) {
            t->t.unverifiable_instances += 1u;
        }
    }
    t->t.alive_instances = 0u;
    t->t.lost_instances = 0u;
    t->t.unverifiable_instances = 0u;
    t->t.old_command_accepts = 0u;
    t->t.flags_observed = 0u;
    ctl_ev_copy(&t->t.evidence, t->ev, sizeof(t->ev), &step->evidence);
    (void)ctl_now_ns(h, &now_ns);
    t->t.created_at.ns = now_ns;
    t->t.created_at.boot_generation = h->boot_generation;
    t->t.updated_at = t->t.created_at;
    h->next_txn_id += 1u;
    t->used = 1;
    *out = t;
    return LV_OK;
}

static void ctl_txn_set_ev(ctl_txn *t, const lv_evidence *ev)
{
    ctl_ev_copy(&t->t.evidence, t->ev, sizeof(t->ev), ev);
}

static lv_err ctl_to_txn(ctl_txn *t, lv_control_txn *out)
{
    if (out != NULL) {
        *out = t->t;
        out->struct_size = (uint32_t)sizeof(*out);
        out->old_image_commit = t->old_image;
        out->new_image_commit = t->new_image;
        out->takeover_list_ref = t->list_ref;
        out->isolation_ref = t->isolation_ref;
    }
    return LV_OK;
}

/* ------------------------------------------------------------ handover */

lv_err lvmps_control_handover_prepare(lv_control *h, const lv_control_step *step,
                                     lv_control_txn *out, lv_diag *diag)
{
    lv_err err;
    uint64_t dig = 0u;
    ctl_txn *t = NULL;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (ctl_find_active_txn(h) != NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_PHASE);
        goto done;
    }
    if (!h->have_published) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_NOT_PUBLISHED);
        goto done;
    }
    err = ctl_gov_check(&step->gov, h->rec.control.generation, 0u, diag);
    if (err != LV_OK) { goto done; }
    if (!lvmps_cell_id_valid(step->domain) || step->execution_generation == 0u ||
        step->old_control_generation == 0u ||
        step->new_control_generation <= step->old_control_generation ||
        step->old_endpoint_id == 0u || step->new_endpoint_id == 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (step->old_control_generation != h->rec.control.generation ||
        step->new_control_generation != h->last_gen) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_CONTROL_DETAIL_OLD_GENERATION);
        goto done;
    }
    if (step->old_endpoint_id != h->rec.endpoint_id && h->rec.endpoint_id != 0u) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH);
        goto done;
    }
    if (!ctl_holder_valid(&step->old_holder) || !ctl_holder_valid(&step->new_holder)) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (ctl_holder_equal(&step->old_holder, &step->new_holder)) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH);
        goto done;
    }
    if (h->rec.holder.pid > 0 &&
        !ctl_holder_equal(&step->old_holder, &h->rec.holder)) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH);
        goto done;
    }
    if (!ctl_str_ok(step->takeover_list_ref, CTL_STR_REF - 1u)) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                       LVMPS_REBUILD_DETAIL_REGISTRATION_LIST_MISSING);
        goto done;
    }
    if (step->instance_count > h->max_instances ||
        (step->instance_count > 0u && step->instances == NULL)) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    err = ctl_insts_validate(step->instances, step->instance_count, diag);
    if (err != LV_OK) { goto done; }
    err = lvmps_control_takeover_digest(step->instances, step->instance_count, &dig);
    if (err != LV_OK) {
        err = ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_CONTROL_DETAIL_CAPACITY);
        goto done;
    }
    if (dig != step->takeover_list_digest || dig == 0u ||
        step->takeover_list_digest == 0u) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                       LVMPS_REBUILD_DETAIL_REGISTRATION_LIST_MISSING);
        goto done;
    }
    err = ctl_txn_create(h, step, (uint32_t)LV_CONTROL_TXN_HANDOVER,
                         (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED, &t, diag);
    if (err != LV_OK) { goto done; }
    t->t.flags_observed = 0u;
    h->rec.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED;
    h->stats.transactions += 1u;
    h->stats.handovers += 1u;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

static lv_err ctl_handover_phase(lv_control *h, const lv_control_step *step,
                                 uint32_t want_phase, ctl_txn **out,
                                 lv_diag *diag)
{
    ctl_txn *t;
    lv_err err;
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { return err; }
    t = ctl_find_txn(h, step->txn_id);
    if (t == NULL || t->t.kind != (uint32_t)LV_CONTROL_TXN_HANDOVER) {
        return ctl_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_CONTROL_DETAIL_UNKNOWN);
    }
    err = ctl_gov_check(&step->gov, t->t.old_control_generation,
                        t->t.new_control_generation, diag);
    if (err != LV_OK) { return err; }
    if (t->t.phase != want_phase) {
        return ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_CONTROL_DETAIL_HANDOVER_PHASE);
    }
    *out = t;
    return LV_OK;
}

lv_err lvmps_control_handover_inner_stable(lv_control *h,
                                          const lv_control_step *step,
                                          lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    uint32_t i;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_handover_phase(h, step, (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED,
                             &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u || step->instance_count != t->inst_count) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_PHASE);
        goto done;
    }
    for (i = 0u; i < t->inst_count; ++i) {
        if (step->instances[i].cell.realm != t->insts[i].v.cell.realm ||
            step->instances[i].cell.instance != t->insts[i].v.cell.instance ||
            step->instances[i].cell.generation != t->insts[i].v.cell.generation ||
            step->instances[i].instance_generation != t->insts[i].v.instance_generation) {
            err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_REBUILD_DETAIL_INSTANCE_MISMATCH);
            goto done;
        }
        if (step->instances[i].evidence.len > 0u) {
            ctl_ev_copy(&t->insts[i].v.evidence, t->insts[i].ev,
                        sizeof(t->insts[i].ev), &step->instances[i].evidence);
        }
    }
    if (step->evidence.len == 0u && step->evidence.data == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_UNCONFIRMED);
        goto done;
    }
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE;
    h->rec.phase = t->t.phase;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_handover_transfer(lv_control *h,
                                       const lv_control_step *step,
                                       lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_handover_phase(h, step,
                             (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE,
                             &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u || step->old_endpoint_id != t->t.old_endpoint_id ||
        step->new_endpoint_id != t->t.new_endpoint_id ||
        !ctl_holder_valid(&step->old_holder) || !ctl_holder_valid(&step->new_holder) ||
        !ctl_holder_equal(&step->old_holder, &t->t.old_holder) ||
        !ctl_holder_equal(&step->new_holder, &t->t.new_holder)) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH);
        goto done;
    }
    if (step->evidence.len == 0u && step->evidence.data == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_UNCONFIRMED);
        goto done;
    }
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_TRANSFERRED;
    h->rec.phase = t->t.phase;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_handover_switch(lv_control *h, const lv_control_step *step,
                                    lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_control_record nr;
    lv_err err;
    uint64_t now_ns = 0u;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_handover_phase(h, step,
                             (uint32_t)LV_CONTROL_PHASE_HANDOVER_TRANSFERRED,
                             &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u || step->new_endpoint_id != t->t.new_endpoint_id ||
        !ctl_holder_valid(&step->new_holder) ||
        !ctl_holder_equal(&step->new_holder, &t->t.new_holder)) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH);
        goto done;
    }
    if (step->evidence.len == 0u && step->evidence.data == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_UNCONFIRMED);
        goto done;
    }
    (void)ctl_now_ns(h, &now_ns);
    memset(&nr, 0, sizeof(nr));
    nr.struct_size = (uint32_t)sizeof(nr);
    nr.published = 1u;
    nr.flags = (uint32_t)(LV_CONTROL_RECORD_FLAG_PUBLISHED |
                          LV_CONTROL_RECORD_FLAG_OLD_ISOLATED);
    nr.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_SWITCHED;
    nr.txn_id = t->t.txn_id;
    nr.control.realm = h->realm;
    nr.control.boot_generation = h->boot_generation;
    nr.control.generation = t->t.new_control_generation;
    nr.previous_generation = t->t.old_control_generation;
    nr.domain = t->t.domain;
    nr.execution_generation = t->t.execution_generation;
    nr.endpoint_id = t->t.new_endpoint_id;
    nr.holder = t->t.new_holder;
    nr.old_isolated = 1u;
    nr.old_released = 0u;
    nr.kernel_bindings_changed = 0u;
    nr.published_at.ns = now_ns;
    nr.published_at.boot_generation = h->boot_generation;
    ctl_ev_copy(&nr.evidence, t->rec_ev, sizeof(t->rec_ev), &step->evidence);
    err = ctl_persist_publish(h, &nr, t->new_image, diag);
    if (err != LV_OK) { goto done; }
    h->rec = nr;
    (void)snprintf(h->rec_image, sizeof(h->rec_image), "%s", t->new_image);
    h->rec.image_commit = h->rec_image;
    ctl_ev_copy(&h->rec.evidence, t->rec_ev, sizeof(t->rec_ev), &step->evidence);
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_SWITCHED;
    t->t.flags_observed |= (uint32_t)(LV_CONTROL_TXN_OBS_OLD_ISOLATED |
                                      LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED);
    h->stats.published += 1u;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_handover_release(lv_control *h, const lv_control_step *step,
                                     lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_control_record nr;
    lv_err err;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_handover_phase(h, step,
                             (uint32_t)LV_CONTROL_PHASE_HANDOVER_SWITCHED,
                             &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u || step->evidence.len == 0u) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_RELEASE_BLOCKED);
        goto done;
    }
    if (!h->have_published ||
        h->rec.control.generation != t->t.new_control_generation) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_RELEASE_BLOCKED);
        goto done;
    }
    nr = h->rec;
    nr.old_released = 1u;
    nr.flags |= (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED;
    nr.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_RELEASED;
    nr.released_at.ns = 0u;
    {
        uint64_t now_ns = 0u;
        (void)ctl_now_ns(h, &now_ns);
        nr.released_at.ns = now_ns;
    }
    nr.released_at.boot_generation = h->boot_generation;
    err = ctl_persist_publish(h, &nr, h->rec_image, diag);
    if (err != LV_OK) { goto done; }
    h->rec = nr;
    h->rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_RELEASED;
    t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_handover_abort(lv_control *h, const lv_control_step *step,
                                   lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { goto done; }
    t = ctl_find_txn(h, step->txn_id);
    if (t == NULL || t->t.kind != (uint32_t)LV_CONTROL_TXN_HANDOVER) {
        err = ctl_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_CONTROL_DETAIL_UNKNOWN);
        goto done;
    }
    err = ctl_gov_check(&step->gov, t->t.old_control_generation,
                        t->t.new_control_generation, diag);
    if (err != LV_OK) { goto done; }
    if (t->t.phase != (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED &&
        t->t.phase != (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE &&
        t->t.phase != (uint32_t)LV_CONTROL_PHASE_HANDOVER_TRANSFERRED) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_HANDOVER_PHASE);
        goto done;
    }
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_HANDOVER_ABORTED;
    h->rec.phase = t->t.phase;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

/* ------------------------------------------------------------- rebuild */

static lv_err ctl_rebuild_phase(lv_control *h, const lv_control_step *step,
                                uint32_t want_phase, ctl_txn **out,
                                lv_diag *diag)
{
    ctl_txn *t;
    lv_err err;
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { return err; }
    t = ctl_find_txn(h, step->txn_id);
    if (t == NULL || t->t.kind != (uint32_t)LV_CONTROL_TXN_REBUILD) {
        return ctl_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_CONTROL_DETAIL_UNKNOWN);
    }
    err = ctl_gov_check(&step->gov, t->t.new_control_generation,
                        t->t.old_control_generation, diag);
    if (err != LV_OK) { return err; }
    if (t->t.phase != want_phase) {
        return ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_REBUILD_DETAIL_PHASE);
    }
    *out = t;
    return LV_OK;
}

lv_err lvmps_control_rebuild_begin(lv_control *h, const lv_control_step *step,
                                   lv_control_txn *out, lv_diag *diag)
{
    lv_err err;
    uint64_t dig = 0u;
    ctl_txn *t = NULL;
    lv_control_record nr;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (ctl_find_active_txn(h) != NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_PHASE);
        goto done;
    }
    if (!h->have_published) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_NOT_PUBLISHED);
        goto done;
    }
    err = ctl_gov_check(&step->gov, h->rec.control.generation, 0u, diag);
    if (err != LV_OK) { goto done; }
    if (!lvmps_cell_id_valid(step->domain) || step->execution_generation == 0u ||
        step->old_control_generation == 0u ||
        step->new_control_generation <= step->old_control_generation ||
        step->old_endpoint_id == 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (step->old_control_generation != h->rec.control.generation ||
        step->new_control_generation != h->last_gen) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_CONTROL_DETAIL_OLD_GENERATION);
        goto done;
    }
    if (step->new_holder.pid > 0 && step->old_holder.pid > 0 &&
        ctl_holder_valid(&step->new_holder) &&
        ctl_holder_equal(&step->old_holder, &step->new_holder)) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_OLD_ALIVE);
        goto done;
    }
    if (!ctl_holder_valid(&step->old_holder)) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (h->rec.holder.pid > 0 &&
        !ctl_holder_equal(&step->old_holder, &h->rec.holder)) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH);
        goto done;
    }
    if (step->old_endpoint_id != h->rec.endpoint_id && h->rec.endpoint_id != 0u) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH);
        goto done;
    }
    if ((step->isolation_ref == NULL || step->isolation_ref[0] == '\0') &&
        (step->isolation_evidence.data == NULL ||
         step->isolation_evidence.len == 0u)) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_OLD_NOT_ISOLATED);
        goto done;
    }
    if (!ctl_str_ok(step->takeover_list_ref, CTL_STR_REF - 1u)) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                       LVMPS_REBUILD_DETAIL_REGISTRATION_LIST_MISSING);
        goto done;
    }
    if (step->instance_count > h->max_instances ||
        (step->instance_count > 0u && step->instances == NULL)) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    err = ctl_insts_validate(step->instances, step->instance_count, diag);
    if (err != LV_OK) { goto done; }
    err = lvmps_control_takeover_digest(step->instances, step->instance_count, &dig);
    if (err != LV_OK) {
        err = ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_CONTROL_DETAIL_CAPACITY);
        goto done;
    }
    if (dig != step->takeover_list_digest || dig == 0u ||
        step->takeover_list_digest == 0u) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                       LVMPS_REBUILD_DETAIL_REGISTRATION_LIST_MISSING);
        goto done;
    }
    err = ctl_txn_create(h, step, (uint32_t)LV_CONTROL_TXN_REBUILD,
                         (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED, &t, diag);
    if (err != LV_OK) { goto done; }
    nr = h->rec;
    nr.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED;
    nr.txn_id = t->t.txn_id;
    nr.old_isolated = 1u;
    nr.flags |= (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_ISOLATED;
    err = ctl_persist_publish(h, &nr, h->rec_image, diag);
    if (err != LV_OK) {
        ctl_txn_free(t);
        goto done;
    }
    h->rec = nr;
    h->rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    h->fenced = 1;
    h->fenced_gen = step->old_control_generation;
    t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_OLD_ISOLATED;
    h->stats.transactions += 1u;
    h->stats.rebuilds += 1u;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_rebuild_classify(lv_control *h,
                                      const lv_control_step *step,
                                      lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    uint32_t i;
    uint32_t alive = 0u;
    uint32_t lost = 0u;
    uint32_t unver = 0u;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_rebuild_phase(h, step, (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED,
                            &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u || step->instances == NULL ||
        step->instance_count != t->inst_count) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_REBUILD_DETAIL_INSTANCE_MISMATCH);
        goto done;
    }
    if (step->evidence.data == NULL || step->evidence.len == 0u) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_EVIDENCE);
        goto done;
    }
    err = ctl_insts_validate(step->instances, step->instance_count, diag);
    if (err != LV_OK) { goto done; }
    for (i = 0u; i < t->inst_count; ++i) {
        const lv_control_instance *n = &step->instances[i];
        if (n->cell.realm != t->insts[i].v.cell.realm ||
            n->cell.instance != t->insts[i].v.cell.instance ||
            n->cell.generation != t->insts[i].v.cell.generation ||
            n->instance_generation != t->insts[i].v.instance_generation) {
            err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_REBUILD_DETAIL_INSTANCE_MISMATCH);
            goto done;
        }
        if (strcmp(n->image_commit, t->insts[i].v.image_commit) != 0) {
            err = ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_REBUILD_DETAIL_ARTIFACT_MISMATCH);
            goto done;
        }
        if (n->liveness < (uint32_t)LV_RECOVERY_INSTANCE_ALIVE ||
            n->liveness > (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE) {
            err = ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_REBUILD_DETAIL_EVIDENCE);
            goto done;
        }
        if (n->liveness == (uint32_t)LV_RECOVERY_INSTANCE_ALIVE) {
            if (n->process.pid <= 0 || n->process.start_time == 0u ||
                n->process.issuance_domain == 0u ||
                n->process.boot_generation == 0u ||
                n->process.role < (uint32_t)LV_PROCESS_ROLE_STAGE0 ||
                n->process.role > (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER ||
                n->endpoint_id == 0u) {
                err = ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                               LVMPS_REBUILD_DETAIL_EVIDENCE);
                goto done;
            }
            alive += 1u;
        } else if (n->liveness == (uint32_t)LV_RECOVERY_INSTANCE_LOST) {
            lost += 1u;
        } else {
            unver += 1u;
        }
    }
    for (i = 0u; i < t->inst_count; ++i) {
        t->insts[i].v = step->instances[i];
        ctl_ev_copy(&t->insts[i].v.evidence, t->insts[i].ev,
                    sizeof(t->insts[i].ev), &step->instances[i].evidence);
        t->insts[i].v.image_commit = t->insts[i].image_commit;
    }
    t->t.alive_instances = alive;
    t->t.lost_instances = lost;
    t->t.unverifiable_instances = unver;
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED;
    if (alive > 0u) {
        t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_SURVIVORS_KEPT;
    }
    ctl_txn_set_ev(t, &step->evidence);
    h->rec.phase = t->t.phase;
    h->rec.alive_instances = alive;
    h->rec.lost_instances = lost;
    h->rec.unverifiable_instances = unver;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_rebuild_recover(lv_control *h,
                                     const lv_control_step *step,
                                     lv_control_txn *out_txn,
                                     lv_recovery_report *out_report,
                                     lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    lv_recovery_request req;
    lv_recovery_report rep;
    lv_diag rd;
    lv_err rerr;
    uint32_t rs;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_rebuild_phase(h, step, (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED,
                            &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (h->cfg.recovery == NULL || h->cfg.recovery_handle == NULL ||
        h->cfg.recovery->run == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_NOT_READY);
        goto done;
    }
    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    memset(&rd, 0, sizeof(rd));
    req.struct_size = (uint32_t)sizeof(req);
    req.mode = (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD;
    req.domain = t->t.domain;
    req.execution_generation = t->t.execution_generation;
    req.old_control_generation = t->t.old_control_generation;
    req.new_control_generation = t->t.new_control_generation;
    req.isolation_ref = t->isolation_ref[0] != '\0' ? t->isolation_ref : NULL;
    req.isolation_evidence = t->t.isolation_evidence;
    req.anchor = step->anchor;
    req.instances = step->recovery_instances;
    req.instance_count = step->recovery_instance_count;
    req.pending = step->pending;
    req.pending_count = step->pending_count;
    req.probes = step->probes;
    req.probe_count = step->probe_count;
    req.required_durability = step->required_durability;
    if (req.required_durability < h->cfg.required_durability) {
        req.required_durability = h->cfg.required_durability;
    }
    rep.struct_size = (uint32_t)sizeof(rep);
    rerr = h->cfg.recovery->run(h->cfg.recovery_handle, &req, &rep, &rd);
    rs = rep.state;
    /* COMPLETE is accepted only when the report is internally complete:
     * unresolved pending/residual/blocked/open findings never publish as
     * success, even if a faulty report claims COMPLETE. */
    if (rs == (uint32_t)LV_RECOVERY_COMPLETE &&
        (rep.pending != 0u || rep.skipped != 0u || rep.residual != 0u ||
         rep.blocked_instances != 0u || rep.reconcile_open != 0u)) {
        rs = rep.blocked_instances != 0u ? (uint32_t)LV_RECOVERY_BLOCKED
                                          : (uint32_t)LV_RECOVERY_INCOMPLETE;
    }
    rep.state = rs;
    t->recovery_ran = 1;
    t->recovery_state = rs;
    t->report_blocked = rep.blocked_instances;
    t->report_pending = rep.pending;
    t->report_residual = rep.residual;
    t->report_alive = rep.alive_instances;
    t->report_rebuilt = rep.rebuilt_instances;
    t->report_auth_state = rep.binding_auth_state;
    t->report_type_state = rep.binding_type_state;
    t->t.pending_items = rep.pending;
    t->t.residual_items = rep.residual;
    t->t.blocked_instances = rep.blocked_instances;
    t->t.binding_missing = 0u;
    /* Missing/expired/revoked/corrupt AUTH or TYPE bindings block the
     * affected scope (never a silent default allow); MODE falls back to
     * restricted and DISPOSAL to the recorded default only. */
    if (rep.binding_auth_state != 0u &&
        rep.binding_auth_state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        t->t.binding_missing += 1u;
    }
    if (rep.binding_type_state != 0u &&
        rep.binding_type_state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        t->t.binding_missing += 1u;
    }
    if (rep.alive_instances == t->t.alive_instances && t->t.alive_instances > 0u) {
        t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_SURVIVORS_KEPT;
    }
    if (rep.rebuilt_instances <= t->t.lost_instances) {
        t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_LOST_REAUTH_ONLY;
    }
    if (rs == (uint32_t)LV_RECOVERY_COMPLETE && rep.pending == 0u &&
        rep.residual == 0u && rep.skipped == 0u && rep.reconcile_open == 0u) {
        t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_PENDING_RECONCILED;
    }
    t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED;
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED;
    h->rec.phase = t->t.phase;
    h->rec.alive_instances = rep.alive_instances;
    h->rec.blocked_instances = rep.blocked_instances;
    if (out_report != NULL) {
        *out_report = rep;
    }
    ctl_ev_copy(&t->t.recovery_evidence, t->recov_ev, sizeof(t->recov_ev),
                &step->evidence);
    if (rerr == LV_OK && rs == (uint32_t)LV_RECOVERY_COMPLETE) {
        err = ctl_to_txn(t, out_txn);
        goto done;
    }
    if (rs == (uint32_t)LV_RECOVERY_ISOLATED) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RECOVERY_ISOLATED);
    } else if (rs == (uint32_t)LV_RECOVERY_BLOCKED) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RECOVERY_BLOCKED);
    } else if (rs == (uint32_t)LV_RECOVERY_INCOMPLETE) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RECOVERY_INCOMPLETE);
    } else if (rerr == LV_E_INTERNAL) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
    } else if (rerr == LV_OK) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RECOVERY_INCOMPLETE);
    } else {
        err = rerr;
        if (diag != NULL) {
            *diag = rd;
        }
    }
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_rebuild_publish(lv_control *h, const lv_control_step *step,
                                     lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_control_record nr;
    lv_err err;
    uint64_t now_ns = 0u;
    uint32_t rs;
    int allow_blocked;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_rebuild_phase(h, step, (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED,
                            &t, diag);
    if (err != LV_OK) { goto done; }
    if (!t->recovery_ran) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_PHASE);
        goto done;
    }
    if ((step->flags & ~(uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED) != 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    allow_blocked = (step->flags & (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED) != 0u;
    if (!ctl_holder_valid(&step->new_holder) || step->new_endpoint_id == 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (step->evidence.len == 0u || step->evidence.data == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_EVIDENCE);
        goto done;
    }
    if (ctl_holder_equal(&step->new_holder, &t->t.old_holder)) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_OLD_ALIVE);
        goto done;
    }
    if (t->t.new_endpoint_id != 0u && step->new_endpoint_id != t->t.new_endpoint_id) {
        err = ctl_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH);
        goto done;
    }
    rs = t->recovery_state;
    if (rs == (uint32_t)LV_RECOVERY_ISOLATED) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RECOVERY_ISOLATED);
        goto done;
    }
    if (rs != (uint32_t)LV_RECOVERY_COMPLETE) {
        if (rs != (uint32_t)LV_RECOVERY_BLOCKED &&
            rs != (uint32_t)LV_RECOVERY_INCOMPLETE) {
            err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_REBUILD_DETAIL_RECOVERY_INCOMPLETE);
            goto done;
        }
        if (!allow_blocked) {
            err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           rs == (uint32_t)LV_RECOVERY_BLOCKED
                               ? LVMPS_REBUILD_DETAIL_RECOVERY_BLOCKED
                               : LVMPS_REBUILD_DETAIL_RECOVERY_INCOMPLETE);
            goto done;
        }
        t->blocked_allowed = 1;
        t->t.blocked_instances = t->report_blocked;
        t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED;
    }
    /* Pending/residual counters are derived from the recovery report on
     * every publish attempt (idempotent; a failed publish retry does not
     * accumulate them). Pending work retained by an allowed blocked publish
     * remains residual; it is never reported as completed. */
    t->t.pending_items = t->report_pending;
    t->t.residual_items = t->report_residual;
    if (t->t.pending_items > 0u) {
        t->t.residual_items += t->t.pending_items;
    }
    (void)ctl_now_ns(h, &now_ns);
    memset(&nr, 0, sizeof(nr));
    nr.struct_size = (uint32_t)sizeof(nr);
    nr.published = 1u;
    nr.flags = (uint32_t)(LV_CONTROL_RECORD_FLAG_PUBLISHED |
                          LV_CONTROL_RECORD_FLAG_OLD_ISOLATED);
    if (t->blocked_allowed != 0) {
        nr.flags |= (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED;
    }
    nr.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED;
    nr.txn_id = t->t.txn_id;
    nr.control.realm = h->realm;
    nr.control.boot_generation = h->boot_generation;
    nr.control.generation = t->t.new_control_generation;
    nr.previous_generation = t->t.old_control_generation;
    nr.domain = t->t.domain;
    nr.execution_generation = t->t.execution_generation;
    nr.endpoint_id = step->new_endpoint_id;
    nr.holder = step->new_holder;
    nr.old_isolated = 1u;
    nr.old_released = 0u;
    nr.alive_instances = t->t.alive_instances;
    nr.lost_instances = t->t.lost_instances;
    nr.unverifiable_instances = t->t.unverifiable_instances;
    nr.blocked_instances = t->t.blocked_instances;
    nr.kernel_bindings_changed = 0u;
    nr.published_at.ns = now_ns;
    nr.published_at.boot_generation = h->boot_generation;
    ctl_ev_copy(&nr.evidence, t->rec_ev, sizeof(t->rec_ev), &step->evidence);
    err = ctl_persist_publish(h, &nr, t->new_image, diag);
    if (err != LV_OK) { goto done; }
    h->rec = nr;
    (void)snprintf(h->rec_image, sizeof(h->rec_image), "%s", t->new_image);
    h->rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    h->fenced = 0;
    ctl_txn_set_ev(t, &step->evidence);
    t->t.new_endpoint_id = step->new_endpoint_id;
    t->t.new_holder = step->new_holder;
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED;
    t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED;
    h->stats.published += 1u;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_rebuild_finish(lv_control *h, const lv_control_step *step,
                                    lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_control_record nr;
    lv_err err;
    uint64_t now_ns = 0u;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_rebuild_phase(h, step, (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED,
                            &t, diag);
    if (err != LV_OK) { goto done; }
    if (step->flags != 0u) {
        err = ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_REBUILD_DETAIL_ARGS);
        goto done;
    }
    if (step->evidence.len == 0u || step->evidence.data == NULL) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RELEASE_BLOCKED);
        goto done;
    }
    if (!h->have_published ||
        h->rec.control.generation != t->t.new_control_generation) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_RELEASE_BLOCKED);
        goto done;
    }
    nr = h->rec;
    nr.old_released = 1u;
    nr.flags |= (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED;
    nr.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED;
    (void)ctl_now_ns(h, &now_ns);
    nr.released_at.ns = now_ns;
    nr.released_at.boot_generation = h->boot_generation;
    err = ctl_persist_publish(h, &nr, h->rec_image, diag);
    if (err != LV_OK) { goto done; }
    h->rec = nr;
    h->rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED;
    t->t.flags_observed |= (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED;
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_control_rebuild_abort(lv_control *h, const lv_control_step *step,
                                   lv_control_txn *out, lv_diag *diag)
{
    ctl_txn *t = NULL;
    lv_err err;
    if (h == NULL || step == NULL) {
        return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_REBUILD_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&h->lock);
    err = ctl_step_basic(step, diag);
    if (err != LV_OK) { goto done; }
    t = ctl_find_txn(h, step->txn_id);
    if (t == NULL || t->t.kind != (uint32_t)LV_CONTROL_TXN_REBUILD) {
        err = ctl_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_CONTROL_DETAIL_UNKNOWN);
        goto done;
    }
    err = ctl_gov_check(&step->gov, t->t.new_control_generation,
                        t->t.old_control_generation, diag);
    if (err != LV_OK) { goto done; }
    if (t->t.phase != (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED &&
        t->t.phase != (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED &&
        t->t.phase != (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED) {
        err = ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REBUILD_DETAIL_PHASE);
        goto done;
    }
    ctl_txn_set_ev(t, &step->evidence);
    t->t.phase = (uint32_t)LV_CONTROL_PHASE_REBUILD_ABORTED;
    h->rec.phase = t->t.phase;
    /* The old generation stays fenced: no new control, fail closed. */
    err = ctl_to_txn(t, out);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}
