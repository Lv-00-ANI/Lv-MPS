/* M3 independent verification: builders for protocol/unit/slot/handover records.
 * Public headers only; static strings are owned by callers/probes. */
#ifndef M3_BUILD_H
#define M3_BUILD_H

#include "m3_services.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Non-empty evidence envelope with FNV digest over static bytes. */
lv_evidence m3_evidence(void);
lv_evidence m3_evidence_named(const char *tag);

/* Protocol helpers. */
lv_protocol_method m3_method(const char *name, const char *signature,
                             uint32_t flags, uint32_t effect_kind);
lv_protocol_capability m3_cap(const char *name);
void m3_sem_default(lv_protocol_semantics *sem);
void m3_def_init(lv_protocol_definition *def, const char *id,
                 uint64_t version, uint32_t handover_class,
                 lv_protocol_method *methods, uint32_t method_count,
                 lv_protocol_capability *caps, uint32_t cap_count,
                 const lv_protocol_semantics *sem);
void m3_gov_init(lv_protocol_governance *gov, uint64_t realm, lv_op_id op,
                 lv_cell_id actor, uint64_t control_gen,
                 lv_cell_id controller, uint64_t auth_version);
void m3_attest_init(lv_protocol_attestation *att, uint32_t flags,
                    lv_op_id op);
lv_protocol_impl_ref m3_impl_ref(const char *protocol_id,
                                 uint64_t version, uint64_t content_hash,
                                 uint64_t interface_hash,
                                 const char *const *caps,
                                 uint32_t cap_count);

/* Independent FNV-1a 64 helper (same algorithm as common.h; probe-local copy so
 * hash oracles never depend on implementation symbols beyond the declared
 * contract). */
uint64_t m3_fnv1a64(const void *data, size_t len);

/* ---------------- unit declaration builder (MPS-21 / M3-P08) ------------ */
#define M3_UNIT_MAX_FACES 16
#define M3_UNIT_MAX_ENTRIES 8
#define M3_UNIT_MAX_EDGES 32
typedef struct m3_unit_buf {
    lv_unit_declaration decl;
    lv_unit_face faces[M3_UNIT_MAX_FACES];
    lv_unit_entry_binding entries[M3_UNIT_MAX_ENTRIES];
    lv_unit_edge edges[M3_UNIT_MAX_EDGES];
    uint32_t face_count;
    uint32_t entry_count;
    uint32_t edge_count;
} m3_unit_buf;

void m3_unit_init(m3_unit_buf *b, uint64_t realm, const char *unit_id,
                  uint64_t unit_version);
int m3_unit_add_face(m3_unit_buf *b, uint32_t face_id, uint32_t visibility,
                     uint32_t kind, uint64_t rule_id, const char *name,
                     const char *signature);
int m3_unit_add_entry(m3_unit_buf *b, uint32_t face_id, uint32_t role);
int m3_unit_add_edge(m3_unit_buf *b, uint32_t kind, const char *target_id,
                     uint64_t target_version, uint32_t target_face_id,
                     uint32_t order, uint64_t target_content_hash);
void m3_unit_finalize(m3_unit_buf *b);

/* ---------------- slot / handover helpers -------------------------------- */
void m3_slot_spec_init(lv_slot_spec *spec, uint64_t realm,
                       const char *service_key, const char *protocol_id);
void m3_slot_bind_init(lv_slot_bind_spec *spec, uint64_t slot_id,
                       lv_cell_id provider, uint32_t provider_kind,
                       uint32_t handover_class, uint64_t protocol_version,
                       uint64_t content_hash, uint64_t interface_hash,
                       uint64_t expected_epoch, lv_op_id op, lv_cell_id actor);
void m3_handover_ctl_init(lv_handover_control *ctl, lv_op_id op,
                          lv_cell_id actor, uint64_t auth_version,
                          uint64_t control_gen);
void m3_handover_compat_init(lv_handover_compat *c, uint32_t old_mode,
                             uint32_t new_mode, uint32_t old_class,
                             uint32_t new_class, uint64_t old_auth,
                             uint64_t new_auth, uint64_t old_constraint,
                             uint64_t new_constraint, uint64_t old_disposal,
                             uint64_t new_disposal, uint64_t old_protocol_ver,
                             uint64_t new_protocol_ver,
                             uint64_t old_content, uint64_t new_content,
                             uint64_t old_interface, uint64_t new_interface);
void m3_baseline_decl_init(lv_handover_baseline_decl *b, uint32_t format,
                           uint32_t digest_algo, uint32_t scope,
                           const char *exclusions);

#ifdef __cplusplus
}
#endif

#endif /* M3_BUILD_H */
