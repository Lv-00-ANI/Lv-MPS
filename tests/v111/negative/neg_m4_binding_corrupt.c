/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M4 binding negative: tampered canonical bytes fail decode and validate with
 * E_TYPE_MISMATCH/binding.corrupt; no record is returned and no state changes. */
#include "unit/m4_auth_test_util.h"

int main(void) {
    lv_binding_key key;
    lv_binding_record rec, dec;
    lv_binding_validation val;
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out out;
    lv_bytes_in in;
    lv_mono_time now;
    lv_err e1, e2, e3;

    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = M4AU_REALM;
    key.domain = 42u;
    m4au_kernel_binding(&key, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u,
                        M4AU_ISSUER_HASH, (lv_cell_id){0u, 0u, 0u}, &rec);
    rec.record_generation = 1u;
    rec.issued_at_ns = 100u;
    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = sizeof(buf);
    e1 = lvmps_binding_encode(&rec, &out, NULL);
    if (e1 != LV_OK || out.len < 16u) {
        return 2;
    }
    buf[out.len - 1u] ^= 0x80u; /* flip a byte of the trailing content hash */
    in.ptr = buf;
    in.len = out.len;
    memset(&dec, 0, sizeof(dec));
    e2 = lvmps_binding_decode(in, &dec, NULL);
    memset(&now, 0, sizeof(now));
    now.ns = 1000u;
    now.boot_generation = lvmps_boot_generation();
    memset(&val, 0, sizeof(val));
    rec.content_hash = lvmps_binding_content_hash(&rec);
    /* Keep a tampered in-memory copy: wrong non-zero hash must be rejected. */
    rec.content_hash ^= 1u;
    e3 = lvmps_binding_validate(&rec, &now, &val, NULL);
    if (e2 == LV_E_TYPE_MISMATCH && e3 == LV_E_TYPE_MISMATCH &&
        dec.struct_size == 0u && val.state == LV_BINDING_STATE_CORRUPT) {
        printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
        return 1;
    }
    return 0;
}
