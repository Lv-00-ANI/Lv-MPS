/* Shared fixture for M10 WP-15 A1 real-candidate-execution tests.
 * Real arena/CellCore/handles/gate/fault log/kernel loader/artifact provider/
 * store/git plus the real in-process A1 executor adapter. No stubs. */
#ifndef LVMPS_TEST_M10_A1_UTIL_H
#define LVMPS_TEST_M10_A1_UTIL_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "unit/m6c_update_test_util.h"
#include "internal/update/update_a1_exec.h"
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include "internal/store/store_hash.h"

#define M10A1_ENTRY_ARTIFACT "kplug_meta_loader.so"

typedef struct m10a1_env {
    m6cu_env u;
    lv_fault_log *faults;
    lv_handle_table *handles;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_update_a1_inproc_exec *iex;
    lv_update_a1_exec_ops iops;
    char entry_path[640];
    char entry_digest_note[96];
    lv_program_image img;
    lv_initial_material_entry entries[8];
    lv_initial_plan plan;
    lv_deployment_record dep;
    lv_update_rule_ref nr;
    lv_update_candidate cand;
    lv_update_governance gov;
    lv_update_attempt att;
    lv_isolation_applied si;
    lv_update_a1_exec_context ex;
    lv_update_a1_request a1r;
    lv_update_check_result ck;
    lv_update_product_item pitems[3];
    lv_update_product prod;
    lv_update_a3_basis basis;
    lv_update_a3_surface surf[2];
    lv_update_a3_observation obs[2];
    lv_update_a2_item_result ires[3];
    uint32_t icount;
    lv_update_a2_request a2r;
    lv_update_a3_request a3r;
    lv_update_commit_request cmr;
    lv_update_commit_result cmres;
    lv_update_compat_decl decl;
    lv_update_current_bottom cur;
    lv_update_compat_result cres;
} m10a1_env;

static inline const char *m10a1_fixture_dir(void)
{
    const char *d = getenv("LVMPS_V111_FIXTURE_DIR");
    if (d != NULL && d[0] != 0) return d;
    return LVMPS_V111_FIXTURE_DIR;
}

static inline int m10a1_read_file(const char *path, unsigned char **out, size_t *out_len)
{
    FILE *f; long n; unsigned char *buf;
    *out = NULL; *out_len = 0u;
    f = fopen(path, "rb");
    if (f == NULL) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { (void)fclose(f); return 0; }
    n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { (void)fclose(f); return 0; }
    buf = (unsigned char *)malloc((size_t)n);
    if (buf == NULL) { (void)fclose(f); return 0; }
    if (fread(buf, 1u, (size_t)n, f) != (size_t)n) { free(buf); (void)fclose(f); return 0; }
    (void)fclose(f);
    *out = buf; *out_len = (size_t)n;
    return 1;
}

static inline int m10a1_copy_file(const char *src, const char *dst)
{
    unsigned char *buf = NULL; size_t len = 0u; FILE *f;
    if (!m10a1_read_file(src, &buf, &len)) return 0;
    f = fopen(dst, "wb");
    if (f == NULL) { free(buf); return 0; }
    if (fwrite(buf, 1u, len, f) != len) { (void)fclose(f); free(buf); return 0; }
    (void)fclose(f); free(buf);
    return 1;
}

/* Stage real candidate artifact bytes (copied from .so fixtures) into the
 * candidate staging dir and register their real digests with the artifact
 * provider. The candidate entry artifact may use a chosen fixture. */
static inline int m10a1_prepare_artifacts(m10a1_env *e, const char *entry_fixture)
{
    uint32_t i; lv_diag d;
    for (i = 0u; i < M6CU_ART_COUNT; ++i) {
        const char *src_name = (i == 0u) ? entry_fixture : "loader_ok.so";
        char src[900], dst[640]; lv_artifact_put put; lv_artifact_record rec;
        unsigned char *buf = NULL; size_t len = 0u; uint8_t dg[32];
        snprintf(src, sizeof(src), "%s/%s", m10a1_fixture_dir(), src_name);
        snprintf(dst, sizeof(dst), "%s/%s", e->u.staging_dir, m6cu_art_names[i]);
        if (!m10a1_read_file(src, &buf, &len)) { fprintf(stderr, "missing fixture %s\n", src); return 0; }
        lvmps_sha256(buf, len, dg);
        memset(&e->u.arts[0][i], 0, sizeof(e->u.arts[0][i]));
        e->u.arts[0][i].name = m6cu_art_names[i];
        e->u.arts[0][i].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(e->u.arts[0][i].digest.bytes, dg, 32u);
        memcpy(e->u.digs[0][i].bytes, dg, 32u);
        e->u.digs[0][i].algorithm = LVMPS_DIGEST_SHA256;
        { FILE *f = fopen(dst, "wb"); if (f == NULL) { free(buf); return 0; }
          if (fwrite(buf, 1u, len, f) != len) { (void)fclose(f); free(buf); return 0; }
          (void)fclose(f); }
        memset(&put, 0, sizeof(put)); memset(&rec, 0, sizeof(rec));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = (uint32_t)LV_ARTIFACT_ZONE_DEV_LOCAL;
        put.kind = (uint32_t)LV_ARTIFACT_KIND_BINARY;
        put.name = m6cu_art_names[i];
        put.data.ptr = buf; put.data.len = len;
        put.required_durability = (uint32_t)LV_AT0_CONTEXT;
        lvmps_diag_clear(&d);
        if (e->u.aops->put(e->u.aops->ctx, &put, &rec, &d) != LV_OK) {
            fprintf(stderr, "artifact put %s failed: %s\n", m6cu_art_names[i],
                    d.detail != NULL ? d.detail : "?");
            free(buf); return 0;
        }
        if (memcmp(rec.digest.bytes, dg, 32u) != 0) { free(buf); return 0; }
        free(buf);
    }
    e->u.have_arts[0] = 1; e->u.have_arts[1] = 0;
    return 1;
}

static inline int m10a1_env_init(m10a1_env *e, const char *tag)
{
    lv_fault_log_config fc; lv_handle_config hc; lv_gate_config gc;
    lv_plugin_loader_config lc; lv_diag d;
    memset(e, 0, sizeof(*e));
    if (!m6cu_env_init(&e->u, tag)) return 0;
    memset(&fc, 0, sizeof(fc)); fc.capacity = 64u; fc.reserved = 8u;
    if (lvmps_fault_log_create(e->u.arena, &fc, &e->faults) != LV_OK) { fprintf(stderr, "fault log create failed\n"); return 0; }
    memset(&hc, 0, sizeof(hc)); hc.issuance_domain = 1u; hc.boot_generation = lvmps_boot_generation();
    hc.pool_epoch = 1u; hc.capacity = 32u;
    if (lvmps_handle_table_create(e->u.arena, &hc, &e->handles) != LV_OK) { fprintf(stderr, "handle table create failed\n"); return 0; }
    memset(&gc, 0, sizeof(gc)); gc.arena = e->u.arena; gc.handles = e->handles; gc.cells = e->u.cells;
    gc.faults = e->faults; gc.issuance_domain = 1u; gc.max_hooks = 8u; gc.max_tickets = 16u;
    gc.required_hook_kinds = 0u; gc.flags = 0u; gc.fault_observer = NULL;
    if (lvmps_gate_create(&gc, &e->gate) != LV_OK) { fprintf(stderr, "gate create failed\n"); return 0; }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    e->mech.capability_mask = LV_MECH_CLOCK_MONO; e->mech.clock_mono = lvmps_clock_mono;
    memset(&lc, 0, sizeof(lc)); lc.arena = e->u.arena; lc.cells = e->u.cells; lc.handles = e->handles;
    lc.gate = e->gate; lc.faults = e->faults; lc.judge = NULL; lc.mechanisms = &e->mech;
    lc.issuance_domain = 1u; lc.max_plugins = 8u; lc.flags = 0u;
    if (lvmps_plugin_loader_create(&lc, &e->loader) != LV_OK) { fprintf(stderr, "loader create failed\n"); return 0; }
    if (lvmps_update_a1_inproc_exec_create(&e->iex, &d) != LV_OK) { m6cu_fail("inproc exec create", &d); return 0; }
    lvmps_update_a1_inproc_exec_ops(e->iex, &e->iops);
    snprintf(e->entry_path, sizeof(e->entry_path), "%s/%s", e->u.staging_dir, M10A1_ENTRY_ARTIFACT);
    return 1;
}

static inline void m10a1_fill_context(m10a1_env *e);
static inline void m10a1_make_candidate(m10a1_env *e, uint32_t ver, const char *deploy_id);
static inline int m10a1_stage_compat_a0(m10a1_env *e);

/* Full fresh environment: real staging artifacts for entry_fixture, open update
 * service, build candidate 1, run stage + compat + A0 (leaves attempt ready for
 * A1). Returns 1 on success. */
static inline int m10a1_env_ready(m10a1_env *e, const char *tag, const char *entry_fixture)
{
    if (!m10a1_env_init(e, tag)) return 0;
    if (!m10a1_prepare_artifacts(e, entry_fixture)) return 0;
    if (!m6cu_open_update(&e->u)) return 0;
    m10a1_fill_context(e);
    m10a1_make_candidate(e, 0u, "deploy-a1");
    if (!m10a1_stage_compat_a0(e)) return 0;
    return 1;
}

static inline void m10a1_env_fini(m10a1_env *e)
{
    lv_diag d; lvmps_diag_clear(&d);
    if (e->iex != NULL) { (void)lvmps_update_a1_inproc_exec_destroy(e->iex, &d); e->iex = NULL; }
    m6cu_env_fini(&e->u);
}

static inline void m10a1_fill_isolation(m10a1_env *e)
{
    memset(&e->si, 0, sizeof(e->si));
    e->si.struct_size = (uint32_t)sizeof(e->si);
    e->si.flags = LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    e->si.form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    e->si.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    e->si.observed_only = 0u;
    e->si.no_new_privs_enforced = 0u;
}

static inline void m10a1_fill_context(m10a1_env *e)
{
    m10a1_fill_isolation(e);
    memset(&e->ex, 0, sizeof(e->ex));
    e->ex.struct_size = (uint32_t)sizeof(e->ex);
    e->ex.loader = e->loader; e->ex.cells = e->u.cells; e->ex.handles = e->handles;
    e->ex.gate = e->gate; e->ex.faults = e->faults; e->ex.exec = &e->iops;
    e->ex.staging_isolation = &e->si;
    e->ex.candidate_entry_artifact = M10A1_ENTRY_ARTIFACT;
    e->ex.candidate_entry_path = e->entry_path;
    e->ex.candidate_entry_symbol = NULL;
    e->ex.max_candidate_plugins = 2u;
    e->ex.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    e->ex.evidence.version = 1u; e->ex.evidence.digest = UINT64_C(0xA1A1);
}

/* Build candidate 1 (image commit 222..., new rules gen 2). version is 0 or 1
 * selecting real artifact set / image commit (1 -> commit 333...). */
static inline void m10a1_make_candidate(m10a1_env *e, uint32_t ver, const char *deploy_id)
{
    const char *commit = ver == 0u ? M6CU_NEW_IMAGE_COMMIT : M6CU_IMAGE_COMMIT_3;
    uint64_t rule_gen = ver == 0u ? 2u : 3u;
    if (ver == 1u && !e->u.have_arts[1]) {
        memcpy(e->u.arts[1], e->u.arts[0], sizeof(e->u.arts[0]));
        memcpy(e->u.digs[1], e->u.digs[0], sizeof(e->u.digs[0]));
        e->u.have_arts[1] = 1;
    }
    m6cu_make_image(&e->u, &e->img, ver, commit);
    m6cu_make_plan(&e->u, &e->plan, e->entries, ver);
    m6cu_make_deployment(&e->u, &e->dep, &e->img, ver, deploy_id);
    m6cu_make_rules(&e->u, &e->nr, rule_gen, commit,
                    ver == 0u ? "rules:gen2" : "rules:gen3",
                    ver == 0u ? UINT64_C(0x2222222222222222) : UINT64_C(0x3333333333333333),
                    ver == 0u ? UINT64_C(0xDDDDDDDDDDDDDDDD) : UINT64_C(0x4444444444444444),
                    ver == 0u ? UINT64_C(0xEEEEEEEEEEEEEEEE) : UINT64_C(0x5555555555555555));
    m6cu_make_candidate(&e->cand, &e->img, &e->plan, &e->nr, &e->dep, e->u.staging_dir,
                        ver == 0u ? LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP : 0u);
    m6cu_make_gov(&e->u, &e->gov);
}

static inline void m10a1_fill_a1_request(m10a1_env *e, uint64_t steps, uint64_t bytes, uint64_t depth)
{
    memset(&e->a1r, 0, sizeof(e->a1r));
    e->a1r.struct_size = (uint32_t)sizeof(e->a1r);
    e->a1r.attempt_id = e->att.attempt_id;
    e->a1r.budget_steps = steps; e->a1r.budget_bytes = bytes; e->a1r.budget_depth = depth;
    e->a1r.staging_path = e->u.staging_dir;
    e->a1r.exec = &e->ex;
}

static inline int m10a1_stage_compat_a0(m10a1_env *e)
{
    const lv_update_ops *ops = lvmps_update_service_ops_v1(); lv_diag d; lv_err err;
    lv_update_stage_request sr; lv_update_compat_request cr; lv_update_a0_request a0r;
    lvmps_diag_clear(&d);
    memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr); sr.gov = e->gov; sr.candidate = &e->cand;
    err = ops->stage(e->u.upd, &sr, &e->att, &d);
    if (err != LV_OK) return m6cu_fail("stage", &d);
    m6cu_make_compat_requests(&e->decl, &e->cur);
    memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr); cr.attempt_id = e->att.attempt_id;
    cr.decl = &e->decl; cr.current = &e->cur; cr.source_version = "1.0"; cr.target_version = "2.0";
    lvmps_diag_clear(&d);
    err = ops->check_compat(e->u.upd, &cr, &e->cres, &d);
    if (err != LV_OK || e->cres.compat != (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) return m6cu_fail("compat", &d);
    memset(&a0r, 0, sizeof(a0r)); a0r.struct_size = (uint32_t)sizeof(a0r);
    a0r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS; a0r.attempt_id = e->att.attempt_id;
    a0r.staging_isolation = &e->si;
    a0r.required_mechanisms_mask = LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO;
    lvmps_diag_clear(&d);
    err = ops->check_a0(e->u.upd, &a0r, &e->ck, &d);
    if (err != LV_OK || e->ck.passed != 1u) return m6cu_fail("A0", &d);
    return 1;
}

static inline int m10a1_run_a1(m10a1_env *e, uint64_t steps, uint64_t bytes, uint64_t depth, lv_diag *d)
{
    m10a1_fill_a1_request(e, steps, bytes, depth);
    lvmps_diag_clear(d);
    return (int)lvmps_update_service_ops_v1()->check_a1(e->u.upd, &e->a1r, &e->ck, d);
}

static inline void m10a1_prepare_a2_a3(m10a1_env *e, uint32_t ver)
{
    uint32_t i; lv_digest oldsurf, newsurf;
    m6cu_make_product(&e->u, &e->prod, &e->img, ver, e->pitems);
    for (i = 0u; i < 2u; ++i) { memset(&e->surf[i], 0, sizeof(e->surf[i])); memset(&e->obs[i], 0, sizeof(e->obs[i])); }
    e->surf[0].struct_size = (uint32_t)sizeof(e->surf[0]);
    e->surf[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    e->surf[0].name = "kplug_kernel_auth.so";
    e->surf[0].old_ref = "artifact:old:kernel_auth";
    m6cu_fill_digest(&e->surf[0].old_digest, 0xA0u); e->surf[0].has_old_digest = 1u;
    e->surf[1].struct_size = (uint32_t)sizeof(e->surf[1]);
    e->surf[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    e->surf[1].version_metadata = 1u; e->surf[1].name = "version";
    e->surf[1].old_ref = "version:1.0";
    e->obs[0].struct_size = (uint32_t)sizeof(e->obs[0]);
    e->obs[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    e->obs[0].name = "kplug_kernel_auth.so";
    e->obs[0].candidate_ref = "artifact:new:kernel_auth";
    e->obs[0].candidate_digest = e->u.digs[ver][1]; e->obs[0].has_candidate_digest = 1u;
    e->obs[1].struct_size = (uint32_t)sizeof(e->obs[1]);
    e->obs[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    e->obs[1].name = "version"; e->obs[1].candidate_ref = "version:1.0";
    (void)oldsurf; (void)newsurf;
    memset(&e->basis, 0, sizeof(e->basis));
    e->basis.struct_size = (uint32_t)sizeof(e->basis);
    e->basis.old_generation = 0u; e->basis.old_image_commit = M6CU_OLD_IMAGE_COMMIT;
    e->basis.old_declaration_ref = "declaration:old";
    e->basis.old_declaration_digest = UINT64_C(0x123);
    e->basis.old_product_verified = 1u;
    e->basis.surfaces = e->surf; e->basis.surface_count = 2u;
    memset(&e->a2r, 0, sizeof(e->a2r)); e->a2r.struct_size = (uint32_t)sizeof(e->a2r);
    e->a2r.attempt_id = e->att.attempt_id; e->a2r.contract = &e->u.contract; e->a2r.product = &e->prod;
    e->a2r.out_items = e->ires; e->a2r.out_item_cap = 3u; e->a2r.out_item_count = &e->icount;
    memset(&e->a3r, 0, sizeof(e->a3r)); e->a3r.struct_size = (uint32_t)sizeof(e->a3r);
    e->a3r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT; e->a3r.attempt_id = e->att.attempt_id;
    e->a3r.basis = &e->basis; e->a3r.product = &e->prod;
    e->a3r.candidate_surfaces = e->obs; e->a3r.candidate_surface_count = 2u;
}

static inline int m10a1_check_a2_a3(m10a1_env *e)
{
    const lv_update_ops *ops = lvmps_update_service_ops_v1(); lv_diag d; lv_err err;
    m10a1_prepare_a2_a3(e, 0u);
    lvmps_diag_clear(&d);
    err = ops->check_a2(e->u.upd, &e->a2r, &e->ck, &d);
    if (err != LV_OK || e->ck.passed != 1u) return m6cu_fail("A2", &d);
    lvmps_diag_clear(&d);
    err = ops->check_a3(e->u.upd, &e->a3r, &e->ck, &d);
    if (err != LV_OK || e->ck.passed != 1u) return m6cu_fail("A3", &d);
    return 1;
}

static inline void m10a1_fill_commit_request(m10a1_env *e, uint64_t old_gen,
                                             uint64_t old_rule_gen, uint64_t old_auth_ref)
{
    memset(&e->cmr, 0, sizeof(e->cmr));
    e->cmr.struct_size = (uint32_t)sizeof(e->cmr);
    e->cmr.gov = e->gov; e->cmr.attempt_id = e->att.attempt_id;
    e->cmr.expected_old_generation = old_gen;
    e->cmr.expected_old_rule_generation = old_rule_gen;
    e->cmr.expected_old_kernel_auth_ref = old_auth_ref;
    e->cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e->cmr.decision_evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    e->cmr.decision_evidence.version = 1u; e->cmr.decision_evidence.digest = UINT64_C(0x5A5A);
    memset(&e->cmres, 0, sizeof(e->cmres)); e->cmres.struct_size = (uint32_t)sizeof(e->cmres);
}

#endif /* LVMPS_TEST_M10_A1_UTIL_H */
