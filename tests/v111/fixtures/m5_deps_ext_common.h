/* Shared constants for M5 dependency extension fixtures. */
#ifndef M5_DEPS_EXT_COMMON_H
#define M5_DEPS_EXT_COMMON_H

#include <lvmps/common.h>

#define M5_EXT_REALM UINT64_C(0x4D355245414C4D)

enum m5_ext_mode {
    M5_EXT_MODE_OK = 0,
    M5_EXT_MODE_ALREADY = 1,
    M5_EXT_MODE_PENDING = 2,
    M5_EXT_MODE_REFUSED = 3,
    M5_EXT_MODE_FAILED = 4,
    M5_EXT_MODE_VERIFY_FAIL = 5,
    M5_EXT_MODE_CB_ERROR = 6,
    M5_EXT_MODE_BLOCK = 7
};

static inline void m5_ext_evidence(lv_evidence *ev)
{
    static const uint8_t bytes[4] = {0x4D, 0x35, 0x45, 0x56};
    ev->kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->version = 1u;
    ev->data = bytes;
    ev->len = sizeof(bytes);
    ev->digest = UINT64_C(0x4D3545564944454E);
    ev->flags = 0u;
    ev->reserved = 0u;
}

#endif
