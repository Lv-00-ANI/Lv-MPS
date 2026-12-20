/* M6cv structure-plane input builders (adapted from M6b independent helpers). */
#include "m6cv_bind.h"
#include "m6cv_model.h"
#include <string.h>

static void key_domain(lv_binding_key *k, uint64_t realm, uint64_t domain)
{
    memset(k, 0, sizeof(*k));
    k->scope = LV_BINDING_SCOPE_DOMAIN;
    k->realm = realm;
    k->domain = domain;
}
static void key_cell(lv_binding_key *k, const lv_cell_id *cell)
{
    memset(k, 0, sizeof(*k));
    k->scope = LV_BINDING_SCOPE_CELL;
    k->realm = cell->realm;
    k->cell = *cell;
}

void m6cv_bind_auth_default(lv_binding_record *r, uint64_t realm, uint64_t domain, uint64_t gen)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_AUTH_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.auth.auth_kind = LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    r->u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.auth.provider_path_class = LV_AUTH_FAST;
    r->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r->u.auth.provider_version = 1u;
    r->u.auth.provider_caps = 0u;
    r->u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    r->u.auth.issuer_id_hash = UINT64_C(0x1111222233334444);
}

void m6cv_bind_disposal_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                                uint64_t gen, uint64_t issuer_id_hash)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r->u.disposal.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.disposal.issuer_id_hash = issuer_id_hash;
}

void m6cv_bind_mode_grant(lv_binding_record *r, uint64_t realm, uint64_t domain,
                          uint64_t gen, uint64_t grantor_id_hash)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_MODE_GRANT;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.mode.mode = LV_MODE_UNRESTRICTED;
    r->u.mode.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.mode.scope_flags = LV_MODE_SCOPE_FLAG_NONE;
    r->u.mode.subject_relation = LV_MODE_SUBJECT_REL_NONE;
    r->u.mode.grantor_id_hash = grantor_id_hash;
}

void m6cv_bind_type_match(lv_binding_record *r, const lv_type_record *type,
                          const lv_cell_id *cell, uint64_t gen)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_TYPE_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    key_cell(&r->key, cell);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    r->u.type.pin_flags = 0u;
    r->u.type.type_id = type->type_id;
    r->u.type.type_version = type->type_version;
    r->u.type.type_content_hash = type->content_hash;
    r->u.type.type_model_hash = type->model.content_hash;
    r->u.type.checker_pin_count = 1u;
    r->u.type.checker_pins[0].checker_id = type->checker.checker_id;
    r->u.type.checker_pins[0].checker_id_hash = type->checker.checker_id_hash;
    r->u.type.checker_pins[0].checker_version = type->checker.checker_version;
    r->u.type.checker_pins[0].path_class = type->checker.path_class;
    r->u.type.checker_pins[0].content_hash = type->checker.content_hash;
}

void m6cv_bind_type_foreign(lv_binding_record *r, const lv_cell_id *cell, uint64_t gen)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_TYPE_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    key_cell(&r->key, cell);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    r->u.type.pin_flags = 0u;
    r->u.type.type_id = UINT64_C(0x7f7f7f7f7f7f7f7f);
    r->u.type.type_version = 99u;
    r->u.type.type_content_hash = UINT64_C(0x123456789abcdef0);
    r->u.type.type_model_hash = 0u;
    r->u.type.checker_pin_count = 1u;
    r->u.type.checker_pins[0].checker_id = "foreign.checker";
    r->u.type.checker_pins[0].checker_id_hash = m6cv_fnv1a64("foreign.checker", 15u);
    r->u.type.checker_pins[0].checker_version = 1u;
    r->u.type.checker_pins[0].path_class = LV_CHECKER_SLOW;
    r->u.type.checker_pins[0].content_hash = UINT64_C(0xabcdef0123456789);
}
