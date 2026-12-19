/* lv-MPS v1.11: CIC-free internal helpers shared by lvcic-model and the CIC
 * adapter units (not a public ABI).
 *
 * This header intentionally includes no CIC (lz2_*) header so the model codec
 * stays pure data; cic_internal.h includes it for the adapter units.
 */
#ifndef LVMPS_INTERNAL_CIC_MODEL_H
#define LVMPS_INTERNAL_CIC_MODEL_H

#include "cic/cic.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Field/reference discipline shared by validate/encode (no reachability or
 * ordering requirement beyond index range). */
lv_err lvcic_internal_validate_terms(const lv_cic_model *model);

/* Canonical encoder used by lvcic_model_encode and by decode's strict
 * canonicality check. */
lv_err lvcic_internal_encode_canonical(const lv_cic_model *model,
                                       uint8_t *out, size_t cap,
                                       size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CIC_MODEL_H */
