/* lv-MPS v1.11 update A1: real candidate execution check (M10 C4).
 *
 * A1 is only passed when a real isolated staging candidate execution was
 * launched through the supplied host executor under the captured OLD/CURRENT
 * rule and kernel-auth authority, within the bounded budget, and was stopped
 * and cleaned up. Staged structural self-checks alone are never A1 evidence:
 * legacy/empty execution contexts fail closed with update.a1 / NOT_READY.
 * Candidate rules are never installed or activated here (candidate_rules_active
 * is always 0); a failed, refused, unknown, budget-exhausted or uncleaned
 * candidate leaves the old generation active and retained.
 */
#include "internal/update/update_internal.h"
#include "internal/store/store_hash.h"

#include <lvmps/abi.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/trust.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define UPD_A1_MAX_STEPS (1024u * 1024u)
#define UPD_A1_MAX_BYTES (1024u * 1024u * 1024u)
#define UPD_A1_MAX_DEPTH 64u
#define UPD_A1_MAX_CANDIDATE_PLUGINS 64u
#define UPD_A1_MAX_ENTRY_FILE_BYTES (128u * 1024u * 1024u)

typedef struct a1_obs {
    uint64_t steps;
    uint64_t bytes;
    uint64_t depth;
    uint64_t elapsed_ns;
    uint64_t launch_id;
    uint64_t load_id;
    uint64_t plugins_loaded;
    lv_cell_id cell;
    uint32_t started;
    uint32_t state;
    uint32_t isolation_form;
    uint32_t isolation_observed_only;
    uint32_t cleanup_done;
} a1_obs;

static int a1_state_valid(uint32_t s)
{
    return s <= (uint32_t)LV_UPDATE_A1_EXEC_STOPPED;
}

static int a1_path_under(const char *base, const char *path)
{
    size_t n; const char *p;
    if (base == NULL || path == NULL) return 0;
    n = strlen(base);
    while (n > 1u && base[n - 1u] == '/') n -= 1u;
    if (n == 0u || strncmp(base, path, n) != 0) return 0;
    if (path[n] != '/') return 0;
    p = path + n + 1u;
    if (*p == 0) return 0;
    while (*p != 0) {
        const char *slash = strchr(p, '/');
        size_t len = slash != NULL ? (size_t)(slash - p) : strlen(p);
        if (len == 2u && p[0] == '.' && p[1] == '.') return 0;
        if (slash == NULL) break;
        p = slash + 1u;
    }
    return 1;
}

static int a1_file_sha256(const char *path, uint8_t out[32])
{
    struct stat st; FILE *f; uint8_t *buf; size_t n;
    if (path == NULL || out == NULL) return 0;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    if (st.st_size <= 0 || (uint64_t)st.st_size > (uint64_t)UPD_A1_MAX_ENTRY_FILE_BYTES) return 0;
    f = fopen(path, "rb");
    if (f == NULL) return 0;
    buf = (uint8_t *)malloc((size_t)st.st_size);
    if (buf == NULL) { (void)fclose(f); return 0; }
    n = fread(buf, 1u, (size_t)st.st_size, f);
    (void)fclose(f);
    if (n != (size_t)st.st_size) { free(buf); return 0; }
    lvmps_sha256(buf, n, out);
    free(buf);
    return 1;
}

/* The staged entry file must be the candidate image artifact named by the
 * execution context: A1 binds the actually-loaded file to the candidate image
 * digest instead of trusting a declared path. */
static int a1_entry_digest_ok(const upd_attempt *a,
                              const lv_update_a1_exec_context *ctx)
{
    uint32_t i; uint8_t file_digest[32];
    if (a == NULL || ctx == NULL || ctx->candidate_entry_artifact == NULL ||
        ctx->candidate_entry_path == NULL) return 0;
    for (i = 0u; i < a->cand_image.artifact_count; ++i) {
        const lv_artifact *art = &a->cand_image.artifacts[i];
        if (art->name == NULL || strcmp(art->name, ctx->candidate_entry_artifact) != 0) continue;
        if (art->digest.algorithm != LVMPS_DIGEST_SHA256 || art->digest.reserved != 0u) return 0;
        if (!a1_file_sha256(ctx->candidate_entry_path, file_digest)) return 0;
        return memcmp(file_digest, art->digest.bytes, 32u) == 0;
    }
    return 0;
}

static void a1_emit_fault(const lv_update_a1_exec_context *ctx,
                          const lv_cell_id *cell, lv_reason reason,
                          uint32_t phase, uint32_t flags)
{
    lv_fault_record fact; lv_diag fd;
    if (ctx == NULL || ctx->faults == NULL || cell == NULL ||
        !lvmps_cell_id_valid(*cell)) return;
    memset(&fact, 0, sizeof(fact));
    fact.subject = *cell;
    fact.mode = (uint32_t)LV_MODE_RESTRICTED;
    fact.phase = phase;
    fact.reason = (uint32_t)reason;
    fact.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_REPORT;
    fact.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_REPORT;
    fact.flags = flags;
    lvmps_diag_clear(&fd);
    (void)lvmps_fault_emit(ctx->faults, &fact, &fd);
}

static int a1_loader_cleaned(lv_plugin_loader *loader, uint64_t load_id)
{
    lv_plugin_load_record rec;
    if (load_id == 0u) return 1;
    memset(&rec, 0, sizeof(rec));
    if (lvmps_plugin_loader_get(loader, load_id, &rec) != LV_OK) return 0;
    if (rec.state == (uint32_t)LV_PLUGIN_UNLOADED) return 1;
    if (rec.state == (uint32_t)LV_PLUGIN_FAILED &&
        (rec.flags & LV_PLUGIN_RECORD_FINI_FAILED) == 0u) return 1;
    return 0;
}

static void a1_fill_out(lv_update_check_result *out, const a1_obs *obs)
{
    out->a1_started = obs->started;
    out->a1_state = obs->state;
    out->a1_isolation_form = obs->isolation_form;
    out->a1_cleanup_done = obs->cleanup_done;
    out->a1_launch_id = obs->launch_id;
    out->a1_load_id = obs->load_id;
    out->a1_cell = obs->cell;
    out->a1_budget_used_depth = obs->depth;
    out->a1_elapsed_ns = obs->elapsed_ns;
    out->a1_plugins_loaded = obs->plugins_loaded;
    out->budget_used_steps = obs->steps;
    out->budget_used_bytes = obs->bytes;
}

lv_err upd_check_a1_impl(lv_update *u, const lv_update_a1_request *req,
                         lv_update_check_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL; lv_err err; lv_err cerr = LV_OK;
    lv_reason creason = LV_REASON_NONE; const char *cdetail = NULL;
    lv_diag ld, sd;
    const lv_update_a1_exec_context *ctx = NULL;
    const lv_isolation_applied *si = NULL;
    lv_update_a1_exec_record launched, stopped;
    lv_deployment_decision dec;
    lv_cell_info ci;
    a1_obs obs; int legacy; int was_started = 0; int launch_ok = 0;
    uint32_t compared;

    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (req->flags != 0u || !upd_str_nonempty(req->staging_path) ||
        (req->struct_size != (uint32_t)sizeof(*req) &&
         req->struct_size != (uint32_t)offsetof(lv_update_a1_request, exec)) ||
        !upd_str_bounded(req->staging_path, 1024u)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    err = upd_check_enter(u, req->attempt_id, LV_BOOT_CHECK_A1, &a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    if (!a->has_candidate) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                             LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    memset(&obs, 0, sizeof(obs));
    memset(&launched, 0, sizeof(launched));
    memset(&stopped, 0, sizeof(stopped));
    launched.struct_size = (uint32_t)sizeof(launched);
    obs.state = (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED;
    obs.cleanup_done = 1u;
    compared = (uint32_t)a->cand_plan.entry_count;

    if (a->s_staging_path == NULL || strcmp(a->s_staging_path, req->staging_path) != 0 ||
        strcmp(req->staging_path, u->kernel_repo_path) == 0 ||
        (u->structure_repo_path != NULL && strcmp(req->staging_path, u->structure_repo_path) == 0)) {
        cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_OUT_OF_SCOPE; cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    legacy = (req->struct_size == (uint32_t)offsetof(lv_update_a1_request, exec)) ||
             req->exec == NULL;
    if (legacy) {
        /* Staged structural checks are not A1 evidence; no context = no pass. */
        cerr = LV_E_NOT_READY; creason = LV_REASON_NOT_READY;
        cdetail = LVMPS_UPDATE_DETAIL_A1; obs.state = (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED;
        goto finish;
    }
    ctx = req->exec;
    if (ctx->struct_size != (uint32_t)sizeof(*ctx) || ctx->flags != 0u ||
        ctx->reserved != 0u || ctx->reserved2 != 0u) {
        cerr = LV_E_INTERNAL; creason = LV_REASON_INTERNAL; cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    if (ctx->exec == NULL || ctx->exec->api_version != LVMPS_UPDATE_A1_EXEC_API_VERSION ||
        ctx->exec->struct_size != (uint32_t)sizeof(*ctx->exec) ||
        ctx->exec->launch == NULL || ctx->exec->stop == NULL) {
        cerr = LV_E_INTERNAL; creason = LV_REASON_INTERNAL; cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    if (ctx->loader == NULL || ctx->cells == NULL || ctx->handles == NULL ||
        ctx->gate == NULL || ctx->faults == NULL || ctx->staging_isolation == NULL ||
        !upd_str_nonempty(ctx->candidate_entry_artifact) ||
        !upd_str_nonempty(ctx->candidate_entry_path) ||
        !upd_str_bounded(ctx->candidate_entry_artifact, 256u) ||
        !upd_str_bounded(ctx->candidate_entry_path, 1024u) ||
        (ctx->candidate_entry_symbol != NULL &&
            !upd_str_bounded(ctx->candidate_entry_symbol, 256u)) ||
        ctx->max_candidate_plugins < 1u ||
        ctx->max_candidate_plugins > UPD_A1_MAX_CANDIDATE_PLUGINS ||
        !upd_evidence_shape_ok(&ctx->evidence)) {
        cerr = LV_E_NOT_READY; creason = LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    si = ctx->staging_isolation;
    if (si->struct_size != (uint32_t)sizeof(*si) ||
        (si->flags & LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK) != 0u ||
        si->form < (uint32_t)LV_ISOLATION_SAME_PROCESS ||
        si->form > (uint32_t)LV_ISOLATION_ISOLATED_PROCESS ||
        si->trust_class < (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST ||
        si->trust_class > (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
        cerr = LV_E_NOT_READY; creason = LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    if (req->budget_steps == 0u || req->budget_bytes == 0u || req->budget_depth == 0u ||
        req->budget_steps > UPD_A1_MAX_STEPS || req->budget_bytes > UPD_A1_MAX_BYTES ||
        req->budget_depth > UPD_A1_MAX_DEPTH) {
        cerr = LV_E_NOT_READY; creason = LV_REASON_BUDGET_EXHAUSTED;
        cdetail = LVMPS_UPDATE_DETAIL_A1_BUDGET;
        /* Invalid/out-of-bound budget: nothing is launched (NOT_STARTED). */
        goto finish;
    }
    if (!a1_path_under(req->staging_path, ctx->candidate_entry_path) ||
        !a1_entry_digest_ok(a, ctx)) {
        cerr = LV_E_NOT_READY; creason = LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    /* Old/current authority must still be the validating authority before launch. */
    lvmps_diag_clear(&ld);
    err = upd_validate_active_authority(u, &ld);
    if (err != LV_OK) {
        cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err);
        cdetail = LVMPS_UPDATE_DETAIL_A1;
        goto finish;
    }
    /* Deployment/trust/isolation admission is re-checked for the actual
     * staging isolation before any candidate code is started. */
    lvmps_diag_clear(&ld);
    err = lvmps_deployment_validate(&a->cand_deployment, &ld);
    if (err != LV_OK) {
        cerr = LV_E_OUT_OF_SCOPE;
        creason = ld.reason != LV_REASON_NONE ? ld.reason : LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        obs.state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        goto finish;
    }
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    lvmps_diag_clear(&ld);
    err = lvmps_deployment_check(&a->cand_deployment, &u->operator_anchor, si, &dec, &ld);
    if (err != LV_OK) {
        cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        obs.state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        goto finish;
    }
    if (dec.decision != (uint32_t)LV_DEPLOY_DECISION_ADMIT || si->observed_only != 0u ||
        (si->flags & LV_ISOLATION_APPLIED_FLAG_VERIFIED) == 0u) {
        cerr = LV_E_OUT_OF_SCOPE;
        creason = dec.decision != (uint32_t)LV_DEPLOY_DECISION_ADMIT && dec.reason != LV_REASON_NONE
                      ? dec.reason : LV_REASON_MODE_VIOLATION;
        cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        obs.state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        goto finish;
    }
    if (ctx->candidate_entry_symbol != NULL && ctx->candidate_entry_symbol[0] != 0 &&
        strcmp(ctx->candidate_entry_symbol, LVMPS_KERNEL_PLUGIN_SYMBOL) != 0) {
        /* The real kernel plugin loader resolves lvmps_kernel_plugin_v1 only. */
        cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_MISSING_COVERAGE;
        cdetail = LVMPS_UPDATE_DETAIL_A1; obs.state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        goto finish;
    }

    /* Real launch through the host executor. */
    lvmps_diag_clear(&ld);
    err = ctx->exec->launch(ctx->exec->ctx, req, ctx, &launched, &ld);
    obs.started = launched.started != 0u ? 1u : 0u;
    obs.state = a1_state_valid(launched.state) ? launched.state : (uint32_t)LV_UPDATE_A1_EXEC_UNKNOWN;
    obs.isolation_form = launched.isolation_form;
    obs.isolation_observed_only = launched.isolation_observed_only;
    obs.launch_id = launched.launch_id;
    obs.load_id = launched.load_id;
    obs.cell = launched.cell;
    obs.steps = launched.steps_used;
    obs.bytes = launched.bytes_used;
    obs.depth = launched.depth_used;
    obs.elapsed_ns = launched.elapsed_ns;
    obs.plugins_loaded = launched.plugins_loaded;
    was_started = launched.started != 0u;
    if (!was_started) obs.cell = (lv_cell_id){0u, 0u, 0u};

    if (!was_started) {
        obs.cleanup_done = 1u;
        if (err == LV_OK) {
            /* A claimed pass without a real launch is invalid evidence. */
            cerr = LV_E_NOT_READY; creason = LV_REASON_NOT_READY; cdetail = LVMPS_UPDATE_DETAIL_A1;
            obs.state = obs.state == (uint32_t)LV_UPDATE_A1_EXEC_REFUSED
                            ? (uint32_t)LV_UPDATE_A1_EXEC_REFUSED
                            : (uint32_t)LV_UPDATE_A1_EXEC_UNKNOWN;
        } else {
            cerr = err;
            creason = launched.reason != LV_REASON_NONE ? launched.reason
                       : (ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err));
            cdetail = creason == LV_REASON_BUDGET_EXHAUSTED ? LVMPS_UPDATE_DETAIL_A1_BUDGET
                                                            : LVMPS_UPDATE_DETAIL_A1;
            if (obs.state == (uint32_t)LV_UPDATE_A1_EXEC_NONE ||
                obs.state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED ||
                obs.state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED) {
                obs.state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
            }
        }
        goto finish;
    }

    /* started == 1: verify the observations are real and complete. */
    obs.cleanup_done = 0u;
    launch_ok = (err == LV_OK && launched.struct_size == (uint32_t)sizeof(launched) &&
                 launched.state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
                 launched.status == LV_OK && launched.reason == LV_REASON_NONE &&
                 launched.launch_id != 0u && lvmps_cell_id_valid(launched.cell) &&
                 launched.isolation_form == si->form &&
                 launched.isolation_observed_only == 0u &&
                 launched.load_id != 0u && launched.plugins_loaded >= 1u &&
                 launched.plugins_loaded <= (uint64_t)ctx->max_candidate_plugins &&
                 launched.steps_used > 0u && launched.bytes_used > 0u &&
                 launched.depth_used > 0u && launched.elapsed_ns > 0u);
    if (launch_ok) {
        memset(&ci, 0, sizeof(ci));
        if (lvmps_cell_core_get(ctx->cells, &launched.cell, &ci) != LV_OK ||
            ci.state != (uint32_t)LV_CELL_RUNNING) launch_ok = 0;
    }
    if (launch_ok) {
        lv_plugin_load_record prec;
        memset(&prec, 0, sizeof(prec));
        if (lvmps_plugin_loader_get(ctx->loader, launched.load_id, &prec) != LV_OK ||
            prec.state != (uint32_t)LV_PLUGIN_ACTIVE ||
            prec.plugin_id == NULL ||
            lvmps_cell_core_get(ctx->cells, &prec.cell, &ci) != LV_OK ||
            memcmp(&ci.parent, &launched.cell, sizeof(launched.cell)) != 0) {
            launch_ok = 0;
        }
    }
    if (launch_ok) {
        /* Old/current authority must be unchanged after candidate execution. */
        lvmps_diag_clear(&ld);
        err = upd_validate_active_authority(u, &ld);
        if (err != LV_OK) {
            launch_ok = 0;
            cerr = err;
            creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err);
            cdetail = LVMPS_UPDATE_DETAIL_A1;
            obs.state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        }
    }
    if (launch_ok && (obs.steps > req->budget_steps || obs.bytes > req->budget_bytes ||
                      obs.depth > req->budget_depth)) {
        launch_ok = 0;
        cerr = LV_E_NOT_READY; creason = LV_REASON_BUDGET_EXHAUSTED;
        cdetail = LVMPS_UPDATE_DETAIL_A1_BUDGET;
        obs.state = (uint32_t)LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED;
    }
    if (launch_ok == 0 && cerr == LV_OK) {
        if (err != LV_OK) {
            cerr = err;
            creason = launched.reason != LV_REASON_NONE ? launched.reason
                       : (ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err));
            cdetail = creason == LV_REASON_BUDGET_EXHAUSTED ? LVMPS_UPDATE_DETAIL_A1_BUDGET
                                                            : LVMPS_UPDATE_DETAIL_A1;
            obs.state = (a1_state_valid(launched.state) &&
                         launched.state != (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
                         launched.state != (uint32_t)LV_UPDATE_A1_EXEC_NONE)
                            ? launched.state : (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        } else {
            /* Inconsistent observation: never pass. */
            cerr = LV_E_NOT_READY; creason = LV_REASON_NOT_READY; cdetail = LVMPS_UPDATE_DETAIL_A1;
            obs.state = (uint32_t)LV_UPDATE_A1_EXEC_UNKNOWN;
        }
    }

    /* stop() is attempted for every successful launch, success or failure. */
    lvmps_diag_clear(&sd);
    {
        lv_err serr = ctx->exec->stop(ctx->exec->ctx, &launched, &stopped, &sd);
        int cleaned = (serr == LV_OK && stopped.struct_size == (uint32_t)sizeof(stopped) &&
                       stopped.started == 1u && stopped.state == (uint32_t)LV_UPDATE_A1_EXEC_STOPPED &&
                       stopped.status == LV_OK && stopped.launch_id == launched.launch_id &&
                       memcmp(&stopped.cell, &launched.cell, sizeof(launched.cell)) == 0);
        if (cleaned) {
            lv_cell_info ci2; lv_err gerr;
            memset(&ci2, 0, sizeof(ci2));
            gerr = lvmps_cell_core_get(ctx->cells, &launched.cell, &ci2);
            if (gerr == LV_OK && ci2.state != (uint32_t)LV_CELL_DESTROYED) cleaned = 0;
            else if (gerr != LV_OK && gerr != LV_E_STALE_HANDLE) cleaned = 0;
        }
        if (cleaned && !a1_loader_cleaned(ctx->loader, launched.load_id)) cleaned = 0;
        if (cleaned) {
            obs.cleanup_done = 1u;
            if (stopped.elapsed_ns > 0u) obs.elapsed_ns = stopped.elapsed_ns;
            else obs.elapsed_ns = launched.elapsed_ns;
        } else {
            obs.cleanup_done = 0u;
            obs.state = (uint32_t)LV_UPDATE_A1_EXEC_UNKNOWN;
            cerr = LV_E_NOT_READY; creason = LV_REASON_UNKNOWN_OUTCOME;
            cdetail = LVMPS_UPDATE_DETAIL_A1;
            launch_ok = 0;
            a1_emit_fault(ctx, &launched.cell, LV_REASON_UNKNOWN_OUTCOME,
                          (uint32_t)LV_FAULT_PHASE_BLOCKED, LV_FAULT_FLAG_CRITICAL);
        }
    }
    if (launch_ok && obs.cleanup_done) {
        obs.state = (uint32_t)LV_UPDATE_A1_EXEC_PASSED;
        goto finish;
    }
    if (obs.cleanup_done) {
        obs.state = a1_state_valid(obs.state) ? obs.state : (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        if (obs.state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED) obs.state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        if (cerr == LV_OK) {
            cerr = LV_E_NOT_READY; creason = LV_REASON_NOT_READY; cdetail = LVMPS_UPDATE_DETAIL_A1;
        }
        a1_emit_fault(ctx, &launched.cell, creason,
                      (uint32_t)LV_FAULT_PHASE_BLOCKED, LV_FAULT_FLAG_NONE);
    }

finish:
    if (cerr == LV_OK) {
        lv_err rerr;
        (void)upd_attempt_add_item(a, LV_BOOT_CHECK_A1, 1u,
                                   "A1 real candidate execution", a->s_staging_path, NULL);
        rerr = upd_check_record_pass(u, a, LV_BOOT_CHECK_A1, out, diag,
                                     compared, 0u, obs.steps, obs.bytes,
                                     "A1 real candidate execution", a->s_staging_path);
        a1_fill_out(out, &obs);
        (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        upd_diag_ok(diag, NULL);
        return LV_OK;
    }
    {
        lv_err rerr; lv_diag fd;
        if (cdetail == NULL) cdetail = LVMPS_UPDATE_DETAIL_A1;
        lvmps_diag_clear(&fd);
        fd.status = cerr; fd.reason = creason; fd.detail = cdetail;
        rerr = upd_check_record_failure(u, a, LV_BOOT_CHECK_A1, cerr, creason, cdetail,
                                        &fd, out, compared, 0u, obs.steps, obs.bytes);
        a1_fill_out(out, &obs);
        if (diag != NULL) *diag = fd;
        (void)pthread_mutex_unlock(&u->lock);
        return rerr;
    }
}
