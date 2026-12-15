#include "ledger.h"
#include <stdlib.h>
static lv_err start(void **obj) {
  *obj = calloc(1, sizeof(uint64_t));
  return *obj ? LV_OK : E_ARENA_FULL;
}
static lv_err end(void *obj) {
  free(obj);
  return LV_OK;
}
static lv_err valid(void *obj, const lv_value *s) {
  return s->len == 8 ? LV_OK : E_TYPE_MISMATCH;
}
static lv_err step(void *obj, uint32_t op, const lv_value *arg,
                   const lv_value *state, const lv_value *dep, lv_result *r) {
  if ((op == 1 && arg->len != 8) || (op == 2 && dep->len != 8))
    return E_TYPE_MISMATCH;
  r->next = *state;
  if (op == 1) {
    unsigned carry = 0;
    for (unsigned i = 0; i < 8; ++i) {
      unsigned sum = state->bytes[i] + arg->bytes[i] + carry;
      r->next.bytes[i] = sum;
      carry = sum >> 8;
    }
  }
  r->output = op == 2 ? *dep : r->next;
  ++*(uint64_t *)obj;
  return LV_OK;
}
const lv_value_plugin lv_mps_value_v2 = {LV_VALUE_ABI, &ledger, start,
                                         valid,        step,    end};
