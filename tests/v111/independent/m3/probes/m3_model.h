/* Independent lvcic-model v1 canonical encoder for M3 probes.
 *
 * The probe side builds model bytes from the published lvcic-model v1 format
 * (magic "LVCICMOD", LE u32 fields, post-order nodes). It does NOT include or
 * link any src/v111/cic implementation file, so the decider's model validation
 * is exercised against independently constructed bytes.
 */
#ifndef M3_MODEL_H
#define M3_MODEL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M3_MODEL_MAX_BYTES 16384u
#define M3_MODEL_NONE 0xFFFFFFFFu

/* Minimal canonical model: metadata + declaration P : Sort 0. Under the type
 * judge this is expected LEGAL. Returns encoded length, 0 on error. */
/* Empty model: 0 declarations, 0 obligations. Under TYPE judgement expected
 * UNDECIDABLE/MISSING_COVERAGE (never LEGAL). */
size_t m3_model_empty(uint8_t *out, size_t cap, const char *scope,
                      const char *abstractions, const char *residuals);

size_t m3_model_minimal(uint8_t *out, size_t cap, const char *scope,
                        const char *abstractions, const char *residuals);

/* Model with an ill-typed proof obligation (P : Sort 0; obligation P : P) so
 * the CIC kernel should report PROBLEM. Returns length or 0. */
size_t m3_model_bad_obligation(uint8_t *out, size_t cap, const char *scope,
                               const char *abstractions, const char *residuals);

/* Model whose second declaration has a nested Pi type of the given depth
 * (depth+1 nodes). Used to exercise the model depth budget (budget depth 128
 * in include/lvmps/type.h). Returns length or 0. */
size_t m3_model_deep(uint8_t *out, size_t cap, const char *scope,
                     const char *abstractions, const char *residuals,
                     uint32_t depth);

/* Copy 'len' bytes and corrupt the magic (malformed model). */
size_t m3_model_bad_magic(uint8_t *out, size_t cap, const uint8_t *src,
                          size_t len);

/* Copy 'len' bytes and append one trailing byte (non-canonical). */
size_t m3_model_trailing(uint8_t *out, size_t cap, const uint8_t *src,
                         size_t len);

/* M3 inductive/fix family encoders (independent of implementation; validated
 * against m2-cic's published recipes/vectors). */
size_t m3_model_nat_legal(uint8_t *out, size_t cap, const char *scope,
                          const char *abstractions, const char *residuals);
size_t m3_model_nat_wrong_proof(uint8_t *out, size_t cap, const char *scope,
                                const char *abstractions, const char *residuals);
size_t m3_model_nat_bad_ctor_index(uint8_t *out, size_t cap, const char *scope,
                                   const char *abstractions, const char *residuals);
size_t m3_model_nat_bad_case_branches(uint8_t *out, size_t cap, const char *scope,
                                      const char *abstractions, const char *residuals);
size_t m3_model_nat_bad_positivity(uint8_t *out, size_t cap, const char *scope,
                                   const char *abstractions, const char *residuals);
size_t m3_model_nat_indexed_boundary(uint8_t *out, size_t cap, const char *scope,
                                     const char *abstractions, const char *residuals);
size_t m3_model_nat_nested_boundary(uint8_t *out, size_t cap, const char *scope,
                                    const char *abstractions, const char *residuals);
size_t m3_model_fix_boundary(uint8_t *out, size_t cap, const char *scope,
                             const char *abstractions, const char *residuals);

#ifdef __cplusplus
}
#endif

#endif /* M3_MODEL_H */
