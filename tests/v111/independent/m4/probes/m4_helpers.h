/* M4 independent verification helpers: binding keys/records, P/T builders,
 * gate target callback and admission helpers. Public headers only. */
#ifndef M4_HELPERS_H
#define M4_HELPERS_H

#include "m4_fixture.h"

#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/plugin/auth.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M4_ISSUER_DOMAIN UINT64_C(0x4D345600)
#define M4_ISSUER_HASH UINT64_C(0xABCDEF0123456789)
#define M4_OTHER_ISSUER_HASH UINT64_C(0x1234567890ABCDEF)
#define M4_DOMAIN_OWNER_HASH UINT64_C(0xD0D0D0D0D0D0D0D0)
#define M4_RESOURCE_OWNER_HASH UINT64_C(0xE0E0E0E0E0E0E0E0)

/* ---- binding keys ---- */
lv_binding_key m4_key_domain(uint64_t realm, uint64_t domain);
lv_binding_key m4_key_cell(lv_cell_id cell, uint64_t domain);
lv_binding_key m4_key_component(uint64_t realm, uint64_t domain, uint64_t comp_hash, uint32_t comp_ver);
lv_binding_key m4_key_kernel_component(uint64_t realm, uint64_t domain, uint64_t comp_hash, uint32_t comp_ver);
lv_binding_key m4_key_instance(uint64_t realm, uint64_t domain, uint64_t instance);

/* ---- binding record builders (request records: generation 0, hash 0) ---- */
lv_binding_record m4_rec_auth_default(lv_binding_key key, uint32_t authority,
                                      uint64_t issuer_hash, lv_cell_id issuer_cell,
                                      uint32_t flags);
lv_binding_record m4_rec_auth_cell_default(lv_cell_id cell, uint64_t issuer_hash);
lv_binding_record m4_rec_auth_domain_default(uint64_t realm, uint64_t domain, uint64_t issuer_hash);

typedef struct m4_mode_grant_spec {
    lv_binding_key key;
    uint32_t authority;          /* lv_binding_authority */
    uint32_t flags;              /* LV_BINDING_FLAG_* (KERNEL_MATERIAL) */
    uint64_t grantor_hash;
    lv_cell_id grantor_cell;
    uint64_t authority_binding_hash;
    uint64_t parent_grant_generation;
    uint32_t scope_flags;
    uint32_t subject_relation;
    const uint8_t *proof;
    uint32_t proof_len;
    uint64_t expires_ns;
    uint64_t boot_generation;
} m4_mode_grant_spec;
lv_binding_record m4_rec_mode_grant(const m4_mode_grant_spec *s);

lv_binding_record m4_rec_disposal_default(lv_binding_key key, uint32_t authority,
                                          uint64_t issuer_hash, lv_cell_id issuer_cell,
                                          uint32_t flags);
lv_binding_record m4_rec_type_binding(lv_binding_key key, uint64_t type_id,
                                      uint64_t type_version, uint64_t type_hash,
                                      const lv_checker_pin *pins, uint32_t pin_count,
                                      uint64_t generation);

/* ---- allow entries / P / T ---- */
lv_allow_entry m4_allow(uint32_t effect_kind, uint32_t target_type, uint64_t max_units);
lv_allow_entry m4_deny(uint32_t effect_kind, uint32_t target_type, uint64_t max_units);

lv_err m4_fx_install_p(m4_fixture *fx, const lv_allow_entry *cp, uint32_t cp_count,
                       uint64_t param_limit, lv_auth_capability_snapshot *out,
                       lv_diag *diag);

typedef struct m4_grant_spec {
    lv_cell_id subject;
    lv_cell_id instance;
    lv_cell_id resource_owner;
    lv_cell_id issuer_cell;
    uint32_t issuer_kind;
    uint32_t expiry_action;
    uint32_t flags;              /* LV_AUTH_GRANT_FLAG_DELEGABLE */
    uint64_t issuer_domain;
    uint64_t issuer_hash;
    uint64_t p_ref;
    uint64_t resource_limit;
    uint64_t parent_ref;
    uint64_t parent_ver;
    uint64_t predecessor_ref;
    const lv_allow_entry *ct;
    uint32_t ct_count;
    uint64_t expires_ns;
    uint64_t boot_gen;
    uint64_t valid_from_ns;
    uint64_t response_deadline_ns;
    const uint8_t *proof;
    uint32_t proof_len;
} m4_grant_spec;
lv_auth_grant m4_grant_build(const m4_grant_spec *s);

/* Bind an explicit kernel-default AuthBinding for a root domain
 * (realm=root.realm, domain=root.instance) through bind_provider. */
lv_err m4_fx_bind_default_auth_domain(m4_fixture *fx, lv_cell_id root,
                                      lv_binding_record *out, lv_diag *diag);

/* Bind B for a kernel-default task (subject/instance/grant/mode). */
lv_err m4_fx_task_bind(m4_fixture *fx, lv_cell_id subject, lv_cell_id instance,
                       uint64_t grant_id, uint64_t auth_version, uint64_t p_ref,
                       uint64_t binding_gen, uint64_t task_gen, uint64_t mode,
                       lv_auth_local_binding *out, lv_diag *diag);

/* Target callback observation for gate probes. */
typedef struct m4_target_obs {
    int calls;
    lv_ticket last_ticket;
    lv_finish_report last_report;
} m4_target_obs;
lv_err m4_target_ok(void *ctx, const lv_ticket *ticket,
                    const lv_gate_request *request, lv_finish_report *report);

/* Admit + invoke + finish via the public gate wrapper. */
lv_err m4_fx_invoke(m4_fixture *fx, lv_gate_request *req, m4_target_obs *obs,
                    lv_finish_report *out_report, lv_diag *diag);

/* Install a minimal allow view for a task (M1-style; for constrained probes). */
lv_err m4_fx_install_allow_view(m4_fixture *fx, lv_cell_id task,
                                const lv_allow_entry *entries, uint32_t count,
                                lv_allow_binding *out, lv_diag *diag);

/* Common non-zero constants for record fields. */
#define M4_IMPL_VERSION UINT64_C(1)
#define M4_RULE_VERSION UINT64_C(1)
#define M4_TYPE_HASH UINT64_C(0x71A9E00000000001)
#define M4_MODEL_HASH UINT64_C(0x71A9E00000000002)


/* ---- query / facts builders (shared by model + gate probes) ---- */
typedef struct m4_query_spec {
    lv_cell_id subject;
    lv_cell_id target_owner;
    lv_handle target;
    uint32_t effect_kind;
    uint32_t target_type;
    uint32_t mode;
    uint32_t flags;
    uint64_t units;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t view_epoch;
    uint64_t policy_version;
    uint64_t target_object_id;
    uint64_t target_revision;
    uint64_t required_process;
    uint64_t process_version;
    uint64_t authority_ref;
    uint32_t op_flags;
    uint64_t response_deadline_ns;
} m4_query_spec;

typedef struct m4_query_facts {
    lv_auth_op_facts facts;
    uint8_t buf[256];
    size_t len;
} m4_query_facts;

/* Fill facts + canonical bytes for an OP_V1 query. */
lv_err m4_query_make_facts(m4_fixture *fx, const m4_query_spec *s,
                           m4_query_facts *out, lv_diag *diag);
/* Build the full lv_auth_query from the spec + facts. */
lv_err m4_query_make(m4_fixture *fx, const m4_query_spec *s,
                     const m4_query_facts *facts, lv_auth_query *out,
                     lv_diag *diag);
/* Convenience: direct model decide with an OP_V1 query. */
lv_err m4_model_decide(m4_fixture *fx, const m4_query_spec *s,
                       lv_auth_result *out, lv_diag *diag);

/* Build (not issue) an lv_auth_mode_grant_facts for provider fixtures. */
lv_err m4_mode_facts_encode(const lv_auth_mode_grant_facts *facts, uint8_t *buf,
                            size_t cap, size_t *out_len, lv_diag *diag);

/* Format a short status/reason/detail summary for case details. */
const char *m4_diag_detail(const lv_diag *diag);


/* Register a minimal user type (handle tag + version 1) with a rooted fast
 * checker and compile a valid check view so the M2 type CHECK gate hook admits
 * requests whose target type tag is `handle_tag` and type_version is 1. */
lv_err m4_fx_setup_gate_type(m4_fixture *fx, uint32_t handle_tag, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* M4_HELPERS_H */