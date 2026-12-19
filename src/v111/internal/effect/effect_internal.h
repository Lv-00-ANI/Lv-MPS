/* lv-MPS v1.11 internal: effect canonical codec (M6a.A).
 *
 * Deterministic little-endian encoding of disposal templates, contribution
 * records, per-operation disposal records, effect domains and independence
 * evidence. Layouts are fixed by LVMPS_EFFECT_*_CODEC_V1 and are documented in
 * audit/implementation/v111-m6a-effect-report.md. content_hash is FNV-1a 64
 * over the encoded bytes (excluding content_hash itself); it is an integrity
 * and traceability digest, not a security primitive.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_EFFECT_H
#define LVMPS_INTERNAL_EFFECT_H

#include <lvmps/kernel/effect.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t lvmps_effect_template_content_hash(const lv_disposal_template *t);
uint64_t lvmps_effect_contribution_content_hash(
    const lv_contribution_record *r);
uint64_t lvmps_effect_record_content_hash(const lv_disposal_record *r);
uint64_t lvmps_effect_domain_content_hash(const lv_effect_domain *d);
uint64_t lvmps_effect_evidence_content_hash(const lv_independence_evidence *e);

/* Allocate the canonical bytes (malloc; caller frees). On success *out and
 * *out_len are set. Returns LV_E_ARENA_FULL on allocation failure. */
lv_err lvmps_effect_template_encode(const lv_disposal_template *t,
                                    uint8_t **out, size_t *out_len);
lv_err lvmps_effect_contribution_encode(const lv_contribution_record *r,
                                        uint8_t **out, size_t *out_len);
lv_err lvmps_effect_record_encode(const lv_disposal_record *r, uint8_t **out,
                                  size_t *out_len);
lv_err lvmps_effect_domain_encode(const lv_effect_domain *d, uint8_t **out,
                                  size_t *out_len);
lv_err lvmps_effect_evidence_encode(const lv_independence_evidence *e,
                                    uint8_t **out, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_EFFECT_H */
