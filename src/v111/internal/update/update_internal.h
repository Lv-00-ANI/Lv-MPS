/* lv-MPS v1.11 internal update helpers (NOT public ABI).
 *
 * Shared by the kplug.boot_update implementation (src/v111/kernel/update/)
 * and the kernel wrapper (src/v111/plugins/initial/kplug_boot_update.c).
 * Never included from a public header or user plugin ABI.
 */
#ifndef LVMPS_INTERNAL_UPDATE_H
#define LVMPS_INTERNAL_UPDATE_H

#include <lvmps/common.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/update.h>

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_UPDATE_COMPONENT "kplug.boot_update"
#define LVMPS_UPDATE_COMPONENT_VERSION 1u
#define LVMPS_UPDATE_RECORD_MAGIC "LVMPS-UP"
#define LVMPS_UPDATE_STATE_MAGIC "LVMPS-US"
#define LVMPS_UPDATE_RECORD_KIND_ATTEMPT 1u
#define LVMPS_UPDATE_RECORD_KIND_GENERATION 2u
#define LVMPS_UPDATE_STATE_PATH "update/state.rec"
#define LVMPS_UPDATE_NS "update"
#define LVMPS_UPDATE_ATTEMPT_NS "attempts"
#define LVMPS_UPDATE_GEN_NS "generations"

/* Fixed maximum size of one persisted attempt/generation record. */
#define LVMPS_UPDATE_RECORD_MAX_BYTES (1024u * 1024u)
#define LVMPS_UPDATE_STATE_MAX_BYTES (1024u * 1024u)

/* Supported fixed-point mechanism mask used by A0 (arena, handles, gate
 * admit/finish, fault emit, mono/wall clock, judge). Unknown bits fail. */
#define LVMPS_UPDATE_SUPPORTED_MECHANISMS (0x0FFull)

typedef struct upd_evidence_item {
    uint32_t criterion; /* LV_BOOT_CHECK_* or 0 */
    uint32_t ok;        /* 1 pass, 0 fail, 2 informational */
    char *name;
    char *ref;
    char *detail;
    lv_digest digest;
    uint32_t has_digest;
    uint8_t *ev_data;
    size_t ev_len;
    lv_evidence evidence;
} upd_evidence_item;

typedef struct upd_attempt {
    lv_update_attempt pub; /* all pointer fields point into owned fields */
    lv_update_rule_ref new_rules;
    lv_update_rule_ref old_rules;
    uint64_t old_rules_content_hash;
    uint64_t artifact_set_digest;
    uint32_t candidate_flags;
    char *s_old_image_commit;
    char *s_new_image_commit;
    char *s_staging_path;
    char *s_deployment_id;
    char *s_commit_ref;
    char *s_detail;
    char *s_old_rules_ref;
    char *s_new_rules_ref;
    char *s_environment;
    char *s_withdraw_reason;
    upd_evidence_item *items;
    uint32_t item_count;
    uint32_t item_cap;
    uint32_t persisted_rev; /* next store revision to write */
    uint32_t has_candidate; /* candidate image/plan/deployment snapshot loaded */
    uint32_t commit_store_done;
    lv_program_image cand_image;
    lv_initial_plan cand_plan;
    lv_deployment_record cand_deployment;
} upd_attempt;

typedef struct upd_gen {
    lv_update_generation pub; /* pointer fields point into owned fields */
    lv_update_rule_ref rules;
    char *s_image_commit;
    char *s_commit_ref;
    uint8_t *ev_data;
    size_t ev_len;
    lv_evidence evidence;
    uint32_t persisted_rev;
} upd_gen;

typedef struct upd_state_view {
    upd_gen *gens;
    uint32_t count;
    uint64_t active_generation;
    char *tip_commit; /* resolved branch tip, NULL when branch does not exist */
} upd_state_view;

struct lv_update {
    pthread_mutex_t lock;
    lv_update_config cfg; /* deep-owned config subset (strings/records copied) */
    lv_arena *arena;
    const lv_store_ops *store;
    lv_store *store_handle;
    const lv_artifact_ops *artifacts;
    const lv_retire_guard_ops *retire;
    char *kernel_repo_path;
    char *structure_repo_path;
    lv_trust_anchor operator_anchor;
    lv_update_rule_ref active_rules;
    lv_update_rule_ref active_a2_rules; /* unused; kept zero */
    lv_update_a2_contract active_a2;
    lv_binding_record active_kernel_auth;
    char kernel_ref[LVMPS_GIT_REF_MAX + 1u];
    upd_attempt *attempts;
    uint32_t attempt_count;
    uint32_t attempt_cap;
    uint64_t next_attempt_id;
    upd_gen *gens;
    uint32_t gen_count;
    uint32_t gen_cap;
    uint64_t active_generation;
    lv_update_evidence_item *ev_cache;
    uint32_t ev_cache_count;
};

/* ------------------------------------------------------------- diagnostics */
lv_err upd_diag_fail(lv_diag *diag, lv_err err, lv_reason reason,
                     const char *detail);
void upd_diag_ok(lv_diag *diag, const char *detail);
lv_reason upd_reason_for_err(lv_err err);

/* --------------------------------------------------------------- ownership */
char *upd_strdup(const char *s);
char *upd_strndup(const char *s, size_t n);
char *upd_ownf(const char *fmt, ...);
int upd_str_nonempty(const char *s);
int upd_str_bounded(const char *s, size_t max);

int upd_evidence_present(const lv_evidence *e);
int upd_evidence_shape_ok(const lv_evidence *e);

lv_err upd_rule_ref_copy(const lv_update_rule_ref *src, lv_update_rule_ref *dst);
void upd_rule_ref_free(lv_update_rule_ref *r);
lv_err upd_contract_copy(const lv_update_a2_contract *src,
                         lv_update_a2_contract *dst);
void upd_contract_free(lv_update_a2_contract *c);
lv_err upd_anchor_copy(const lv_trust_anchor *src, lv_trust_anchor *dst);
void upd_anchor_free(lv_trust_anchor *a);
lv_err upd_binding_copy(const lv_binding_record *src, lv_binding_record *dst);
void upd_binding_free(lv_binding_record *b);
lv_err upd_deployment_copy(const lv_deployment_record *src,
                           lv_deployment_record *dst);
void upd_deployment_free(lv_deployment_record *d);
lv_err upd_image_copy(const lv_program_image *src, lv_program_image *dst);
void upd_image_free(lv_program_image *im);
lv_err upd_plan_copy(const lv_initial_plan *src, lv_initial_plan *dst);
void upd_plan_free(lv_initial_plan *p);
void upd_attempt_free(upd_attempt *a);
void upd_gen_free(upd_gen *g);
void upd_gen_move(upd_gen *dst, upd_gen *src);
lv_err upd_gen_clone(const upd_gen *src, upd_gen *dst);
lv_err upd_attempt_clone_snapshot(const upd_attempt *src, upd_attempt *dst);
void upd_state_view_free(upd_state_view *v);

lv_err upd_evidence_copy(const lv_evidence *src, lv_evidence *dst);
void upd_evidence_free(lv_evidence *e);

/* --------------------------------------------------------------- evidence */
int upd_attempt_add_item(upd_attempt *a, uint32_t criterion, uint32_t ok,
                         const char *name, const char *ref,
                         const char *detail);
lv_err upd_attempt_persist(lv_update *u, upd_attempt *a, lv_diag *diag);
lv_err upd_gen_persist(lv_update *u, upd_gen *g, lv_diag *diag);

/* ---------------------------------------------------------------- codecs */
lv_err upd_a2_contract_hash(const lv_update_a2_contract *contract,
                            uint64_t *out_hash);
int upd_a2_contract_equal(const lv_update_a2_contract *a,
                          const lv_update_a2_contract *b);
lv_err upd_artifact_set_digest(const lv_program_image *image,
                               uint64_t *out_digest);
lv_err upd_attempt_encode(const upd_attempt *a, uint8_t **out, size_t *out_len);
lv_err upd_attempt_decode(const uint8_t *buf, size_t len, upd_attempt *out);
lv_err upd_gen_encode(const upd_gen *g, uint8_t **out, size_t *out_len);
lv_err upd_gen_decode(const uint8_t *buf, size_t len, upd_gen *out);
lv_err upd_state_encode(const upd_state_view *v, uint8_t **out,
                        size_t *out_len);
lv_err upd_state_decode(const uint8_t *buf, size_t len, upd_state_view *out);

/* ---------------------------------------------------------------- service */
lv_err upd_clock(lv_update *u, lv_mono_time *out);
void upd_attempt_sync_pub(upd_attempt *a);
void upd_gen_sync_pub(upd_gen *g);
upd_attempt *upd_find_attempt(lv_update *u, uint64_t attempt_id);
upd_gen *upd_find_gen(lv_update *u, uint64_t generation);
lv_err upd_git_snapshot(lv_update *u, upd_state_view *out, lv_diag *diag);
lv_err upd_snapshot_commit(lv_update *u, upd_state_view *view,
                           const char *message, lv_diag *diag);
lv_err upd_git_commit_state(lv_update *u, upd_state_view *view,
                            const uint8_t *state_bytes, size_t state_len,
                            const char *message, char **out_commit,
                            lv_diag *diag);
lv_err upd_finalize_committing(lv_update *u, upd_attempt *a, lv_diag *diag);
lv_err upd_refresh_from_git(lv_update *u, upd_state_view *out, lv_diag *diag);
lv_err upd_check_kernel_auth_current(lv_update *u, const lv_binding_record *captured,
                                     lv_diag *diag, int *out_present);
int upd_kernel_auth_record_ok(const lv_update *u, const lv_binding_record *rec,
                              const lv_mono_time *now);
/* shared check helpers (update_checks.c) */
lv_err upd_check_enter(lv_update *u, uint64_t attempt_id, uint32_t criterion,
                       upd_attempt **out, lv_diag *diag);
void upd_attempt_state_sync(upd_attempt *a);
int upd_set_detail(upd_attempt *a, const char *detail);
lv_err upd_check_record_failure(lv_update *u, upd_attempt *a,
                                uint32_t criterion, lv_err err, lv_reason reason,
                                const char *detail, lv_diag *diag,
                                lv_update_check_result *out, uint32_t compared,
                                uint32_t differing, uint64_t steps, uint64_t bytes);
lv_err upd_check_record_pass(lv_update *u, upd_attempt *a, uint32_t criterion,
                             lv_update_check_result *out, lv_diag *diag,
                             uint32_t compared, uint32_t differing, uint64_t steps,
                             uint64_t bytes, const char *name, const char *ref);
void upd_check_result_fill(lv_update *u, upd_attempt *a,
                           lv_update_check_result *out, uint32_t criterion,
                           int passed, lv_err err, lv_reason reason,
                           const char *detail, lv_diag *diag, uint32_t compared,
                           uint32_t differing, uint64_t steps, uint64_t bytes);
int upd_validate_contract_shape(const lv_update_a2_contract *c, lv_diag *diag);
int upd_validate_product_shape(const lv_update_product *p, lv_diag *diag);
int upd_rule_ref_shape_ok(const lv_update_rule_ref *r);
lv_err upd_validate_active_authority(lv_update *u, lv_diag *diag);
lv_err upd_plan_validate(const lv_program_image *image, const lv_initial_plan *plan,
                         int require_required, lv_diag *diag);
int upd_rules_match_candidate(const lv_update_rule_ref *cand, const lv_update_rule_ref *cur);
lv_err upd_build_attempt_evidence(lv_update *u, upd_attempt *a,
                                  lv_update_evidence *out);

/* ------------------------------------------------------------ commit/exec */
lv_err upd_stage_impl(lv_update *u, const lv_update_stage_request *req,
                      lv_update_attempt *out, lv_diag *diag);
lv_err upd_abort_impl(lv_update *u, const lv_update_abort_request *req,
                      lv_update_abort_result *out, lv_diag *diag);
lv_err upd_commit_impl(lv_update *u, const lv_update_commit_request *req,
                       lv_update_commit_result *out, lv_diag *diag);
lv_err upd_rollback_impl(lv_update *u, const lv_update_rollback_request *req,
                         lv_update_rollback_result *out, lv_diag *diag);
lv_err upd_release_impl(lv_update *u, const lv_update_release_request *req,
                        lv_update_release_result *out, lv_diag *diag);
lv_err upd_check_a0_impl(lv_update *u, const lv_update_a0_request *req,
                         lv_update_check_result *out, lv_diag *diag);
lv_err upd_check_a1_impl(lv_update *u, const lv_update_a1_request *req,
                         lv_update_check_result *out, lv_diag *diag);
lv_err upd_check_a2_impl(lv_update *u, const lv_update_a2_request *req,
                         lv_update_check_result *out, lv_diag *diag);
lv_err upd_check_a3_impl(lv_update *u, const lv_update_a3_request *req,
                         lv_update_check_result *out, lv_diag *diag);
lv_err upd_compat_impl(lv_update *u, const lv_update_compat_request *req,
                       lv_update_compat_result *out, lv_diag *diag);

const lv_update_ops *lvmps_update_service_ops_v1(void);

/* exported provider operations (update_service.c) */
lv_err lvmps_update_open(void *ctx, const lv_update_config *cfg,
                         lv_update **out, lv_diag *diag);
lv_err lvmps_update_close(lv_update *u, lv_diag *diag);
lv_err lvmps_update_status(const lv_update *u, lv_update_attempt *out,
                           lv_diag *diag);
lv_err lvmps_update_list_generations(const lv_update *u,
                                     lv_update_generation *out, uint32_t cap,
                                     uint32_t *out_count, lv_diag *diag);
lv_err lvmps_update_get_active_generation(const lv_update *u,
                                          lv_update_generation *out,
                                          lv_diag *diag);
lv_err lvmps_update_get_evidence(const lv_update *u, uint64_t attempt_id,
                                 lv_update_evidence *out, lv_diag *diag);
void upd_fill_identity(lv_git_identity *id);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_UPDATE_H */
