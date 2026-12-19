/* M4 binding helpers unit test: canonical encode/decode/content_hash/validate
 * for all four record kinds, state evaluation, flags acceptance and rejection
 * of reserved/invalid fields (pure public helper API; no plugin load). */
#include "m4_auth_test_util.h"

static lv_binding_record make_auth_default(void) {
    lv_binding_key key;
    lv_binding_record rec;
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = M4AU_REALM;
    key.domain = 42u;
    m4au_kernel_binding(&key, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u,
                        M4AU_ISSUER_HASH, (lv_cell_id){0u, 0u, 0u}, &rec);
    rec.record_generation = 1u;
    rec.issued_at_ns = 1234u;
    return rec;
}

static lv_binding_record make_mode_grant(uint32_t flags, uint64_t domain,
                                         uint32_t authority, uint64_t proof_len) {
    lv_binding_record rec;
    static uint8_t proof[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static uint8_t conds[4] = {9, 8, 7, 6};
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.flags = flags;
    rec.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec.key.realm = M4AU_REALM;
    rec.key.domain = domain;
    rec.record_generation = 1u;
    rec.issued_at_ns = 100u;
    rec.u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    rec.u.mode.authority = authority;
    rec.u.mode.scope_flags =
        (uint32_t)(LV_MODE_SCOPE_FLAG_CELL_ONLY |
                   LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE |
                   LV_MODE_SCOPE_FLAG_NO_DELEGATION);
    rec.u.mode.subject_relation = (uint32_t)LV_MODE_SUBJECT_REL_NONE;
    rec.u.mode.grantor_id_hash = UINT64_C(0x6772);
    rec.u.mode.grantor_cell = (lv_cell_id){M4AU_REALM, 7u, 1u};
    rec.u.mode.authority_binding_hash = 0u;
    rec.u.mode.conditions.ptr = conds;
    rec.u.mode.conditions.len = sizeof(conds);
    rec.u.mode.conditions_codec = 1u;
    rec.u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rec.u.mode.authority_proof.version = 1u;
    rec.u.mode.authority_proof.data = proof_len > 0u ? proof : NULL;
    rec.u.mode.authority_proof.len = proof_len;
    return rec;
}

static lv_binding_record make_type_binding(void) {
    lv_binding_record rec;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_TYPE_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.flags = 0u;
    rec.key.scope = (uint32_t)LV_BINDING_SCOPE_INSTANCE;
    rec.key.realm = M4AU_REALM;
    rec.key.instance = 9u;
    rec.record_generation = 1u;
    rec.issued_at_ns = 55u;
    rec.u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    rec.u.type.type_id = 3u;
    rec.u.type.type_version = 2u;
    rec.u.type.type_content_hash = UINT64_C(0x7A7A);
    rec.u.type.type_model_hash = UINT64_C(0x7B);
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
    rec.u.type.checker_pins[1].checker_version = 3u;
    rec.u.type.checker_pins[1].path_class = (uint32_t)LV_CHECKER_SLOW;
    rec.u.type.checker_pins[1].content_hash = UINT64_C(0xBB);
    return rec;
}

static int roundtrip_state(m4au_result *r, const char *name,
                           const lv_binding_record *rec, uint32_t expect_state) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out out;
    lv_bytes_in in;
    lv_binding_record dec;
    lv_binding_validation val;
    lv_mono_time now;
    lv_bytes_out small;
    uint8_t tiny[4];
    lv_err e1, e2, e3, e4;
    uint64_t expect_hash;
    int ok;

    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = sizeof(buf);
    e1 = lvmps_binding_encode(rec, &out, NULL);
    memset(&small, 0, sizeof(small));
    small.buf = tiny;
    small.cap = sizeof(tiny);
    e2 = lvmps_binding_encode(rec, &small, NULL);
    memset(&dec, 0, sizeof(dec));
    in.ptr = buf;
    in.len = out.len;
    e3 = lvmps_binding_decode(in, &dec, NULL);
    memset(&now, 0, sizeof(now));
    now.ns = 2000u;
    now.boot_generation = lvmps_boot_generation();
    memset(&val, 0, sizeof(val));
    e4 = lvmps_binding_validate(&dec, &now, &val, NULL);
    expect_hash = (e1 == LV_OK && out.len >= 8u)
                      ? lvmps_fnv1a64(buf, out.len - 8u)
                      : 0u;
    ok = e1 == LV_OK && e2 == LV_E_ARENA_FULL && small.len == out.len &&
         e3 == LV_OK && e4 == LV_OK && val.state == expect_state &&
         dec.kind == rec->kind &&
         dec.key.domain == rec->key.domain &&
         dec.key.domain == rec->key.domain &&
         dec.content_hash == expect_hash &&
         lvmps_binding_content_hash(rec) == expect_hash;
    m4au_check(r, name, ok,
               "enc=%s short=%s(%zu/%zu) dec=%s val=%s state=%u hash=%llx exp=%llx",
               lvmps_err_name(e1), lvmps_err_name(e2), small.len, out.len,
               lvmps_err_name(e3), lvmps_err_name(e4), val.state,
               (unsigned long long)dec.content_hash,
               (unsigned long long)expect_hash);
    return ok;
}

static int roundtrip(m4au_result *r, const char *name,
                     const lv_binding_record *rec) {
    return roundtrip_state(r, name, rec, (uint32_t)LV_BINDING_STATE_ACTIVE);
}

static void expect_tamper_rejected(m4au_result *r, const char *name,
                                   const lv_binding_record *rec,
                                   size_t flip_index) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    lv_bytes_out out;
    lv_bytes_in in;
    lv_binding_record dec;
    lv_err err;
    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = sizeof(buf);
    if (lvmps_binding_encode(rec, &out, NULL) != LV_OK) {
        m4au_check(r, name, 0, "encode failed");
        return;
    }
    buf[flip_index] ^= 0x01u;
    in.ptr = buf;
    in.len = out.len;
    err = lvmps_binding_decode(in, &dec, NULL);
    m4au_check(r, name, err == LV_E_TYPE_MISMATCH,
               "err=%s", lvmps_err_name(err));
}

int main(void) {
    m4au_result r;
    lv_binding_record rec;
    lv_binding_validation val;
    lv_mono_time now;
    lv_binding_key key;
    lv_err err;

    memset(&r, 0, sizeof(r));
    memset(&now, 0, sizeof(now));
    now.ns = 1000u;
    now.boot_generation = lvmps_boot_generation();

    /* 1. explicit kernel default auth binding roundtrip */
    rec = make_auth_default();
    roundtrip(&r, "auth_kernel_default_roundtrip", &rec);
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "auth_default_active",
               err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE &&
                   val.content_hash == lvmps_binding_content_hash(&rec),
               "err=%s state=%u", lvmps_err_name(err), val.state);

    /* 2. REVOKED flag accepted and reported */
    rec = make_auth_default();
    rec.flags |= LV_BINDING_FLAG_REVOKED;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "auth_revoked_flag_accepted",
               err == LV_OK && val.state == LV_BINDING_STATE_REVOKED &&
                   val.content_hash != 0u,
               "err=%s state=%u", lvmps_err_name(err), val.state);
    roundtrip_state(&r, "auth_revoked_roundtrip", &rec,
                    (uint32_t)LV_BINDING_STATE_REVOKED);

    /* 3. expiry: now >= expires -> EXPIRED; other boot generation -> EXPIRED;
     * missing now -> E_INTERNAL. */
    rec = make_auth_default();
    rec.expires_at_ns = 500u;
    rec.boot_generation = now.boot_generation;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    {
        lv_mono_time other = now;
        lv_binding_validation v2;
        lv_binding_validation v3;
        other.boot_generation = now.boot_generation + 1u;
        err = lvmps_binding_validate(&rec, &now, &val, NULL);
        {
            lv_err e2 = lvmps_binding_validate(&rec, &other, &v2, NULL);
            lv_err e3 = lvmps_binding_validate(&rec, NULL, &v3, NULL);
            m4au_check(&r, "auth_expiry_states",
                       err == LV_OK &&
                           val.state == LV_BINDING_STATE_EXPIRED &&
                           e2 == LV_OK &&
                           v2.state == LV_BINDING_STATE_EXPIRED &&
                           e3 == LV_E_INTERNAL,
                       "e=%s state=%u e2=%s state2=%u e3=%s",
                       lvmps_err_name(err), val.state, lvmps_err_name(e2),
                       v2.state, lvmps_err_name(e3));
        }
    }

    /* 4. DOMAIN{0}: only kernel-material records accepted. */
    rec = make_mode_grant((uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL, 0u,
                          (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH, 0u);
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    roundtrip(&r, "mode_kernel_material_domain0_accepted", &rec);
    m4au_check(&r, "mode_kernel_material_domain0_valid",
               err == LV_OK && val.state == LV_BINDING_STATE_ACTIVE,
               "err=%s detail=%s", lvmps_err_name(err),
               val.state == LV_BINDING_STATE_ACTIVE ? "-" : "invalid");
    rec = make_mode_grant(0u, 0u, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                          0u);
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "mode_nonmaterial_domain0_rejected",
               err == LV_E_TYPE_MISMATCH &&
                   val.state == LV_BINDING_STATE_CORRUPT,
               "err=%s state=%u", lvmps_err_name(err), val.state);
    rec = make_mode_grant(0u, 42u, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                          0u);
    roundtrip(&r, "mode_domain_nonzero_accepted", &rec);

    /* 5. MODE_GRANT with legal scope/subject flags + REVOKED accepted;
     * reserved scope bit rejected. */
    rec = make_mode_grant((uint32_t)LV_BINDING_FLAG_REVOKED, 42u,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u);
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "mode_revoked_flag_accepted",
               err == LV_OK && val.state == LV_BINDING_STATE_REVOKED,
               "err=%s state=%u", lvmps_err_name(err), val.state);
    rec = make_mode_grant(0u, 42u, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                          0u);
    rec.u.mode.scope_flags |= 1u << 7;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "mode_reserved_scope_flag_rejected",
               err == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(err));
    rec = make_mode_grant(0u, 42u, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                          0u);
    rec.u.mode.subject_relation = (uint32_t)LV_MODE_SUBJECT_REL_SELF;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "mode_self_grant_rejected", err == LV_E_OUT_OF_SCOPE,
               "err=%s", lvmps_err_name(err));

    /* 6. Type binding with checker pins: roundtrip + ordering/hash checks. */
    rec = make_type_binding();
    roundtrip(&r, "type_binding_roundtrip", &rec);
    rec = make_type_binding();
    rec.u.type.checker_pins[0].checker_id = "checker.c";
    rec.u.type.checker_pins[0].checker_id_hash =
        lvmps_fnv1a64("checker.c", strlen("checker.c"));
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "type_pins_order_rejected", err == LV_E_TYPE_MISMATCH,
               "err=%s", lvmps_err_name(err));
    rec = make_type_binding();
    rec.u.type.checker_pins[0].checker_id_hash ^= 1u;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "type_pin_hash_mismatch_rejected",
               err == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(err));

    /* 7. Reserved record flags rejected; unknown version/format rejected. */
    rec = make_auth_default();
    rec.flags |= 1u << 6;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "reserved_record_flag_rejected", err == LV_E_INTERNAL,
               "err=%s", lvmps_err_name(err));
    rec = make_auth_default();
    rec.record_version = 2u;
    {
        lv_diag vd;
        lvmps_diag_clear(&vd);
        err = lvmps_binding_validate(&rec, &now, &val, &vd);
        m4au_check(&r, "unknown_record_version_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       val.reason == LV_REASON_VERSION_MISMATCH &&
                       vd.reason == LV_REASON_VERSION_MISMATCH,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(val.reason));
    }
    rec = make_auth_default();
    rec.record_generation = 0u;
    err = lvmps_binding_encode(&(lv_binding_record){0}, &(lv_bytes_out){0},
                               NULL);
    {
        uint8_t buf[LVMPS_BINDING_MAX_BYTES];
        lv_bytes_out o;
        memset(&o, 0, sizeof(o));
        o.buf = buf;
        o.cap = sizeof(buf);
        err = lvmps_binding_encode(&rec, &o, NULL);
        m4au_check(&r, "zero_generation_encode_rejected", err == LV_E_INTERNAL,
                   "err=%s", lvmps_err_name(err));
    }

    /* 8. User plugin binding rules: kernel id, proof, self-binding. */
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = M4AU_REALM;
    key.domain = 42u;
    m4au_user_binding(&key, "kplug.kernel_auth", 1u, (uint32_t)LV_AUTH_FAST,
                      0u, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      UINT64_C(0xB0B), (lv_cell_id){0u, 0u, 0u}, NULL, 0u,
                      &rec);
    rec.record_generation = 1u;
    rec.issued_at_ns = 10u;
    err = lvmps_binding_validate(&rec, &now, &val, NULL);
    m4au_check(&r, "user_provider_kernel_id_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   val.state == LV_BINDING_STATE_CORRUPT,
               "err=%s", lvmps_err_name(err));
    {
        static const uint8_t proof[3] = {1, 2, 3};
        m4au_user_binding(&key, "user.auth.provider", 2u,
                          (uint32_t)LV_AUTH_SLOW,
                          (uint32_t)LV_AUTH_M4_CAP_CROSS_OBJECT,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          UINT64_C(0xB0B), (lv_cell_id){0u, 0u, 0u}, NULL, 0u,
                          &rec);
        rec.record_generation = 1u;
        rec.issued_at_ns = 10u;
        err = lvmps_binding_validate(&rec, &now, &val, NULL);
        m4au_check(&r, "user_plugin_missing_proof_rejected",
                   err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
        m4au_user_binding(&key, "user.auth.provider", 2u,
                          (uint32_t)LV_AUTH_FAST,
                          (uint32_t)LV_AUTH_M4_CAP_CROSS_OBJECT,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          lvmps_fnv1a64("user.auth.provider",
                                        strlen("user.auth.provider")),
                          (lv_cell_id){0u, 0u, 0u}, proof, sizeof(proof),
                          &rec);
        rec.record_generation = 1u;
        rec.issued_at_ns = 10u;
        err = lvmps_binding_validate(&rec, &now, &val, NULL);
        m4au_check(&r, "user_plugin_self_binding_rejected",
                   err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
        m4au_user_binding(&key, "user.auth.provider", 2u,
                          (uint32_t)LV_AUTH_FAST,
                          (uint32_t)LV_AUTH_M4_CAP_CROSS_OBJECT,
                          (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                          UINT64_C(0xB0B), (lv_cell_id){0u, 0u, 0u}, proof,
                          sizeof(proof), &rec);
        rec.record_generation = 1u;
        rec.issued_at_ns = 10u;
        roundtrip(&r, "user_plugin_valid_roundtrip", &rec);
        rec.u.auth.provider_caps |= 1u << 9;
        err = lvmps_binding_validate(&rec, &now, &val, NULL);
        m4au_check(&r, "user_plugin_reserved_cap_rejected",
                   err == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(err));
    }

    /* 9. KERNEL_COMPONENT binding requires kernel material + kernel path; user
     * binding for it is rejected specifically. */
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    key.realm = M4AU_REALM;
    key.component_id_hash = 77u;
    key.component_version = 1u;
    m4au_kernel_binding(&key, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                        (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL,
                        UINT64_C(0x4B45524E454C), (lv_cell_id){0u, 0u, 0u},
                        &rec);
    rec.record_generation = 1u;
    rec.issued_at_ns = 10u;
    roundtrip(&r, "kernel_component_default_roundtrip", &rec);
    {
        static const uint8_t proof[2] = {5, 6};
        m4au_user_binding(&key, "user.auth.provider", 1u,
                          (uint32_t)LV_AUTH_FAST, 0u,
                          (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                          UINT64_C(0xB0B), (lv_cell_id){0u, 0u, 0u}, proof,
                          sizeof(proof), &rec);
        rec.record_generation = 1u;
        rec.issued_at_ns = 10u;
        err = lvmps_binding_validate(&rec, &now, &val, NULL);
        m4au_check(&r, "user_kernel_component_rejected",
                   err == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(err));
    }

    /* 10. Tamper/truncation/trailing rejection. */
    rec = make_auth_default();
    expect_tamper_rejected(&r, "tamper_header_rejected", &rec, 5u);
    expect_tamper_rejected(&r, "tamper_payload_rejected", &rec, 70u);
    {
        uint8_t buf[LVMPS_BINDING_MAX_BYTES + 8u];
        lv_bytes_out out;
        lv_bytes_in in;
        lv_binding_record dec;
        lv_err e1, e2;
        memset(&out, 0, sizeof(out));
        out.buf = buf;
        out.cap = sizeof(buf);
        (void)lvmps_binding_encode(&rec, &out, NULL);
        in.ptr = buf;
        in.len = out.len - 1u;
        e1 = lvmps_binding_decode(in, &dec, NULL);
        buf[out.len] = 0u;
        in.len = out.len + 1u;
        e2 = lvmps_binding_decode(in, &dec, NULL);
        m4au_check(&r, "truncated_and_trailing_rejected",
                   e1 == LV_E_TYPE_MISMATCH && e2 == LV_E_TYPE_MISMATCH,
                   "trunc=%s trailing=%s", lvmps_err_name(e1),
                   lvmps_err_name(e2));
    }

    /* 11. content_hash helpers: NULL/unknown -> 0; changing a field changes
     * the digest. */
    {
        lv_binding_record a = make_auth_default();
        lv_binding_record b = make_auth_default();
        uint64_t h0 = lvmps_binding_content_hash(NULL);
        uint64_t h1 = lvmps_binding_content_hash(&a);
        uint64_t h2;
        b.u.auth.provider_version = 2u;
        h2 = lvmps_binding_content_hash(&b);
        m4au_check(&r, "content_hash_sensitivity",
                   h0 == 0u && h1 != 0u && h1 != h2,
                   "h0=%llx h1=%llx h2=%llx", (unsigned long long)h0,
                   (unsigned long long)h1, (unsigned long long)h2);
    }

    /* 12. Disposal binding: default and plugin roundtrip. */
    {
        lv_binding_record d;
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        d.kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
        d.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
        d.key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        d.key.realm = M4AU_REALM;
        d.key.domain = 42u;
        d.record_generation = 1u;
        d.issued_at_ns = 10u;
        d.u.disposal.disposal_kind =
            (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
        d.u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        d.u.disposal.issuer_id_hash = M4AU_ISSUER_HASH;
        roundtrip(&r, "disposal_default_roundtrip", &d);
    }

    return m4au_finish(&r, "m4_binding_codec_test");
}