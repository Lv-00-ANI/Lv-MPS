/* M6a independent verification oracle helpers: FNV-1a 64, kernel default
 * action table (from kernel/fault.h prose), and exact error-triple checks.
 * Independent of implementation code and of implementation expected tables. */
#ifndef M6A_MODEL_H
#define M6A_MODEL_H

#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <stdint.h>

uint64_t m6a_fnv1a64(const void *data, size_t len);
uint32_t m6a_default_action_oracle(uint32_t category, uint32_t mode, uint32_t phase);
void m6a_diag_fmt(const lv_diag *diag, lv_err err, char *buf, size_t cap);
int m6a_expect(lv_err err, const lv_diag *diag, lv_err want_err,
               lv_reason want_reason, const char *want_detail);

#endif /* M6A_MODEL_H */
