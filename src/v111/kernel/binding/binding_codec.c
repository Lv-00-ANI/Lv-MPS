/* lv-MPS v1.11 binding canonical codec and self-contained validation (M4).
 *
 * Implements kernel/binding.h: lvmps_binding_content_hash, lvmps_binding_encode,
 * lvmps_binding_decode and lvmps_binding_validate. Canonical layout is
 * little-endian, no padding, with a trailing FNV-1a 64 content_hash over all
 * preceding bytes (see binding.h). Pure functions: no allocation, no I/O, no
 * lock. Encode/decode/validate do not consult external authority records;
 * relative authority is enforced by the services (auth/mode/store).
 */
#include <lvmps/kernel/binding.h>

#include <lvmps/kernel/constraint.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>

#include <string.h>

#include "../../internal/binding/binding_internal.h"

#define BIND_MAX LVMPS_BINDING_MAX_BYTES

/* ------------------------------------------------------------- tiny writer */

typedef struct bind_writer {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool overflow;
} bind_writer;

static void bw_u32(bind_writer *w, uint32_t v) {
    uint32_t i;
    if (w->overflow || w->len + 4u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 4u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 4u;
}

static void bw_u64(bind_writer *w, uint64_t v) {
    uint32_t i;
    if (w->overflow || w->len + 8u > w->cap) {
        w->overflow = true;
        return;
    }
    for (i = 0u; i < 8u; ++i) {
        w->buf[w->len + i] = (uint8_t)(v >> (8u * i));
    }
    w->len += 8u;
}

static void bw_bytes(bind_writer *w, const uint8_t *data, size_t len) {
    size_t i;
    if (len > 0xFFFFFFFFu || w->overflow || w->len + 4u + len > w->cap) {
        w->overflow = true;
        return;
    }
    bw_u32(w, (uint32_t)len);
    if (w->overflow || len == 0u) {
        return;
    }
    for (i = 0u; i < len; ++i) {
        w->buf[w->len + i] = data[i];
    }
    w->len += len;
}

static void bw_evidence(bind_writer *w, const lv_evidence *ev) {
    const uint8_t *data = ev->data;
    if (ev->len > 0u && data == NULL) {
        w->overflow = true;
        return;
    }
    bw_u32(w, ev->kind);
    bw_u32(w, ev->version);
    bw_u64(w, ev->digest);
    bw_bytes(w, data, ev->len);
}

/* ------------------------------------------------------------- tiny reader */

typedef struct bind_reader {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    bool bad;
} bind_reader;

static uint32_t br_u32(bind_reader *r) {
    uint32_t v = 0u;
    uint32_t i;
    if (r->bad || r->pos + 4u > r->len) {
        r->bad = true;
        return 0u;
    }
    for (i = 0u; i < 4u; ++i) {
        v |= (uint32_t)r->buf[r->pos + i] << (8u * i);
    }
    r->pos += 4u;
    return v;
}

static uint64_t br_u64(bind_reader *r) {
    uint64_t v = 0u;
    uint32_t i;
    if (r->bad || r->pos + 8u > r->len) {
        r->bad = true;
        return 0u;
    }
    for (i = 0u; i < 8u; ++i) {
        v |= (uint64_t)r->buf[r->pos + i] << (8u * i);
    }
    r->pos += 8u;
    return v;
}

/* Returns a borrowed pointer into the input; *out_len receives the length. */
static const uint8_t *br_bytes(bind_reader *r, size_t *out_len) {
    uint32_t len = br_u32(r);
    const uint8_t *p;
    if (r->bad || (size_t)len > r->len - r->pos) {
        r->bad = true;
        *out_len = 0u;
        return NULL;
    }
    p = r->buf + r->pos;
    r->pos += (size_t)len;
    *out_len = (size_t)len;
    return p;
}

static void br_evidence(bind_reader *r, lv_evidence *ev) {
    size_t len = 0u;
    const uint8_t *p;
    memset(ev, 0, sizeof(*ev));
    ev->kind = br_u32(r);
    ev->version = br_u32(r);
    ev->digest = br_u64(r);
    p = br_bytes(r, &len);
    if (r->bad || len > LVMPS_BINDING_PROOF_MAX) {
        r->bad = true;
        return;
    }
    ev->data = p;
    ev->len = len;
    ev->flags = 0u;
    ev->reserved = 0u;
}

/* ------------------------------------------------------------ diagnostics */

static lv_err bfail(lv_diag *diag, lv_err err, lv_reason reason,
                    const char *loc, const char *detail) {
    lvmps_binding_diag_set(diag, err, reason, loc, detail);
    return err;
}

/* ----------------------------------------------------------- key checking */

uint64_t lvmps_binding_hash_str(const char *s) {
    if (s == NULL) {
        return 0u;
    }
    return lvmps_fnv1a64(s, strlen(s));
}

bool lvmps_binding_key_all_zero(const lv_binding_key *key) {
    lv_binding_key z;
    if (key == NULL) {
        return true;
    }
    memset(&z, 0, sizeof(z));
    return memcmp(key, &z, sizeof(z)) == 0;
}

bool lvmps_binding_key_equal(const lv_binding_key *a, const lv_binding_key *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    return a->scope == b->scope && a->reserved == b->reserved &&
           a->realm == b->realm && a->domain == b->domain &&
           a->cell.realm == b->cell.realm &&
           a->cell.instance == b->cell.instance &&
           a->cell.generation == b->cell.generation &&
           a->instance == b->instance &&
           a->component_id_hash == b->component_id_hash &&
           a->component_version == b->component_version &&
           a->reserved2 == b->reserved2;
}

static bool binding_kind_known(uint32_t kind) {
    return kind == (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
           kind == (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING ||
           kind == (uint32_t)LV_BINDING_KIND_MODE_GRANT ||
           kind == (uint32_t)LV_BINDING_KIND_TYPE_BINDING;
}

static bool binding_scope_known(uint32_t scope) {
    return scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN ||
           scope == (uint32_t)LV_BINDING_SCOPE_COMPONENT ||
           scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT ||
           scope == (uint32_t)LV_BINDING_SCOPE_CELL ||
           scope == (uint32_t)LV_BINDING_SCOPE_INSTANCE;
}

/* Validate key scope/field combination for the record kind. */
lv_err lvmps_binding_key_check(uint32_t kind, const lv_binding_key *key,
                               lv_diag *diag) {
    bool auth_like;
    bool mode_like;
    if (key == NULL) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, "binding.key.args",
                     LVMPS_BINDING_DETAIL_ARGS);
    }
    if (key->reserved != 0u || key->reserved2 != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.key.reserved", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (!binding_kind_known(kind)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.key.kind", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (!binding_scope_known(key->scope)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.key.scope", LVMPS_BINDING_DETAIL_SCOPE);
    }
    auth_like = kind == (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
                kind == (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    mode_like = kind == (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    if ((auth_like || mode_like) &&
        (key->scope == (uint32_t)LV_BINDING_SCOPE_INSTANCE)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.key.scope_for_kind", LVMPS_BINDING_DETAIL_SCOPE);
    }
    if (kind == (uint32_t)LV_BINDING_KIND_TYPE_BINDING &&
        key->scope != (uint32_t)LV_BINDING_SCOPE_INSTANCE &&
        key->scope != (uint32_t)LV_BINDING_SCOPE_CELL) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.key.scope_for_kind", LVMPS_BINDING_DETAIL_SCOPE);
    }
    switch (key->scope) {
    case LV_BINDING_SCOPE_DOMAIN:
        if (key->realm == 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.domain", LVMPS_BINDING_DETAIL_KEY);
        }
        /* domain == 0 is the kernel realm; only kernel-material records may
         * use it (checked in record_check where flags are known). */
        if (!lvmps_cell_id_valid(key->cell) && key->cell.realm != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.domain_cell", LVMPS_BINDING_DETAIL_KEY);
        }
        if (key->cell.realm != 0u || key->cell.instance != 0u ||
            key->cell.generation != 0u || key->instance != 0u ||
            key->component_id_hash != 0u || key->component_version != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.domain_fields", LVMPS_BINDING_DETAIL_KEY);
        }
        break;
    case LV_BINDING_SCOPE_COMPONENT:
        if (key->realm == 0u || key->domain == 0u ||
            key->component_id_hash == 0u || key->component_version == 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.component", LVMPS_BINDING_DETAIL_KEY);
        }
        if (key->cell.realm != 0u || key->cell.instance != 0u ||
            key->cell.generation != 0u || key->instance != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.component_fields", LVMPS_BINDING_DETAIL_KEY);
        }
        break;
    case LV_BINDING_SCOPE_KERNEL_COMPONENT:
        if (key->realm == 0u || key->component_id_hash == 0u ||
            key->component_version == 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.kernel_component", LVMPS_BINDING_DETAIL_KEY);
        }
        if (key->cell.realm != 0u || key->cell.instance != 0u ||
            key->cell.generation != 0u || key->instance != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.kernel_component_fields",
                         LVMPS_BINDING_DETAIL_KEY);
        }
        break;
    case LV_BINDING_SCOPE_CELL:
        if (!lvmps_cell_id_valid(key->cell) ||
            key->realm != key->cell.realm) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.cell", LVMPS_BINDING_DETAIL_KEY);
        }
        if (key->instance != 0u || key->component_id_hash != 0u ||
            key->component_version != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.cell_fields", LVMPS_BINDING_DETAIL_KEY);
        }
        break;
    case LV_BINDING_SCOPE_INSTANCE:
        if (key->realm == 0u || key->instance == 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.instance", LVMPS_BINDING_DETAIL_KEY);
        }
        if (key->cell.realm != 0u || key->cell.instance != 0u ||
            key->cell.generation != 0u || key->component_id_hash != 0u ||
            key->component_version != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.key.instance_fields", LVMPS_BINDING_DETAIL_KEY);
        }
        break;
    default:
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.key.scope_default", LVMPS_BINDING_DETAIL_SCOPE);
    }
    return LV_OK;
}

/* -------------------------------------------------- kind payload checking */

static bool issuer_cell_ok(lv_cell_id cell) {
    return lvmps_cell_id_valid(cell) ||
           (cell.realm == 0u && cell.instance == 0u && cell.generation == 0u);
}

static bool proof_ok(const lv_evidence *ev, lv_diag *diag, bool require) {
    if (ev->flags != 0u || ev->reserved != 0u) {
        bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, "binding.proof.flags",
              LVMPS_BINDING_DETAIL_ARGS);
        return false;
    }
    if (ev->len > LVMPS_BINDING_PROOF_MAX ||
        (ev->len > 0u && ev->data == NULL)) {
        bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
              "binding.proof.bounds", LVMPS_BINDING_DETAIL_CORRUPT);
        return false;
    }
    if (require && ev->len == 0u) {
        bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
              "binding.proof.required", LVMPS_BINDING_DETAIL_AUTHORITY);
        return false;
    }
    return true;
}

static bool authority_in(uint32_t authority, const uint32_t *allowed,
                         size_t n) {
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (authority == allowed[i]) {
            return true;
        }
    }
    return false;
}

static lv_err auth_payload_check(const lv_binding_record *rec, lv_diag *diag) {
    const lv_auth_binding_payload *a = &rec->u.auth;
    bool kernel_scope = rec->key.scope ==
                        (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    bool kernel_material = (rec->flags & LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u;
    static const uint32_t non_kernel_auth[] = {
        LV_BINDING_AUTHORITY_DOMAIN_OWNER, LV_BINDING_AUTHORITY_ASSEMBLY,
        LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN};
    static const uint32_t all_auth[] = {
        LV_BINDING_AUTHORITY_KERNEL_PATH, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
        LV_BINDING_AUTHORITY_ASSEMBLY, LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN};
    static const uint32_t user_auth[] = {
        LV_BINDING_AUTHORITY_DOMAIN_OWNER, LV_BINDING_AUTHORITY_ASSEMBLY,
        LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN};

    if (a->reserved != 0u || a->reserved2 != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.auth.reserved", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (a->auth_kind != (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT &&
        a->auth_kind != (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.auth.kind", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (a->issuer_id_hash == 0u || !issuer_cell_ok(a->issuer_cell)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.auth.issuer", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (!proof_ok(&a->authority_proof, diag, false)) {
        return LV_E_TYPE_MISMATCH;
    }

    if (kernel_scope && a->auth_kind !=
                            (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.kernel_user",
                     LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL);
    }
    if (kernel_material && a->authority != LV_BINDING_AUTHORITY_KERNEL_PATH) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.kernel_material_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (a->authority == LV_BINDING_AUTHORITY_KERNEL_PATH && !kernel_material) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.kernel_path_user_scope",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (kernel_scope && a->authority != LV_BINDING_AUTHORITY_KERNEL_PATH) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.kernel_component_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (!kernel_material && a->authority == LV_BINDING_AUTHORITY_CHECKER_PLUGIN) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.checker_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (!kernel_material && a->authority == LV_BINDING_AUTHORITY_TYPE_PLUGIN) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.auth.type_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }

    if (a->auth_kind == (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
        if (a->provider_id_hash != LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH ||
            a->provider_version == 0u ||
            a->provider_api_version != LVMPS_AUTH_API_VERSION ||
            a->provider_path_class != (uint32_t)LV_AUTH_FAST ||
            a->provider_caps != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.auth.default_provider",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        if (!authority_in(a->authority, all_auth, sizeof(all_auth) /
                                                  sizeof(all_auth[0]))) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.auth.default_authority",
                         LVMPS_BINDING_DETAIL_AUTHORITY);
        }
        if (kernel_scope && !kernel_material) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.auth.kernel_flags",
                         LVMPS_BINDING_DETAIL_AUTHORITY);
        }
    } else {
        if (kernel_scope ||
            a->provider_id_hash == 0u ||
            a->provider_id_hash == LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.auth.user_provider_id",
                         kernel_scope ? LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL
                                      : LVMPS_BINDING_DETAIL_USER_REPLACES_KERNEL);
        }
        if (a->provider_version == 0u ||
            a->provider_api_version != LVMPS_AUTH_API_VERSION ||
            (a->provider_path_class != (uint32_t)LV_AUTH_FAST &&
             a->provider_path_class != (uint32_t)LV_AUTH_SLOW) ||
            (a->provider_caps & (uint32_t)LV_AUTH_M4_CAP_RESERVED_MASK) != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.auth.user_provider_fields",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        if (!authority_in(a->authority, non_kernel_auth,
                          sizeof(non_kernel_auth) / sizeof(non_kernel_auth[0])) ||
            !authority_in(a->authority, user_auth,
                          sizeof(user_auth) / sizeof(user_auth[0]))) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.auth.user_authority",
                         LVMPS_BINDING_DETAIL_AUTHORITY);
        }
        if (a->authority == LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
            if (a->authority_proof.len == 0u) {
                return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             "binding.auth.plugin_proof",
                             LVMPS_BINDING_DETAIL_AUTHORITY);
            }
            if (a->provider_id_hash == a->issuer_id_hash) {
                return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             "binding.auth.self_binding",
                             LVMPS_BINDING_DETAIL_SELF_BINDING);
            }
        }
    }
    return LV_OK;
}

static lv_err disposal_payload_check(const lv_binding_record *rec,
                                     lv_diag *diag) {
    const lv_disposal_binding_payload *d = &rec->u.disposal;
    bool kernel_scope = rec->key.scope ==
                        (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    bool kernel_material = (rec->flags & LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u;
    static const uint32_t all_authorities[] = {
        LV_BINDING_AUTHORITY_KERNEL_PATH, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
        LV_BINDING_AUTHORITY_ASSEMBLY, LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN};
    static const uint32_t user_authorities[] = {
        LV_BINDING_AUTHORITY_DOMAIN_OWNER, LV_BINDING_AUTHORITY_ASSEMBLY,
        LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN};

    if (d->reserved != 0u || d->reserved2 != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.disposal.reserved", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (d->disposal_kind != (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT &&
        d->disposal_kind != (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.disposal.kind", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (d->issuer_id_hash == 0u || !issuer_cell_ok(d->issuer_cell)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.disposal.issuer", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (!proof_ok(&d->authority_proof, diag, false)) {
        return LV_E_TYPE_MISMATCH;
    }
    if (kernel_material && d->authority != LV_BINDING_AUTHORITY_KERNEL_PATH) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.disposal.kernel_material_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (d->authority == LV_BINDING_AUTHORITY_KERNEL_PATH && !kernel_material) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.disposal.kernel_path_user_scope",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (kernel_scope &&
        (d->disposal_kind != (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT ||
         d->authority != LV_BINDING_AUTHORITY_KERNEL_PATH || !kernel_material)) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.disposal.kernel_scope",
                     kernel_scope && d->disposal_kind ==
                                         (uint32_t)LV_BINDING_DISPOSAL_PLUGIN
                         ? LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL
                         : LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (d->disposal_kind == (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT) {
        if (d->provider_id_hash != 0u || d->provider_version != 0u ||
            d->provider_api_version != 0u || d->provider_path_class != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.disposal.default_provider",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        if (!authority_in(d->authority, all_authorities,
                          sizeof(all_authorities) / sizeof(all_authorities[0]))) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.disposal.default_authority",
                         LVMPS_BINDING_DETAIL_AUTHORITY);
        }
    } else {
        if (kernel_scope || d->provider_id_hash == 0u ||
            d->provider_version == 0u ||
            d->provider_api_version != LVMPS_DISPOSAL_API_VERSION ||
            (d->provider_path_class != (uint32_t)LV_DISPOSAL_FAST &&
             d->provider_path_class != (uint32_t)LV_DISPOSAL_SLOW)) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.disposal.plugin_fields",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        if (!authority_in(d->authority, user_authorities,
                          sizeof(user_authorities) / sizeof(user_authorities[0]))) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.disposal.user_authority",
                         LVMPS_BINDING_DETAIL_AUTHORITY);
        }
        if (d->authority == LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
            if (d->authority_proof.len == 0u) {
                return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             "binding.disposal.plugin_proof",
                             LVMPS_BINDING_DETAIL_AUTHORITY);
            }
            if (d->provider_id_hash == d->issuer_id_hash) {
                return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                             "binding.disposal.self_binding",
                             LVMPS_BINDING_DETAIL_SELF_BINDING);
            }
        }
    }
    return LV_OK;
}

static lv_err mode_payload_check(const lv_binding_record *rec, lv_diag *diag) {
    const lv_mode_grant_payload *m = &rec->u.mode;
    bool kernel_scope = rec->key.scope ==
                        (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    bool kernel_material = (rec->flags & LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u;

    if (m->reserved != 0u || m->reserved2 != 0u || m->reserved3 != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.mode.reserved", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (m->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.mode.value", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if ((m->scope_flags & (uint32_t)LV_MODE_SCOPE_FLAG_RESERVED_MASK) != 0u ||
        (m->subject_relation &
         (uint32_t)LV_MODE_SUBJECT_REL_RESERVED_MASK) != 0u) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.mode.flags", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (m->grantor_id_hash == 0u || !issuer_cell_ok(m->grantor_cell)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.mode.grantor", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (m->conditions.len > LVMPS_BINDING_CONDITIONS_MAX ||
        (m->conditions.len > 0u && m->conditions.ptr == NULL) ||
        (m->conditions.len == 0u) != (m->conditions_codec == 0u)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.mode.conditions", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (!proof_ok(&m->authority_proof, diag, false)) {
        return LV_E_TYPE_MISMATCH;
    }
    if (m->authority == LV_BINDING_AUTHORITY_CHECKER_PLUGIN ||
        m->authority == LV_BINDING_AUTHORITY_TYPE_PLUGIN) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.mode.plugin_declares", "mode.plugin_declares");
    }
    if (kernel_scope &&
        (m->authority != LV_BINDING_AUTHORITY_KERNEL_PATH || !kernel_material)) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.mode.kernel_scope",
                     m->authority != LV_BINDING_AUTHORITY_KERNEL_PATH
                         ? LVMPS_BINDING_DETAIL_AUTHORITY
                         : LVMPS_BINDING_DETAIL_KERNEL_COMPONENT);
    }
    if (kernel_material && m->authority != LV_BINDING_AUTHORITY_KERNEL_PATH) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.mode.kernel_material_authority",
                     LVMPS_BINDING_DETAIL_AUTHORITY);
    }
    if (!kernel_material) {
        if (m->authority != LV_BINDING_AUTHORITY_DOMAIN_OWNER &&
            m->authority != LV_BINDING_AUTHORITY_ASSEMBLY &&
            m->authority != LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.mode.user_authority",
                         m->authority == LV_BINDING_AUTHORITY_KERNEL_PATH
                             ? "mode.user_authority_required"
                             : LVMPS_BINDING_DETAIL_AUTHORITY);
        }
    }
    if ((m->subject_relation & (uint32_t)LV_MODE_SUBJECT_REL_SELF) != 0u) {
        return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                     "binding.mode.self_grant", "mode.self_grant");
    }
    if (m->authority == LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
        if ((m->subject_relation &
             ((uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR |
              (uint32_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR)) != 0u) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.mode.self_grant_relation", "mode.self_grant");
        }
        if (m->authority_binding_hash == 0u ||
            m->authority_proof.len == 0u) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.mode.owner_basis", "mode.owner_basis");
        }
        if (rec->key.scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
            lvmps_cell_id_valid(m->grantor_cell) &&
            m->grantor_cell.realm == rec->key.cell.realm &&
            m->grantor_cell.instance == rec->key.cell.instance &&
            m->grantor_cell.generation == rec->key.cell.generation) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.mode.self_grant_cell", "mode.self_grant");
        }
        if (rec->key.scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT &&
            m->grantor_id_hash == rec->key.component_id_hash) {
            return bfail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "binding.mode.self_grant_component", "mode.self_grant");
        }
    }
    return LV_OK;
}

/* Recover a checker_id length from its recorded hash. Decoded records point
 * into a non-NUL-terminated input buffer, so the length is recovered by
 * advancing FNV-1a over the id bytes until the recorded hash matches. The id
 * bytes are present in the input (or caller string); at most
 * LVMPS_BINDING_CHECKER_ID_MAX bytes are examined. Returns 0 if no match. */
static size_t pin_id_len(const char *id, uint64_t expected_hash) {
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t len;
    if (id == NULL) {
        return 0u;
    }
    for (len = 1u; len <= LVMPS_BINDING_CHECKER_ID_MAX; ++len) {
        uint8_t c = (uint8_t)id[len - 1u];
        if (c == 0u) {
            return 0u; /* NUL-terminated caller string with a mismatching hash */
        }
        h ^= (uint64_t)c;
        h *= UINT64_C(0x100000001b3);
        if (h == expected_hash) {
            return len;
        }
    }
    return 0u;
}

static lv_err type_payload_check(const lv_binding_record *rec, lv_diag *diag) {
    const lv_type_binding_payload *t = &rec->u.type;
    uint32_t i;
    if (t->reserved != 0u || t->reserved2 != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.type.reserved", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (t->format != LVMPS_TYPE_BINDING_FORMAT_V1 || t->pin_flags != 0u ||
        t->type_id == 0u || t->type_version == 0u ||
        t->type_content_hash == 0u ||
        t->checker_pin_count < 1u ||
        t->checker_pin_count > LVMPS_TYPE_BINDING_MAX_CHECKER_PINS) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.type.fields", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    for (i = 0u; i < t->checker_pin_count; ++i) {
        const lv_checker_pin *p = &t->checker_pins[i];
        size_t idlen;
        if (p->checker_id == NULL) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.type.pin_id_null",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        idlen = pin_id_len(p->checker_id, p->checker_id_hash);
        if (idlen == 0u || p->checker_version == 0u ||
            (p->path_class != (uint32_t)LV_CHECKER_FAST &&
             p->path_class != (uint32_t)LV_CHECKER_SLOW) ||
            p->content_hash == 0u || p->flags != 0u || p->reserved != 0u) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.type.pin_fields",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        if (i > 0u) {
            const lv_checker_pin *prev = &t->checker_pins[i - 1u];
            size_t plen = pin_id_len(prev->checker_id, prev->checker_id_hash);
            size_t mlen = plen < idlen ? plen : idlen;
            int cmp = memcmp(prev->checker_id, p->checker_id, mlen);
            if (cmp == 0) {
                if (plen < idlen) {
                    cmp = -1;
                } else if (plen > idlen) {
                    cmp = 1;
                }
            }
            if (cmp > 0 || (cmp == 0 &&
                            prev->checker_version >= p->checker_version)) {
                return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             "binding.type.pin_order",
                             LVMPS_BINDING_DETAIL_CORRUPT);
            }
        }
    }
    return LV_OK;
}

/* Full self-contained record check (excluding content_hash matching). */
static lv_err record_check(const lv_binding_record *rec, lv_diag *diag) {
    lv_err err;
    if (rec == NULL) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, "binding.rec.null",
                     LVMPS_BINDING_DETAIL_ARGS);
    }
    if (rec->struct_size != (uint32_t)sizeof(*rec)) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.rec.struct_size", LVMPS_BINDING_DETAIL_ARGS);
    }
    if ((rec->flags & (uint32_t)LV_BINDING_FLAG_RESERVED_MASK) != 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.rec.flags", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (rec->record_version != LVMPS_BINDING_RECORD_VERSION_V1) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                     "binding.rec.version", LVMPS_BINDING_DETAIL_VERSION);
    }
    if (!binding_kind_known(rec->kind)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.rec.kind", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (rec->record_generation == 0u) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.rec.generation", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (rec->expires_at_ns != 0u && rec->boot_generation == 0u) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.rec.boot_generation",
                     LVMPS_BINDING_DETAIL_CORRUPT);
    }
    err = lvmps_binding_key_check(rec->kind, &rec->key, diag);
    if (err != LV_OK) {
        return err;
    }
    if (rec->key.scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
        rec->key.domain == 0u &&
        (rec->flags & LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) {
        /* domain 0 is the kernel realm and is reserved for kernel-material
         * records (kernel path authority enforced by the kind payload). */
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.rec.domain_zero", LVMPS_BINDING_DETAIL_KEY);
    }
    switch (rec->kind) {
    case LV_BINDING_KIND_AUTH_BINDING:
        return auth_payload_check(rec, diag);
    case LV_BINDING_KIND_DISPOSAL_BINDING:
        return disposal_payload_check(rec, diag);
    case LV_BINDING_KIND_MODE_GRANT:
        return mode_payload_check(rec, diag);
    case LV_BINDING_KIND_TYPE_BINDING:
        return type_payload_check(rec, diag);
    default:
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.rec.kind_default", LVMPS_BINDING_DETAIL_CORRUPT);
    }
}

/* -------------------------------------------------------------- serializing */

/* Serialize the record fields preceding the trailing content_hash into buf.
 * Returns the byte length or 0 on overflow (should not happen for valid
 * records: LVMPS_BINDING_MAX_BYTES bounds every payload). */
static size_t record_serialize(const lv_binding_record *rec, uint8_t *buf,
                               size_t cap, bool include_hash,
                               uint64_t hash_value) {
    bind_writer w;
    const lv_binding_key *k = &rec->key;
    size_t i;

    memset(&w, 0, sizeof(w));
    w.buf = buf;
    w.cap = cap;
    bw_u32(&w, LVMPS_BINDING_FORMAT_V1);
    bw_u32(&w, rec->kind);
    bw_u32(&w, rec->record_version);
    bw_u32(&w, rec->flags);
    bw_u32(&w, k->scope);
    bw_u32(&w, k->reserved);
    bw_u64(&w, k->realm);
    bw_u64(&w, k->domain);
    bw_u64(&w, k->cell.realm);
    bw_u64(&w, k->cell.instance);
    bw_u64(&w, k->cell.generation);
    bw_u64(&w, k->instance);
    bw_u64(&w, k->component_id_hash);
    bw_u32(&w, k->component_version);
    bw_u32(&w, k->reserved2);
    bw_u64(&w, rec->record_generation);
    bw_u64(&w, rec->issued_at_ns);
    bw_u64(&w, rec->expires_at_ns);
    bw_u64(&w, rec->boot_generation);

    switch (rec->kind) {
    case LV_BINDING_KIND_AUTH_BINDING: {
        const lv_auth_binding_payload *a = &rec->u.auth;
        bw_u32(&w, a->auth_kind);
        bw_u32(&w, a->authority);
        bw_u32(&w, a->provider_path_class);
        bw_u32(&w, a->provider_api_version);
        bw_u32(&w, a->provider_version);
        bw_u32(&w, a->provider_caps);
        bw_u64(&w, a->provider_id_hash);
        bw_u64(&w, a->issuer_id_hash);
        bw_u64(&w, a->issuer_cell.realm);
        bw_u64(&w, a->issuer_cell.instance);
        bw_u64(&w, a->issuer_cell.generation);
        bw_evidence(&w, &a->authority_proof);
        bw_u64(&w, a->reserved);
        bw_u64(&w, a->reserved2);
        break;
    }
    case LV_BINDING_KIND_DISPOSAL_BINDING: {
        const lv_disposal_binding_payload *d = &rec->u.disposal;
        bw_u32(&w, d->disposal_kind);
        bw_u32(&w, d->authority);
        bw_u32(&w, d->provider_path_class);
        bw_u32(&w, d->provider_api_version);
        bw_u32(&w, d->provider_version);
        bw_u32(&w, d->reserved);
        bw_u64(&w, d->provider_id_hash);
        bw_u64(&w, d->issuer_id_hash);
        bw_u64(&w, d->issuer_cell.realm);
        bw_u64(&w, d->issuer_cell.instance);
        bw_u64(&w, d->issuer_cell.generation);
        bw_evidence(&w, &d->authority_proof);
        bw_u64(&w, d->reserved2);
        break;
    }
    case LV_BINDING_KIND_MODE_GRANT: {
        const lv_mode_grant_payload *m = &rec->u.mode;
        bw_u32(&w, m->mode);
        bw_u32(&w, m->authority);
        bw_u32(&w, m->scope_flags);
        bw_u32(&w, m->subject_relation);
        bw_u64(&w, m->grantor_id_hash);
        bw_u64(&w, m->grantor_cell.realm);
        bw_u64(&w, m->grantor_cell.instance);
        bw_u64(&w, m->grantor_cell.generation);
        bw_u64(&w, m->authority_binding_hash);
        bw_u64(&w, m->parent_grant_generation);
        bw_u64(&w, m->reserved);
        bw_bytes(&w, m->conditions.ptr, m->conditions.len);
        bw_u32(&w, m->conditions_codec);
        bw_u32(&w, m->reserved2);
        bw_evidence(&w, &m->authority_proof);
        bw_u64(&w, m->reserved3);
        break;
    }
    case LV_BINDING_KIND_TYPE_BINDING: {
        const lv_type_binding_payload *t = &rec->u.type;
        bw_u32(&w, t->format);
        bw_u32(&w, t->pin_flags);
        bw_u64(&w, t->type_id);
        bw_u64(&w, t->type_version);
        bw_u64(&w, t->type_content_hash);
        bw_u64(&w, t->type_model_hash);
        bw_u32(&w, t->checker_pin_count);
        bw_u32(&w, t->reserved);
        for (i = 0u; i < t->checker_pin_count; ++i) {
            const lv_checker_pin *p = &t->checker_pins[i];
            size_t idlen = pin_id_len(p->checker_id, p->checker_id_hash);
            if (idlen == 0u) {
                return 0u;
            }
            bw_bytes(&w, (const uint8_t *)p->checker_id, idlen);
            bw_u64(&w, p->checker_id_hash);
            bw_u32(&w, p->checker_version);
            bw_u32(&w, p->path_class);
            bw_u64(&w, p->content_hash);
            bw_u32(&w, p->flags);
            bw_u32(&w, p->reserved);
        }
        bw_u64(&w, t->reserved2);
        break;
    }
    default:
        return 0u;
    }
    if (w.overflow) {
        return 0u;
    }
    if (include_hash) {
        bw_u64(&w, hash_value);
        if (w.overflow) {
            return 0u;
        }
    }
    return w.len;
}

/* --------------------------------------------------------------- public API */

uint64_t lvmps_binding_content_hash(const lv_binding_record *record) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    size_t len;
    lv_diag diag;
    if (record == NULL || !binding_kind_known(record->kind)) {
        return 0u;
    }
    if (record->struct_size != (uint32_t)sizeof(*record)) {
        return 0u;
    }
    lvmps_diag_clear(&diag);
    if (record_check(record, &diag) != LV_OK) {
        return 0u;
    }
    len = record_serialize(record, buf, sizeof(buf), false, 0u);
    if (len == 0u) {
        return 0u;
    }
    return lvmps_fnv1a64(buf, len);
}

lv_err lvmps_binding_encode(const lv_binding_record *record, lv_bytes_out *out,
                            lv_diag *diag) {
    uint8_t buf[LVMPS_BINDING_MAX_BYTES];
    size_t len;
    size_t hash_off;
    uint64_t hash;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (record == NULL || out == NULL || (out->buf == NULL && out->cap != 0u)) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.encode.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    out->len = 0u;
    err = record_check(record, diag);
    if (err != LV_OK) {
        return err;
    }
    len = record_serialize(record, buf, sizeof(buf), false, 0u);
    if (len == 0u || len + 8u > sizeof(buf)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.encode.overflow", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    hash = lvmps_fnv1a64(buf, len);
    if (record->content_hash != 0u && record->content_hash != hash) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.encode.hash_mismatch",
                     LVMPS_BINDING_DETAIL_CORRUPT);
    }
    hash_off = len;
    len += 8u;
    {
        uint32_t i;
        for (i = 0u; i < 8u; ++i) {
            buf[hash_off + i] = (uint8_t)(hash >> (8u * i));
        }
    }
    if (out->cap < len) {
        out->len = len;
        return bfail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                     "binding.encode.capacity", LVMPS_BINDING_DETAIL_CAPACITY);
    }
    memcpy(out->buf, buf, len);
    out->len = len;
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_binding_decode(lv_bytes_in in, lv_binding_record *out,
                            lv_diag *diag) {
    bind_reader r;
    lv_binding_record rec;
    uint32_t format;
    uint64_t hash;
    uint64_t computed;
    size_t body_len;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL || (in.ptr == NULL && in.len != 0u)) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.decode.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (in.ptr == NULL || in.len < 4u) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.truncated", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&r, 0, sizeof(r));
    r.buf = in.ptr;
    r.len = in.len;

    format = br_u32(&r);
    if (format != LVMPS_BINDING_FORMAT_V1) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                     "binding.decode.format", LVMPS_BINDING_DETAIL_VERSION);
    }
    rec.kind = br_u32(&r);
    rec.record_version = br_u32(&r);
    if (rec.record_version != LVMPS_BINDING_RECORD_VERSION_V1) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                     "binding.decode.version", LVMPS_BINDING_DETAIL_VERSION);
    }
    if (!binding_kind_known(rec.kind)) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.kind", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    rec.flags = br_u32(&r);
    rec.key.scope = br_u32(&r);
    rec.key.reserved = br_u32(&r);
    rec.key.realm = br_u64(&r);
    rec.key.domain = br_u64(&r);
    rec.key.cell.realm = br_u64(&r);
    rec.key.cell.instance = br_u64(&r);
    rec.key.cell.generation = br_u64(&r);
    rec.key.instance = br_u64(&r);
    rec.key.component_id_hash = br_u64(&r);
    rec.key.component_version = br_u32(&r);
    rec.key.reserved2 = br_u32(&r);
    rec.record_generation = br_u64(&r);
    rec.issued_at_ns = br_u64(&r);
    rec.expires_at_ns = br_u64(&r);
    rec.boot_generation = br_u64(&r);

    switch (rec.kind) {
    case LV_BINDING_KIND_AUTH_BINDING: {
        lv_auth_binding_payload *a = &rec.u.auth;
        a->auth_kind = br_u32(&r);
        a->authority = br_u32(&r);
        a->provider_path_class = br_u32(&r);
        a->provider_api_version = br_u32(&r);
        a->provider_version = br_u32(&r);
        a->provider_caps = br_u32(&r);
        a->provider_id_hash = br_u64(&r);
        a->issuer_id_hash = br_u64(&r);
        a->issuer_cell.realm = br_u64(&r);
        a->issuer_cell.instance = br_u64(&r);
        a->issuer_cell.generation = br_u64(&r);
        br_evidence(&r, &a->authority_proof);
        a->reserved = br_u64(&r);
        a->reserved2 = br_u64(&r);
        break;
    }
    case LV_BINDING_KIND_DISPOSAL_BINDING: {
        lv_disposal_binding_payload *d = &rec.u.disposal;
        d->disposal_kind = br_u32(&r);
        d->authority = br_u32(&r);
        d->provider_path_class = br_u32(&r);
        d->provider_api_version = br_u32(&r);
        d->provider_version = br_u32(&r);
        d->reserved = br_u32(&r);
        d->provider_id_hash = br_u64(&r);
        d->issuer_id_hash = br_u64(&r);
        d->issuer_cell.realm = br_u64(&r);
        d->issuer_cell.instance = br_u64(&r);
        d->issuer_cell.generation = br_u64(&r);
        br_evidence(&r, &d->authority_proof);
        d->reserved2 = br_u64(&r);
        break;
    }
    case LV_BINDING_KIND_MODE_GRANT: {
        lv_mode_grant_payload *m = &rec.u.mode;
        m->mode = br_u32(&r);
        m->authority = br_u32(&r);
        m->scope_flags = br_u32(&r);
        m->subject_relation = br_u32(&r);
        m->grantor_id_hash = br_u64(&r);
        m->grantor_cell.realm = br_u64(&r);
        m->grantor_cell.instance = br_u64(&r);
        m->grantor_cell.generation = br_u64(&r);
        m->authority_binding_hash = br_u64(&r);
        m->parent_grant_generation = br_u64(&r);
        m->reserved = br_u64(&r);
        {
            size_t clen = 0u;
            const uint8_t *cp = br_bytes(&r, &clen);
            m->conditions.ptr = cp;
            m->conditions.len = clen;
        }
        m->conditions_codec = br_u32(&r);
        m->reserved2 = br_u32(&r);
        br_evidence(&r, &m->authority_proof);
        m->reserved3 = br_u64(&r);
        break;
    }
    case LV_BINDING_KIND_TYPE_BINDING: {
        lv_type_binding_payload *t = &rec.u.type;
        uint32_t i;
        t->format = br_u32(&r);
        t->pin_flags = br_u32(&r);
        t->type_id = br_u64(&r);
        t->type_version = br_u64(&r);
        t->type_content_hash = br_u64(&r);
        t->type_model_hash = br_u64(&r);
        t->checker_pin_count = br_u32(&r);
        t->reserved = br_u32(&r);
        if (t->checker_pin_count > LVMPS_TYPE_BINDING_MAX_CHECKER_PINS) {
            return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         "binding.decode.pin_count",
                         LVMPS_BINDING_DETAIL_CORRUPT);
        }
        for (i = 0u; i < t->checker_pin_count; ++i) {
            lv_checker_pin *p = &t->checker_pins[i];
            size_t idlen = 0u;
            const uint8_t *idp = br_bytes(&r, &idlen);
            if (r.bad || idp == NULL || idlen == 0u ||
                idlen > LVMPS_BINDING_CHECKER_ID_MAX ||
                memchr(idp, 0, idlen) != NULL) {
                return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                             "binding.decode.pin_id",
                             LVMPS_BINDING_DETAIL_CORRUPT);
            }
            p->checker_id = (const char *)idp;
            p->checker_id_hash = br_u64(&r);
            p->checker_version = br_u32(&r);
            p->path_class = br_u32(&r);
            p->content_hash = br_u64(&r);
            p->flags = br_u32(&r);
            p->reserved = br_u32(&r);
            /* Verify the id hash from the known byte length before the
             * hash-recovering record check sees the borrowed bytes. */
            if (r.bad ||
                p->checker_id_hash != lvmps_fnv1a64(idp, idlen)) {
                return bfail(diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH,
                             "binding.decode.pin_hash",
                             LVMPS_BINDING_DETAIL_CORRUPT);
            }
        }
        t->reserved2 = br_u64(&r);
        break;
    }
    default:
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.kind_default", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    if (r.bad) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.truncated",
                     LVMPS_BINDING_DETAIL_CORRUPT);
    }
    body_len = r.pos;
    if (r.len - body_len != 8u) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.length", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    hash = br_u64(&r);
    if (r.bad) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.hash_truncated",
                     LVMPS_BINDING_DETAIL_CORRUPT);
    }
    computed = lvmps_fnv1a64(in.ptr, body_len);
    if (computed != hash) {
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.decode.hash_mismatch",
                     LVMPS_BINDING_DETAIL_CORRUPT);
    }
    rec.content_hash = hash;
    err = record_check(&rec, diag);
    if (err != LV_OK) {
        return err;
    }
    /* Pointer fields in rec borrow from in.ptr; type pins are inline. For
     * mode conditions/proof this is already the case. */
    *out = rec;
    return LV_OK;
}

lv_err lvmps_binding_validate(const lv_binding_record *record,
                              const lv_mono_time *now,
                              lv_binding_validation *out, lv_diag *diag) {
    lv_err err;
    uint64_t computed;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL) {
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.validate.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (record == NULL) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = LV_E_INTERNAL;
        out->reason = LV_REASON_INTERNAL;
        return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     "binding.validate.null", LVMPS_BINDING_DETAIL_ARGS);
    }
    err = record_check(record, diag);
    if (err != LV_OK) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = err;
        out->reason = diag != NULL ? diag->reason : LV_REASON_TYPE_MISMATCH;
        out->record_generation = record->record_generation;
        return err;
    }
    computed = lvmps_binding_content_hash(record);
    if (computed == 0u ||
        (record->content_hash != 0u && record->content_hash != computed)) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        out->record_generation = record->record_generation;
        return bfail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                     "binding.validate.hash", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    out->content_hash = computed;
    out->record_generation = record->record_generation;
    out->flags = record->flags;
    if ((record->flags & LV_BINDING_FLAG_REVOKED) != 0u) {
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
        out->status = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_OUT_OF_SCOPE;
        return LV_OK;
    }
    if (record->expires_at_ns != 0u) {
        if (now == NULL) {
            out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
            out->status = LV_E_INTERNAL;
            out->reason = LV_REASON_INTERNAL;
            return bfail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "binding.validate.now", LVMPS_BINDING_DETAIL_ARGS);
        }
        if (now->boot_generation != record->boot_generation ||
            now->ns >= record->expires_at_ns) {
            out->state = (uint32_t)LV_BINDING_STATE_EXPIRED;
            out->status = LV_E_LEASE_EXPIRED;
            out->reason = LV_REASON_LEASE_EXPIRED;
            return LV_OK;
        }
    }
    out->state = (uint32_t)LV_BINDING_STATE_ACTIVE;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}