/* lv-MPS v1.11 update A1: in-process candidate execution adapter.
 *
 * Real loader + real CellCore: launch creates a staging Cell, loads the staged
 * candidate entry plugin through the kernel plugin loader (which runs the
 * candidate init/self-check in a child Cell), and returns actual observations.
 * stop unloads the plugin and destroys the staging Cell. Only host-trusted
 * SAME_PROCESS staging is admitted here; process isolation is a host executor.
 */
#include "internal/update/update_a1_exec.h"
#include "internal/update/update_internal.h"

#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define UPD_A1_INPROC_MAX_ACTIVE 8u

typedef struct a1x_slot {
    int used;
    uint64_t launch_id;
    uint64_t load_id;
    lv_cell_id cell;
    lv_plugin_loader *loader;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_mono_time start;
    uint64_t steps;
    uint64_t bytes;
    uint64_t depth;
    uint64_t plugins_loaded;
    uint32_t started;
    uint32_t isolation_form;
    uint32_t isolation_observed_only;
    lv_err status;
    lv_reason reason;
} a1x_slot;

struct lv_update_a1_inproc_exec {
    pthread_mutex_t lock;
    uint64_t next_launch_id;
    a1x_slot slots[UPD_A1_INPROC_MAX_ACTIVE];
};

static uint64_t a1x_elapsed_ns(const lv_mono_time *start, const lv_mono_time *end)
{
    if (start == NULL || end == NULL) return 0u;
    if (start->boot_generation != end->boot_generation) return 0u;
    if (end->ns < start->ns) return 0u;
    return end->ns - start->ns;
}

static void a1x_emit_fault(lv_fault_log *faults, const lv_cell_id *cell,
                          lv_reason reason, uint32_t phase, uint32_t flags)
{
    lv_fault_record fact; lv_diag fd;
    if (faults == NULL || cell == NULL || !lvmps_cell_id_valid(*cell)) return;
    memset(&fact, 0, sizeof(fact));
    fact.subject = *cell;
    fact.mode = (uint32_t)LV_MODE_RESTRICTED;
    fact.phase = phase;
    fact.reason = (uint32_t)reason;
    fact.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_REPORT;
    fact.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_REPORT;
    fact.flags = flags;
    lvmps_diag_clear(&fd);
    (void)lvmps_fault_emit(faults, &fact, &fd);
}

/* Force a Cell to DESTROYED from any non-terminal state. Counts transitions
 * performed into *steps. Used for cleanup after a launch that never reached
 * RUNNING or after stop failed to take the graceful path. */
static lv_err a1x_force_destroy(lv_cell_core *cells, const lv_cell_id *id,
                               uint64_t *steps)
{
    lv_cell_info info; lv_err err;
    err = lvmps_cell_core_get(cells, id, &info);
    if (err == LV_E_STALE_HANDLE) return LV_OK;
    if (err != LV_OK) return err;
    if (info.state == (uint32_t)LV_CELL_DESTROYED) return LV_OK;
    if (info.state == (uint32_t)LV_CELL_DRAINED) {
        if (steps != NULL) *steps += 1u;
        return lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_DESTROYED);
    }
    if (info.state != (uint32_t)LV_CELL_FAILED) {
        if (steps != NULL) *steps += 1u;
        err = lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_FAILED);
        if (err != LV_OK) return err;
    }
    if (steps != NULL) *steps += 1u;
    return lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_DESTROYED);
}

/* Graceful stop path: RUNNING/READY -> DRAINING -> DRAINED -> DESTROYED, or
 * force via FAILED for states from which DRAINING is not an edge. */
static lv_err a1x_stop_destroy(lv_cell_core *cells, const lv_cell_id *id,
                              uint64_t *steps)
{
    lv_cell_info info; lv_err err;
    err = lvmps_cell_core_get(cells, id, &info);
    if (err == LV_E_STALE_HANDLE) return LV_OK;
    if (err != LV_OK) return err;
    if (info.state == (uint32_t)LV_CELL_DESTROYED) return LV_OK;
    if (info.state == (uint32_t)LV_CELL_READY ||
        info.state == (uint32_t)LV_CELL_RUNNING) {
        if (steps != NULL) *steps += 1u;
        err = lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_DRAINING);
        if (err != LV_OK) return err;
        if (steps != NULL) *steps += 1u;
        err = lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_DRAINED);
        if (err != LV_OK) {
            (void)a1x_force_destroy(cells, id, steps);
            return err;
        }
        if (steps != NULL) *steps += 1u;
        return lvmps_cell_core_transition(cells, id, (uint32_t)LV_CELL_DESTROYED);
    }
    return a1x_force_destroy(cells, id, steps);
}

static int a1x_loader_record_cleaned(lv_plugin_loader *loader, uint64_t load_id,
                                     lv_plugin_load_record *out_rec)
{
    lv_plugin_load_record rec;
    if (load_id == 0u) return 1;
    memset(&rec, 0, sizeof(rec));
    if (lvmps_plugin_loader_get(loader, load_id, &rec) != LV_OK) return 0;
    if (out_rec != NULL) *out_rec = rec;
    if (rec.state == (uint32_t)LV_PLUGIN_UNLOADED) return 1;
    if (rec.state == (uint32_t)LV_PLUGIN_FAILED &&
        (rec.flags & LV_PLUGIN_RECORD_FINI_FAILED) == 0u) return 1;
    return 0;
}

static lv_err a1x_launch(void *ctx, const lv_update_a1_request *request,
                         const lv_update_a1_exec_context *exec,
                         lv_update_a1_exec_record *out, lv_diag *diag)
{
    lv_update_a1_inproc_exec *ex = (lv_update_a1_inproc_exec *)ctx;
    const lv_isolation_applied *si;
    lv_cell_spec cs; lv_cell_id staging;
    lv_plugin_load_spec spec; lv_plugin_load_record rec; lv_diag ld;
    lv_cell_info ci; lv_mono_time t0, t1;
    uint64_t steps = 0u, bytes = 0u;
    memset(&t0, 0, sizeof(t0)); memset(&t1, 0, sizeof(t1));
    lv_err err;
    int have_t0 = 0;

    if (diag != NULL) lvmps_diag_clear(diag);
    if (out != NULL) { memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); }
    if (ex == NULL || request == NULL || exec == NULL || out == NULL ||
        exec->staging_isolation == NULL || exec->cells == NULL ||
        exec->loader == NULL) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_UPDATE_DETAIL_ARGS);
    }
    si = exec->staging_isolation;
    if (si->struct_size != (uint32_t)sizeof(*si) ||
        (si->flags & LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK) != 0u) {
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->status = LV_E_NOT_READY; out->reason = LV_REASON_MISSING_COVERAGE;
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                             LVMPS_UPDATE_DETAIL_A1);
    }
    /* This adapter is only an in-process staging domain. It must never claim
     * to provide process isolation. */
    if (si->form != (uint32_t)LV_ISOLATION_SAME_PROCESS ||
        si->trust_class != (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST ||
        si->observed_only != 0u ||
        (si->flags & LV_ISOLATION_APPLIED_FLAG_VERIFIED) == 0u) {
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->status = LV_E_OUT_OF_SCOPE; out->reason = LV_REASON_MODE_VIOLATION;
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                             LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED);
    }
    if (exec->candidate_entry_symbol != NULL &&
        exec->candidate_entry_symbol[0] != 0 &&
        strcmp(exec->candidate_entry_symbol, LVMPS_KERNEL_PLUGIN_SYMBOL) != 0) {
        /* The kernel plugin loader only resolves lvmps_kernel_plugin_v1. */
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->status = LV_E_OUT_OF_SCOPE; out->reason = LV_REASON_MISSING_COVERAGE;
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                             LVMPS_UPDATE_DETAIL_A1);
    }
    if (lvmps_clock_mono(&t0) == LV_OK) have_t0 = 1;
    bytes += (uint64_t)strlen(exec->candidate_entry_path);
    bytes += (uint64_t)strlen(exec->candidate_entry_artifact);
    if (exec->candidate_entry_symbol != NULL) {
        bytes += (uint64_t)strlen(exec->candidate_entry_symbol);
    }

    memset(&cs, 0, sizeof(cs));
    cs.mode = (uint32_t)LV_MODE_RESTRICTED; cs.max_inflight = 1u;
    memset(&staging, 0, sizeof(staging));
    steps += 1u;
    err = lvmps_cell_core_add(exec->cells, &cs, &staging);
    if (err != LV_OK) {
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->status = err; out->reason = upd_reason_for_err(err);
        return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_A1);
    }
    steps += 1u;
    err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        steps += 1u;
        err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_READY);
    }
    if (err != LV_OK) {
        uint64_t csteps = 0u;
        (void)a1x_force_destroy(exec->cells, &staging, &csteps);
        steps += csteps;
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->status = err; out->reason = upd_reason_for_err(err);
        out->steps_used = steps; out->bytes_used = bytes;
        return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_A1);
    }

    memset(&spec, 0, sizeof(spec));
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.parent = staging;
    spec.cell_max_inflight = 1u;
    memset(&rec, 0, sizeof(rec)); lvmps_diag_clear(&ld);
    steps += 1u;
    err = lvmps_plugin_loader_load(exec->loader, exec->candidate_entry_path,
                                   &spec, &rec, &ld);
    if (rec.load_id != 0u) {
        out->load_id = rec.load_id;
        out->plugins_loaded = 1u;
    }
    if (rec.plugin_id != NULL) bytes += (uint64_t)strlen(rec.plugin_id);
    bytes += (uint64_t)sizeof(rec);
    if (err != LV_OK) {
        if (lvmps_cell_id_valid(rec.cell)) {
            /* The loader created a candidate Cell and ran candidate code before
             * failing init. A real candidate execution domain started: keep the
             * staging Cell alive so check_a1 always calls stop(). */
            out->started = 1u;
            out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
            out->cell = staging;
            out->isolation_form = si->form;
            out->isolation_observed_only = 0u;
            out->steps_used = steps; out->bytes_used = bytes; out->depth_used = 1u;
            out->status = err;
            out->reason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err);
            if (have_t0 && lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&t0, &t1);
            {
                uint32_t i; int allocated = 0;
                (void)pthread_mutex_lock(&ex->lock);
                for (i = 0u; i < UPD_A1_INPROC_MAX_ACTIVE; ++i) {
                    if (!ex->slots[i].used) {
                        a1x_slot *s = &ex->slots[i];
                        ex->next_launch_id += 1u;
                        if (ex->next_launch_id == 0u) ex->next_launch_id = 1u;
                        memset(s, 0, sizeof(*s));
                        s->used = 1; s->launch_id = ex->next_launch_id;
                        s->load_id = rec.load_id; s->cell = staging;
                        s->loader = exec->loader; s->cells = exec->cells;
                        s->faults = exec->faults; s->start = t0;
                        s->steps = steps; s->bytes = bytes; s->depth = 1u;
                        s->plugins_loaded = rec.load_id != 0u ? 1u : 0u;
                        s->started = 1u; s->isolation_form = si->form;
                        s->status = err; s->reason = out->reason;
                        out->launch_id = s->launch_id;
                        allocated = 1;
                        break;
                    }
                }
                (void)pthread_mutex_unlock(&ex->lock);
                if (!allocated) {
                    out->launch_id = 0u; out->load_id = 0u; out->plugins_loaded = 0u;
                    return upd_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                         LVMPS_UPDATE_DETAIL_A1);
                }
            }
            return upd_diag_fail(diag, err,
                                 out->reason != LV_REASON_NONE ? out->reason : upd_reason_for_err(err),
                                 LVMPS_UPDATE_DETAIL_A1);
        }
        /* Failure before any candidate Cell existed: loader refused the entry. */
        {
            uint64_t csteps = 0u;
            (void)a1x_force_destroy(exec->cells, &staging, &csteps);
            steps += csteps;
        }
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->started = 0u;
        out->steps_used = steps; out->bytes_used = bytes;
        out->status = err;
        out->reason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err);
        if (have_t0 && lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&t0, &t1);
        return upd_diag_fail(diag, err, out->reason, LVMPS_UPDATE_DETAIL_A1);
    }

    /* Loader succeeded: verify the record is ACTIVE and its Cell is a child of
     * the staging Cell in the supplied real CellCore. */
    memset(&ci, 0, sizeof(ci));
    steps += 1u;
    if (rec.state != (uint32_t)LV_PLUGIN_ACTIVE || rec.load_id == 0u ||
        lvmps_cell_core_get(exec->cells, &rec.cell, &ci) != LV_OK ||
        memcmp(&ci.parent, &staging, sizeof(staging)) != 0) {
        lv_diag ud; (void)lvmps_plugin_loader_unload(exec->loader, rec.load_id, &ud);
        { uint64_t csteps = 0u; (void)a1x_force_destroy(exec->cells, &staging, &csteps); steps += csteps; }
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->load_id = rec.load_id; out->plugins_loaded = 1u;
        out->steps_used = steps; out->bytes_used = bytes;
        out->status = LV_E_NOT_READY; out->reason = LV_REASON_NOT_READY;
        if (have_t0 && lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&t0, &t1);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_UPDATE_DETAIL_A1);
    }
    steps += 1u;
    err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_RUNNING);
    if (err != LV_OK) {
        lv_diag ud; (void)lvmps_plugin_loader_unload(exec->loader, rec.load_id, &ud);
        { uint64_t csteps = 0u; (void)a1x_force_destroy(exec->cells, &staging, &csteps); steps += csteps; }
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->load_id = rec.load_id; out->plugins_loaded = 1u;
        out->steps_used = steps; out->bytes_used = bytes;
        out->status = err; out->reason = upd_reason_for_err(err);
        if (have_t0 && lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&t0, &t1);
        return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_A1);
    }

    {
        uint32_t i; int allocated = 0;
        (void)pthread_mutex_lock(&ex->lock);
        for (i = 0u; i < UPD_A1_INPROC_MAX_ACTIVE; ++i) {
            if (!ex->slots[i].used) {
                a1x_slot *s = &ex->slots[i];
                ex->next_launch_id += 1u;
                if (ex->next_launch_id == 0u) ex->next_launch_id = 1u;
                memset(s, 0, sizeof(*s));
                s->used = 1; s->launch_id = ex->next_launch_id;
                s->load_id = rec.load_id; s->cell = staging;
                s->loader = exec->loader; s->cells = exec->cells;
                s->faults = exec->faults; s->start = t0;
                s->steps = steps; s->bytes = bytes; s->depth = 2u;
                s->plugins_loaded = 1u; s->started = 1u;
                s->isolation_form = si->form; s->status = LV_OK; s->reason = LV_REASON_NONE;
                out->launch_id = s->launch_id;
                allocated = 1;
                break;
            }
        }
        (void)pthread_mutex_unlock(&ex->lock);
        if (!allocated) {
            lv_diag ud; (void)lvmps_plugin_loader_unload(exec->loader, rec.load_id, &ud);
            { uint64_t csteps = 0u; (void)a1x_force_destroy(exec->cells, &staging, &csteps); steps += csteps; }
            out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
            out->load_id = rec.load_id; out->plugins_loaded = 1u;
            out->steps_used = steps; out->bytes_used = bytes;
            out->status = LV_E_POOL_FULL; out->reason = LV_REASON_CAPACITY;
            return upd_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                 LVMPS_UPDATE_DETAIL_A1);
        }
    }
    out->started = 1u;
    out->state = (uint32_t)LV_UPDATE_A1_EXEC_PASSED;
    out->isolation_form = si->form;
    out->isolation_observed_only = 0u;
    out->cell = staging;
    out->steps_used = steps; out->bytes_used = bytes; out->depth_used = 2u;
    out->status = LV_OK; out->reason = LV_REASON_NONE;
    if (have_t0 && lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&t0, &t1);
    if (diag != NULL) upd_diag_ok(diag, NULL);
    return LV_OK;
}

static lv_err a1x_stop(void *ctx, const lv_update_a1_exec_record *launched,
                       lv_update_a1_exec_record *out, lv_diag *diag)
{
    lv_update_a1_inproc_exec *ex = (lv_update_a1_inproc_exec *)ctx;
    a1x_slot *slot = NULL; a1x_slot snap; uint32_t i;
    lv_diag ld; lv_err err = LV_OK, uerr;
    uint64_t steps = 0u; lv_mono_time t1;

    if (diag != NULL) lvmps_diag_clear(diag);
    if (out != NULL) { memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); }
    if (ex == NULL || launched == NULL || out == NULL) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_UPDATE_DETAIL_ARGS);
    }
    memset(&snap, 0, sizeof(snap));
    (void)pthread_mutex_lock(&ex->lock);
    for (i = 0u; i < UPD_A1_INPROC_MAX_ACTIVE; ++i) {
        if (ex->slots[i].used && ex->slots[i].launch_id == launched->launch_id) {
            slot = &ex->slots[i]; snap = *slot; break;
        }
    }
    (void)pthread_mutex_unlock(&ex->lock);
    if (slot == NULL || launched->launch_id == 0u) {
        out->started = launched->started; out->cell = launched->cell;
        out->launch_id = launched->launch_id; out->load_id = launched->load_id;
        out->plugins_loaded = launched->plugins_loaded;
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_STOPPED;
        out->status = LV_E_STALE_HANDLE; out->reason = LV_REASON_HANDLE_STALE;
        return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                             LVMPS_UPDATE_DETAIL_A1);
    }
    steps = snap.steps;

    /* Unload candidate entry when the loader record still needs cleanup. */
    if (snap.load_id != 0u) {
        lv_plugin_load_record rec;
        memset(&rec, 0, sizeof(rec)); lvmps_diag_clear(&ld);
        if (lvmps_plugin_loader_get(snap.loader, snap.load_id, &rec) != LV_OK) {
            err = LV_E_NOT_READY;
        } else if (rec.state == (uint32_t)LV_PLUGIN_ACTIVE ||
                   rec.state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED ||
                   (rec.state == (uint32_t)LV_PLUGIN_FAILED &&
                    (rec.flags & LV_PLUGIN_RECORD_FINI_FAILED) != 0u)) {
            steps += 1u;
            uerr = lvmps_plugin_loader_unload(snap.loader, snap.load_id, &ld);
            if (uerr != LV_OK) err = uerr;
        }
    }
    /* Destroy the staging Cell (only when the plugin Cell is gone). */
    if (err == LV_OK && lvmps_cell_id_valid(snap.cell)) {
        lv_err derr = a1x_stop_destroy(snap.cells, &snap.cell, &steps);
        if (derr != LV_OK) err = derr;
    }
    if (err == LV_OK && snap.load_id != 0u &&
        !a1x_loader_record_cleaned(snap.loader, snap.load_id, NULL)) {
        err = LV_E_NOT_READY;
    }
    if (err == LV_OK && lvmps_cell_id_valid(snap.cell)) {
        lv_cell_info ci;
        lv_err gerr = lvmps_cell_core_get(snap.cells, &snap.cell, &ci);
        if (gerr == LV_OK && ci.state != (uint32_t)LV_CELL_DESTROYED) err = LV_E_NOT_READY;
        else if (gerr != LV_OK && gerr != LV_E_STALE_HANDLE) err = gerr;
    }

    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    out->started = snap.started;
    out->isolation_form = snap.isolation_form;
    out->isolation_observed_only = snap.isolation_observed_only;
    out->cell = snap.cell; out->launch_id = snap.launch_id; out->load_id = snap.load_id;
    out->plugins_loaded = snap.plugins_loaded;
    out->steps_used = steps; out->bytes_used = snap.bytes; out->depth_used = snap.depth;
    out->state = (uint32_t)LV_UPDATE_A1_EXEC_STOPPED;
    if (lvmps_clock_mono(&t1) == LV_OK) out->elapsed_ns = a1x_elapsed_ns(&snap.start, &t1);
    if (err != LV_OK) {
        out->status = err; out->reason = LV_REASON_NOT_READY;
        /* Keep the slot: residual responsibility is retained and stop may be
         * retried; a fault fact records the failure when a log is available. */
        a1x_emit_fault(snap.faults, &snap.cell, LV_REASON_NOT_READY,
                       (uint32_t)LV_FAULT_PHASE_BLOCKED, LV_FAULT_FLAG_CRITICAL);
        return upd_diag_fail(diag, err, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_A1);
    }
    (void)pthread_mutex_lock(&ex->lock);
    for (i = 0u; i < UPD_A1_INPROC_MAX_ACTIVE; ++i) {
        if (ex->slots[i].used && ex->slots[i].launch_id == snap.launch_id) {
            memset(&ex->slots[i], 0, sizeof(ex->slots[i])); break;
        }
    }
    (void)pthread_mutex_unlock(&ex->lock);
    out->status = LV_OK; out->reason = LV_REASON_NONE;
    if (diag != NULL) upd_diag_ok(diag, NULL);
    return LV_OK;
}

lv_err lvmps_update_a1_inproc_exec_create(lv_update_a1_inproc_exec **out,
                                          lv_diag *diag)
{
    lv_update_a1_inproc_exec *ex;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (out == NULL) return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    *out = NULL;
    ex = (lv_update_a1_inproc_exec *)calloc(1u, sizeof(*ex));
    if (ex == NULL) return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    if (pthread_mutex_init(&ex->lock, NULL) != 0) {
        free(ex);
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    *out = ex;
    return LV_OK;
}

void lvmps_update_a1_inproc_exec_ops(lv_update_a1_inproc_exec *ex,
                                     lv_update_a1_exec_ops *out_ops)
{
    if (out_ops == NULL) return;
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->api_version = LVMPS_UPDATE_A1_EXEC_API_VERSION;
    out_ops->struct_size = (uint32_t)sizeof(*out_ops);
    out_ops->ctx = ex;
    out_ops->launch = a1x_launch;
    out_ops->stop = a1x_stop;
}

lv_err lvmps_update_a1_inproc_exec_destroy(lv_update_a1_inproc_exec *ex,
                                           lv_diag *diag)
{
    uint32_t i;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (ex == NULL) return LV_OK;
    (void)pthread_mutex_lock(&ex->lock);
    for (i = 0u; i < UPD_A1_INPROC_MAX_ACTIVE; ++i) {
        if (ex->slots[i].used) {
            (void)pthread_mutex_unlock(&ex->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                 LVMPS_UPDATE_DETAIL_A1);
        }
    }
    (void)pthread_mutex_unlock(&ex->lock);
    (void)pthread_mutex_destroy(&ex->lock);
    free(ex);
    return LV_OK;
}
