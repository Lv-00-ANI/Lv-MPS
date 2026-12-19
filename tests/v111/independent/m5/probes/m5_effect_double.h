/* M5 independent verification: probe-side effect boundary double.
 * Implements the subset of lv_effect_ops that M5 revocation calls
 * (get_contribution/get_template/dispose/resolve) with controllable but
 * effect.h-shaped outcomes. It verifies M5 orchestration/classification/report;
 * it is NOT the real M6a effect service and does not count as M6a evidence. */
#ifndef M5_EFFECT_DOUBLE_H
#define M5_EFFECT_DOUBLE_H

#include <lvmps/kernel/effect.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M5_ED_MAX_ITEMS 64
#define M5_ED_MAX_TEMPLATES 32
#define M5_ED_MAX_DEPS 8

typedef enum m5_ed_mode {
    M5_ED_OK = 0,
    M5_ED_UNKNOWN = 1,
    M5_ED_CLAIM_UNVERIFIED = 2,
    M5_ED_CLAIM_NO_EVIDENCE = 3,
    M5_ED_STATE_NOT_UPDATED = 4,
    M5_ED_ALREADY_DONE = 5,
    M5_ED_SKIPPED_NO_EVIDENCE = 6,
    M5_ED_REFUSED = 7,
    M5_ED_FAILED_RESIDUAL = 8,
    M5_ED_FAILED_NOCHANGE = 9,
    M5_ED_PARTIAL = 10,
    M5_ED_EXTERNAL_FORWARD = 11,
    M5_ED_ENTRY_UNAVAILABLE = 12,
    M5_ED_SKIPPED_WITH_EVIDENCE = 13
} m5_ed_mode;

typedef struct m5_ed_item {
    lv_contribution_record rec;
    char target[64];
    char dedup[32];
    lv_contribution_dep deps[M5_ED_MAX_DEPS];
    int mode;
    int dispose_calls;
} m5_ed_item;

typedef struct m5_ed {
    lv_effect_ops ops;
    lv_disposal_template tmpl[M5_ED_MAX_TEMPLATES];
    int n_tmpl;
    m5_ed_item items[M5_ED_MAX_ITEMS];
    int n_items;
    int dispose_total;
    uint64_t dispose_order[M5_ED_MAX_ITEMS];
    int dispose_order_n;
} m5_ed;

typedef struct m5_ed_item_spec {
    uint64_t id;
    uint64_t domain_id;
    uint64_t execgen;
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    lv_cell_id resource_owner;
    uint64_t template_id;
    uint64_t template_version;
    lv_op_id op;
    const char *target;
    const char *dedup;
    uint32_t flags;
    uint32_t state;
    uint32_t handover_ref;
} m5_ed_item_spec;

void m5_ed_init(m5_ed *ed);
lv_err m5_ed_add_template(m5_ed *ed, uint64_t id, uint64_t version,
                          uint32_t boundary, uint32_t disposal_kind,
                          uint32_t effect_kind, lv_cell_id target_domain);
lv_err m5_ed_add_item(m5_ed *ed, const m5_ed_item_spec *spec);
void m5_ed_set_mode(m5_ed *ed, uint64_t id, int mode);
void m5_ed_set_state(m5_ed *ed, uint64_t id, uint32_t state);
uint32_t m5_ed_get_state(m5_ed *ed, uint64_t id);
int m5_ed_calls(m5_ed *ed, uint64_t id);
void m5_ed_set_deps(m5_ed *ed, uint64_t id, const lv_contribution_dep *deps,
                    int n);

#ifdef __cplusplus
}
#endif

#endif /* M5_EFFECT_DOUBLE_H */
