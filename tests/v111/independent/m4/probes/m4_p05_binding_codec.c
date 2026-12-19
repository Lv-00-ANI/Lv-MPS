/* M4-P05 关键绑定规范字节/状态/验证 (EU5; MPS-54/39/42).
 *
 * Independent public-ABI probe. Oracle: O5, D13 12.1/12.5/19.3, T5 MPS-54/39,
 * frozen kernel/binding.h. Canonical bytes/FNV are independently reimplemented
 * in m4_binding_oracle.c (not derived from implementation helpers).
 */
#include "m4_binding_oracle.h"
#include "m4_helpers.h"

#include <stdio.h>
#include <string.h>

static m4_ctx g_ctx;
#define REALM UINT64_C(0x4D345200)
#define CELL_INST UINT64_C(0x101)
#define COMP_HASH UINT64_C(0xA1A2A3A4A5A6A7A8)
#define TYPE_ID UINT64_C(0x9001)
#define TYPE_VER UINT64_C(3)
#define TYPE_HASH UINT64_C(0x9001ABCDEF000003)

static lv_binding_record auth_default_rec(void) {
    lv_binding_record r = m4_rec_auth_domain_default(REALM, UINT64_C(0x5555), M4_DOMAIN_OWNER_HASH);
    r.record_generation = 1u;
    r.issued_at_ns = 100u;
    return r;
}

static lv_binding_record auth_user_rec(void) {
    lv_binding_key k = m4_key_cell((lv_cell_id){REALM, CELL_INST, 1u}, 0u);
    lv_binding_record r;
    static const uint8_t proof[] = {0x11, 0x22, 0x33, 0x44};
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_AUTH_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.key = k;
    r.record_generation = 2u;
    r.issued_at_ns = 200u;
    r.u.auth.auth_kind = LV_BINDING_AUTH_USER_PLUGIN;
    r.u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r.u.auth.provider_path_class = LV_AUTH_FAST;
    r.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r.u.auth.provider_version = 7u;
    r.u.auth.provider_caps = LV_AUTH_M4_CAP_CROSS_OBJECT | LV_AUTH_M4_CAP_MODE_GRANT;
    r.u.auth.provider_id_hash = UINT64_C(0x1234567890ABCDEF);
    r.u.auth.issuer_id_hash = M4_DOMAIN_OWNER_HASH;
    r.u.auth.authority_proof.kind = LV_EVIDENCE_POLICY;
    r.u.auth.authority_proof.version = 1u;
    r.u.auth.authority_proof.data = proof;
    r.u.auth.authority_proof.len = sizeof(proof);
    r.u.auth.authority_proof.digest = m4v_fnv1a64(proof, sizeof(proof));
    return r;
}

static lv_binding_record disposal_rec(void) {
    lv_binding_key k = m4_key_component(REALM, UINT64_C(0x5555), COMP_HASH, 2u);
    lv_binding_record r = m4_rec_disposal_default(k, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                  M4_DOMAIN_OWNER_HASH, (lv_cell_id){0,0,0}, 0u);
    r.record_generation = 1u;
    r.issued_at_ns = 300u;
    return r;
}

static lv_binding_record mode_rec(uint64_t expires_ns, uint64_t boot_gen, uint32_t rel, uint32_t authority) {
    m4_mode_grant_spec ms;
    static const uint8_t proof[] = {0xAA, 0xBB};
    memset(&ms, 0, sizeof(ms));
    ms.key = m4_key_domain(REALM, UINT64_C(0x5555));
    ms.authority = authority;
    ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
    ms.grantor_cell = (lv_cell_id){REALM, 1u, 1u};
    ms.parent_grant_generation = 0u;
    ms.subject_relation = rel;
    ms.proof = proof;
    ms.proof_len = sizeof(proof);
    ms.expires_ns = expires_ns;
    ms.boot_generation = boot_gen;
    lv_binding_record r = m4_rec_mode_grant(&ms);
    r.record_generation = 1u;
    r.issued_at_ns = 400u;
    if (r.expires_at_ns != 0u && r.boot_generation == 0u) r.boot_generation = 5u;
    return r;
}

static lv_binding_record type_rec(int order) {
    lv_checker_pin pins[2];
    const char *id0 = "base.root.checker";
    const char *id1 = "user.m4v.checker";
    memset(pins, 0, sizeof(pins));
    pins[0].checker_id = id0;
    pins[0].checker_id_hash = m4v_fnv1a64(id0, strlen(id0));
    pins[0].checker_version = 1u;
    pins[0].path_class = LV_CHECKER_FAST;
    pins[0].content_hash = UINT64_C(0xB1B2B3B4B5B6B7B8);
    pins[1].checker_id = id1;
    pins[1].checker_id_hash = m4v_fnv1a64(id1, strlen(id1));
    pins[1].checker_version = 2u;
    pins[1].path_class = LV_CHECKER_FAST;
    pins[1].content_hash = UINT64_C(0xC1C2C3C4C5C6C7C8);
    if (order != 0) {
        lv_checker_pin tmp = pins[0];
        pins[0] = pins[1];
        pins[1] = tmp;
    }
    lv_binding_key k = m4_key_instance(REALM, 0u, CELL_INST);
    return m4_rec_type_binding(k, TYPE_ID, TYPE_VER, TYPE_HASH, pins, 2u, 3u);
}

static int enc_eq(const char *tag, const lv_binding_record *r) {
    uint8_t impl[LVMPS_BINDING_MAX_BYTES];
    uint8_t orc[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out bo;
    lv_diag diag;
    size_t olen;
    lv_err err;
    memset(&diag, 0, sizeof(diag));
    memset(impl, 0xCC, sizeof(impl));
    memset(orc, 0xDD, sizeof(orc));
    bo.buf = impl;
    bo.cap = sizeof(impl);
    bo.len = 0u;
    err = lvmps_binding_encode(r, &bo, &diag);
    olen = m4v_binding_canonical_write(r, orc, sizeof(orc));
    int ok = (err == LV_OK && olen > 0u && bo.len == olen
              && memcmp(impl, orc, olen) == 0 && m4v_binding_verify_bytes(impl, olen)
              && m4v_binding_oracle_check(r) == 0);
    m4_check(&g_ctx, tag, ok,
             "err=%s impl_len=%zu oracle_len=%zu detail=%s", lvmps_err_name(err),
             bo.len, olen, m4_diag_detail(&diag));
    return ok;
}

static int reject_record(const char *tag, const lv_binding_record *r,
                         lv_err want_err, lv_reason want_reason, const char *want_detail) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out bo;
    lv_diag diag;
    lv_err err;
    memset(&diag, 0, sizeof(diag));
    memset(buf, 0xEE, sizeof(buf));
    bo.buf = buf;
    bo.cap = sizeof(buf);
    bo.len = 0u;
    err = lvmps_binding_encode(r, &bo, &diag);
    int ok = (err == want_err) && (diag.reason == want_reason);
    if (want_detail != NULL) {
        ok = ok && diag.detail != NULL && strcmp(diag.detail, want_detail) == 0;
    }
    /* zero writes on failure */
    int untouched = 1;
    for (size_t i = 0; i < sizeof(buf); i++) {
        if (buf[i] != 0xEE) { untouched = 0; break; }
    }
    ok = ok && untouched;
    m4_check(&g_ctx, tag, ok,
             "err=%s reason=%s detail=%s want=%s/%s/%s untouched=%d",
             lvmps_err_name(err), lvmps_reason_name(diag.reason), m4_diag_detail(&diag),
             lvmps_err_name(want_err), lvmps_reason_name(want_reason),
             want_detail != NULL ? want_detail : "(any)", untouched);
    return ok;
}

int main(void) {
    lv_diag diag;
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    uint8_t orc[LVMPS_BINDING_MAX_BYTES];
    lv_binding_record r, dec, bad;
    lv_binding_validation val;
    lv_bytes_out bo;
    lv_bytes_in bi;
    lv_err err;
    size_t olen;

    m4_init(&g_ctx, "M4-P05", "real-abi");
    memset(&diag, 0, sizeof(diag));

    /* ---- A. encode/decode/validate for the four kinds ---- */
    {
        r = auth_default_rec();
        enc_eq("auth_default_encode_matches_independent_oracle", &r);
        memset(&dec, 0, sizeof(dec));
        dec.struct_size = (uint32_t)sizeof(dec);
        olen = m4v_binding_canonical_write(&r, buf, sizeof(buf));
        uint64_t exp_hash = m4v_fnv1a64(buf, olen - 8u);
        bi.ptr = buf; bi.len = olen;
        err = lvmps_binding_decode(bi, &dec, &diag);
        m4_check(&g_ctx, "auth_default_decode_roundtrip",
                 err == LV_OK && dec.kind == LV_BINDING_KIND_AUTH_BINDING
                 && dec.record_generation == 1u
                 && dec.u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT
                 && dec.u.auth.provider_id_hash == LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH
                 && dec.u.auth.authority == LV_BINDING_AUTHORITY_DOMAIN_OWNER
                 && dec.key.scope == LV_BINDING_SCOPE_DOMAIN && dec.key.domain == UINT64_C(0x5555)
                 && dec.content_hash == exp_hash,
                 "err=%s gen=%llu hash=%llx want=%llx detail=%s", lvmps_err_name(err),
                 (unsigned long long)dec.record_generation, (unsigned long long)dec.content_hash,
                 (unsigned long long)exp_hash, m4_diag_detail(&diag));
        memset(&val, 0, sizeof(val));
        val.struct_size = (uint32_t)sizeof(val);
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "auth_default_validate_active_no_expiry",
                 err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE
                 && val.content_hash == exp_hash && val.record_generation == 1u,
                 "err=%s state=%u hash=%llx want=%llx detail=%s", lvmps_err_name(err), val.state,
                 (unsigned long long)val.content_hash, (unsigned long long)exp_hash, m4_diag_detail(&diag));
    }
    {
        r = auth_user_rec();
        enc_eq("auth_user_encode_matches_independent_oracle", &r);
        olen = m4v_binding_canonical_write(&r, buf, sizeof(buf));
        memset(&dec, 0, sizeof(dec));
        bi.ptr = buf; bi.len = olen;
        err = lvmps_binding_decode(bi, &dec, &diag);
        m4_check(&g_ctx, "auth_user_decode_roundtrip",
                 err == LV_OK && dec.u.auth.auth_kind == LV_BINDING_AUTH_USER_PLUGIN
                 && dec.u.auth.provider_version == 7u
                 && dec.u.auth.provider_caps == (LV_AUTH_M4_CAP_CROSS_OBJECT | LV_AUTH_M4_CAP_MODE_GRANT)
                 && dec.u.auth.authority_proof.len == 4u
                 && dec.u.auth.authority_proof.data != NULL
                 && dec.u.auth.authority_proof.data >= buf
                 && dec.u.auth.authority_proof.data < buf + olen,
                 "err=%s pv=%u caps=%u proof_len=%zu detail=%s", lvmps_err_name(err),
                 dec.u.auth.provider_version, dec.u.auth.provider_caps,
                 dec.u.auth.authority_proof.len, m4_diag_detail(&diag));
    }
    {
        r = disposal_rec();
        enc_eq("disposal_default_encode_matches_independent_oracle", &r);
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "disposal_default_validate_active",
                 err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
    }
    {
        r = mode_rec(0u, 0u, LV_MODE_SUBJECT_REL_NONE, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        enc_eq("mode_grant_domain_encode_matches_independent_oracle", &r);
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "mode_grant_validate_active",
                 err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
        olen = m4v_binding_canonical_write(&r, buf, sizeof(buf));
        memset(&dec, 0, sizeof(dec));
        bi.ptr = buf; bi.len = olen;
        err = lvmps_binding_decode(bi, &dec, &diag);
        m4_check(&g_ctx, "mode_grant_decode_roundtrip",
                 err == LV_OK && dec.u.mode.mode == LV_MODE_UNRESTRICTED
                 && dec.u.mode.authority == LV_BINDING_AUTHORITY_DOMAIN_OWNER
                 && dec.u.mode.grantor_id_hash == M4_DOMAIN_OWNER_HASH
                 && dec.u.mode.authority_proof.len == 2u,
                 "err=%s mode=%u authority=%u detail=%s", lvmps_err_name(err),
                 dec.u.mode.mode, dec.u.mode.authority, m4_diag_detail(&diag));
    }
    {
        r = type_rec(0);
        enc_eq("type_binding_encode_matches_independent_oracle", &r);
        olen = m4v_binding_canonical_write(&r, buf, sizeof(buf));
        memset(&dec, 0, sizeof(dec));
        bi.ptr = buf; bi.len = olen;
        err = lvmps_binding_decode(bi, &dec, &diag);
        m4_check(&g_ctx, "type_binding_decode_roundtrip_exact_pins",
                 err == LV_OK && dec.u.type.type_id == TYPE_ID
                 && dec.u.type.type_version == TYPE_VER
                 && dec.u.type.type_content_hash == TYPE_HASH
                 && dec.u.type.checker_pin_count == 2u
                 && dec.u.type.checker_pins[0].checker_version == 1u
                 && dec.u.type.checker_pins[1].checker_version == 2u
                 && dec.u.type.checker_pins[0].checker_id != NULL
                 /* decoded checker_id borrows the wire buffer and is not NUL-terminated */
                 && strncmp(dec.u.type.checker_pins[0].checker_id, "base.root.checker", 17u) == 0,
                 "err=%s pins=%u detail=%s", lvmps_err_name(err),
                 dec.u.type.checker_pin_count, m4_diag_detail(&diag));
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "type_binding_validate_active",
                 err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
    }

    /* ---- B. short buffer / size query / content_hash 0 vs matching ---- */
    {
        r = auth_default_rec();
        r.content_hash = 0u;
        memset(buf, 0xAB, sizeof(buf));
        bo.buf = buf; bo.cap = 8u; bo.len = 0u;
        err = lvmps_binding_encode(&r, &bo, &diag);
        int untouched = 1;
        for (size_t i = 0; i < sizeof(buf); i++) if (buf[i] != 0xAB) { untouched = 0; break; }
        olen = m4v_binding_canonical_size(&r);
        m4_check(&g_ctx, "encode_short_buffer_zero_write_and_required_len",
                 err == LV_E_ARENA_FULL && diag.reason == LV_REASON_CAPACITY
                 && strcmp(m4_diag_detail(&diag), "binding.capacity") == 0
                 && bo.len == olen && untouched,
                 "err=%s len=%zu want=%zu untouched=%d detail=%s", lvmps_err_name(err),
                 bo.len, olen, untouched, m4_diag_detail(&diag));
        bo.buf = NULL; bo.cap = 0u; bo.len = 0u;
        err = lvmps_binding_encode(&r, &bo, &diag);
        m4_check(&g_ctx, "encode_size_query_null_buf", err == LV_E_ARENA_FULL && bo.len == olen,
                 "err=%s len=%zu", lvmps_err_name(err), bo.len);
        bo.buf = buf; bo.cap = olen; bo.len = 0u;
        err = lvmps_binding_encode(&r, &bo, &diag);
        m4_check(&g_ctx, "encode_zero_hash_computes_trailing_hash",
                 err == LV_OK && bo.len == olen && m4v_binding_verify_bytes(buf, olen),
                 "err=%s len=%zu detail=%s", lvmps_err_name(err), bo.len, m4_diag_detail(&diag));
        r.content_hash = 0x1234u;
        reject_record("encode_mismatched_nonzero_hash_rejected", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, "binding.corrupt");
    }

    /* ---- C. self-contained invariant rejections (encode) ---- */
    {
        r = auth_default_rec();
        r.kind = 0u;
        reject_record("reject_unknown_kind", &r, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
        r = auth_default_rec();
        r.record_version = 2u;
        reject_record("reject_unknown_record_version", &r, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH, "binding.version");
        r = auth_default_rec();
        r.record_generation = 0u;
        /* zero generation is an args/field violation: accept E_INTERNAL/binding.args or corrupt */
        {
            uint8_t b[LVMPS_BINDING_MAX_BYTES]; lv_bytes_out o; lv_diag d;
            memset(&d, 0, sizeof(d)); memset(b, 0xEE, sizeof(b));
            o.buf = b; o.cap = sizeof(b); o.len = 0;
            err = lvmps_binding_encode(&r, &o, &d);
            m4_check(&g_ctx, "reject_zero_generation",
                     (err == LV_E_INTERNAL && d.detail != NULL && strcmp(d.detail, "binding.args") == 0)
                     || (err == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_TYPE_MISMATCH),
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(d.reason), m4_diag_detail(&d));
        }
        r = auth_default_rec();
        r.flags = 0x80000000u;
        reject_record("reject_unknown_flags", &r, LV_E_INTERNAL, LV_REASON_INTERNAL, "binding.args");
        r = auth_default_rec();
        r.key.instance = 7u; /* DOMAIN key must not carry instance */
        reject_record("reject_key_unused_field_nonzero", &r, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, NULL);
        r = auth_default_rec();
        r.key.reserved = 1u;
        reject_record("reject_key_reserved_nonzero", &r, LV_E_INTERNAL, LV_REASON_INTERNAL, "binding.args");

        /* user plugin binding a kernel component */
        r = auth_user_rec();
        r.key = m4_key_kernel_component(REALM, 0u, COMP_HASH, 1u);
        reject_record("reject_user_binds_kernel_component", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "binding.user_manages_kernel");
        /* user provider claims kernel auth identity (user scope) */
        r = auth_user_rec();
        r.u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
        reject_record("reject_user_provider_claims_kernel_auth", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "binding.user_replaces_kernel");
        /* DOMAIN_AUTH_PLUGIN self-binding: provider id == issuer id */
        r = auth_user_rec();
        r.u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
        r.u.auth.issuer_id_hash = r.u.auth.provider_id_hash;
        reject_record("reject_domain_auth_plugin_self_binding", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "binding.self_binding");
        /* DOMAIN_AUTH_PLUGIN without authority proof */
        r = auth_user_rec();
        r.u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
        r.u.auth.authority_proof.len = 0u;
        r.u.auth.authority_proof.data = NULL;
        reject_record("reject_domain_auth_plugin_without_owner_proof", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "binding.authority");
        /* kernel component default requires KERNEL_MATERIAL + KERNEL_PATH */
        r = auth_default_rec();
        r.key = m4_key_kernel_component(REALM, 0u, COMP_HASH, 1u);
        r.u.auth.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
        r.flags = 0u;
        {
            /* kernel component default without KERNEL_MATERIAL: authority violation */
            uint8_t b[LVMPS_BINDING_MAX_BYTES]; lv_bytes_out o; lv_diag d;
            memset(&d, 0, sizeof(d)); memset(b, 0xEE, sizeof(b));
            o.buf = b; o.cap = sizeof(b); o.len = 0;
            err = lvmps_binding_encode(&r, &o, &d);
            m4_check(&g_ctx, "reject_kernel_component_without_kernel_material",
                     err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE
                     && d.detail != NULL
                     && (strcmp(d.detail, "binding.user_manages_kernel") == 0
                         || strcmp(d.detail, "binding.authority") == 0),
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&d));
        }

        /* checker/type authority in ModeGrant */
        r = mode_rec(0u, 0u, LV_MODE_SUBJECT_REL_NONE, LV_BINDING_AUTHORITY_CHECKER_PLUGIN);
        reject_record("reject_mode_grant_checker_plugin_authority", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "mode.plugin_declares");
        r = mode_rec(0u, 0u, LV_MODE_SUBJECT_REL_NONE, LV_BINDING_AUTHORITY_TYPE_PLUGIN);
        reject_record("reject_mode_grant_type_plugin_authority", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "mode.plugin_declares");
        r = mode_rec(0u, 0u, LV_MODE_SUBJECT_REL_SELF, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        reject_record("reject_mode_grant_self_relation", &r, LV_E_OUT_OF_SCOPE,
                      LV_REASON_OUT_OF_SCOPE, "mode.self_grant");

        /* TypeBinding: descending / duplicate pins, pin id hash mismatch, zero pins */
        r = type_rec(1);
        reject_record("reject_type_binding_unsorted_pins", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, NULL);
        r = type_rec(0);
        r.u.type.checker_pins[1] = r.u.type.checker_pins[0];
        reject_record("reject_type_binding_duplicate_pins", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, NULL);
        r = type_rec(0);
        r.u.type.checker_pins[0].checker_id_hash ^= 1u;
        reject_record("reject_type_binding_pin_id_hash_mismatch", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, NULL);
        r = type_rec(0);
        r.u.type.checker_pin_count = 0u;
        reject_record("reject_type_binding_zero_pins", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, NULL);
        r = type_rec(0);
        r.u.type.type_content_hash = 0u;
        reject_record("reject_type_binding_zero_content_hash", &r, LV_E_TYPE_MISMATCH,
                      LV_REASON_TYPE_MISMATCH, NULL);
    }

    /* ---- D. decode tamper / version / hash / truncation ---- */
    {
        r = auth_default_rec();
        olen = m4v_binding_canonical_write(&r, orc, sizeof(orc));
        /* baseline decode ok */
        memset(&dec, 0, sizeof(dec));
        bi.ptr = orc; bi.len = olen;
        err = lvmps_binding_decode(bi, &dec, &diag);
        m4_check(&g_ctx, "decode_baseline_ok", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
#define DEC_TAIL(tag, mutate, want_err, want_detail) do { \
            memcpy(buf, orc, olen); \
            mutate; \
            memset(&dec, 0x5A, sizeof(dec)); \
            bi.ptr = buf; bi.len = olen; \
            memset(&diag, 0, sizeof(diag)); \
            err = lvmps_binding_decode(bi, &dec, &diag); \
            int zeroed = 1; \
            for (size_t zi = 0; zi < sizeof(dec); zi++) if (((uint8_t *)&dec)[zi] != 0) { zeroed = 0; break; } \
            m4_check(&g_ctx, tag, err == want_err && diag.detail != NULL \
                     && strcmp(diag.detail, want_detail) == 0 && zeroed, \
                     "err=%s detail=%s zeroed=%d", lvmps_err_name(err), m4_diag_detail(&diag), zeroed); \
        } while (0)
        DEC_TAIL("decode_mutated_payload_fails_hash", buf[32] ^= 0x01u, LV_E_TYPE_MISMATCH, "binding.corrupt");
        DEC_TAIL("decode_mutated_trailing_hash_fails", buf[olen - 1u] ^= 0x01u, LV_E_TYPE_MISMATCH, "binding.corrupt");
        DEC_TAIL("decode_unknown_format_reports_version", { buf[0] = 2u; }, LV_E_TYPE_MISMATCH, "binding.version");
        DEC_TAIL("decode_unknown_record_version_reports_version", { buf[8] = 2u; }, LV_E_TYPE_MISMATCH, "binding.version");
        {
            memcpy(buf, orc, olen);
            memset(&dec, 0x5A, sizeof(dec));
            bi.ptr = buf; bi.len = olen - 1u;
            memset(&diag, 0, sizeof(diag));
            err = lvmps_binding_decode(bi, &dec, &diag);
            m4_check(&g_ctx, "decode_truncated_rejected",
                     err == LV_E_TYPE_MISMATCH && diag.detail != NULL
                     && strcmp(diag.detail, "binding.corrupt") == 0,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
        {
            memcpy(buf, orc, olen);
            buf[olen] = 0u;
            memset(&dec, 0x5A, sizeof(dec));
            bi.ptr = buf; bi.len = olen + 1u;
            memset(&diag, 0, sizeof(diag));
            err = lvmps_binding_decode(bi, &dec, &diag);
            m4_check(&g_ctx, "decode_trailing_byte_rejected",
                     err == LV_E_TYPE_MISMATCH && diag.detail != NULL
                     && strcmp(diag.detail, "binding.corrupt") == 0,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
        {
            /* unknown key scope with valid hash: mutate scope and recompute hash,
             * so only the key invariant can reject it. */
            memcpy(buf, orc, olen);
            buf[16] = 99u; /* key.scope at offset 16 */
            uint64_t h = m4v_fnv1a64(buf, olen - 8u);
            for (int i = 0; i < 8; i++) buf[olen - 8u + (size_t)i] = (uint8_t)((h >> (8 * i)) & 0xffu);
            memset(&dec, 0, sizeof(dec));
            bi.ptr = buf; bi.len = olen;
            memset(&diag, 0, sizeof(diag));
            err = lvmps_binding_decode(bi, &dec, &diag);
            m4_check(&g_ctx, "decode_unknown_scope_rejected_even_with_valid_hash",
                     err == LV_E_TYPE_MISMATCH && diag.detail != NULL
                     && (strcmp(diag.detail, "binding.scope") == 0
                         || strcmp(diag.detail, "binding.key") == 0
                         || strcmp(diag.detail, "binding.corrupt") == 0),
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
    }

    /* ---- E. validate state machine / expiry boundary / boot generation ---- */
    {
        lv_mono_time now;
        r = mode_rec(1000u, 5u, LV_MODE_SUBJECT_REL_NONE, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        memset(&now, 0, sizeof(now));
        now.boot_generation = 5u;
        now.ns = 999u;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, &now, &val, &diag);
        m4_check(&g_ctx, "validate_expiry_before_boundary_active",
                 err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
        now.ns = 1000u;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, &now, &val, &diag);
        m4_check(&g_ctx, "validate_expiry_at_boundary_expired",
                 err == LV_OK && val.state == LV_BINDING_STATE_EXPIRED,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
        now.ns = 100u;
        now.boot_generation = 6u;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, &now, &val, &diag);
        m4_check(&g_ctx, "validate_expiry_boot_generation_mismatch_expired",
                 err == LV_OK && val.state == LV_BINDING_STATE_EXPIRED,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
        /* REVOKED wins over expired */
        r.flags |= LV_BINDING_FLAG_REVOKED;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, &now, &val, &diag);
        m4_check(&g_ctx, "validate_revoked_precedence",
                 err == LV_OK && val.state == LV_BINDING_STATE_REVOKED,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
        /* now NULL with expiry -> E_INTERNAL binding.args */
        r = mode_rec(1000u, 5u, LV_MODE_SUBJECT_REL_NONE, LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "validate_expiry_requires_now",
                 err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL
                 && strcmp(m4_diag_detail(&diag), "binding.args") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        /* mismatched content hash -> corrupt */
        r = auth_default_rec();
        r.u.auth.provider_version = 9u; /* content changed, hash stale */
        r.content_hash = 0x1111u;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&r, NULL, &val, &diag);
        m4_check(&g_ctx, "validate_hash_mismatch_corrupt",
                 err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_TYPE_MISMATCH
                 && diag.detail != NULL && strcmp(diag.detail, "binding.corrupt") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        /* validate corrupt structural record with freshly computed hash: use
         * encode-rejected record (no content_hash) -> corrupt. */
        bad = auth_default_rec();
        bad.key.scope = 99u;
        memset(&val, 0, sizeof(val));
        err = lvmps_binding_validate(&bad, NULL, &val, &diag);
        m4_check(&g_ctx, "validate_bad_scope_corrupt",
                 err != LV_OK && val.state == LV_BINDING_STATE_CORRUPT,
                 "err=%s state=%u detail=%s", lvmps_err_name(err), val.state, m4_diag_detail(&diag));
    }

    /* ---- F. determinism: same record encodes identically twice ---- */
    {
        uint8_t b1[LVMPS_BINDING_MAX_BYTES], b2[LVMPS_BINDING_MAX_BYTES];
        lv_bytes_out o1, o2;
        r = type_rec(0);
        memset(&o1, 0, sizeof(o1)); memset(&o2, 0, sizeof(o2));
        o1.buf = b1; o1.cap = sizeof(b1);
        o2.buf = b2; o2.cap = sizeof(b2);
        err = lvmps_binding_encode(&r, &o1, &diag);
        lv_err err2 = lvmps_binding_encode(&r, &o2, &diag);
        m4_check(&g_ctx, "encode_deterministic_twice",
                 err == LV_OK && err2 == LV_OK && o1.len == o2.len
                 && memcmp(b1, b2, o1.len) == 0,
                 "err=%s/%s len=%zu/%zu", lvmps_err_name(err), lvmps_err_name(err2), o1.len, o2.len);
    }

    return m4_finish(&g_ctx);
}
