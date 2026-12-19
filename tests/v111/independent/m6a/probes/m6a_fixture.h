/* M6a independent verification fixture: public-ABI service opens and helpers.
 * Only public lvmps headers; ops accessors are documented symbol names taken
 * through lvmps_*_ops_v1() (zero-argument entry functions). */
#ifndef M6A_FIXTURE_H
#define M6A_FIXTURE_H

#include <lvmps/common.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/fixed_point.h>

#ifdef __cplusplus
extern "C" {
#endif

const lv_store_ops *lvmps_store_ops_v1(void);
const lv_effect_ops *lvmps_effect_ops_v1(void);
const lv_outbox_ops *lvmps_outbox_ops_v1(void);
const lv_faults_ops *lvmps_faults_ops_v1(void);
const lv_disposal_host_ops *lvmps_disposal_host_ops_v1(void);

#define M6A_FX_ARENA_BYTES (64u * 1024u * 1024u)

typedef struct m6a_fx {
    uint8_t *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    char root[512];
    char store_root[640];
    lv_store *store;
    lv_store_info store_info;
    lv_faults *faults;
    lv_effects *effects;
    lv_outbox *outbox;
    lv_disposal_host *host;
    lv_fault_log *minimal_log;
    lv_mono_time now;
    uint64_t boot_gen;
} m6a_fx;

int m6a_fx_init(m6a_fx *fx, const char *tag);
void m6a_fx_destroy(m6a_fx *fx);
void m6a_fx_advance(m6a_fx *fx, uint64_t nanos);
lv_cell_id m6a_cell(uint64_t realm, uint64_t instance, uint64_t generation);
lv_op_id m6a_op(uint64_t sequence);

lv_err m6a_store_open(m6a_fx *fx, uint32_t required_durability);
void m6a_store_close(m6a_fx *fx);
lv_err m6a_faults_open(m6a_fx *fx, int with_store, uint32_t max_facts,
                       uint32_t max_audits, uint32_t max_pending,
                       uint32_t batch_limit, uint32_t max_retries,
                       uint32_t report_durability);
void m6a_faults_close(m6a_fx *fx);
lv_err m6a_effects_open(m6a_fx *fx, uint32_t max_templates, uint32_t max_domains,
                        uint32_t max_contribs, uint32_t max_records,
                        uint32_t max_evidence, uint64_t writer_id);
void m6a_effects_close(m6a_fx *fx);
lv_err m6a_fx_clock(void *ctx, lv_mono_time *out);
lv_err m6a_outbox_open(m6a_fx *fx, uint32_t max_records, uint32_t max_adapters,
                       uint64_t default_durability);
void m6a_outbox_close(m6a_fx *fx);
lv_err m6a_host_open(m6a_fx *fx, lv_disposal_provider_resolve_fn resolve,
                     void *resolve_ctx, const lv_retire_guard_ops *retire,
                     uint64_t default_timeout_ns, uint32_t default_budget_steps,
                     uint32_t max_attempts_cap);
void m6a_host_close(m6a_fx *fx);

lv_err m6a_emit_fault(m6a_fx *fx, uint32_t category, uint32_t phase,
                      uint32_t mode, lv_cell_id subject, lv_cell_id domain,
                      lv_fault_fact *out);
lv_err m6a_put_disposal_binding(m6a_fx *fx, const lv_binding_key *key,
                                uint32_t disposal_kind, uint32_t authority,
                                uint64_t provider_id_hash, uint32_t provider_version,
                                uint32_t path_class, uint64_t generation,
                                uint64_t expires_at_ns, lv_binding_record *out);

#ifdef __cplusplus
}
#endif

#endif /* M6A_FIXTURE_H */
