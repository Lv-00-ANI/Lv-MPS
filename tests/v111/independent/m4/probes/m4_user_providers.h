/* M4 probe-local user authorization provider fixtures (V lane, task-45).
 *
 * These are real lv_auth_ops / lv_auth_m4_ops implementations compiled into the
 * probe binary and handed to the public bind_provider ABI. They let the probe
 * drive provider allow/deny/undecidable/error/invalid/m4-cap/slow behavior and
 * observe host routing, failure-closed and no-fallback semantics without
 * depending on implementation-internal test fixtures.
 */
#ifndef M4_USER_PROVIDERS_H
#define M4_USER_PROVIDERS_H

#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/plugin/auth.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum m4_prov_mode {
    M4_PROV_ALLOW = 0,
    M4_PROV_DENY = 1,
    M4_PROV_UNDECIDED = 2,
    M4_PROV_ERROR = 3,
    M4_PROV_INVALID_VERDICT = 4,
    M4_PROV_NONOK_LEGAL = 5,
    M4_PROV_BAD_POLICY = 6,
    M4_PROV_BUDGET = 7,
    M4_PROV_WAIT = 8,
    M4_PROV_CROSS_ALLOW = 9,
    M4_PROV_CROSS_DENY = 10,
    M4_PROV_MODE_ALLOW = 11,
    M4_PROV_MODE_DENY = 12,
    M4_PROV_MODE_UNDECIDED = 13
} m4_prov_mode;

typedef struct m4_prov_state {
    const char *provider_id;
    uint32_t version;
    uint32_t path_class;
    uint32_t mode;
    int has_m4;
    uint32_t caps;
    uint32_t calls;
    uint32_t m4_calls;
    uint32_t special_in_v1;
    uint32_t wrong_cap_calls;
    uint32_t last_flags;
    uint32_t last_facts_codec;
    uint64_t last_policy_version;
    lv_auth_query last_query;
} m4_prov_state;

typedef struct m4_prov {
    m4_prov_state state;
    lv_auth_ops v1;
    lv_auth_m4_ops m4;
} m4_prov;

/* Initialize a provider fixture. provider id is used for FNV hash. mode
 * selects the v1 behavior; has_m4/caps configure the M4 optional ops. */
void m4_prov_init(m4_prov *p, const char *provider_id, uint32_t version,
                  uint32_t path_class, uint32_t mode, int has_m4, uint32_t caps);
void m4_prov_reset_counts(m4_prov *p);

/* Build a provider AuthBinding request record for bind_provider. authority may
 * be DOMAIN_OWNER (no proof needed) or DOMAIN_AUTH_PLUGIN (proof required and
 * provider hash != issuer hash). */
lv_binding_record m4_prov_binding(const m4_prov *p, lv_binding_key key,
                                  uint32_t authority, uint64_t issuer_id_hash,
                                  const uint8_t *proof, uint32_t proof_len);

#ifdef __cplusplus
}
#endif

#endif /* M4_USER_PROVIDERS_H */
