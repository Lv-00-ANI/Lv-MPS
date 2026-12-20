/* M6c-P03 independent probe: kernel update / bootstrap A0-A3, old-rule A2
 * contract, no self-approval, independent canonical hashes, compat bootstrap,
 * commit CAS, old-generation retention, rollback new generation, retire hold
 * blocking release, abort-after-commit refusal, reopen persistence (O1/O2). */
#include "m6cv_common.h"
#include "m6cv_model.h"
#include "m6cv_fixture.h"
#include "m6cv_bootfx.h"

/* ---- M10 C4 / D-7: A1 real candidate execution context (update API v2) ----
 * Real kernel services come from the public-ABI Stage-0 boot fixture
 * (real kplug initial materials). The probe provides the host isolation
 * executor adapter (launch/stop) required by update.h: launch starts a real
 * candidate Cell in the real CellCore and reports real observations; the
 * update service owns candidate plugin loading via ctx->loader and metering. */
static m6cv_bootfx g_a1fx;
static int g_a1fx_ok = 0;
static lv_isolation_applied g_a1iso;
static lv_update_a1_exec_ops g_a1ops;
static lv_update_a1_exec_context g_a1ctx;
static int g_a1_launch_calls = 0, g_a1_stop_calls = 0;
static uint64_t g_a1_next_launch = 1;
static char g_a1_entry_path[700];

/* Active in-probe launch slot (one at a time is enough for P03). */
static struct {
    int used;
    uint64_t launch_id;
    uint64_t load_id;
    lv_cell_id cell;
    lv_cell_id child;
    lv_plugin_loader *loader;
    lv_cell_core *cells;
} g_a1_slot;

static void a1_force_destroy_cell(lv_cell_core *cells, lv_cell_id cell)
{
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(cells, &cell, &ci) != LV_OK) return;
    if (ci.state == (uint32_t)LV_CELL_DESTROYED) return;
    if (ci.state == (uint32_t)LV_CELL_READY || ci.state == (uint32_t)LV_CELL_RUNNING) {
        (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_DRAINING);
        (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_DRAINED);
        (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_DESTROYED);
        return;
    }
    if (ci.state != (uint32_t)LV_CELL_DRAINED) {
        (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_FAILED);
    }
    (void)lvmps_cell_core_transition(cells, &cell, (uint32_t)LV_CELL_DESTROYED);
}

static lv_err a1_exec_launch(void *ctx, const lv_update_a1_request *req,
                             const lv_update_a1_exec_context *exec,
                             lv_update_a1_exec_record *out, lv_diag *diag)
{
    lv_cell_spec cs;
    lv_cell_id staging;
    lv_plugin_load_spec pspec;
    lv_plugin_load_record rec;
    lv_diag ld;
    lv_cell_info ci;
    lv_err err;
    uint64_t steps = 0u, bytes = 0u;
    memset(diag, 0, sizeof(*diag));
    memset(&ld, 0, sizeof(ld));
    memset(&rec, 0, sizeof(rec));
    g_a1_launch_calls += 1;
    if (ctx != (void *)&g_a1ops || req == NULL || exec == NULL || out == NULL ||
        exec->cells == NULL || exec->loader == NULL || exec->gate == NULL ||
        exec->candidate_entry_path == NULL || req->budget_steps == 0u ||
        req->budget_bytes == 0u || req->budget_depth == 0u || g_a1_slot.used) {
        diag->status = LV_E_INTERNAL;
        diag->reason = LV_REASON_INTERNAL;
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);

    /* 1) real candidate staging Cell in the supplied real CellCore */
    memset(&cs, 0, sizeof(cs));
    cs.mode = (uint32_t)LV_MODE_RESTRICTED;
    cs.max_inflight = 1u;
    memset(&staging, 0, sizeof(staging));
    steps += 1u;
    err = lvmps_cell_core_add(exec->cells, &cs, &staging);
    if (err != LV_OK) {
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->status = err; out->reason = LV_REASON_NOT_READY;
        diag->status = err; diag->reason = LV_REASON_NOT_READY; diag->detail = "update.a1";
        return err;
    }
    steps += 1u;
    err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_READY);
    if (err != LV_OK) {
        a1_force_destroy_cell(exec->cells, staging);
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->status = err; out->reason = LV_REASON_NOT_READY;
        diag->status = err; diag->reason = LV_REASON_NOT_READY; diag->detail = "update.a1";
        return err;
    }

    /* 2) real kernel plugin loader loads the staged candidate entry .so with
     *    the staging Cell as parent (candidate init runs under the real loader) */
    memset(&pspec, 0, sizeof(pspec));
    pspec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    pspec.parent = staging;
    pspec.cell_max_inflight = 1u;
    steps += 1u;
    err = lvmps_plugin_loader_load(exec->loader, exec->candidate_entry_path, &pspec, &rec, &ld);
    if (rec.load_id != 0u) {
        out->load_id = rec.load_id;
        out->plugins_loaded = 1u;
    }
    if (err != LV_OK) {
        if (rec.load_id != 0u && lvmps_cell_id_valid(rec.cell)) {
            /* candidate code started before failing init: keep staging Cell for stop() */
            out->started = 1u;
            out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
            out->cell = staging;
            out->isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
            out->isolation_observed_only = 0u;
            out->steps_used = steps; out->bytes_used = 512u; out->depth_used = 1u;
            out->status = err; out->reason = ld.reason != LV_REASON_NONE ? ld.reason : LV_REASON_NOT_READY;
            out->elapsed_ns = 1000u;
            memset(&g_a1_slot, 0, sizeof(g_a1_slot));
            g_a1_slot.used = 1; g_a1_slot.launch_id = g_a1_next_launch++;
            g_a1_slot.load_id = rec.load_id; g_a1_slot.cell = staging;
            g_a1_slot.child = rec.cell; g_a1_slot.loader = exec->loader; g_a1_slot.cells = exec->cells;
            out->launch_id = g_a1_slot.launch_id;
            diag->status = err; diag->reason = out->reason; diag->detail = "update.a1";
            return err;
        }
        a1_force_destroy_cell(exec->cells, staging);
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_REFUSED;
        out->started = 0u; out->steps_used = steps; out->bytes_used = 512u;
        out->status = err; out->reason = ld.reason != LV_REASON_NONE ? ld.reason : LV_REASON_NOT_READY;
        diag->status = err; diag->reason = out->reason; diag->detail = "update.a1";
        return err;
    }
    /* 3) observation consistency: real ACTIVE loader record whose plugin Cell is a child of staging */
    memset(&ci, 0, sizeof(ci));
    steps += 1u;
    if (rec.state != (uint32_t)LV_PLUGIN_ACTIVE || rec.load_id == 0u ||
        lvmps_cell_core_get(exec->cells, &rec.cell, &ci) != LV_OK ||
        memcmp(&ci.parent, &staging, sizeof(staging)) != 0) {
        lv_diag ud; memset(&ud, 0, sizeof(ud));
        (void)lvmps_plugin_loader_unload(exec->loader, rec.load_id, &ud);
        a1_force_destroy_cell(exec->cells, staging);
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->load_id = rec.load_id; out->plugins_loaded = 1u;
        out->steps_used = steps; out->bytes_used = 512u;
        out->status = LV_E_NOT_READY; out->reason = LV_REASON_NOT_READY;
        diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; diag->detail = "update.a1";
        return LV_E_NOT_READY;
    }
    steps += 1u;
    err = lvmps_cell_core_transition(exec->cells, &staging, (uint32_t)LV_CELL_RUNNING);
    if (err != LV_OK) {
        lv_diag ud; memset(&ud, 0, sizeof(ud));
        (void)lvmps_plugin_loader_unload(exec->loader, rec.load_id, &ud);
        a1_force_destroy_cell(exec->cells, staging);
        out->state = (uint32_t)LV_UPDATE_A1_EXEC_FAILED;
        out->load_id = rec.load_id; out->plugins_loaded = 1u;
        out->steps_used = steps; out->bytes_used = 512u;
        out->status = err; out->reason = LV_REASON_NOT_READY;
        diag->status = err; diag->reason = LV_REASON_NOT_READY; diag->detail = "update.a1";
        return err;
    }
    bytes = 256u + (uint64_t)strlen(exec->candidate_entry_path);
    if (exec->candidate_entry_artifact != NULL) bytes += (uint64_t)strlen(exec->candidate_entry_artifact);
    memset(&g_a1_slot, 0, sizeof(g_a1_slot));
    g_a1_slot.used = 1;
    g_a1_slot.launch_id = g_a1_next_launch++;
    if (g_a1_slot.launch_id == 0u) g_a1_slot.launch_id = g_a1_next_launch++;
    g_a1_slot.load_id = rec.load_id;
    g_a1_slot.cell = staging;
    g_a1_slot.child = rec.cell;
    g_a1_slot.loader = exec->loader;
    g_a1_slot.cells = exec->cells;
    out->started = 1u;
    out->state = (uint32_t)LV_UPDATE_A1_EXEC_PASSED;
    out->isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS; /* actual form of this host-trusted same-process staging */
    out->isolation_observed_only = 0u;
    out->cell = staging;
    out->launch_id = g_a1_slot.launch_id;
    out->steps_used = steps;
    out->bytes_used = bytes;
    out->depth_used = 2u;
    out->elapsed_ns = 1000u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    out->evidence.digest = UINT64_C(0x4121);
    out->evidence.data = (const uint8_t *)"m6cv a1 executor: real Cell + real loader candidate entry";
    out->evidence.len = 56u;
    return LV_OK;
}

static lv_err a1_exec_stop(void *ctx, const lv_update_a1_exec_record *launched,
                           lv_update_a1_exec_record *out, lv_diag *diag)
{
    lv_diag ud;
    lv_err uerr = LV_OK, err = LV_OK;
    lv_plugin_load_record rec;
    memset(diag, 0, sizeof(*diag));
    memset(&ud, 0, sizeof(ud));
    g_a1_stop_calls += 1;
    if (ctx != (void *)&g_a1ops || launched == NULL || out == NULL ||
        !g_a1_slot.used || launched->launch_id != g_a1_slot.launch_id ||
        launched->cell.instance != g_a1_slot.cell.instance) {
        diag->status = LV_E_NOT_READY;
        diag->reason = LV_REASON_NOT_READY;
        diag->detail = "update.a1";
        return LV_E_NOT_READY;
    }
    /* 1) unload the candidate entry plugin through the real loader */
    memset(&rec, 0, sizeof(rec));
    if (g_a1_slot.load_id != 0u &&
        lvmps_plugin_loader_get(g_a1_slot.loader, g_a1_slot.load_id, &rec) == LV_OK &&
        (rec.state == (uint32_t)LV_PLUGIN_ACTIVE || rec.state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED)) {
        uerr = lvmps_plugin_loader_unload(g_a1_slot.loader, g_a1_slot.load_id, &ud);
    }
    /* 2) destroy the staging Cell in the real CellCore */
    a1_force_destroy_cell(g_a1_slot.cells, g_a1_slot.cell);
    /* 3) verify the loader record is cleaned and the staging Cell is destroyed */
    {
        lv_cell_info ci;
        memset(&ci, 0, sizeof(ci));
        if (lvmps_cell_core_get(g_a1_slot.cells, &g_a1_slot.cell, &ci) == LV_OK &&
            ci.state != (uint32_t)LV_CELL_DESTROYED) {
            err = LV_E_NOT_READY;
        }
    }
    if (g_a1_slot.load_id != 0u) {
        lv_plugin_load_record chk;
        memset(&chk, 0, sizeof(chk));
        if (lvmps_plugin_loader_get(g_a1_slot.loader, g_a1_slot.load_id, &chk) == LV_OK &&
            (chk.state == (uint32_t)LV_PLUGIN_ACTIVE || chk.state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED ||
             chk.state == (uint32_t)LV_PLUGIN_FAILED)) {
            lv_diag ud2;
            memset(&ud2, 0, sizeof(ud2));
            (void)lvmps_plugin_loader_unload(g_a1_slot.loader, g_a1_slot.load_id, &ud2);
        }
    }
    *out = *launched;
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_UPDATE_A1_EXEC_STOPPED;
    out->started = 1u;
    out->launch_id = launched->launch_id;
    out->cell = launched->cell;
    out->load_id = launched->load_id;
    out->plugins_loaded = launched->plugins_loaded;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    if (uerr != LV_OK && err == LV_OK) err = uerr;
    if (err != LV_OK) {
        diag->status = err;
        diag->reason = LV_REASON_NOT_READY;
        diag->detail = "update.a1";
        return err;
    }
    g_a1_slot.used = 0;
    return LV_OK;
}

static int a1_fixture_init(void)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (m6cv_bootfx_start(&g_a1fx, m6cv_kplug_dir(), &d) != LV_OK ||
        g_a1fx.services.type_system == NULL) {
        fprintf(stderr, "P03 a1 fixture: boot failed: %s\n", d.detail ? d.detail : "(null)");
        return 0;
    }
    memset(&g_a1iso, 0, sizeof(g_a1iso));
    g_a1iso.struct_size = (uint32_t)sizeof(g_a1iso);
    g_a1iso.flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    g_a1iso.form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    g_a1iso.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    g_a1iso.observed_only = 0u;
    memset(&g_a1ops, 0, sizeof(g_a1ops));
    g_a1ops.api_version = LVMPS_UPDATE_A1_EXEC_API_VERSION;
    g_a1ops.struct_size = (uint32_t)sizeof(g_a1ops);
    g_a1ops.ctx = (void *)&g_a1ops;
    g_a1ops.launch = a1_exec_launch;
    g_a1ops.stop = a1_exec_stop;
    memset(&g_a1ctx, 0, sizeof(g_a1ctx));
    g_a1ctx.struct_size = (uint32_t)sizeof(g_a1ctx);
    g_a1ctx.flags = 0u;
    g_a1ctx.loader = g_a1fx.loader;
    g_a1ctx.cells = g_a1fx.cells;
    g_a1ctx.handles = g_a1fx.handles;
    g_a1ctx.gate = g_a1fx.gate;
    g_a1ctx.faults = g_a1fx.faults;
    g_a1ctx.exec = &g_a1ops;
    g_a1ctx.staging_isolation = &g_a1iso;
    g_a1ctx.candidate_entry_artifact = m6cv_art_names[M6CV_ART_COUNT - 1u];
    g_a1ctx.candidate_entry_path = NULL; /* filled per flow staging dir */
    g_a1ctx.candidate_entry_symbol = NULL; /* lvmps_kernel_plugin_v1 */
    g_a1ctx.max_candidate_plugins = 2u;
    g_a1fx_ok = 1;
    return 1;
}

#include <dlfcn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct m6cv_flow {
    m6cv_ud e;
    lv_program_image img;
    lv_initial_material_entry entries[8];
    lv_initial_plan plan;
    lv_deployment_record dep;
    lv_update_rule_ref nr;
    lv_update_candidate cand;
    lv_update_governance gov;
    lv_update_attempt att;
    lv_update_product_item pitems[3];
    lv_update_product prod;
    lv_update_a3_basis basis;
    lv_update_a3_surface surf[2];
    lv_update_a3_observation obs[3];
    lv_update_compat_decl decl;
    lv_update_current_bottom cur;
    lv_update_compat_result cres;
    lv_update_check_result ck;
    lv_update_a2_item_result ires[3];
    uint32_t icount;
    lv_diag diag;
} m6cv_flow;

static void a1_ctx_for(m6cv_flow *f, lv_update_a1_exec_context *ctx)
{
    *ctx = g_a1ctx;
    (void)snprintf(g_a1_entry_path, sizeof(g_a1_entry_path), "%s/%s", f->e.staging_dir,
                   m6cv_art_names[M6CV_ART_COUNT - 1u]);
    ctx->candidate_entry_path = g_a1_entry_path;
}

static void ev(lv_evidence *v, uint64_t digest)
{
    memset(v, 0, sizeof(*v));
    v->kind = (uint32_t)LV_EVIDENCE_POLICY;
    v->version = 1u;
    v->digest = digest;
    v->data = (const uint8_t *)"m6cv evidence";
    v->len = 12u;
}

static void make_compat_inputs(m6cv_flow *f)
{
    memset(&f->decl, 0, sizeof(f->decl));
    memset(&f->cur, 0, sizeof(f->cur));
    f->decl.struct_size = (uint32_t)sizeof(f->decl);
    f->decl.required_mechanisms_mask = (uint64_t)(LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO);
    f->decl.abi_major = LVMPS_ABI_MAJOR;
    f->decl.abi_minor = LVMPS_ABI_MINOR;
    f->decl.abi_patch = LVMPS_ABI_PATCH;
    f->decl.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    f->decl.codec_version = LVMPS_CODEC_VERSION;
    f->decl.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    f->decl.compat_manifest_ref = "compat:decl:v1";
    ev(&f->decl.evidence, UINT64_C(0x44));
    f->cur.struct_size = (uint32_t)sizeof(f->cur);
    f->cur.supported_mechanisms_mask = UINT64_C(0x3F);
    f->cur.abi_major = LVMPS_ABI_MAJOR;
    f->cur.abi_minor = LVMPS_ABI_MINOR;
    f->cur.abi_patch = LVMPS_ABI_PATCH;
    f->cur.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    f->cur.codec_version = LVMPS_CODEC_VERSION;
    f->cur.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
}

static lv_err do_compat(m6cv_flow *f)
{
    lv_update_compat_request cr;
    lv_diag d;
    memset(&cr, 0, sizeof(cr));
    cr.struct_size = (uint32_t)sizeof(cr);
    cr.attempt_id = f->att.attempt_id;
    cr.decl = &f->decl;
    cr.current = &f->cur;
    cr.source_version = "1.0.0";
    cr.target_version = "7.3.0";
    memset(&d, 0, sizeof(d));
    memset(&f->cres, 0, sizeof(f->cres));
    f->cres.struct_size = (uint32_t)sizeof(f->cres);
    {
        lv_err rr = f->e.uops->check_compat(f->e.upd, &cr, &f->cres, &d);
        f->diag = d;
        return rr;
    }
}

static lv_err do_a0(m6cv_flow *f, lv_diag *d)
{
    lv_update_a0_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = (uint32_t)LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS;
    r.attempt_id = f->att.attempt_id;
    r.required_mechanisms_mask = (uint64_t)(LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO);
    memset(&f->ck, 0, sizeof(f->ck));
    f->ck.struct_size = (uint32_t)sizeof(f->ck);
    return f->e.uops->check_a0(f->e.upd, &r, &f->ck, d);
}

static lv_err do_a1(m6cv_flow *f, uint64_t steps, uint64_t bytes, uint64_t depth, lv_diag *d)
{
    lv_update_a1_request r;
    lv_update_a1_exec_context ctx;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.attempt_id = f->att.attempt_id;
    r.budget_steps = steps;
    r.budget_bytes = bytes;
    r.budget_depth = depth;
    r.staging_path = f->e.staging_dir;
    a1_ctx_for(f, &ctx);
    r.exec = &ctx;
    r.reserved3 = 0u;
    memset(&f->ck, 0, sizeof(f->ck));
    f->ck.struct_size = (uint32_t)sizeof(f->ck);
    return f->e.uops->check_a1(f->e.upd, &r, &f->ck, d);
}

static lv_err do_a2(m6cv_flow *f, const lv_update_a2_contract *contract, lv_diag *d)
{
    lv_update_a2_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.attempt_id = f->att.attempt_id;
    r.contract = contract;
    r.product = &f->prod;
    r.out_items = f->ires;
    r.out_item_cap = 3u;
    r.out_item_count = &f->icount;
    memset(&f->ck, 0, sizeof(f->ck));
    f->ck.struct_size = (uint32_t)sizeof(f->ck);
    memset(f->ires, 0, sizeof(f->ires));
    return f->e.uops->check_a2(f->e.upd, &r, &f->ck, d);
}

/* basis for initial bootstrap (old_generation == 0): compares against declared
 * initial root image commit; artifact_set_digest is informational 0. */
static void build_a3_initial(m6cv_flow *f, const lv_digest *old_surface, const lv_digest *new_surface)
{
    memset(f->surf, 0, sizeof(f->surf));
    memset(f->obs, 0, sizeof(f->obs));
    memset(&f->basis, 0, sizeof(f->basis));
    f->surf[0].struct_size = (uint32_t)sizeof(f->surf[0]);
    f->surf[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    f->surf[0].name = "kplug_kernel_auth.so";
    f->surf[0].old_ref = "artifact:old:kernel_auth";
    f->surf[0].old_digest = *old_surface;
    f->surf[0].has_old_digest = 1u;
    f->surf[1].struct_size = (uint32_t)sizeof(f->surf[1]);
    f->surf[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    f->surf[1].version_metadata = 1u;
    f->surf[1].name = "version";
    f->surf[1].old_ref = "version:1.0";
    f->obs[0].struct_size = (uint32_t)sizeof(f->obs[0]);
    f->obs[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    f->obs[0].name = "kplug_kernel_auth.so";
    f->obs[0].candidate_ref = "artifact:new:kernel_auth";
    f->obs[0].candidate_digest = *new_surface;
    f->obs[0].has_candidate_digest = 1u;
    f->obs[1].struct_size = (uint32_t)sizeof(f->obs[1]);
    f->obs[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    f->obs[1].name = "version";
    f->obs[1].candidate_ref = "version:1.0";
    f->basis.struct_size = (uint32_t)sizeof(f->basis);
    f->basis.old_generation = 0u;
    f->basis.old_image_commit = M6CV_OLD_IMG;
    f->basis.old_artifact_set_digest = 0u;
    f->basis.old_declaration_ref = "declaration:old";
    f->basis.old_declaration_digest = UINT64_C(0x123);
    f->basis.old_product_verified = 1u;
    f->basis.surfaces = f->surf;
    f->basis.surface_count = 2u;
}

/* basis for a normal upgrade: compares against retained old generation. */
static void build_a3_upgrade(m6cv_flow *f, uint64_t old_gen, const char *old_commit,
                             uint64_t old_artifact_digest, const lv_digest *old_surface,
                             const lv_digest *new_surface)
{
    build_a3_initial(f, old_surface, new_surface);
    f->basis.old_generation = old_gen;
    f->basis.old_image_commit = old_commit;
    f->basis.old_artifact_set_digest = old_artifact_digest;
}

static lv_err do_a3(m6cv_flow *f, uint32_t obs_count, lv_diag *d)
{
    lv_update_a3_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = (uint32_t)LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT;
    r.attempt_id = f->att.attempt_id;
    r.basis = &f->basis;
    r.product = &f->prod;
    r.candidate_surfaces = f->obs;
    r.candidate_surface_count = obs_count;
    memset(&f->ck, 0, sizeof(f->ck));
    f->ck.struct_size = (uint32_t)sizeof(f->ck);
    return f->e.uops->check_a3(f->e.upd, &r, &f->ck, d);
}

/* init + open + build initial-bootstrap candidate (not yet staged) */
static int flow_init(m6cv_flow *f, const char *tag)
{
    if (!m6cv_ud_init(&f->e, tag)) return 0;
    if (!m6cv_ud_open(&f->e)) return 0;
    m6cv_make_image(&f->e, &f->img, 0u, M6CV_NEW_IMG);
    m6cv_make_plan(&f->e, &f->plan, f->entries, 0u);
    m6cv_make_dep(&f->e, &f->dep, &f->img, 0u, "deploy-cand-1");
    m6cv_make_rules(&f->e, &f->nr, 2u, M6CV_NEW_IMG, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cv_make_candidate(&f->cand, &f->img, &f->plan, &f->nr, &f->dep, f->e.staging_dir,
                        (uint32_t)LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
    m6cv_make_gov(&f->e, &f->gov, 1u);
    m6cv_make_product(&f->e, &f->prod, &f->img, 0u, f->pitems);
    make_compat_inputs(f);
    return 1;
}

static lv_err flow_stage(m6cv_flow *f, lv_diag *d)
{
    lv_update_stage_request sr;
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    sr.gov = f->gov;
    sr.candidate = &f->cand;
    memset(&f->att, 0, sizeof(f->att));
    f->att.struct_size = (uint32_t)sizeof(f->att);
    return f->e.uops->stage(f->e.upd, &sr, &f->att, d);
}

/* stage + compat + A0 + A1 + A2 (good). Leaves CHECKING with A0-A2 passed. */
static int flow_pass_through_a2(m6cv_flow *f, const char *tag)
{
    lv_diag d;
    if (!flow_init(f, tag)) return 0;
    memset(&d, 0, sizeof(d));
    if (flow_stage(f, &d) != LV_OK) return 0;
    memset(&d, 0, sizeof(d));
    if (do_compat(f) != LV_OK || f->cres.compat != (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) return 0;
    memset(&d, 0, sizeof(d));
    if (do_a0(f, &d) != LV_OK || f->ck.passed != 1u) return 0;
    memset(&d, 0, sizeof(d));
    if (do_a1(f, 4096u, 65536u, 8u, &d) != LV_OK || f->ck.passed != 1u) return 0;
    memset(&d, 0, sizeof(d));
    if (do_a2(f, &f->e.contract, &d) != LV_OK || f->ck.passed != 1u) return 0;
    return 1;
}

/* stage + compat + A0 only (leaves CHECKING with A0 passed, before A1). */
static int flow_ready_a0(m6cv_flow *f, const char *tag)
{
    lv_diag d;
    if (!flow_init(f, tag)) return 0;
    memset(&d, 0, sizeof(d));
    if (flow_stage(f, &d) != LV_OK) return 0;
    memset(&d, 0, sizeof(d));
    if (do_compat(f) != LV_OK || f->cres.compat != (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) return 0;
    memset(&d, 0, sizeof(d));
    if (do_a0(f, &d) != LV_OK || f->ck.passed != 1u) return 0;
    return 1;
}

static int find_gen(const lv_update_generation *g, uint32_t n, uint64_t gen,
                    lv_update_generation *out)
{
    uint32_t i;
    for (i = 0; i < n; ++i) {
        if (g[i].generation == gen) { *out = g[i]; return 1; }
    }
    return 0;
}

static int gen_state_of(m6cv_flow *f, uint64_t gen, lv_update_generation *out, lv_diag *d)
{
    lv_update_generation gl[8];
    uint32_t n = 0u;
    memset(gl, 0, sizeof(gl));
    if (f->e.uops->list_generations(f->e.upd, gl, 8u, &n, d) != LV_OK) return 0;
    return find_gen(gl, n, gen, out);
}

int main(void)
{
    static m6cv_flow f;
    lv_diag d;
    lv_err err;
    lv_update_attempt st;
    lv_update_generation active;
    char cref1[48] = "";
    char cref2[48] = "";
    char cref3[48] = "";
    lv_update_rollback_request rlr;
    lv_update_rollback_result rlres;
    lv_update_release_request rel;
    lv_update_release_result relres;
    lv_update_abort_request ab;
    lv_update_abort_result abres;
    lv_update_commit_request cmr;
    lv_update_commit_result cmres;
    lv_retire_hold hs, ho;
    lv_git_oid oid;
    uint64_t h_contract, adig0, adig1;
    lv_digest oldsurf, newsurf;

    m6cv_probe = "M6c-P03";
    m6cv_case("P03.C00", "independent model self-check (FNV-1a 64 + SHA-256 vectors)", m6cv_self_check(),
              "vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();

    /* P03.A01: kplug_boot_update fails closed before init (public symbol) */
    {
        char path[512];
        void *h;
        typedef const lv_update_ops *(*ops_fn)(void);
        ops_fn of;
        const lv_update_ops *ops_before;
        (void)snprintf(path, sizeof(path), "%s/kplug_boot_update.so", m6cv_kplug_dir());
        h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        of = (h != NULL) ? (ops_fn)dlsym(h, "lvmps_boot_update_ops_v1") : NULL;
        ops_before = (of != NULL) ? of() : NULL;
        m6cv_case("P03.A01", "kplug_boot_update ops symbol returns NULL before init (fail closed)",
                  h != NULL && of != NULL && ops_before == NULL,
                  "dlopen ok; ops NULL before init",
                  "h=%p of=%p ops_before=%p", h, (void *)of, (const void *)ops_before);
        if (h != NULL) dlclose(h);
    }
    {
        int a1ok = a1_fixture_init();
        m6cv_case("P03.A00", "M10 C4 A1 execution context: public-ABI Stage-0 boot fixture supplies real lv_plugin_loader/CellCore/handle table/gate/fault log; host isolation executor (launch/stop) and staging isolation are ready",
                  a1ok && g_a1fx_ok && g_a1ctx.loader != NULL && g_a1ctx.cells != NULL &&
                  g_a1ctx.handles != NULL && g_a1ctx.gate != NULL && g_a1ctx.faults != NULL &&
                  g_a1ctx.exec == &g_a1ops && g_a1ops.api_version == LVMPS_UPDATE_A1_EXEC_API_VERSION &&
                  g_a1ops.launch != NULL && g_a1ops.stop != NULL,
                  "boot ok; all exec-context pointers real/non-NULL; exec ops api=1 with launch/stop",
                  "ok=%d loader=%p cells=%p handles=%p gate=%p faults=%p", a1ok,
                  (void *)g_a1ctx.loader, (void *)g_a1ctx.cells, (void *)g_a1ctx.handles,
                  (void *)g_a1ctx.gate, (void *)g_a1ctx.faults);
        if (!a1ok) return m6cv_finish();
    }
    if (!flow_init(&f, "p03main")) {
        m6cv_block("P03.A02", "update fixture (real store/artifact/git/retire guard/kplug)", "fixture init failed");
        return m6cv_finish();
    }
    {
        const lv_update_ops *o = f.e.uops;
        int okops = o != NULL && LVMPS_UPDATE_API_VERSION == 2u && LVMPS_UPDATE_API_VERSION_V1 == 1u &&
                    o->api_version == LVMPS_UPDATE_API_VERSION &&
                    o->struct_size == (uint32_t)sizeof(lv_update_ops) && o->open && o->close &&
                    o->stage && o->check_a0 && o->check_a1 && o->check_a2 && o->check_a3 &&
                    o->check_compat && o->commit && o->abort && o->rollback && o->release_old &&
                    o->status && o->list_generations && o->get_active_generation && o->get_evidence;
        m6cv_case("P03.A02", "kplug.boot_update publishes the current update ops table: API version 2 (M10 C4/D-7; legacy _V1=1 constant kept), sizeof(lv_update_ops) and all 16 operations",
                  okops, "api_version==2, struct_size==sizeof(lv_update_ops), all function pointers non-NULL",
                  "uops=%p api=%u size=%u", (const void *)o, o ? o->api_version : 0u, o ? o->struct_size : 0u);
    }

    /* A03: idle, no active generation before any commit */
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    memset(&d, 0, sizeof(d));
    {
        lv_err e1 = f.e.uops->status(f.e.upd, &st, &d);
        lv_err e2 = f.e.uops->get_active_generation(f.e.upd, &active, &d);
        m6cv_case("P03.A03", "fresh service: status IDLE/attempt 0 and no active generation yet (STALE_HANDLE)",
                  e1 == LV_OK && st.state == (uint32_t)LV_UPDATE_IDLE && st.attempt_id == 0u &&
                  e2 == LV_E_STALE_HANDLE, "IDLE attempt_id=0; get_active_generation -> LV_E_STALE_HANDLE",
                  "status=%s state=%u attempt=%llu active=%s", lvmps_err_name(e1), st.state,
                  (unsigned long long)st.attempt_id, lvmps_err_name(e2));
    }
    h_contract = m6cv_a2_contract_hash(&f.e.contract);
    adig0 = m6cv_artifact_set_digest(&f.img);
    m6cv_case("P03.A04", "independent canonical A2 contract_hash and artifact_set_digest are non-zero (derived from header bytes rules)",
              h_contract != 0u && adig0 != 0u && f.e.contract.contract_hash == h_contract,
              "both non-zero; attempt contract hash was set from independent model",
              "contract_hash=0x%llx artifact_set_digest=0x%llx", (unsigned long long)h_contract,
              (unsigned long long)adig0);

    /* A05: stage captures old/current refs; candidate not active */
    memset(&d, 0, sizeof(d));
    err = flow_stage(&f, &d);
    m6cv_case("P03.A05", "stage captures old rules/auth refs, records new rules as input only, candidate_rules_active=0",
              err == LV_OK && f.att.state == (uint32_t)LV_UPDATE_STAGED && f.att.old_generation == 0u &&
              f.att.old_rule_generation == 1u && f.att.new_rule_generation == 2u &&
              f.att.old_kernel_auth_ref == f.e.rules.kernel_auth_ref &&
              f.att.candidate_rules_active == 0u && f.att.checks_passed == 0u &&
              f.att.a2_contract_hash == h_contract && f.att.attempt_id != 0u,
              "STAGED, old_gen=0, old_rule=1, new_rule=2, old_auth_ref captured, candidate_rules_active=0, contract_hash independent",
              "err=%s state=%u old_gen=%llu old_rule=%llu new_rule=%llu auth_ref=0x%llx active=%u contract_hash=0x%llx detail=%s",
              lvmps_err_name(err), f.att.state, (unsigned long long)f.att.old_generation,
              (unsigned long long)f.att.old_rule_generation, (unsigned long long)f.att.new_rule_generation,
              (unsigned long long)f.att.old_kernel_auth_ref, f.att.candidate_rules_active,
              (unsigned long long)f.att.a2_contract_hash, d.detail ? d.detail : "(null)");
    memset(&d, 0, sizeof(d));
    {
        lv_err eg = f.e.uops->get_active_generation(f.e.upd, &active, &d);
        lv_err es = f.e.uops->status(f.e.upd, &st, &d);
        m6cv_case("P03.A06", "candidate is not active after stage: no active generation, status STAGED, candidate_rules_active=0",
                  eg == LV_E_STALE_HANDLE && es == LV_OK && st.state == (uint32_t)LV_UPDATE_STAGED &&
                  st.candidate_rules_active == 0u,
                  "get_active_generation STALE_HANDLE; status STAGED candidate_rules_active=0",
                  "active_err=%s state=%u active_flag=%u", lvmps_err_name(eg), st.state, st.candidate_rules_active);
    }

    /* A07: candidate cannot validate itself: new_rules with rule_generation <= current is self_approval */
    {
        lv_update_rule_ref selfr;
        lv_update_candidate selfc;
        lv_update_stage_request sr;
        lv_update_attempt att2;
        memset(&d, 0, sizeof(d));
        selfr = f.nr;
        selfr.rule_generation = 1u;
        m6cv_make_candidate(&selfc, &f.img, &f.plan, &selfr, &f.dep, f.e.staging_dir,
                            (uint32_t)LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        sr.gov = f.gov;
        sr.candidate = &selfc;
        memset(&att2, 0, sizeof(att2));
        err = f.e.uops->stage(f.e.upd, &sr, &att2, &d);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)f.e.uops->status(f.e.upd, &st, &ds); }
        m6cv_case("P03.A07", "candidate new_rules with generation <= current is rejected as self-approval and creates no attempt",
                  err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OWNER_MISMATCH && d.detail != NULL &&
                  strcmp(d.detail, "update.self_approval") == 0 && st.attempt_id == f.att.attempt_id &&
                  st.state == (uint32_t)LV_UPDATE_STAGED,
                  "LV_E_OUT_OF_SCOPE/OWNER_MISMATCH update.self_approval; current attempt unchanged",
                  "err=%s reason=%s detail=%s attempt_id=%llu state=%u", lvmps_err_name(err),
                  lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)",
                  (unsigned long long)st.attempt_id, st.state);
    }

    /* A08: checks must run in order A0 -> A1 -> A2 -> A3 */
    memset(&d, 0, sizeof(d));
    err = do_a1(&f, 4096u, 65536u, 8u, &d);
    m6cv_case("P03.A08", "A1 before A0 is refused with update.check_order and does not mark A1 passed",
              err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.check_order") == 0 &&
              f.ck.passed == 0u && (f.ck.checks_passed & LV_BOOT_CHECK_A1) == 0u,
              "LV_E_NOT_READY update.check_order; A1 bit not passed",
              "err=%s detail=%s passed=%u bits=0x%x", lvmps_err_name(err), d.detail ? d.detail : "(null)",
              f.ck.passed, f.ck.checks_passed);

    /* A09: compatibility by actual dependencies, not version distance */
    memset(&d, 0, sizeof(d));
    err = do_compat(&f);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    (void)f.e.uops->status(f.e.upd, &st, &d);
    m6cv_case("P03.A09", "compat: version jump 1.0.0 -> 7.3.0 with actual compatible deps is COMPATIBLE; version numbers never decide",
              err == LV_OK && f.cres.compat == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE &&
              f.cres.failure_mask == 0u && f.cres.version_only_used == 0u && f.cres.jump_versions >= 1u &&
              st.state == (uint32_t)LV_UPDATE_CHECKING &&
              st.compat_class == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE,
              "COMPATIBLE, failure_mask=0, version_only_used=0, jump_versions>=1; status CHECKING",
              "err=%s compat=%u mask=0x%x version_only_used=%u jump=%u state=%u",
              lvmps_err_name(err), f.cres.compat, f.cres.failure_mask, f.cres.version_only_used,
              f.cres.jump_versions, st.state);

    /* A10: A0 */
    memset(&d, 0, sizeof(d));
    err = do_a0(&f, &d);
    m6cv_case("P03.A10", "A0 passes with verified artifacts under old rules; validated refs are the captured old ones and candidate_rules_active=0",
              err == LV_OK && f.ck.passed == 1u && (f.ck.checks_passed & LV_BOOT_CHECK_A0) != 0u &&
              f.ck.validated_rule_generation == 1u &&
              f.ck.validated_kernel_auth_ref == f.e.rules.kernel_auth_ref &&
              f.ck.candidate_rules_active == 0u && f.ck.compared_count == M6CV_ART_COUNT,
              "passed=1, validated_rule_generation=1, validated_kernel_auth_ref=old, candidate_rules_active=0, compared=8",
              "err=%s passed=%u vrule=%llu vauth=0x%llx active=%u compared=%u detail=%s",
              lvmps_err_name(err), f.ck.passed, (unsigned long long)f.ck.validated_rule_generation,
              (unsigned long long)f.ck.validated_kernel_auth_ref, f.ck.candidate_rules_active,
              f.ck.compared_count, d.detail ? d.detail : "(null)");

    /* A11: A1 bounded self-check */
    memset(&d, 0, sizeof(d));
    err = do_a1(&f, 4096u, 65536u, 8u, &d);
    m6cv_case("P03.A11", "A1 passes with a REAL candidate execution launched in a candidate Cell under old rules/bounded budget: a1_started=1, a1_state=PASSED, cleanup done, launch id/cell/actual isolation, used budget; A0|A1 bits; candidate_rules_active=0; validated refs are old/current",
              err == LV_OK && f.ck.passed == 1u &&
              (f.ck.checks_passed & (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1)) ==
                  (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1) &&
              f.ck.budget_used_steps > 0u && f.ck.budget_used_bytes > 0u &&
              f.ck.a1_started == 1u && f.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
              f.ck.a1_cleanup_done == 1u && f.ck.a1_launch_id != 0u &&
              f.ck.a1_cell.realm != 0u && f.ck.a1_budget_used_depth > 0u &&
              f.ck.a1_isolation_form == (uint32_t)LV_ISOLATION_SAME_PROCESS &&
              f.ck.candidate_rules_active == 0u &&
              f.ck.validated_rule_generation == 1u &&
              f.ck.validated_kernel_auth_ref == f.e.rules.kernel_auth_ref &&
              g_a1_launch_calls >= 1 && g_a1_stop_calls >= 1,
              "passed=1, A0|A1 bits, budget used>0, a1_started=1, a1_state=PASSED, a1_cleanup_done=1, launch_id!=0, cell valid, depth>0, actual isolation=SAME_PROCESS, candidate_rules_active=0, old validated refs, executor launch/stop called",
              "err=%s passed=%u bits=0x%x steps=%llu bytes=%llu depth=%llu started=%u a1_state=%u cleanup=%u launch=%llu cell=%llu iso=%u active=%u vrule=%llu launches=%d stops=%d detail=%s",
              lvmps_err_name(err), f.ck.passed, f.ck.checks_passed,
              (unsigned long long)f.ck.budget_used_steps, (unsigned long long)f.ck.budget_used_bytes,
              (unsigned long long)f.ck.a1_budget_used_depth, f.ck.a1_started, f.ck.a1_state,
              f.ck.a1_cleanup_done, (unsigned long long)f.ck.a1_launch_id,
              (unsigned long long)f.ck.a1_cell.instance, f.ck.a1_isolation_form,
              f.ck.candidate_rules_active, (unsigned long long)f.ck.validated_rule_generation,
              g_a1_launch_calls, g_a1_stop_calls, d.detail ? d.detail : "(null)");

    /* A12: A2 against captured old contract */
    memset(&d, 0, sizeof(d));
    err = do_a2(&f, &f.e.contract, &d);
    m6cv_case("P03.A12", "A2 verifies all 3 required product items against the captured old contract and passes",
              err == LV_OK && f.ck.passed == 1u && f.icount == 3u &&
              (f.ck.checks_passed & (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2)) ==
                  (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2) &&
              f.ires[0].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS &&
              f.ires[1].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS &&
              f.ires[2].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS,
              "passed=1, 3 item results PASS, A0|A1|A2 bits",
              "err=%s passed=%u icount=%u outcomes=%u/%u/%u detail=%s", lvmps_err_name(err), f.ck.passed,
              f.icount, f.ires[0].outcome, f.ires[1].outcome, f.ires[2].outcome,
              d.detail ? d.detail : "(null)");

    /* A13: A3 substantive difference from independent artifact digests */
    m6cv_fill_digest(&oldsurf, 0xA0u);
    newsurf = f.e.digs[0][1];
    build_a3_initial(&f, &oldsurf, &newsurf);
    memset(&d, 0, sizeof(d));
    err = do_a3(&f, 2u, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    (void)f.e.uops->status(f.e.upd, &st, &d);
    m6cv_case("P03.A13", "A3 with a verified substantive difference on a declared content surface passes (SUBSTANTIVE), attempt CHECKED, candidate still not active",
              err == LV_OK && f.ck.passed == 1u && f.ck.compared_count == 2u && f.ck.differing_count == 1u &&
              st.state == (uint32_t)LV_UPDATE_CHECKED && st.a3_class == (uint32_t)LV_UPDATE_A3_SUBSTANTIVE &&
              st.candidate_rules_active == 0u && st.new_generation == 0u && st.active_generation_after == 0u &&
              st.checks_passed == LV_BOOT_CHECK_MASK,
              "A3 passed; compared=2 differing=1; CHECKED/SUBSTANTIVE; candidate_rules_active=0; no generation",
              "err=%s passed=%u compared=%u diff=%u state=%u a3=%u active=%u newgen=%llu bits=0x%x detail=%s",
              lvmps_err_name(err), f.ck.passed, f.ck.compared_count, f.ck.differing_count, st.state,
              st.a3_class, st.candidate_rules_active, (unsigned long long)st.new_generation,
              st.checks_passed, d.detail ? d.detail : "(null)");

    /* A14: commit CAS mismatches */
    memset(&cmr, 0, sizeof(cmr));
    cmr.struct_size = (uint32_t)sizeof(cmr);
    cmr.gov = f.gov;
    cmr.attempt_id = f.att.attempt_id;
    cmr.expected_old_generation = 0u;
    cmr.expected_old_rule_generation = 1u;
    cmr.expected_old_kernel_auth_ref = f.e.rules.kernel_auth_ref;
    cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ev(&cmr.decision_evidence, UINT64_C(0x5A5A));
    {
        lv_update_commit_request bad;
        lv_diag bd;
        memset(&bd, 0, sizeof(bd));
        memset(&cmres, 0, sizeof(cmres));
        cmres.struct_size = (uint32_t)sizeof(cmres);
        bad = cmr; bad.expected_old_rule_generation = 99u;
        err = f.e.uops->commit(f.e.upd, &bad, &cmres, &bd);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)f.e.uops->status(f.e.upd, &st, &ds); }
        m6cv_case("P03.A14", "commit with stale expected_old_rule_generation is rejected (CONSTRAINT_CHANGED, update.old_rules_mismatch) and attempt stays CHECKED",
                  err == LV_E_CONSTRAINT_CHANGED && bd.detail != NULL &&
                  strcmp(bd.detail, "update.old_rules_mismatch") == 0 && st.state == (uint32_t)LV_UPDATE_CHECKED,
                  "LV_E_CONSTRAINT_CHANGED / update.old_rules_mismatch; still CHECKED",
                  "err=%s detail=%s state=%u", lvmps_err_name(err), bd.detail ? bd.detail : "(null)", st.state);
    }
    {
        lv_update_commit_request bad;
        lv_diag bd;
        memset(&bd, 0, sizeof(bd));
        bad = cmr; bad.expected_old_kernel_auth_ref ^= 0x10u;
        err = f.e.uops->commit(f.e.upd, &bad, &cmres, &bd);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)f.e.uops->status(f.e.upd, &st, &ds); }
        m6cv_case("P03.A15", "commit with stale expected_old_kernel_auth_ref is rejected (update.old_kernel_auth_mismatch) and attempt stays CHECKED",
                  err == LV_E_CONSTRAINT_CHANGED && bd.detail != NULL &&
                  strcmp(bd.detail, "update.old_kernel_auth_mismatch") == 0 && st.state == (uint32_t)LV_UPDATE_CHECKED,
                  "LV_E_CONSTRAINT_CHANGED / update.old_kernel_auth_mismatch; still CHECKED",
                  "err=%s detail=%s state=%u", lvmps_err_name(err), bd.detail ? bd.detail : "(null)", st.state);
    }
    {
        lv_update_commit_request bad;
        lv_diag bd;
        memset(&bd, 0, sizeof(bd));
        bad = cmr; bad.expected_old_generation = 5u;
        err = f.e.uops->commit(f.e.upd, &bad, &cmres, &bd);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        (void)f.e.uops->status(f.e.upd, &st, &bd);
        m6cv_case("P03.A16", "commit with stale expected_old_generation is rejected and no generation is published",
                  err != LV_OK && st.state == (uint32_t)LV_UPDATE_CHECKED && st.active_generation_after == 0u &&
                  f.e.uops->get_active_generation(f.e.upd, &active, &bd) == LV_E_STALE_HANDLE,
                  "non-OK; CHECKED; no active generation",
                  "err=%s detail=%s state=%u active_after=%u", lvmps_err_name(err),
                  bd.detail ? bd.detail : "(null)", st.state, st.active_generation_after);
    }

    /* A17: successful commit (initial bootstrap -> gen1) */
    memset(&d, 0, sizeof(d));
    memset(&cmres, 0, sizeof(cmres));
    cmres.struct_size = (uint32_t)sizeof(cmres);
    err = f.e.uops->commit(f.e.upd, &cmr, &cmres, &d);
    m6cv_case("P03.A17", "commit publishes generation 1 ACTIVE and makes the candidate rules effective (candidate_rules_active=1 after commit)",
              err == LV_OK && cmres.state == (uint32_t)LV_UPDATE_COMMITTED && cmres.new_generation == 1u &&
              cmres.rules_effective_generation == 1u && cmres.candidate_rules_active == 1u &&
              cmres.commit_ref != NULL && strlen(cmres.commit_ref) >= 40u &&
              cmres.image_commit != NULL && strcmp(cmres.image_commit, M6CV_NEW_IMG) == 0,
              "COMMITTED, new_generation=1, rules_effective=1, candidate_rules_active=1, commit_ref (40 hex), image=NEW",
              "err=%s state=%u newgen=%llu rules_eff=%llu active=%u commit=%s detail=%s",
              lvmps_err_name(err), cmres.state, (unsigned long long)cmres.new_generation,
              (unsigned long long)cmres.rules_effective_generation, cmres.candidate_rules_active,
              cmres.commit_ref ? cmres.commit_ref : "(null)", d.detail ? d.detail : "(null)");
    if (cmres.commit_ref != NULL) (void)snprintf(cref1, sizeof(cref1), "%s", cmres.commit_ref);
    memset(&d, 0, sizeof(d));
    {
        lv_err er = lvmps_git_resolve(f.e.kernel_repo, "refs/heads/main", &oid, &d);
        lv_err ea = f.e.uops->get_active_generation(f.e.upd, &active, &d);
        m6cv_case("P03.A18", "git main tip equals commit_ref; active generation is gen1 with candidate image, new rules gen and independent artifact digest",
                  er == LV_OK && cmres.commit_ref != NULL && strcmp(oid.hex, cmres.commit_ref) == 0 &&
                  ea == LV_OK && active.generation == 1u && active.state == (uint32_t)LV_UPDATE_GEN_ACTIVE &&
                  active.image_commit != NULL && strcmp(active.image_commit, M6CV_NEW_IMG) == 0 &&
                  active.rules.rule_generation == 2u && active.artifact_set_digest == adig0 &&
                  active.can_serve_independently == 0u && active.responsibilities_complete == 0u,
                  "tip==commit_ref; gen1 ACTIVE image=NEW rules.rule_generation=2 artifact_set_digest==independent value",
                  "resolve=%s tip=%s commit_ref=%s active_err=%s gen=%llu state=%u rgen=%llu adig=0x%llx can_serve=%u",
                  lvmps_err_name(er), er == LV_OK ? oid.hex : "-", cmres.commit_ref ? cmres.commit_ref : "(null)",
                  lvmps_err_name(ea), (unsigned long long)active.generation, active.state,
                  (unsigned long long)active.rules.rule_generation,
                  (unsigned long long)active.artifact_set_digest, active.can_serve_independently);
    }

    /* A19: abort after commit refused */
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    ab.gov = f.gov;
    ab.attempt_id = f.att.attempt_id;
    ab.expected_old_generation = 1u;
    ab.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ab.reason_text = "late abort attempt";
    ev(&ab.candidate_stopped_evidence, UINT64_C(0x71));
    memset(&abres, 0, sizeof(abres));
    memset(&d, 0, sizeof(d));
    err = f.e.uops->abort(f.e.upd, &ab, &abres, &d);
    {
        lv_diag ds; lv_err ea; memset(&ds, 0, sizeof(ds)); ea = f.e.uops->get_active_generation(f.e.upd, &active, &ds);
        m6cv_case("P03.A19", "abort after commit is refused (update.abort_after_commit); generation 1 stays ACTIVE",
                  err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.abort_after_commit") == 0 &&
                  ea == LV_OK && active.generation == 1u,
                  "LV_E_NOT_READY / update.abort_after_commit; active gen 1",
                  "err=%s detail=%s active_err=%s gen=%llu", lvmps_err_name(err),
                  d.detail ? d.detail : "(null)", lvmps_err_name(ea), (unsigned long long)active.generation);
    }

    /* A20: evidence and generation list after commit */
    {
        lv_update_evidence evd;
        lv_update_generation gl[8];
        uint32_t n = 0u;
        memset(&evd, 0, sizeof(evd));
        evd.struct_size = (uint32_t)sizeof(evd);
        memset(&d, 0, sizeof(d));
        err = f.e.uops->get_evidence(f.e.upd, f.att.attempt_id, &evd, &d);
        m6cv_case("P03.A20", "get_evidence reports attempt state, old/new rule and auth refs, and a non-empty item list",
                  err == LV_OK && evd.attempt_id == f.att.attempt_id &&
                  evd.state == (uint32_t)LV_UPDATE_COMMITTED &&
                  evd.old_rule_generation == 1u && evd.new_rule_generation == 2u &&
                  evd.old_kernel_auth_ref == f.e.rules.kernel_auth_ref &&
                  evd.new_kernel_auth_ref == f.nr.kernel_auth_ref &&
                  evd.items != NULL && evd.item_count > 0u && evd.item_count <= LVMPS_UPDATE_MAX_EVIDENCE_ITEMS,
                  "COMMITTED, old_rule=1 new_rule=2, old/new auth refs, item_count in 1..64",
                  "err=%s state=%u old_rule=%llu new_rule=%llu old_auth=0x%llx items=%u detail=%s",
                  lvmps_err_name(err), evd.state, (unsigned long long)evd.old_rule_generation,
                  (unsigned long long)evd.new_rule_generation, (unsigned long long)evd.old_kernel_auth_ref,
                  evd.item_count, d.detail ? d.detail : "(null)");
        memset(gl, 0, sizeof(gl));
        err = f.e.uops->list_generations(f.e.upd, gl, 8u, &n, &d);
        m6cv_case("P03.A21", "list_generations after first commit returns exactly one ACTIVE generation",
                  err == LV_OK && n == 1u && gl[0].generation == 1u &&
                  gl[0].state == (uint32_t)LV_UPDATE_GEN_ACTIVE,
                  "count=1, gen1 ACTIVE", "err=%s count=%u gen=%llu state=%u",
                  lvmps_err_name(err), n, (unsigned long long)gl[0].generation, gl[0].state);
    }

    /* A22: reopen service (persisted) with gen2 rules -> second upgrade */
    if (f.e.uops->close(f.e.upd, &d) != LV_OK) { m6cv_block("P03.A22", "reopen update service", "close failed"); return m6cv_finish(); }
    f.e.upd = NULL;
    m6cv_make_rules(&f.e, &f.e.rules, 2u, M6CV_NEW_IMG, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cv_make_contract(&f.e, 2u);
    if (!m6cv_ud_open(&f.e)) { m6cv_block("P03.A22", "reopen update service", "open failed"); return m6cv_finish(); }
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    memset(&d, 0, sizeof(d));
    {
        lv_err e1 = f.e.uops->status(f.e.upd, &st, &d);
        lv_err e2 = f.e.uops->get_active_generation(f.e.upd, &active, &d);
        m6cv_case("P03.A22", "reopened service (same store + git repo) restores state: last attempt COMMITTED and generation 1 ACTIVE",
                  e1 == LV_OK && st.state == (uint32_t)LV_UPDATE_COMMITTED &&
                  e2 == LV_OK && active.generation == 1u && active.state == (uint32_t)LV_UPDATE_GEN_ACTIVE,
                  "status COMMITTED; active gen 1", "status=%s state=%u active=%s gen=%llu",
                  lvmps_err_name(e1), st.state, lvmps_err_name(e2), (unsigned long long)active.generation);
    }

    /* Build second candidate: new image (ver1) commit IMG3, new rules gen3 */
    m6cv_make_image(&f.e, &f.img, 1u, M6CV_IMG3);
    m6cv_make_plan(&f.e, &f.plan, f.entries, 1u);
    m6cv_make_dep(&f.e, &f.dep, &f.img, 1u, "deploy-cand-2");
    m6cv_make_rules(&f.e, &f.nr, 3u, M6CV_IMG3, "rules:gen3",
                    UINT64_C(0x3333333333333333), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cv_make_candidate(&f.cand, &f.img, &f.plan, &f.nr, &f.dep, f.e.staging_dir, 0u);
    m6cv_make_gov(&f.e, &f.gov, 2u);
    m6cv_make_product(&f.e, &f.prod, &f.img, 1u, f.pitems);
    adig1 = m6cv_artifact_set_digest(&f.img);
    memset(&d, 0, sizeof(d));
    err = flow_stage(&f, &d);
    m6cv_case("P03.A23", "second upgrade stages on active gen1: old_generation=1, old_rule_generation=2, new_rule_generation=3, candidate_rules_active=0",
              err == LV_OK && f.att.old_generation == 1u && f.att.old_rule_generation == 2u &&
              f.att.new_rule_generation == 3u && f.att.candidate_rules_active == 0u &&
              f.att.a2_contract_hash == m6cv_a2_contract_hash(&f.e.contract),
              "STAGED old_gen=1 old_rule=2 new_rule=3 candidate_rules_active=0",
              "err=%s old_gen=%llu old_rule=%llu new_rule=%llu active=%u detail=%s", lvmps_err_name(err),
              (unsigned long long)f.att.old_generation, (unsigned long long)f.att.old_rule_generation,
              (unsigned long long)f.att.new_rule_generation, f.att.candidate_rules_active,
              d.detail ? d.detail : "(null)");
    memset(&d, 0, sizeof(d));
    err = do_compat(&f);
    memset(&d, 0, sizeof(d));
    if (err == LV_OK) err = do_a0(&f, &d);
    memset(&d, 0, sizeof(d));
    if (err == LV_OK) err = do_a1(&f, 4096u, 65536u, 8u, &d);
    memset(&d, 0, sizeof(d));
    if (err == LV_OK) err = do_a2(&f, &f.e.contract, &d);
    m6cv_case("P03.A24", "second upgrade passes compat, A0 (new artifacts), A1 and A2 under captured gen2 rules/contract",
              err == LV_OK && f.ck.passed == 1u,
              "all pass under old gen2 rules", "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
    newsurf = f.e.digs[1][1]; /* old surface observation now must be old generation artifact digest */
    {
        lv_digest oldv1;
        m6cv_fill_digest(&oldv1, 0xA5u); /* old rule declared old-product observation; candidate observation is the new artifact digest */
        build_a3_upgrade(&f, 1u, M6CV_NEW_IMG, adig0, &oldv1, &newsurf);
    }
    memset(&d, 0, sizeof(d));
    err = do_a3(&f, 2u, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    (void)f.e.uops->status(f.e.upd, &st, &d);
    m6cv_case("P03.A25", "second upgrade A3 basis matches retained old generation (gen1 image + independent artifact digest) and passes SUBSTANTIVE",
              err == LV_OK && f.ck.passed == 1u && f.ck.differing_count == 1u &&
              st.state == (uint32_t)LV_UPDATE_CHECKED && st.a3_class == (uint32_t)LV_UPDATE_A3_SUBSTANTIVE,
              "A3 passed; CHECKED/SUBSTANTIVE", "err=%s passed=%u diff=%u state=%u a3=%u detail=%s",
              lvmps_err_name(err), f.ck.passed, f.ck.differing_count, st.state, st.a3_class,
              d.detail ? d.detail : "(null)");

    /* A26: commit gen2 -> old gen1 retained */
    memset(&cmr, 0, sizeof(cmr));
    cmr.struct_size = (uint32_t)sizeof(cmr);
    cmr.gov = f.gov;
    cmr.attempt_id = f.att.attempt_id;
    cmr.expected_old_generation = 1u;
    cmr.expected_old_rule_generation = 2u;
    cmr.expected_old_kernel_auth_ref = f.e.rules.kernel_auth_ref;
    cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ev(&cmr.decision_evidence, UINT64_C(0x5A5B));
    memset(&cmres, 0, sizeof(cmres));
    memset(&d, 0, sizeof(d));
    err = f.e.uops->commit(f.e.upd, &cmr, &cmres, &d);
    if (cmres.commit_ref != NULL) (void)snprintf(cref2, sizeof(cref2), "%s", cmres.commit_ref);
    {
        bool is_anc = false;
        lv_err ea = lvmps_git_is_ancestor(f.e.kernel_repo, cref1, cref2, &is_anc, &d);
        lv_err e2 = lvmps_git_resolve(f.e.kernel_repo, "refs/heads/main", &oid, &d);
        m6cv_case("P03.A26", "second commit publishes gen2 ACTIVE, retains gen1, advances git history by a new commit (old tip is parent/ancestor)",
                  err == LV_OK && cmres.new_generation == 2u && cmres.old_generation == 1u &&
                  cmres.old_generation_retained == 1u && cmres.candidate_rules_active == 1u &&
                  cmres.rules_effective_generation == 2u && cmres.commit_ref != NULL &&
                  e2 == LV_OK && strcmp(oid.hex, cmres.commit_ref) == 0 &&
                  ea == LV_OK && is_anc,
                  "COMMITTED gen2, old=1 retained=1 active=1 rules_eff=2; tip==commit_ref; is_ancestor(ref,ref)",
                  "err=%s newgen=%llu old=%llu retained=%u active=%u commit=%s tip=%s anc=%d detail=%s",
                  lvmps_err_name(err), (unsigned long long)cmres.new_generation,
                  (unsigned long long)cmres.old_generation, cmres.old_generation_retained,
                  cmres.candidate_rules_active, cmres.commit_ref ? cmres.commit_ref : "(null)",
                  e2 == LV_OK ? oid.hex : "-", (int)is_anc, d.detail ? d.detail : "(null)");
    }
    {
        lv_update_generation g1, g2;
        memset(&d, 0, sizeof(d));
        memset(&g1, 0, sizeof(g1)); memset(&g2, 0, sizeof(g2));
        {
            int ok1 = gen_state_of(&f, 1u, &g1, &d);
            int ok2 = gen_state_of(&f, 2u, &g2, &d);
            m6cv_case("P03.A27", "after gen2 commit: gen1 RETAINED (not deleted), gen2 ACTIVE with previous_generation=1; two generations listed",
                      ok1 && ok2 && g1.state == (uint32_t)LV_UPDATE_GEN_RETAINED &&
                      g2.state == (uint32_t)LV_UPDATE_GEN_ACTIVE && g2.previous_generation == 1u &&
                      g2.image_commit != NULL && strcmp(g2.image_commit, M6CV_IMG3) == 0 &&
                      g2.artifact_set_digest == adig1,
                      "gen1 RETAINED; gen2 ACTIVE previous=1 image=IMG3 artifact digest==independent value",
                      "ok1=%d state1=%u ok2=%d state2=%u prev2=%llu", ok1, g1.state, ok2, g2.state,
                      (unsigned long long)g2.previous_generation);
        }
    }

    /* A28: rollback (reverse commit) 2 -> 1 creates generation 3 and a new commit */
    memset(&rlr, 0, sizeof(rlr));
    rlr.struct_size = (uint32_t)sizeof(rlr);
    rlr.gov = f.gov;
    rlr.from_generation = 2u;
    rlr.to_generation = 1u;
    rlr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ev(&rlr.decision_evidence, UINT64_C(0x5A5C));
    memset(&rlres, 0, sizeof(rlres));
    rlres.struct_size = (uint32_t)sizeof(rlres);
    memset(&d, 0, sizeof(d));
    err = f.e.uops->rollback(f.e.upd, &rlr, &rlres, &d);
    if (rlres.commit_ref != NULL) (void)snprintf(cref3, sizeof(cref3), "%s", rlres.commit_ref);
    {
        bool a1 = false, a2 = false;
        lv_err e1 = (err == LV_OK && cref3[0] != '\0')
                        ? lvmps_git_is_ancestor(f.e.kernel_repo, cref2, cref3, &a2, &d)
                        : LV_E_INTERNAL;
        lv_err e2 = (err == LV_OK && cref3[0] != '\0')
                        ? lvmps_git_is_ancestor(f.e.kernel_repo, cref1, cref3, &a1, &d)
                        : LV_E_INTERNAL;
        m6cv_case("P03.A28", "rollback 2->1 creates NEW generation 3 and NEW git commit (reverse commit, history preserved: old tip is ancestor of new tip)",
                  err == LV_OK && rlres.new_generation == 3u && rlres.from_generation == 2u &&
                  rlres.to_generation == 1u && rlres.history_rewritten == 0u &&
                  (rlres.flags & (uint32_t)LV_UPDATE_ROLLBACK_FLAG_REVERSE_COMMIT) != 0u &&
                  (rlres.flags & (uint32_t)LV_UPDATE_ROLLBACK_FLAG_HISTORY_PRESERVED) != 0u &&
                  rlres.commit_ref != NULL && strcmp(rlres.commit_ref, cref2) != 0 &&
                  rlres.image_commit != NULL && strcmp(rlres.image_commit, M6CV_NEW_IMG) == 0 &&
                  e1 == LV_OK && a2 && e2 == LV_OK && a1,
                  "new_generation=3, from=2 to=1, history_rewritten=0, REVERSE_COMMIT|HISTORY_PRESERVED, new commit, image=gen1 image, old tip ancestor",
                  "err=%s newgen=%llu history_rewritten=%u flags=0x%x commit=%s image=%s anc=%d detail=%s",
                  lvmps_err_name(err), (unsigned long long)rlres.new_generation,
                  rlres.history_rewritten, rlres.flags, rlres.commit_ref ? rlres.commit_ref : "(null)",
                  rlres.image_commit ? rlres.image_commit : "(null)", (int)a2, d.detail ? d.detail : "(null)");
    }
    {
        lv_update_generation g1, g2, g3;
        uint32_t n = 0u;
        lv_update_generation gl[8];
        memset(&g1, 0, sizeof(g1)); memset(&g2, 0, sizeof(g2)); memset(&g3, 0, sizeof(g3));
        memset(&d, 0, sizeof(d));
        memset(gl, 0, sizeof(gl));
        {
            int okall = gen_state_of(&f, 1u, &g1, &d) && gen_state_of(&f, 2u, &g2, &d) &&
                        gen_state_of(&f, 3u, &g3, &d) &&
                        f.e.uops->list_generations(f.e.upd, gl, 8u, &n, &d) == LV_OK && n == 3u;
            m6cv_case("P03.A29", "after rollback: gen3 ACTIVE with restored gen1 image/rules (rules gen 2); gen2 ROLLED_BACK; gen1 RETAINED; history count 3",
                      okall && g3.state == (uint32_t)LV_UPDATE_GEN_ACTIVE && g3.rollback_of_generation == 1u &&
                      g3.image_commit != NULL && strcmp(g3.image_commit, M6CV_NEW_IMG) == 0 &&
                      g3.rules.rule_generation == 2u && g2.state == (uint32_t)LV_UPDATE_GEN_ROLLED_BACK &&
                      g1.state == (uint32_t)LV_UPDATE_GEN_RETAINED,
                      "gen3 ACTIVE image=gen1 rules.gen=2; gen2 ROLLED_BACK; gen1 RETAINED; count=3",
                      "ok=%d state1=%u state2=%u state3=%u rules3=%llu count=%u", okall, g1.state, g2.state,
                      g3.state, (unsigned long long)g3.rules.rule_generation, n);
        }
    }

    /* A30: release evidence required */
    memset(&rel, 0, sizeof(rel));
    rel.struct_size = (uint32_t)sizeof(rel);
    rel.gov = f.gov;
    rel.generation = 2u;
    rel.active_generation = 3u;
    rel.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&relres, 0, sizeof(relres));
    memset(&d, 0, sizeof(d));
    err = f.e.uops->release_old(f.e.upd, &rel, &relres, &d);
    {
        lv_update_generation g2;
        lv_diag ds;
        int okg, acc;
        memset(&g2, 0, sizeof(g2));
        memset(&ds, 0, sizeof(ds));
        okg = gen_state_of(&f, 2u, &g2, &ds);
        /* Missing required evidence is refused either as incomplete arguments
         * (E_INTERNAL/update.args) or as not-releasable (NOT_READY/old_release_blocked);
         * both fail closed and release nothing. */
        acc = (err == LV_E_INTERNAL) ||
              (err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.old_release_blocked") == 0);
        m6cv_case("P03.A30", "release_old without independent-service / responsibilities-complete evidence is refused and releases nothing; gen2 state is unchanged",
                  acc && relres.released == 0u && okg && g2.state == (uint32_t)LV_UPDATE_GEN_ROLLED_BACK,
                  "non-OK (E_INTERNAL/update.args or NOT_READY/update.old_release_blocked); released=0; gen2 still ROLLED_BACK",
                  "err=%s detail=%s released=%u state2=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)",
                  relres.released, g2.state);
    }
    ev(&rel.serves_independently_evidence, UINT64_C(0x61));
    ev(&rel.responsibilities_complete_evidence, UINT64_C(0x62));

    /* A31: live retire hold on old kernel auth provider blocks release */
    memset(&hs, 0, sizeof(hs));
    memset(&ho, 0, sizeof(ho));
    memset(&d, 0, sizeof(d));
    hs.struct_size = (uint32_t)sizeof(hs);
    hs.holder = f.e.cell;
    hs.op = f.gov.op;
    hs.target.struct_size = (uint32_t)sizeof(hs.target);
    hs.target.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
    hs.target.provider_id = "kplug.kernel_auth";
    hs.target.provider_id_hash = (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    hs.target.provider_version = 1u;
    hs.count = 1u;
    ev(&hs.evidence, UINT64_C(0x31));
    err = f.e.guard->hold(f.e.guard->ctx, &hs, &ho, &d);
    {
        lv_err hrec = err;
        lv_err erel;
        lv_update_generation g2;
        memset(&d, 0, sizeof(d));
        memset(&relres, 0, sizeof(relres));
        erel = f.e.uops->release_old(f.e.upd, &rel, &relres, &d);
        memset(&g2, 0, sizeof(g2));
        {
            lv_diag ds;
            int okg;
            memset(&ds, 0, sizeof(ds));
            okg = gen_state_of(&f, 2u, &g2, &ds);
            m6cv_case("P03.A31", "live retire hold on old kernel-auth provider blocks release (update.old_refs_live); released=0, RETENTION_BLOCKED flag, gen2 unchanged",
                      hrec == LV_OK && ho.hold_id != 0u && erel == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "update.old_refs_live") == 0 && relres.released == 0u &&
                      (relres.flags & (uint32_t)LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED) != 0u &&
                      okg && g2.state == (uint32_t)LV_UPDATE_GEN_ROLLED_BACK,
                      "hold OK; release -> LV_E_NOT_READY / update.old_refs_live; released=0; RETENTION_BLOCKED; state unchanged",
                      "hold=%s erel=%s detail=%s released=%u flags=0x%x state2=%u", lvmps_err_name(hrec),
                      lvmps_err_name(erel), d.detail ? d.detail : "(null)", relres.released, relres.flags, g2.state);
        }
    }

    /* A32: release hold -> release_old succeeds; history retained */
    memset(&d, 0, sizeof(d));
    err = f.e.guard->release(f.e.guard->ctx, ho.hold_id, &d);
    {
        lv_err erel;
        lv_update_generation g2, g3;
        uint32_t n = 0u;
        lv_update_generation gl[8];
        bool anc2 = false;
        memset(&d, 0, sizeof(d));
        memset(&relres, 0, sizeof(relres));
        erel = f.e.uops->release_old(f.e.upd, &rel, &relres, &d);
        memset(&g2, 0, sizeof(g2)); memset(&g3, 0, sizeof(g3));
        memset(gl, 0, sizeof(gl));
        {
            int okg = gen_state_of(&f, 2u, &g2, &d) && gen_state_of(&f, 3u, &g3, &d) &&
                      f.e.uops->list_generations(f.e.upd, gl, 8u, &n, &d) == LV_OK && n == 3u;
            lv_err ea = (erel == LV_OK) ? lvmps_git_is_ancestor(f.e.kernel_repo, cref2, cref3, &anc2, &d) : LV_E_INTERNAL;
            m6cv_case("P03.A32", "after the hold is released, release_old succeeds: gen2 RETIRED, released=1, history_retained=1; gen3 proves independent service; git history still holds gen2 commit",
                      err == LV_OK && erel == LV_OK && relres.released == 1u && relres.history_retained == 1u &&
                      (relres.flags & (uint32_t)LV_UPDATE_RELEASE_FLAG_RETIRED) != 0u &&
                      okg && g2.state == (uint32_t)LV_UPDATE_GEN_RETIRED && g2.released_at.ns != 0u &&
                      g3.can_serve_independently == 1u && g3.responsibilities_complete == 1u &&
                      ea == LV_OK && anc2,
                      "released=1 history_retained=1 RETIRED flag; gen2 RETIRED released_at!=0; gen3 can_serve=1 responsibilities=1; history still contains gen2 commit",
                      "holdrel=%s erel=%s released=%u hist=%u flags=0x%x state2=%u released_at=%llu can_serve=%u resp=%u anc=%d",
                      lvmps_err_name(err), lvmps_err_name(erel), relres.released, relres.history_retained,
                      relres.flags, g2.state, (unsigned long long)g2.released_at.ns,
                      g3.can_serve_independently, g3.responsibilities_complete, (int)anc2);
        }
    }

    /* A33: double release refused */
    memset(&d, 0, sizeof(d));
    memset(&relres, 0, sizeof(relres));
    err = f.e.uops->release_old(f.e.upd, &rel, &relres, &d);
    m6cv_case("P03.A33", "releasing an already RETIRED generation is refused (update.old_release_blocked) and does not report released",
              err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "update.old_release_blocked") == 0 &&
              relres.released == 0u,
              "LV_E_NOT_READY / update.old_release_blocked; released=0",
              "err=%s detail=%s released=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)", relres.released);

    /* A34: rollback to a RETIRED generation is refused; active stays gen3 */
    {
        lv_update_rollback_request bad;
        lv_update_rollback_result br;
        memset(&bad, 0, sizeof(bad));
        memset(&br, 0, sizeof(br));
        bad.struct_size = (uint32_t)sizeof(bad);
        bad.gov = f.gov;
        bad.from_generation = 3u;
        bad.to_generation = 2u;
        bad.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        ev(&bad.decision_evidence, UINT64_C(0x5A5D));
        memset(&d, 0, sizeof(d));
        err = f.e.uops->rollback(f.e.upd, &bad, &br, &d);
        memset(&active, 0, sizeof(active));
        {
            lv_err ea = f.e.uops->get_active_generation(f.e.upd, &active, &d);
            m6cv_case("P03.A34", "rollback to a RETIRED old generation is refused; active generation stays 3",
                      err != LV_OK && ea == LV_OK && active.generation == 3u,
                      "non-OK; active gen stays 3", "err=%s detail=%s active=%llu",
                      lvmps_err_name(err), d.detail ? d.detail : "(null)", (unsigned long long)active.generation);
        }
    }

    /* A35: reopen again: persisted state consistent (3 generations, gen3 active, gen2 retired) */
    if (f.e.uops->close(f.e.upd, &d) == LV_OK) {
        f.e.upd = NULL;
        if (m6cv_ud_open(&f.e)) {
            lv_update_generation gl[8];
            uint32_t n = 0u;
            lv_update_generation g1, g2, g3;
            memset(gl, 0, sizeof(gl));
            memset(&g1, 0, sizeof(g1)); memset(&g2, 0, sizeof(g2)); memset(&g3, 0, sizeof(g3));
            memset(&d, 0, sizeof(d));
            {
                int okg = f.e.uops->list_generations(f.e.upd, gl, 8u, &n, &d) == LV_OK && n == 3u &&
                          gen_state_of(&f, 1u, &g1, &d) && gen_state_of(&f, 2u, &g2, &d) &&
                          gen_state_of(&f, 3u, &g3, &d) &&
                          f.e.uops->get_active_generation(f.e.upd, &active, &d) == LV_OK;
                m6cv_case("P03.A35", "after reopen, persisted generations are consistent: gen3 ACTIVE, gen2 RETIRED, gen1 RETAINED (history kept)",
                          okg && g3.state == (uint32_t)LV_UPDATE_GEN_ACTIVE &&
                          g2.state == (uint32_t)LV_UPDATE_GEN_RETIRED &&
                          g1.state == (uint32_t)LV_UPDATE_GEN_RETAINED && active.generation == 3u,
                          "count=3; gen3 ACTIVE; gen2 RETIRED; gen1 RETAINED",
                          "ok=%d count=%u state1=%u state2=%u state3=%u active=%llu", okg, n, g1.state, g2.state,
                          g3.state, (unsigned long long)active.generation);
            }
        }
    } else {
        m6cv_block("P03.A35", "reopen persistence", "close failed");
    }
    m6cv_ud_fini(&f.e);

    /* ================= negative A2/A3/A1 environments ================= */
    {
        static m6cv_flow nf;
        lv_update_a2_contract evil;
        lv_update_a2_item evil_items[3];
        lv_diag d2;
        if (!flow_init(&nf, "p03a2")) { m6cv_block("P03.N01", "A2 tamper env", "init failed"); }
        else {
            memset(&d2, 0, sizeof(d2));
            if (flow_stage(&nf, &d2) == LV_OK && do_compat(&nf) == LV_OK && do_a0(&nf, &d2) == LV_OK &&
                do_a1(&nf, 4096u, 65536u, 8u, &d2) == LV_OK) {
                /* N01: contract hash does not match captured old contract */
                evil = nf.e.contract;
                evil.contract_hash ^= 1u;
                memset(&d2, 0, sizeof(d2));
                err = do_a2(&nf, &evil, &d2);
                m6cv_case("P03.N01", "A2 with a tampered contract_hash is rejected as self-approval (not judged), A2 not recorded passed",
                          err == LV_E_OUT_OF_SCOPE && d2.reason == LV_REASON_OWNER_MISMATCH &&
                          d2.detail != NULL && strcmp(d2.detail, "update.self_approval") == 0 &&
                          nf.ck.passed == 0u && (nf.ck.checks_passed & LV_BOOT_CHECK_A2) == 0u,
                          "LV_E_OUT_OF_SCOPE/OWNER_MISMATCH update.self_approval; A2 bit not passed",
                          "err=%s reason=%s detail=%s passed=%u bits=0x%x", lvmps_err_name(err),
                          lvmps_reason_name(d2.reason), d2.detail ? d2.detail : "(null)", nf.ck.passed,
                          nf.ck.checks_passed);
                /* N02: attacker supplies own looser contract with independently recomputed valid hash */
                memset(evil_items, 0, sizeof(evil_items));
                evil_items[0] = nf.e.contract_items[0];
                evil_items[0].expectation = "anything goes";
                memset(&evil, 0, sizeof(evil));
                evil.struct_size = (uint32_t)sizeof(evil);
                evil.rule_generation = 1u;
                evil.items = evil_items;
                evil.item_count = 1u;
                evil.contract_hash = m6cv_a2_contract_hash(&evil);
                {
                    lv_update_attempt before, after;
                    memset(&before, 0, sizeof(before)); memset(&after, 0, sizeof(after));
                    before.struct_size = (uint32_t)sizeof(before); after.struct_size = (uint32_t)sizeof(after);
                    { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)nf.e.uops->status(nf.e.upd, &before, &ds); }
                    memset(&d2, 0, sizeof(d2));
                    err = do_a2(&nf, &evil, &d2);
                    { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)nf.e.uops->status(nf.e.upd, &after, &ds); }
                    m6cv_case("P03.N02", "A2 with a candidate-authored looser contract (internally consistent hash) is rejected as self_approval; attempt has no A2 pass",
                              err == LV_E_OUT_OF_SCOPE && d2.reason == LV_REASON_OWNER_MISMATCH &&
                              d2.detail != NULL && strcmp(d2.detail, "update.self_approval") == 0 &&
                              nf.ck.passed == 0u && (after.checks_passed & LV_BOOT_CHECK_A2) == 0u &&
                              after.a2_contract_hash == before.a2_contract_hash,
                              "rejected self_approval; A2 bit 0; captured contract hash unchanged",
                              "err=%s detail=%s bits=0x%x hash_before=0x%llx hash_after=0x%llx",
                              lvmps_err_name(err), d2.detail ? d2.detail : "(null)", after.checks_passed,
                              (unsigned long long)before.a2_contract_hash, (unsigned long long)after.a2_contract_hash);
                }
            } else {
                m6cv_block("P03.N01", "A2 tamper env setup", "stage/compat/A0/A1 failed");
                m6cv_block("P03.N02", "A2 tamper env setup", "stage/compat/A0/A1 failed");
            }
            m6cv_ud_fini(&nf.e);
        }
    }

    /* N03: A1 budget zero */
    {
        static m6cv_flow nf;
        lv_update_attempt st2;
        if (flow_init(&nf, "p03bud")) {
            memset(&d, 0, sizeof(d));
            if (flow_stage(&nf, &d) == LV_OK && do_compat(&nf) == LV_OK && do_a0(&nf, &d) == LV_OK) {
                memset(&d, 0, sizeof(d));
                err = do_a1(&nf, 0u, 65536u, 8u, &d);
                memset(&st2, 0, sizeof(st2)); st2.struct_size = (uint32_t)sizeof(st2);
                { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)nf.e.uops->status(nf.e.upd, &st2, &ds); }
                m6cv_case("P03.N03", "A1 with zero budget is rejected with BUDGET_EXHAUSTED / update.a1_budget; A1 bit not passed; no generation",
                          err == LV_E_NOT_READY && d.reason == LV_REASON_BUDGET_EXHAUSTED && d.detail != NULL &&
                          strcmp(d.detail, "update.a1_budget") == 0 && (st2.checks_passed & LV_BOOT_CHECK_A1) == 0u &&
                          (st2.checks_failed & LV_BOOT_CHECK_A1) != 0u && st2.candidate_rules_active == 0u &&
                          nf.e.uops->get_active_generation(nf.e.upd, &active, &d) == LV_E_STALE_HANDLE,
                          "LV_E_NOT_READY/BUDGET_EXHAUSTED update.a1_budget; checks_failed has A1; no active gen",
                          "err=%s reason=%s detail=%s passed=0x%x failed=0x%x active=%u", lvmps_err_name(err),
                          lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)", st2.checks_passed,
                          st2.checks_failed, st2.candidate_rules_active);
            } else m6cv_block("P03.N03", "A1 budget env", "setup failed");
            m6cv_ud_fini(&nf.e);
        }
    }

    /* N04/N05/N06/N07/N08: A3 negative variants (each fresh env) */
    {
        static m6cv_flow nf;
        lv_update_generation active2;
        if (flow_pass_through_a2(&nf, "p03a3copy")) {
            lv_digest oldv;
            m6cv_fill_digest(&oldv, 0xA0u);
            build_a3_initial(&nf, &oldv, &oldv); /* content identical to old */
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 2u, &d);
            memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
            { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)nf.e.uops->status(nf.e.upd, &st, &ds); }
            memset(&active2, 0, sizeof(active2));
            m6cv_case("P03.N04", "A3 byte-identical product is rejected as IDENTICAL (update.a3_copy); attempt REJECTED; no active generation",
                      err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE && d.detail != NULL &&
                      strcmp(d.detail, "update.a3_copy") == 0 && nf.ck.passed == 0u &&
                      st.state == (uint32_t)LV_UPDATE_REJECTED && st.a3_class == (uint32_t)LV_UPDATE_A3_IDENTICAL &&
                      st.candidate_rules_active == 0u && st.new_generation == 0u &&
                      nf.e.uops->get_active_generation(nf.e.upd, &active2, &d) == LV_E_STALE_HANDLE,
                      "LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE update.a3_copy; REJECTED/IDENTICAL; no active generation",
                      "err=%s reason=%s detail=%s state=%u a3=%u active=%u", lvmps_err_name(err),
                      lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)", st.state, st.a3_class,
                      st.candidate_rules_active);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N04", "A3 copy env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03a3ver")) {
            lv_digest oldv;
            m6cv_fill_digest(&oldv, 0xA0u);
            build_a3_initial(&nf, &oldv, &oldv); /* content identical */
            nf.obs[1].candidate_ref = "version:2.0"; /* only version metadata differs */
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 2u, &d);
            memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
            { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)nf.e.uops->status(nf.e.upd, &st, &ds); }
            m6cv_case("P03.N05", "A3 with only version-metadata difference is rejected as VERSION_ONLY (update.a3_version_only); REJECTED",
                      err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE && d.detail != NULL &&
                      strcmp(d.detail, "update.a3_version_only") == 0 && nf.ck.passed == 0u &&
                      st.state == (uint32_t)LV_UPDATE_REJECTED && st.a3_class == (uint32_t)LV_UPDATE_A3_VERSION_ONLY &&
                      st.candidate_rules_active == 0u,
                      "LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE update.a3_version_only; REJECTED/VERSION_ONLY",
                      "err=%s reason=%s detail=%s state=%u a3=%u", lvmps_err_name(err),
                      lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)", st.state, st.a3_class);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N05", "A3 version env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03a3und")) {
            lv_digest oldv, newv;
            m6cv_fill_digest(&oldv, 0xA0u);
            newv = nf.e.digs[0][1];
            build_a3_initial(&nf, &oldv, &newv);
            nf.obs[0].has_candidate_digest = 0u; /* content surface unverifiable */
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 2u, &d);
            m6cv_case("P03.N06", "A3 content surface without a verifiable candidate digest is rejected as UNDECIDABLE (update.a3_undecidable); A3 not passed",
                      err != LV_OK && d.detail != NULL && strcmp(d.detail, "update.a3_undecidable") == 0 &&
                      nf.ck.passed == 0u,
                      "non-OK; detail update.a3_undecidable; passed=0",
                      "err=%s detail=%s passed=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)", nf.ck.passed);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N06", "A3 undecidable env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03a3old")) {
            lv_digest oldv, newv;
            m6cv_fill_digest(&oldv, 0xA0u);
            newv = nf.e.digs[0][1];
            build_a3_initial(&nf, &oldv, &newv);
            nf.basis.old_product_verified = 0u;
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 2u, &d);
            m6cv_case("P03.N07", "A3 with old_product_verified=0 fails closed (not passed; rejected)",
                      err != LV_OK && nf.ck.passed == 0u,
                      "non-OK; passed=0", "err=%s detail=%s passed=%u", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)", nf.ck.passed);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N07", "A3 old-unverified env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03a3mis")) {
            lv_digest oldv, newv;
            m6cv_fill_digest(&oldv, 0xA0u);
            newv = nf.e.digs[0][1];
            build_a3_initial(&nf, &oldv, &newv);
            nf.basis.old_image_commit = "0000000000000000000000000000000000000000";
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 2u, &d);
            m6cv_case("P03.N08", "A3 basis whose old image commit does not match the active/retained old generation is rejected (update.a3_mismatch)",
                      err != LV_OK && d.detail != NULL && strcmp(d.detail, "update.a3_mismatch") == 0 &&
                      nf.ck.passed == 0u,
                      "non-OK; detail update.a3_mismatch; passed=0",
                      "err=%s detail=%s passed=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)", nf.ck.passed);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N08", "A3 mismatch env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03a3extra")) {
            /* content identical on declared surfaces; an UNDECLARED surface differs and must be ignored */
            lv_digest oldv, diffv;
            m6cv_fill_digest(&oldv, 0xA0u);
            m6cv_fill_digest(&diffv, 0x55u);
            build_a3_initial(&nf, &oldv, &oldv);
            nf.obs[2].struct_size = (uint32_t)sizeof(nf.obs[2]);
            nf.obs[2].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
            nf.obs[2].name = "undeclared_extra.so";
            nf.obs[2].candidate_ref = "artifact:new:extra";
            nf.obs[2].candidate_digest = diffv;
            nf.obs[2].has_candidate_digest = 1u;
            memset(&d, 0, sizeof(d));
            err = do_a3(&nf, 3u, &d);
            m6cv_case("P03.N09", "an undeclared candidate observation surface with a different digest cannot establish substantive difference: still IDENTICAL (update.a3_copy)",
                      err == LV_E_OUT_OF_SCOPE && d.detail != NULL && strcmp(d.detail, "update.a3_copy") == 0 &&
                      nf.ck.passed == 0u,
                      "rejected update.a3_copy despite extra undeclared observation",
                      "err=%s detail=%s passed=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)", nf.ck.passed);
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N09", "A3 extra-observation env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }

    /* N10: commit before A3 passes is refused */
    {
        static m6cv_flow nf;
        if (flow_pass_through_a2(&nf, "p03early")) {
            lv_update_commit_request early;
            lv_update_commit_result eres;
            memset(&early, 0, sizeof(early));
            memset(&eres, 0, sizeof(eres));
            early.struct_size = (uint32_t)sizeof(early);
            early.gov = nf.gov;
            early.attempt_id = nf.att.attempt_id;
            early.expected_old_generation = 0u;
            early.expected_old_rule_generation = 1u;
            early.expected_old_kernel_auth_ref = nf.e.rules.kernel_auth_ref;
            early.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
            ev(&early.decision_evidence, UINT64_C(0x5A5E));
            memset(&d, 0, sizeof(d));
            err = nf.e.uops->commit(nf.e.upd, &early, &eres, &d);
            m6cv_case("P03.N10", "commit before A3 has passed is refused; no generation published",
                      err != LV_OK && nf.e.uops->get_active_generation(nf.e.upd, &active, &d) == LV_E_STALE_HANDLE &&
                      nf.att.candidate_rules_active == 0u,
                      "non-OK; no active generation", "err=%s detail=%s", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)");
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N10", "early-commit env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }

    /* ===== N16..N19: legacy / incomplete A1 requests (M10 C4/D-7) =====
     * A1 is REAL candidate execution (API v2). A legacy request without an
     * execution context is NOT a pass: fail closed, no launch, no commit, old
     * generation retained (or initial root still the only authority). */
    /* N16: legacy 56-byte request struct_size (stops before the exec field) */
    {
        static m6cv_flow nf;
        if (flow_ready_a0(&nf, "p03a1legacy_size")) {
            lv_update_a1_request lr;
            lv_update_a1_exec_context lctx;
            int lc0 = g_a1_launch_calls, sc0 = g_a1_stop_calls;
            lv_update_generation ag;
            memset(&lr, 0, sizeof(lr));
            lr.struct_size = (uint32_t)offsetof(lv_update_a1_request, exec);
            lr.attempt_id = nf.att.attempt_id;
            lr.budget_steps = 4096u; lr.budget_bytes = 65536u; lr.budget_depth = 8u;
            lr.staging_path = nf.e.staging_dir;
            a1_ctx_for(&nf, &lctx);
            lr.exec = &lctx; /* bytes beyond legacy struct_size must not be trusted */
            memset(&nf.ck, 0, sizeof(nf.ck)); nf.ck.struct_size = (uint32_t)sizeof(nf.ck);
            memset(&d, 0, sizeof(d));
            err = nf.e.uops->check_a1(nf.e.upd, &lr, &nf.ck, &d);
            memset(&ag, 0, sizeof(ag));
            {
                lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
                eg = nf.e.uops->get_active_generation(nf.e.upd, &ag, &ds);
                m6cv_case("P03.N16", "legacy A1 request (struct_size stops before exec; legacy layout) fails closed: NOT_READY/UNJUDGED/update.a1, a1_state=NOT_STARTED, passed=0, no launch/stop, candidate not active (no generation published; initial root retained)",
                          err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                          d.detail != NULL && strcmp(d.detail, "update.a1") == 0 && nf.ck.passed == 0u &&
                          nf.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED && nf.ck.a1_started == 0u &&
                          (nf.ck.checks_passed & LV_BOOT_CHECK_A1) == 0u && nf.ck.candidate_rules_active == 0u &&
                          g_a1_launch_calls == lc0 && g_a1_stop_calls == sc0 && eg == LV_E_STALE_HANDLE,
                          "LV_E_NOT_READY / LV_REASON_NOT_READY (lead L0-M10-01) / update.a1; a1_state NOT_STARTED; a1_started=0; passed=0; no launch/stop; candidate_rules_active=0; no active generation",
                          "err=%s reason=%s detail=%s passed=%u a1_state=%u started=%u launches=%d->%d active=%s",
                          lvmps_err_name(err), lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)",
                          nf.ck.passed, nf.ck.a1_state, nf.ck.a1_started, lc0, g_a1_launch_calls,
                          lvmps_err_name(eg));
            }
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N16", "legacy A1 (size) env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    /* N17: current struct_size but exec == NULL */
    {
        static m6cv_flow nf;
        if (flow_ready_a0(&nf, "p03a1legacy_null")) {
            lv_update_a1_request lr;
            int lc0 = g_a1_launch_calls, sc0 = g_a1_stop_calls;
            lv_update_generation ag;
            memset(&lr, 0, sizeof(lr));
            lr.struct_size = (uint32_t)sizeof(lr);
            lr.attempt_id = nf.att.attempt_id;
            lr.budget_steps = 4096u; lr.budget_bytes = 65536u; lr.budget_depth = 8u;
            lr.staging_path = nf.e.staging_dir;
            lr.exec = NULL;
            memset(&nf.ck, 0, sizeof(nf.ck)); nf.ck.struct_size = (uint32_t)sizeof(nf.ck);
            memset(&d, 0, sizeof(d));
            err = nf.e.uops->check_a1(nf.e.upd, &lr, &nf.ck, &d);
            memset(&ag, 0, sizeof(ag));
            {
                lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
                eg = nf.e.uops->get_active_generation(nf.e.upd, &ag, &ds);
                m6cv_case("P03.N17", "A1 request with current struct_size but exec == NULL fails closed: NOT_READY/UNJUDGED/update.a1, a1_state=NOT_STARTED, passed=0, no launch/stop, candidate not active",
                          err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                          d.detail != NULL && strcmp(d.detail, "update.a1") == 0 && nf.ck.passed == 0u &&
                          nf.ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_NOT_STARTED && nf.ck.a1_started == 0u &&
                          (nf.ck.checks_passed & LV_BOOT_CHECK_A1) == 0u && nf.ck.candidate_rules_active == 0u &&
                          g_a1_launch_calls == lc0 && g_a1_stop_calls == sc0 && eg == LV_E_STALE_HANDLE,
                          "LV_E_NOT_READY + closed-set NOT_READY/UNDECIDABLE reason (header names LV_REASON_UNJUDGED which is not in common.h closed set) update.a1; a1_state NOT_STARTED; a1_started=0; passed=0; no launch/stop; no active generation",
                          "err=%s reason=%s detail=%s passed=%u a1_state=%u started=%u launches=%d->%d active=%s",
                          lvmps_err_name(err), lvmps_reason_name(d.reason), d.detail ? d.detail : "(null)",
                          nf.ck.passed, nf.ck.a1_state, nf.ck.a1_started, lc0, g_a1_launch_calls,
                          lvmps_err_name(eg));
            }
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N17", "legacy A1 (exec NULL) env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    /* N18: exec context with legacy struct_size (stops before evidence/reserved) */
    {
        static m6cv_flow nf;
        if (flow_ready_a0(&nf, "p03a1legacy_ctx")) {
            lv_update_a1_request lr;
            lv_update_a1_exec_context lctx;
            int lc0 = g_a1_launch_calls, sc0 = g_a1_stop_calls;
            lv_update_generation ag;
            memset(&lr, 0, sizeof(lr));
            lr.struct_size = (uint32_t)sizeof(lr);
            lr.attempt_id = nf.att.attempt_id;
            lr.budget_steps = 4096u; lr.budget_bytes = 65536u; lr.budget_depth = 8u;
            lr.staging_path = nf.e.staging_dir;
            a1_ctx_for(&nf, &lctx);
            lctx.struct_size = (uint32_t)offsetof(lv_update_a1_exec_context, evidence); /* legacy context layout */
            lr.exec = &lctx;
            memset(&nf.ck, 0, sizeof(nf.ck)); nf.ck.struct_size = (uint32_t)sizeof(nf.ck);
            memset(&d, 0, sizeof(d));
            err = nf.e.uops->check_a1(nf.e.upd, &lr, &nf.ck, &d);
            memset(&ag, 0, sizeof(ag));
            {
                lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
                eg = nf.e.uops->get_active_generation(nf.e.upd, &ag, &ds);
                m6cv_case("P03.N18", "A1 with an execution context whose struct_size is a legacy layout fails closed: non-OK, passed=0, a1_started=0 / a1_state != PASSED, no launch, no generation published",
                          err != LV_OK && nf.ck.passed == 0u && nf.ck.a1_started == 0u &&
                          nf.ck.a1_state != (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
                          g_a1_launch_calls == lc0 && g_a1_stop_calls == sc0 &&
                          eg == LV_E_STALE_HANDLE, "non-OK; passed=0; a1_started=0; a1_state!=PASSED; no launch; no active generation",
                          "err=%s detail=%s passed=%u a1_state=%u started=%u launches=%d->%d active=%s",
                          lvmps_err_name(err), d.detail ? d.detail : "(null)", nf.ck.passed,
                          nf.ck.a1_state, nf.ck.a1_started, lc0, g_a1_launch_calls, lvmps_err_name(eg));
            }
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N18", "legacy A1 (ctx size) env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }
    /* N19: executor ops with a wrong/legacy api_version */
    {
        static m6cv_flow nf;
        if (flow_ready_a0(&nf, "p03a1legacy_ops_api")) {
            lv_update_a1_request lr;
            lv_update_a1_exec_context lctx;
            lv_update_a1_exec_ops badops;
            int lc0 = g_a1_launch_calls, sc0 = g_a1_stop_calls;
            lv_update_generation ag;
            memset(&lr, 0, sizeof(lr));
            lr.struct_size = (uint32_t)sizeof(lr);
            lr.attempt_id = nf.att.attempt_id;
            lr.budget_steps = 4096u; lr.budget_bytes = 65536u; lr.budget_depth = 8u;
            lr.staging_path = nf.e.staging_dir;
            a1_ctx_for(&nf, &lctx);
            badops = g_a1ops;
            badops.api_version = 0u; /* wrong/legacy executor API version */
            lctx.exec = &badops;
            lr.exec = &lctx;
            memset(&nf.ck, 0, sizeof(nf.ck)); nf.ck.struct_size = (uint32_t)sizeof(nf.ck);
            memset(&d, 0, sizeof(d));
            err = nf.e.uops->check_a1(nf.e.upd, &lr, &nf.ck, &d);
            memset(&ag, 0, sizeof(ag));
            {
                lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
                eg = nf.e.uops->get_active_generation(nf.e.upd, &ag, &ds);
                m6cv_case("P03.N19", "A1 with an executor ops table whose api_version is not LVMPS_UPDATE_A1_EXEC_API_VERSION fails closed: non-OK, passed=0, a1_started=0, no launch, no generation published",
                          err != LV_OK && nf.ck.passed == 0u && nf.ck.a1_started == 0u &&
                          nf.ck.a1_state != (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
                          g_a1_launch_calls == lc0 && g_a1_stop_calls == sc0 &&
                          eg == LV_E_STALE_HANDLE, "non-OK; passed=0; a1_started=0; no launch; no active generation",
                          "err=%s detail=%s passed=%u a1_started=%u launches=%d->%d active=%s",
                          lvmps_err_name(err), d.detail ? d.detail : "(null)", nf.ck.passed,
                          nf.ck.a1_started, lc0, g_a1_launch_calls, lvmps_err_name(eg));
            }
            m6cv_ud_fini(&nf.e);
        } else { m6cv_block("P03.N19", "legacy A1 (exec ops api) env", "setup failed"); m6cv_ud_fini(&nf.e); }
    }

    /* N11..N15: compatibility matrix (fresh env each) */
    {
        static m6cv_flow nf;
        if (flow_init(&nf, "p03cmech") && flow_stage(&nf, &d) == LV_OK) {
            uint64_t bogus_mech = UINT64_C(1) << 40;
            nf.decl.required_mechanisms_mask |= bogus_mech;
            memset(&d, 0, sizeof(d));
            err = do_compat(&nf);
            m6cv_case("P03.N11", "compat: target requires an unsupported fixed-point mechanism -> INCOMPATIBLE (update.compat_mechanism), version proximity cannot rescue",
                      err != LV_OK && nf.cres.compat == (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE &&
                      (nf.cres.failure_mask & (uint32_t)LV_UPDATE_COMPAT_FAIL_MECHANISM) != 0u &&
                      nf.cres.missing_mechanisms == bogus_mech && nf.diag.detail != NULL &&
                      strcmp(nf.diag.detail, "update.compat_mechanism") == 0,
                      "non-OK INCOMPATIBLE, FAIL_MECHANISM, missing_mechanisms==bogus, detail update.compat_mechanism",
                      "err=%s compat=%u mask=0x%x missing=0x%llx detail=%s", lvmps_err_name(err), nf.cres.compat,
                      nf.cres.failure_mask, (unsigned long long)nf.cres.missing_mechanisms,
                      nf.diag.detail ? nf.diag.detail : "(null)");
            m6cv_ud_fini(&nf.e);
        } else { if (nf.e.base[0] != 0) m6cv_ud_fini(&nf.e); m6cv_block("P03.N11", "compat mech env", "setup failed"); }
    }
    {
        static m6cv_flow nf;
        if (flow_init(&nf, "p03cabi") && flow_stage(&nf, &d) == LV_OK) {
            nf.decl.abi_major = LVMPS_ABI_MAJOR + 1u;
            memset(&d, 0, sizeof(d));
            err = do_compat(&nf);
            m6cv_case("P03.N12", "compat: target ABI major mismatch -> INCOMPATIBLE (update.compat_abi), not decided by version numbers",
                      err != LV_OK && nf.cres.compat == (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE &&
                      (nf.cres.failure_mask & (uint32_t)LV_UPDATE_COMPAT_FAIL_ABI) != 0u &&
                      nf.diag.detail != NULL && strcmp(nf.diag.detail, "update.compat_abi") == 0,
                      "INCOMPATIBLE, FAIL_ABI, detail update.compat_abi",
                      "err=%s compat=%u mask=0x%x detail=%s", lvmps_err_name(err), nf.cres.compat,
                      nf.cres.failure_mask, nf.diag.detail ? nf.diag.detail : "(null)");
            m6cv_ud_fini(&nf.e);
        } else { if (nf.e.base[0] != 0) m6cv_ud_fini(&nf.e); m6cv_block("P03.N12", "compat abi env", "setup failed"); }
    }
    {
        static m6cv_flow nf;
        if (flow_init(&nf, "p03ccod") && flow_stage(&nf, &d) == LV_OK) {
            nf.decl.codec_version = LVMPS_CODEC_VERSION + 1u;
            memset(&d, 0, sizeof(d));
            err = do_compat(&nf);
            m6cv_case("P03.N13", "compat: target codec version mismatch -> INCOMPATIBLE (update.compat_codec)",
                      err != LV_OK && nf.cres.compat == (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE &&
                      (nf.cres.failure_mask & (uint32_t)LV_UPDATE_COMPAT_FAIL_CODEC) != 0u &&
                      nf.diag.detail != NULL && strcmp(nf.diag.detail, "update.compat_codec") == 0,
                      "INCOMPATIBLE, FAIL_CODEC, detail update.compat_codec",
                      "err=%s compat=%u mask=0x%x detail=%s", lvmps_err_name(err), nf.cres.compat,
                      nf.cres.failure_mask, nf.diag.detail ? nf.diag.detail : "(null)");
            m6cv_ud_fini(&nf.e);
        } else { if (nf.e.base[0] != 0) m6cv_ud_fini(&nf.e); m6cv_block("P03.N13", "compat codec env", "setup failed"); }
    }
    {
        static m6cv_flow nf;
        if (flow_init(&nf, "p03ccap") && flow_stage(&nf, &d) == LV_OK) {
            uint64_t want[1] = { UINT64_C(0xC0FFEE) };
            uint64_t have[1] = { UINT64_C(0xBEEF) };
            nf.decl.required_capabilities = want;
            nf.decl.capability_count = 1u;
            nf.cur.supported_capabilities = have;
            nf.cur.capability_count = 1u;
            memset(&d, 0, sizeof(d));
            err = do_compat(&nf);
            m6cv_case("P03.N14", "compat: target requires a capability the current bottom does not support -> INCOMPATIBLE (update.compat_capability)",
                      err != LV_OK && nf.cres.compat == (uint32_t)LV_UPDATE_COMPAT_INCOMPATIBLE &&
                      (nf.cres.failure_mask & (uint32_t)LV_UPDATE_COMPAT_FAIL_CAPABILITY) != 0u &&
                      nf.cres.missing_capabilities == 1u && nf.diag.detail != NULL &&
                      strcmp(nf.diag.detail, "update.compat_capability") == 0,
                      "INCOMPATIBLE, FAIL_CAPABILITY, missing_capabilities=1, detail update.compat_capability",
                      "err=%s compat=%u mask=0x%x missing=%u detail=%s", lvmps_err_name(err), nf.cres.compat,
                      nf.cres.failure_mask, nf.cres.missing_capabilities, nf.diag.detail ? nf.diag.detail : "(null)");
            m6cv_ud_fini(&nf.e);
        } else { if (nf.e.base[0] != 0) m6cv_ud_fini(&nf.e); m6cv_block("P03.N14", "compat cap env", "setup failed"); }
    }
    {
        static m6cv_flow nf;
        if (flow_init(&nf, "p03cmig") && flow_stage(&nf, &d) == LV_OK) {
            nf.decl.codec_version = LVMPS_CODEC_VERSION + 1u;
            nf.decl.migration_plan_ref = "migration:plan:v1";
            memset(&d, 0, sizeof(d));
            err = do_compat(&nf);
            {
                lv_update_generation ag;
                memset(&ag, 0, sizeof(ag));
                m6cv_case("P03.N15", "compat: incompatible actual dependency with an explicit migration plan -> LV_OK + MIGRATION_REQUIRED (not auto-executed, no generation)",
                          err == LV_OK && nf.cres.compat == (uint32_t)LV_UPDATE_COMPAT_MIGRATION_REQUIRED &&
                          nf.cres.migration_plan_ref != NULL &&
                          strcmp(nf.cres.migration_plan_ref, "migration:plan:v1") == 0 &&
                          nf.e.uops->get_active_generation(nf.e.upd, &ag, &d) == LV_E_STALE_HANDLE,
                          "LV_OK MIGRATION_REQUIRED, migration_plan_ref echoed, no active generation",
                          "err=%s compat=%u plan=%s", lvmps_err_name(err), nf.cres.compat,
                          nf.cres.migration_plan_ref ? nf.cres.migration_plan_ref : "(null)");
            }
            m6cv_ud_fini(&nf.e);
        } else { if (nf.e.base[0] != 0) m6cv_ud_fini(&nf.e); m6cv_block("P03.N15", "compat migration env", "setup failed"); }
    }

    return m6cv_finish();
}
