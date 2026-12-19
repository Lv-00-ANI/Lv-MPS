/* M4 adversarial: exhaustive single-byte tamper of canonical binding bytes.
 * For every kind, every single-byte mutation of an encoded record must be
 * rejected by decode or change the validated content hash; no mutation may
 * decode to a valid record with the original content_hash. */
#include "unit/m4_auth_test_util.h"

static int check_record(m4au_result *r, const char *name,
                        const lv_binding_record *rec) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out out;
    lv_binding_validation val;
    lv_mono_time now;
    lv_err err;
    size_t i;
    int accepted = 0;
    int checked = 0;

    memset(&now, 0, sizeof(now));
    now.ns = 1000u;
    now.boot_generation = lvmps_boot_generation();
    err = lvmps_binding_validate(rec, &now, &val, NULL);
    if (err != LV_OK || val.state != LV_BINDING_STATE_ACTIVE) {
        m4au_check(r, name, 0, "original invalid: %s", lvmps_err_name(err));
        return 0;
    }
    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = sizeof(buf);
    err = lvmps_binding_encode(rec, &out, NULL);
    if (err != LV_OK || out.len < 16u) {
        m4au_check(r, name, 0, "encode failed: %s", lvmps_err_name(err));
        return 0;
    }
    for (i = 0u; i < out.len; ++i) {
        uint8_t saved = buf[i];
        lv_binding_record dec;
        lv_binding_validation v2;
        lv_bytes_in in;
        lv_err derr;
        buf[i] ^= 0x5Au;
        in.ptr = buf;
        in.len = out.len;
        memset(&dec, 0, sizeof(dec));
        derr = lvmps_binding_decode(in, &dec, NULL);
        checked++;
        if (derr == LV_OK) {
            memset(&v2, 0, sizeof(v2));
            if (lvmps_binding_validate(&dec, &now, &v2, NULL) == LV_OK &&
                v2.content_hash == val.content_hash) {
                accepted++;
            }
        }
        buf[i] = saved;
    }
    m4au_check(r, name, accepted == 0 && (size_t)checked == out.len,
               "accepted=%d checked=%d len=%zu", accepted, checked, out.len);
    return accepted == 0;
}

int main(void) {
    m4au_result r;
    lv_binding_record rec;
    lv_binding_key key;
    static uint8_t proof[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    memset(&r, 0, sizeof(r));

    /* AUTH_BINDING: user plugin with proof. */
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = M4AU_REALM;
    key.domain = 42u;
    m4au_user_binding(&key, "user.auth.provider", 2u, (uint32_t)LV_AUTH_FAST,
                      (uint32_t)LV_AUTH_M4_CAP_CROSS_OBJECT,
                      (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                      UINT64_C(0xB0B), (lv_cell_id){M4AU_REALM, 1u, 1u}, proof,
                      sizeof(proof), &rec);
    rec.record_generation = 1u;
    rec.issued_at_ns = 10u;
    check_record(&r, "auth_binding_single_byte_tamper", &rec);

    /* MODE_GRANT: kernel material domain 0 with conditions + proof. */
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.flags = (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL;
    rec.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec.key.realm = M4AU_REALM;
    rec.key.domain = 0u;
    rec.record_generation = 1u;
    rec.issued_at_ns = 10u;
    rec.u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    rec.u.mode.authority = (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH;
    rec.u.mode.scope_flags = (uint32_t)LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE;
    rec.u.mode.grantor_id_hash = UINT64_C(0x4B45524E454C);
    rec.u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rec.u.mode.authority_proof.version = 1u;
    rec.u.mode.authority_proof.data = proof;
    rec.u.mode.authority_proof.len = 4u;
    check_record(&r, "mode_grant_single_byte_tamper", &rec);

    /* TYPE_BINDING: two pins. */
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_TYPE_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.key.scope = (uint32_t)LV_BINDING_SCOPE_INSTANCE;
    rec.key.realm = M4AU_REALM;
    rec.key.instance = 9u;
    rec.record_generation = 1u;
    rec.issued_at_ns = 10u;
    rec.u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    rec.u.type.type_id = 3u;
    rec.u.type.type_version = 2u;
    rec.u.type.type_content_hash = UINT64_C(0x7A);
    rec.u.type.checker_pin_count = 2u;
    rec.u.type.checker_pins[0].checker_id = "checker.a";
    rec.u.type.checker_pins[0].checker_id_hash =
        lvmps_fnv1a64("checker.a", strlen("checker.a"));
    rec.u.type.checker_pins[0].checker_version = 1u;
    rec.u.type.checker_pins[0].path_class = (uint32_t)LV_CHECKER_FAST;
    rec.u.type.checker_pins[0].content_hash = UINT64_C(0xAA);
    rec.u.type.checker_pins[1].checker_id = "checker.b";
    rec.u.type.checker_pins[1].checker_id_hash =
        lvmps_fnv1a64("checker.b", strlen("checker.b"));
    rec.u.type.checker_pins[1].checker_version = 2u;
    rec.u.type.checker_pins[1].path_class = (uint32_t)LV_CHECKER_SLOW;
    rec.u.type.checker_pins[1].content_hash = UINT64_C(0xBB);
    check_record(&r, "type_binding_single_byte_tamper", &rec);

    return m4au_finish(&r, "adv_m4_binding_tamper");
}
