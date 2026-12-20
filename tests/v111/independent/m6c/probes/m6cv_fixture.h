/* M6c independent verification fixture: public-ABI-only scratch environment
 * for update / control / host probes. Uses real store, artifact provider, git
 * repository, arena, CellCore and real kplug wrappers loaded via dlopen. */
#ifndef M6CV_FIXTURE_H
#define M6CV_FIXTURE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/trust.h>
#include <lvmps/kernel/update.h>

#include <stdint.h>

/* Documented zero-argument provider symbols (defined in lib or kplug .so). */
const lv_store_ops *lvmps_store_ops_v1(void);
/* Documented host artifact-area provider entry points (implementation-versioned
 * host supply, not part of the user plugin ABI; same documented entry M6b used). */
lv_err lvmps_artifact_provider_open(const char *root_path, uint32_t flags,
                                     lv_artifact_ops **out, lv_diag *diag);
void lvmps_artifact_provider_close(lv_artifact_ops *ops);
/* Documented host supply entry for the live-reference retire guard (the same
 * one kplug.lifecycle exports as lvmps_retire_guard_ops_v1). */
lv_err lvmps_retire_guard_service_create(const lv_kernel_plugin_env *env,
                                         void **out_state,
                                         const lv_retire_guard_ops **out_ops);
lv_err lvmps_retire_guard_service_destroy(void *state);

/* Directory containing the built kplug .so files; default from
 * LVMPS_M6CV_KPLUG_DIR or /var/tmp/lv-mps-m6cv/lib/v111/kplug. */
const char *m6cv_kplug_dir(void);

#define M6CV_ART_COUNT 9u /* 8 staged kernel materials + a probe-built candidate entry plugin (M10 C4 A1) */
extern const char *const m6cv_art_names[M6CV_ART_COUNT];
/* Host-probe-built candidate entry plugin path (env LVMPS_M6CV_CANDIDATE_PLUGIN). */
const char *m6cv_candidate_plugin_path(void);
#define M6CV_OLD_IMG "1111111111111111111111111111111111111111"
#define M6CV_NEW_IMG "2222222222222222222222222222222222222222"
#define M6CV_IMG3    "3333333333333333333333333333333333333333"

typedef struct m6cv_ud {
    char base[256];
    char store_dir[320];
    char art_dir[320];
    char staging_dir[320];
    char kernel_repo[320];
    const lv_store_ops *sops;
    lv_store *store;
    lv_artifact_ops *aops;
    void *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_cell_id cell;
    void *life_handle;
    void *life_state;
    void *boot_state;
    const lv_retire_guard_ops *guard;
    const lv_update_ops *uops;
    void *boot_handle;
    lv_binding_record binding;
    lv_trust_anchor anchor;
    lv_update_rule_ref rules;
    lv_update_a2_contract contract;
    lv_update_a2_item contract_items[4];
    lv_artifact arts[2][M6CV_ART_COUNT];
    lv_digest digs[2][M6CV_ART_COUNT];
    int have_arts[2];
    lv_update *upd;
    lv_update_config cfg;
} m6cv_ud;

void m6cv_rm_tree(const char *path);
int m6cv_ud_init(m6cv_ud *e, const char *tag);
void m6cv_ud_fini(m6cv_ud *e);
int m6cv_ud_open(m6cv_ud *e);
void m6cv_ud_reconfigure(m6cv_ud *e, const lv_update_rule_ref *rules,
                         const lv_update_a2_contract *contract,
                         const lv_binding_record *binding);
void m6cv_ensure_arts(m6cv_ud *e, uint32_t ver);
void m6cv_make_image(m6cv_ud *e, lv_program_image *img, uint32_t ver, const char *commit);
void m6cv_make_plan(m6cv_ud *e, lv_initial_plan *plan,
                    lv_initial_material_entry *entries, uint32_t ver);
void m6cv_make_dep(m6cv_ud *e, lv_deployment_record *dep, const lv_program_image *img,
                   uint32_t ver, const char *deploy_id);
void m6cv_make_rules(m6cv_ud *e, lv_update_rule_ref *r, uint64_t rule_gen,
                     const char *image_commit, const char *rules_ref, uint64_t rules_hash,
                     uint64_t base_types_hash, uint64_t base_checkers_hash);
void m6cv_make_contract(m6cv_ud *e, uint64_t rule_gen);
void m6cv_make_gov(m6cv_ud *e, lv_update_governance *g, uint64_t seq);
void m6cv_make_candidate(lv_update_candidate *cand, const lv_program_image *img,
                         const lv_initial_plan *plan, const lv_update_rule_ref *new_rules,
                         const lv_deployment_record *dep, const char *staging_path,
                         uint32_t flags);
void m6cv_fill_digest(lv_digest *d, uint8_t seed);
void m6cv_make_product_items(lv_update_product_item *it, uint32_t ver);
void m6cv_make_product(m6cv_ud *e, lv_update_product *prod, const lv_program_image *img,
                       uint32_t ver, lv_update_product_item *items);

/* Control/host fixture */
typedef struct m6cv_ctl {
    char root[256];
    char sock_path[300];
    const lv_store_ops *sops;
    lv_store *store;
    void *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    const lv_control_ops *ops;
    lv_control *ctl;
    uint64_t realm;
    uint64_t boot;
} m6cv_ctl;

lv_err m6cv_ctl_init(m6cv_ctl *c, const char *tag);
void m6cv_ctl_fini(m6cv_ctl *c);
lv_process_identity m6cv_ident(uint32_t role, uint64_t dom, int64_t pid,
                               uint64_t start, uint64_t ctrlgen);
lv_err m6cv_clock(void *ctx, lv_mono_time *out);
lv_mono_time m6cv_future(uint64_t add_ns);

#endif /* M6CV_FIXTURE_H */