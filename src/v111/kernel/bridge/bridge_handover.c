/* lv-MPS v1.11 M7: bridge-level C<->Python replacement helper.
 *
 * Sequenced stateful handover between two endpoints (C implementation and
 * Python plugin instance, or any two endpoints implementing the service
 * endpoint ops):
 *   prepare(new) -> prepare(old) -> drain(old) -> export_state(old) ->
 *   import_state(new) -> fence(new) -> fence(old) -> commit(new) ->
 *   retire(old)
 *
 * This helper does NOT own slot/lifecycle state (M3 does); it only orders the
 * bridge-side state transfer and never turns a failed abort into a claim of
 * rollback. Before commit, any failure aborts the candidate and the old
 * endpoint; rollback_ok is 1 only when both needed aborts succeeded. After
 * commit, an old-retire failure keeps committed=1 and sets retire_pending=1
 * (responsibility retained, no rollback and no re-execution).
 *
 * State is a canonical bridge value (bytes); no C/Python pointer crosses.
 * ASCII-only by contract.
 */
#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HO_COMPONENT LVMPS_BRIDGE_COMPONENT
#define HO_COMP_VERSION LVMPS_BRIDGE_COMPONENT_VERSION
#define HO_DETAIL_MAX 240u
#define HO_STATE_MAX (4u * 1024u * 1024u)

static lv_err ho_step(lv_bridge_endpoint_ops *ep, const char *name,
                      lv_err (*fn)(void *, lv_diag *), char *detail,
                      size_t dcap)
{
    lv_diag d;
    lv_err err;

    if (fn == NULL) {
        return LV_OK;
    }
    lvmps_diag_clear(&d);
    err = fn(ep->ctx, &d);
    if (err != LV_OK) {
        (void)snprintf(detail, dcap, "%s failed: %s", name,
                       d.detail != NULL ? d.detail : lvmps_err_name(err));
        return err;
    }
    return LV_OK;
}

static lv_err ho_export(lv_bridge_endpoint_ops *ep, uint8_t **out_buf,
                        size_t *out_len, char *detail, size_t dcap)
{
    size_t cap = 4096u;
    uint8_t *buf = NULL;
    uint32_t attempt;

    *out_buf = NULL;
    *out_len = 0u;
    for (attempt = 0u; attempt < 4u; ++attempt) {
        lv_bytes_out out;
        lv_diag d;
        lv_err err;

        buf = (uint8_t *)malloc(cap);
        if (buf == NULL) {
            (void)snprintf(detail, dcap, "out of memory for handover state");
            return LV_E_ARENA_FULL;
        }
        memset(&out, 0, sizeof(out));
        out.buf = buf;
        out.cap = cap;
        lvmps_diag_clear(&d);
        err = ep->export_state(ep->ctx, &out, &d);
        if (err == LV_OK) {
            *out_buf = buf;
            *out_len = out.len;
            return LV_OK;
        }
        free(buf);
        buf = NULL;
        if (err == LV_E_ARENA_FULL && out.len > cap && out.len <= HO_STATE_MAX) {
            cap = out.len;
            continue;
        }
        (void)snprintf(detail, dcap, "export_state failed: %s",
                       d.detail != NULL ? d.detail : lvmps_err_name(err));
        return err;
    }
    (void)snprintf(detail, dcap, "export_state did not converge");
    return LV_E_ARENA_FULL;
}

static void ho_fill_result(lv_bridge_handover_result *out, lv_err status,
                           lv_reason reason, uint32_t stage, uint32_t committed,
                           uint32_t rollback_ok, uint32_t retire_pending,
                           const char *detail)
{
    char detail_copy[HO_DETAIL_MAX];

    detail_copy[0] = '\0';
    if (detail != NULL) {
        (void)snprintf(detail_copy, sizeof(detail_copy), "%s", detail);
    }
    out->status = status;
    out->stage = stage;
    out->committed = committed;
    out->rollback_ok = rollback_ok;
    out->retire_pending = retire_pending;
    (void)memcpy(out->detail, detail_copy, sizeof(out->detail));
    out->detail[sizeof(out->detail) - 1u] = '\0';
    lvmps_diag_clear(&out->diag);
    out->diag.status = status;
    out->diag.reason = reason;
    out->diag.budget_kind = (uint32_t)LV_BUDGET_NONE;
    out->diag.flags = 0u;
    out->diag.component_version = HO_COMP_VERSION;
    out->diag.component = HO_COMPONENT;
    out->diag.detail = out->detail;
    out->diag.location = NULL;
}

static lv_err ho_abort(lv_bridge_endpoint_ops *ep, const char *name,
                       char *detail, size_t dcap, bool *ok)
{
    lv_diag d;
    lv_err err;

    *ok = true;
    if (ep == NULL || ep->abort == NULL) {
        return LV_OK;
    }
    lvmps_diag_clear(&d);
    err = ep->abort(ep->ctx, &d);
    if (err != LV_OK) {
        *ok = false;
        if (detail[0] != '\0') {
            size_t n = strlen(detail);
            (void)snprintf(detail + n, dcap - n, "; %s abort failed: %s", name,
                           d.detail != NULL ? d.detail
                                            : lvmps_err_name(err));
        } else {
            (void)snprintf(detail, dcap, "%s abort failed: %s", name,
                           d.detail != NULL ? d.detail
                                            : lvmps_err_name(err));
        }
        return err;
    }
    return LV_OK;
}

static lv_err ho_fail_before_commit(lv_bridge_endpoint_ops *old_ep,
                                    lv_bridge_endpoint_ops *new_ep,
                                    lv_err err, lv_reason reason,
                                    uint32_t stage, bool new_touched,
                                    bool old_touched, const char *step,
                                    lv_bridge_handover_result *out)
{
    char detail[HO_DETAIL_MAX];
    bool new_ok = true;
    bool old_ok = true;

    (void)snprintf(detail, sizeof(detail), "handover failed at %s: %s", step,
                   lvmps_err_name(err));
    if (new_touched) {
        (void)ho_abort(new_ep, "candidate", detail, sizeof(detail), &new_ok);
    }
    if (old_touched) {
        (void)ho_abort(old_ep, "old", detail, sizeof(detail), &old_ok);
    }
    ho_fill_result(out, err, bridge_reason_valid(reason)
                                  ? reason
                                  : bridge_reason_for_err(err),
                   stage, 0u, (new_ok && old_ok) ? 1u : 0u, 0u, detail);
    return err;
}

lv_err lvmps_bridge_handover_run(const lv_bridge_endpoint_ops *old_ep,
                                 const lv_bridge_endpoint_ops *new_ep,
                                 lv_bridge_handover_result *out)
{
    lv_bridge_endpoint_ops oldc;
    lv_bridge_endpoint_ops newc;
    uint8_t *state = NULL;
    size_t state_len = 0u;
    lv_err err = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    uint32_t stage = 0u;
    uint32_t committed = 0u;
    char detail[HO_DETAIL_MAX];

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    detail[0] = '\0';
    if (old_ep == NULL || new_ep == NULL ||
        old_ep->struct_size < (uint32_t)sizeof(*old_ep) ||
        new_ep->struct_size < (uint32_t)sizeof(*new_ep) ||
        old_ep->api_version != LVMPS_BRIDGE_SERVICE_API_VERSION ||
        new_ep->api_version != LVMPS_BRIDGE_SERVICE_API_VERSION ||
        old_ep->ctx == NULL || new_ep->ctx == NULL ||
        old_ep->prepare == NULL || old_ep->drain == NULL ||
        old_ep->export_state == NULL || old_ep->import_state == NULL ||
        old_ep->commit == NULL || old_ep->abort == NULL ||
        old_ep->retire == NULL || new_ep->prepare == NULL ||
        new_ep->drain == NULL || new_ep->export_state == NULL ||
        new_ep->import_state == NULL || new_ep->commit == NULL ||
        new_ep->abort == NULL || new_ep->retire == NULL) {
        ho_fill_result(out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u, 0u, 0u, 0u,
                       "handover endpoint ops are incomplete");
        return LV_E_INTERNAL;
    }
    oldc = *old_ep;
    newc = *new_ep;

    /* 1. prepare candidate */
    err = ho_step(&newc, "prepare(new)", newc.prepare, detail, sizeof(detail));
    if (err != LV_OK) {
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     false, "prepare(new)", out);
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_PREPARE_NEW;

    /* 2. prepare old */
    err = ho_step(&oldc, "prepare(old)", oldc.prepare, detail, sizeof(detail));
    if (err != LV_OK) {
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     false, "prepare(old)", out);
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_PREPARE_OLD;

    /* 3. drain old (stops new work; requires in-flight drained) */
    err = ho_step(&oldc, "drain(old)", oldc.drain, detail, sizeof(detail));
    if (err != LV_OK) {
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     true, "drain(old)", out);
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_DRAIN_OLD;

    /* 4. export state from old */
    err = ho_export(&oldc, &state, &state_len, detail, sizeof(detail));
    if (err != LV_OK) {
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     true, "export_state(old)", out);
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_EXPORT_STATE;

    /* 5. import state into candidate */
    {
        lv_bytes_in in;
        lv_diag d;
        in.ptr = state;
        in.len = state_len;
        lvmps_diag_clear(&d);
        err = newc.import_state(newc.ctx, in, &d);
        if (err != LV_OK) {
            (void)snprintf(detail, sizeof(detail), "import_state failed: %s",
                           d.detail != NULL ? d.detail
                                            : lvmps_err_name(err));
            free(state);
            return ho_fail_before_commit(&oldc, &newc, err,
                                         bridge_reason_for_err(err), stage,
                                         true, true, "import_state(new)", out);
        }
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_IMPORT_STATE;

    /* 6. fence: both sides must have no in-flight callbacks */
    err = ho_step(&newc, "fence(new)", newc.fence, detail, sizeof(detail));
    if (err == LV_OK) {
        err = ho_step(&oldc, "fence(old)", oldc.fence, detail,
                      sizeof(detail));
    }
    if (err != LV_OK) {
        free(state);
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     true, "fence", out);
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_FENCE;

    /* 7. commit candidate */
    err = ho_step(&newc, "commit(new)", newc.commit, detail, sizeof(detail));
    if (err != LV_OK) {
        free(state);
        return ho_fail_before_commit(&oldc, &newc, err,
                                     bridge_reason_for_err(err), stage, true,
                                     true, "commit(new)", out);
    }
    committed = 1u;
    stage = (uint32_t)LV_BRIDGE_HANDOVER_COMMIT;
    free(state);
    state = NULL;

    /* 8. retire old: after commit this is not rolled back. */
    {
        lv_diag d;
        lvmps_diag_clear(&d);
        err = oldc.retire(oldc.ctx, &d);
        if (err != LV_OK) {
            (void)snprintf(detail, sizeof(detail),
                           "handover committed but retire(old) failed: %s",
                           d.detail != NULL ? d.detail
                                            : lvmps_err_name(err));
            ho_fill_result(out, err, bridge_reason_for_err(err), stage, 1u, 0u,
                           1u, detail);
            return err;
        }
    }
    stage = (uint32_t)LV_BRIDGE_HANDOVER_RETIRE_OLD;
    ho_fill_result(out, LV_OK, LV_REASON_NONE, stage, 1u, 0u, 0u, NULL);
    (void)reason;
    (void)committed;
    return LV_OK;
}
