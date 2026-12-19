/* M0.A1 handle table unit tests (m0-fp).
 *
 * Covers fixed_point.h + abi.h handle contract: 48-byte all-field token
 * validation, tampering, generation/ABA, slot reuse with new resource_id,
 * parent derivation and transitive cascade invalidation, mode non-laundering,
 * type/owner checks, capacity exhaustion, cross-table isolation, invalid
 * arguments, concurrent linearizability and reentrancy.
 */
#include "fp_test_util.h"

#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

_Static_assert(sizeof(lv_handle) == 48u, "lv_handle must stay 48 bytes");

#define HANDLE_TEST_STORAGE (1u << 20)
static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char g_storage[HANDLE_TEST_STORAGE];

static int cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static lv_cell_id make_cell(uint64_t realm, uint64_t instance, uint64_t generation)
{
    lv_cell_id id;
    id.realm = realm;
    id.instance = instance;
    id.generation = generation;
    return id;
}

static lv_handle_spec make_spec(lv_cell_id owner, uint32_t type, uint32_t mode)
{
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = type;
    spec.mode = mode;
    return spec;
}

static lv_handle_config make_cfg(uint32_t capacity)
{
    lv_handle_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.issuance_domain = UINT64_C(0x1111);
    cfg.boot_generation = lvmps_boot_generation();
    cfg.pool_epoch = UINT64_C(0x2222);
    cfg.capacity = capacity;
    cfg.reserved = 0;
    return cfg;
}

static lv_handle_table *new_table(uint32_t capacity)
{
    lv_arena *arena = NULL;
    lv_handle_table *table = NULL;
    lv_handle_config cfg = make_cfg(capacity);

    memset(g_storage, 0, sizeof(g_storage));
    if (lvmps_arena_create(g_storage, sizeof(g_storage), &arena) != LV_OK) {
        return NULL;
    }
    if (lvmps_handle_table_create(arena, &cfg, &table) != LV_OK) {
        return NULL;
    }
    return table;
}

static bool diag_is(const lv_diag *diag, lv_err status, lv_reason reason)
{
    return diag->status == status && diag->reason == reason &&
           diag->flags == 0 && diag->budget_kind == LV_BUDGET_NONE &&
           diag->component != NULL;
}

/* ------------------------------------------------------------------ tests */

static void test_config_and_validation(void)
{
    lv_arena *arena = NULL;
    lv_handle_table *table = NULL;
    lv_handle_config cfg;
    lv_err rc;

    rc = lvmps_handle_table_create(NULL, NULL, NULL);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL args rc=%u", rc);

    memset(g_storage, 0, 4096);
    rc = lvmps_arena_create(g_storage, 4096, &arena);
    FP_CHECK(rc == LV_OK, "small arena rc=%u", rc);

    cfg = make_cfg(4);
    rc = lvmps_handle_table_create(NULL, &cfg, &table);
    FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "create NULL arena rc=%u", rc);
    rc = lvmps_handle_table_create(arena, NULL, &table);
    FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "create NULL cfg rc=%u", rc);
    rc = lvmps_handle_table_create(arena, &cfg, NULL);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL out rc=%u", rc);

    {
        lv_handle_config bad = make_cfg(4);
        bad.issuance_domain = 0;
        rc = lvmps_handle_table_create(arena, &bad, &table);
        FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "zero domain rc=%u", rc);
        bad = make_cfg(4);
        bad.boot_generation = 0;
        rc = lvmps_handle_table_create(arena, &bad, &table);
        FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "zero boot rc=%u", rc);
        bad = make_cfg(4);
        bad.boot_generation = (bad.boot_generation == 1u) ? 2u
                                                          : (bad.boot_generation ^ 1u);
        rc = lvmps_handle_table_create(arena, &bad, &table);
        FP_CHECK(rc == LV_E_INTERNAL && table == NULL,
                 "wrong boot generation rc=%u", rc);
        bad = make_cfg(0);
        rc = lvmps_handle_table_create(arena, &bad, &table);
        FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "capacity 0 rc=%u", rc);
        bad = make_cfg(4);
        bad.reserved = 1;
        rc = lvmps_handle_table_create(arena, &bad, &table);
        FP_CHECK(rc == LV_E_INTERNAL && table == NULL, "reserved rc=%u", rc);
    }
    FP_CHECK(lvmps_arena_used(arena) == 0,
             "failed table creates must leave arena unchanged, used=%zu",
             lvmps_arena_used(arena));

    /* Arena too small for the requested table: named E_ARENA_FULL, strong. */
    {
        lv_handle_config big = make_cfg(64);
        size_t used_before = lvmps_arena_used(arena);
        rc = lvmps_handle_table_create(arena, &big, &table);
        FP_CHECK(rc == LV_E_ARENA_FULL && table == NULL,
                 "arena too small rc=%u", rc);
        FP_CHECK(lvmps_arena_used(arena) == used_before,
                 "failed table create must rewind arena");
    }

    /* A valid table survives invalid issue/resolve/require/retire arguments. */
    table = new_table(4);
    FP_CHECK(table != NULL, "valid table create");
    if (table == NULL) {
        return;
    }
    {
        lv_handle_spec spec = make_spec(make_cell(1, 1, 1), 7, LV_MODE_RESTRICTED);
        lv_handle token;
        lv_handle zero;
        lv_handle sentinel;
        lv_obj_info info_sentinel;
        lv_obj_info info;
        lv_diag diag;
        lv_err e;

        memset(&token, 0xEE, sizeof(token));
        memset(&zero, 0, sizeof(zero));
        memset(&sentinel, 0xEE, sizeof(sentinel));
        memset(&info_sentinel, 0xEE, sizeof(info_sentinel));
        memset(&info, 0xEE, sizeof(info));

        rc = lvmps_handle_issue(NULL, &spec, &token);
        FP_CHECK(rc == LV_E_INTERNAL, "issue NULL table rc=%u", rc);
        rc = lvmps_handle_issue(table, NULL, &token);
        FP_CHECK(rc == LV_E_INTERNAL, "issue NULL spec rc=%u", rc);
        rc = lvmps_handle_issue(table, &spec, NULL);
        FP_CHECK(rc == LV_E_INTERNAL, "issue NULL out rc=%u", rc);

        /* Out must remain untouched on every invalid-spec failure. */
        {
            lv_handle_spec bad;
            bad = spec;
            bad.owner = make_cell(0, 1, 1);
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue zero realm rc=%u", rc);
            bad = spec;
            bad.owner = make_cell(1, 0, 1);
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue zero instance rc=%u", rc);
            bad = spec;
            bad.owner = make_cell(1, 1, 0);
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue zero generation rc=%u", rc);
            bad = spec;
            bad.type = 0;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue type 0 rc=%u", rc);
            bad = spec;
            bad.mode = 2;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue mode 2 rc=%u", rc);
            bad = spec;
            bad.mode = LVMPS_MODE_ANY;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue mode ANY rc=%u", rc);
            bad = spec;
            bad.flags = LV_HANDLE_FLAG_DERIVED;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue flags!=0 rc=%u", rc);
            bad = spec;
            bad.flags = LV_HANDLE_FLAG_RESERVED_MASK;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue reserved flag rc=%u", rc);
            bad = spec;
            bad.reserved = 1;
            rc = lvmps_handle_issue(table, &bad, &token);
            FP_CHECK(rc == LV_E_INTERNAL, "issue reserved field rc=%u", rc);
        }
        FP_CHECK(memcmp(&token, &sentinel, sizeof(token)) == 0,
                 "failed issue must not write *out");

        /* Resolve/require/retire invalid arguments. */
        rc = lvmps_handle_resolve(NULL, &zero, &info);
        FP_CHECK(rc == LV_E_INTERNAL, "resolve NULL table rc=%u", rc);
        rc = lvmps_handle_resolve(table, NULL, &info);
        FP_CHECK(rc == LV_E_INTERNAL, "resolve NULL handle rc=%u", rc);
        rc = lvmps_handle_resolve(table, &zero, NULL);
        FP_CHECK(rc == LV_E_INTERNAL, "resolve NULL out rc=%u", rc);
        rc = lvmps_handle_resolve(table, &zero, &info);
        FP_CHECK(rc == LV_E_STALE_HANDLE, "resolve zero token rc=%u", rc);
        FP_CHECK(memcmp(&info, &info_sentinel, sizeof(info)) == 0,
                 "failed resolve must not write *out");

        rc = lvmps_handle_require(NULL, &zero, 0, LVMPS_MODE_ANY, NULL, &info, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag_is(&diag, LV_E_INTERNAL, LV_REASON_INTERNAL),
                 "require NULL table rc=%u", rc);
        rc = lvmps_handle_require(table, NULL, 0, LVMPS_MODE_ANY, NULL, &info, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag_is(&diag, LV_E_INTERNAL, LV_REASON_INTERNAL),
                 "require NULL handle rc=%u", rc);
        rc = lvmps_handle_require(table, &zero, 0, LVMPS_MODE_ANY, NULL, NULL, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag_is(&diag, LV_E_INTERNAL, LV_REASON_INTERNAL),
                 "require NULL out_info rc=%u", rc);
        rc = lvmps_handle_require(table, &zero, 0, 2, NULL, &info, &diag);
        FP_CHECK(rc == LV_E_INTERNAL && diag_is(&diag, LV_E_INTERNAL, LV_REASON_INTERNAL),
                 "require invalid expected mode rc=%u", rc);
        rc = lvmps_handle_require(table, &zero, 0, LVMPS_MODE_ANY, NULL, &info, NULL);
        FP_CHECK(rc == LV_E_STALE_HANDLE, "require NULL diag allowed rc=%u", rc);
        FP_CHECK(memcmp(&info, &info_sentinel, sizeof(info)) == 0,
                 "failed require must not write *out_info");

        e = lvmps_handle_retire(NULL, &zero);
        FP_CHECK(e == LV_E_INTERNAL, "retire NULL table rc=%u", e);
        e = lvmps_handle_retire(table, NULL);
        FP_CHECK(e == LV_E_INTERNAL, "retire NULL handle rc=%u", e);
        e = lvmps_handle_retire(table, &zero);
        FP_CHECK(e == LV_E_STALE_HANDLE, "retire stale token rc=%u", e);
    }
}

static void test_issue_resolve_and_owner(void)
{
    lv_handle_table *table = new_table(8);
    lv_cell_id owner_a = make_cell(11, 22, 33);
    lv_cell_id owner_b = make_cell(11, 22, 34);
    lv_handle_spec spec;
    lv_handle h1;
    lv_handle h2;
    lv_obj_info info;
    lv_diag diag;

    if (table == NULL) {
        FP_CHECK(0, "table create failed");
        return;
    }
    spec = make_spec(owner_a, 7, LV_MODE_RESTRICTED);
    memset(&h1, 0, sizeof(h1));
    if (lvmps_handle_issue(table, &spec, &h1) != LV_OK) {
        FP_CHECK(0, "issue h1 failed");
        return;
    }
    FP_CHECK(h1.issuance_domain == UINT64_C(0x1111), "domain carried");
    FP_CHECK(h1.boot_generation == lvmps_boot_generation(), "boot carried");
    FP_CHECK(h1.pool_epoch == UINT64_C(0x2222), "pool epoch carried");
    FP_CHECK(h1.resource_id != 0, "resource id non-zero");
    FP_CHECK(h1.generation == 1u, "first generation=1, got %u", h1.generation);
    FP_CHECK(h1.type == 7u && h1.mode == LV_MODE_RESTRICTED &&
                 h1.flags == LV_HANDLE_FLAG_NONE,
             "token tags type=%u mode=%u flags=%u", h1.type, h1.mode, h1.flags);

    memset(&info, 0xEE, sizeof(info));
    FP_CHECK(lvmps_handle_resolve(table, &h1, &info) == LV_OK, "resolve h1");
    FP_CHECK(cell_eq(info.owner, owner_a), "owner round-trip");
    FP_CHECK(info.resource_id == h1.resource_id &&
                 info.generation == h1.generation && info.type == 7u &&
                 info.mode == LV_MODE_RESTRICTED && info.flags == 0 &&
                 info.has_parent == 0 && info.depth == 0,
             "resolved info matches token");
    FP_CHECK(info.parent.issuance_domain == 0 && info.parent.resource_id == 0,
             "root parent is zero");

    spec = make_spec(owner_b, 9, LV_MODE_UNRESTRICTED);
    FP_CHECK(lvmps_handle_issue(table, &spec, &h2) == LV_OK, "issue h2");
    FP_CHECK(h2.resource_id != h1.resource_id, "distinct resource ids");
    FP_CHECK(lvmps_handle_resolve(table, &h2, &info) == LV_OK &&
                 cell_eq(info.owner, owner_b) &&
                 info.type == 9u && info.mode == LV_MODE_UNRESTRICTED,
             "h2 resolve");

    /* require: type / mode / owner checks and skip sentinels */
    memset(&info, 0, sizeof(info));
    FP_CHECK(lvmps_handle_require(table, &h1, 7, LV_MODE_RESTRICTED, &owner_a,
                                  &info, &diag) == LV_OK,
             "require h1 matching");
    FP_CHECK(cell_eq(info.owner, owner_a), "require owner info");
    FP_CHECK(diag.status == LV_OK && diag.reason == LV_REASON_NONE &&
                 diag.flags == 0 && diag.component == NULL,
             "success clears diag");

    FP_CHECK(lvmps_handle_require(table, &h1, 0, LVMPS_MODE_ANY, NULL, &info,
                                  &diag) == LV_OK,
             "require skips when expected_type=0/mode=ANY/actor=NULL");

    FP_CHECK(lvmps_handle_require(table, &h1, 8, LVMPS_MODE_ANY, NULL, &info,
                                  &diag) == LV_E_TYPE_MISMATCH,
             "require type mismatch rc=%u", diag.status);
    FP_CHECK(diag_is(&diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH),
             "type mismatch diag status=%u reason=%u", diag.status, diag.reason);

    FP_CHECK(lvmps_handle_require(table, &h1, 0, LV_MODE_UNRESTRICTED, NULL,
                                  &info, &diag) == LV_E_OUT_OF_SCOPE,
             "restricted handle used as unrestricted rc=%u", diag.status);
    FP_CHECK(diag_is(&diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION),
             "mode mismatch diag status=%u reason=%u", diag.status, diag.reason);

    FP_CHECK(lvmps_handle_require(table, &h2, 0, LV_MODE_RESTRICTED, NULL,
                                  &info, &diag) == LV_E_OUT_OF_SCOPE,
             "unrestricted handle rejected when restricted expected rc=%u",
             diag.status);
    FP_CHECK(diag_is(&diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION),
             "reverse mode mismatch diag");

    FP_CHECK(lvmps_handle_require(table, &h1, 0, LVMPS_MODE_ANY, &owner_b,
                                  &info, &diag) == LV_E_OWNER_MISMATCH,
             "owner mismatch rc=%u", diag.status);
    FP_CHECK(diag_is(&diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH),
             "owner mismatch diag status=%u reason=%u", diag.status, diag.reason);

    /* Multiple simultaneous mismatches: token validity -> type -> mode -> owner. */
    FP_CHECK(lvmps_handle_require(table, &h1, 8, LV_MODE_UNRESTRICTED, &owner_b,
                                  &info, &diag) == LV_E_TYPE_MISMATCH,
             "priority type before mode/owner");
    FP_CHECK(lvmps_handle_require(table, &h1, 7, LV_MODE_UNRESTRICTED, &owner_b,
                                  &info, &diag) == LV_E_OUT_OF_SCOPE,
             "priority mode before owner");

    /* Failed require leaves out_info untouched. */
    {
        lv_obj_info sentinel;
        memset(&sentinel, 0xEE, sizeof(sentinel));
        info = sentinel;
        (void)lvmps_handle_require(table, &h1, 8, LVMPS_MODE_ANY, NULL, &info, &diag);
        FP_CHECK(memcmp(&info, &sentinel, sizeof(info)) == 0,
                 "failed require must not write out_info");
    }
}

static void test_tampering(void)
{
    lv_handle_table *table = new_table(4);
    lv_handle original;
    lv_handle_spec spec = make_spec(make_cell(5, 6, 7), 3, LV_MODE_RESTRICTED);
    lv_obj_info info;
    lv_diag diag;
    unsigned i;

    if (table == NULL) {
        FP_CHECK(0, "table create failed");
        return;
    }
    memset(&original, 0, sizeof(original));
    if (lvmps_handle_issue(table, &spec, &original) != LV_OK) {
        FP_CHECK(0, "issue failed");
        return;
    }

    /* Flip each of the 48 bytes: every field participates in validation. */
    for (i = 0; i < sizeof(lv_handle); ++i) {
        lv_handle mutated = original;
        lv_obj_info sentinel;
        unsigned char *bytes = (unsigned char *)&mutated;
        lv_err rc;

        memset(&sentinel, 0xEE, sizeof(sentinel));
        info = sentinel;
        bytes[i] ^= 0x01u;
        rc = lvmps_handle_resolve(table, &mutated, &info);
        FP_CHECK(rc == LV_E_STALE_HANDLE, "byte %u mutated: resolve rc=%u", i, rc);
        FP_CHECK(memcmp(&info, &sentinel, sizeof(info)) == 0,
                 "byte %u mutated: out untouched", i);
        rc = lvmps_handle_require(table, &mutated, 0, LVMPS_MODE_ANY, NULL,
                                  &info, &diag);
        FP_CHECK(rc == LV_E_STALE_HANDLE, "byte %u mutated: require rc=%u", i, rc);
        FP_CHECK(diag_is(&diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE),
                 "byte %u mutated: diag status=%u reason=%u", i, diag.status,
                 diag.reason);
        rc = lvmps_handle_retire(table, &mutated);
        FP_CHECK(rc == LV_E_STALE_HANDLE, "byte %u mutated: retire rc=%u", i, rc);
    }

    /* Targeted single-field mutations. */
    {
        lv_handle m;
        m = original;
        m.issuance_domain ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "domain mutation");
        m = original;
        m.boot_generation ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "boot generation mutation");
        m = original;
        m.pool_epoch ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "pool epoch mutation");
        m = original;
        m.resource_id ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "resource id mutation");
        m = original;
        m.resource_id ^= UINT64_C(0x100000000);
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "table serial mutation");
        m = original;
        m.generation ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "generation mutation");
        m = original;
        m.type ^= 1u;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "type mutation");
        m = original;
        m.mode = LV_MODE_UNRESTRICTED;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "mode mutation is stale, not mode mismatch");
        m = original;
        m.flags = LV_HANDLE_FLAG_DERIVED;
        FP_CHECK(lvmps_handle_resolve(table, &m, &info) == LV_E_STALE_HANDLE,
                 "flags mutation");
    }
    {
        lv_handle zero;
        lv_handle ones;
        memset(&zero, 0, sizeof(zero));
        memset(&ones, 0xFF, sizeof(ones));
        FP_CHECK(lvmps_handle_resolve(table, &zero, &info) == LV_E_STALE_HANDLE,
                 "zero token stale");
        FP_CHECK(lvmps_handle_resolve(table, &ones, &info) == LV_E_STALE_HANDLE,
                 "all-ones token stale");
        FP_CHECK(lvmps_handle_retire(table, &zero) == LV_E_STALE_HANDLE,
                 "retire zero token stale");
    }

    /* The original token is still live; a mutated token cannot retire it. */
    {
        lv_handle mutated = original;
        mutated.type ^= 1u;
        FP_CHECK(lvmps_handle_retire(table, &mutated) == LV_E_STALE_HANDLE,
                 "mutated retire rejected");
        FP_CHECK(lvmps_handle_resolve(table, &original, &info) == LV_OK,
                 "live handle survives mutated retire attempt");
    }
}

static void test_capacity_and_aba(void)
{
    lv_handle_table *table = new_table(2);
    lv_handle a;
    lv_handle b;
    lv_handle c;
    lv_handle d;
    lv_handle_spec spec = make_spec(make_cell(1, 1, 1), 4, LV_MODE_RESTRICTED);
    lv_obj_info info;

    if (table == NULL) {
        FP_CHECK(0, "table create failed");
        return;
    }
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&c, 0xEE, sizeof(c));
    memset(&d, 0, sizeof(d));

    FP_CHECK(lvmps_handle_issue(table, &spec, &a) == LV_OK, "issue a");
    FP_CHECK(lvmps_handle_issue(table, &spec, &b) == LV_OK, "issue b");
    FP_CHECK(a.resource_id != b.resource_id, "a/b distinct resource ids");

    /* Capacity full: named E_ARENA_FULL, *out untouched, live handles valid. */
    FP_CHECK(lvmps_handle_issue(table, &spec, &c) == LV_E_ARENA_FULL,
             "third issue must fail with capacity error");
    FP_CHECK(c.issuance_domain == UINT64_C(0xEEEEEEEEEEEEEEEE),
             "failed issue must not write *out");
    FP_CHECK(lvmps_handle_resolve(table, &a, &info) == LV_OK &&
                 info.resource_id == a.resource_id,
             "a still live after capacity failure");
    FP_CHECK(lvmps_handle_resolve(table, &b, &info) == LV_OK,
             "b still live after capacity failure");

    /* Retire a, then reuse its slot: higher generation, new resource_id. */
    FP_CHECK(lvmps_handle_retire(table, &a) == LV_OK, "retire a");
    FP_CHECK(lvmps_handle_resolve(table, &a, &info) == LV_E_STALE_HANDLE,
             "a stale after retire");
    FP_CHECK(lvmps_handle_retire(table, &a) == LV_E_STALE_HANDLE,
             "double retire a rejected");
    FP_CHECK(lvmps_handle_retire(table, &b) == LV_OK, "retire b");
    FP_CHECK(lvmps_handle_issue(table, &spec, &c) == LV_OK, "issue c after retire");
    FP_CHECK(c.resource_id != a.resource_id && c.resource_id != b.resource_id,
             "slot reuse assigns a new resource_id");
    FP_CHECK(c.generation == 2u, "slot reuse generation=2, got %u", c.generation);
    FP_CHECK(lvmps_handle_resolve(table, &a, &info) == LV_E_STALE_HANDLE,
             "old a stale after slot reuse");
    FP_CHECK(lvmps_handle_resolve(table, &b, &info) == LV_E_STALE_HANDLE,
             "old b stale after slot reuse");
    FP_CHECK(lvmps_handle_resolve(table, &c, &info) == LV_OK &&
                 info.resource_id == c.resource_id && info.generation == 2u,
             "new c resolves");

    /* ABA churn at capacity 1: every old token stays stale. */
    {
        lv_handle_table *one = new_table(1);
        lv_handle history[33];
        lv_handle current;
        unsigned i;
        int all_stale = 1;

        if (one == NULL) {
            FP_CHECK(0, "capacity-1 table create failed");
            return;
        }
        memset(history, 0, sizeof(history));
        for (i = 0; i < 32; ++i) {
            lv_handle h;
            memset(&h, 0, sizeof(h));
            if (lvmps_handle_issue(one, &spec, &h) != LV_OK) {
                all_stale = 0;
                break;
            }
            if (h.generation != i + 1u) {
                all_stale = 0;
                break;
            }
            if (i > 0 && h.resource_id <= history[i - 1u].resource_id) {
                all_stale = 0;
                break;
            }
            history[i] = h;
            if (lvmps_handle_retire(one, &h) != LV_OK) {
                all_stale = 0;
                break;
            }
        }
        FP_CHECK(all_stale, "32 ABA churn rounds with monotonic gen/resource id");
        for (i = 0; i < 32; ++i) {
            void *dummy = NULL;
            (void)dummy;
            if (lvmps_handle_resolve(one, &history[i], &info) != LV_E_STALE_HANDLE) {
                all_stale = 0;
            }
        }
        FP_CHECK(all_stale, "all 32 old tokens stale");
        memset(&current, 0, sizeof(current));
        FP_CHECK(lvmps_handle_issue(one, &spec, &current) == LV_OK,
                 "fresh issue after churn");
        FP_CHECK(lvmps_handle_resolve(one, &current, &info) == LV_OK &&
                     info.generation == 33u,
                 "current token generation=33, got %u", info.generation);
        FP_CHECK(lvmps_handle_issue(one, &spec, &d) == LV_E_ARENA_FULL,
                 "capacity-1 full again");
    }
}

static void test_derive_and_cascade(void)
{
    lv_handle_table *table = new_table(16);
    lv_cell_id owner_a = make_cell(1, 10, 1);
    lv_cell_id owner_b = make_cell(1, 11, 1);
    lv_handle root;
    lv_handle child1;
    lv_handle child2;
    lv_handle grand1;
    lv_handle grand2;
    lv_handle sibling;
    lv_handle_spec spec;
    lv_handle_spec child_spec;
    lv_obj_info info;
    lv_diag diag;

    if (table == NULL) {
        FP_CHECK(0, "table create failed");
        return;
    }
    memset(&root, 0, sizeof(root));
    memset(&child1, 0, sizeof(child1));
    memset(&child2, 0, sizeof(child2));
    memset(&grand1, 0, sizeof(grand1));
    memset(&grand2, 0, sizeof(grand2));
    memset(&sibling, 0, sizeof(sibling));

    spec = make_spec(owner_a, 5, LV_MODE_RESTRICTED);
    child_spec = make_spec(owner_b, 5, LV_MODE_RESTRICTED);
    FP_CHECK(lvmps_handle_issue(table, &spec, &root) == LV_OK, "issue root");
    FP_CHECK(lvmps_handle_issue(table, &spec, &sibling) == LV_OK, "issue sibling");

    /* Restricted parent can only derive restricted children. */
    {
        lv_handle_spec esc = make_spec(owner_b, 5, LV_MODE_UNRESTRICTED);
        lv_handle bad;
        memset(&bad, 0xEE, sizeof(bad));
        FP_CHECK(lvmps_handle_derive(table, &root, &esc, &bad) == LV_E_OUT_OF_SCOPE,
                 "restricted parent -> unrestricted child rc=%u", 0);
        FP_CHECK(bad.issuance_domain == UINT64_C(0xEEEEEEEEEEEEEEEE),
                 "failed derive must not write *out");
        FP_CHECK(lvmps_handle_derive(table, &root, &spec, &bad) == LV_OK,
                 "restricted parent -> restricted child");
        FP_CHECK(bad.flags == LV_HANDLE_FLAG_DERIVED, "derived flag set");
        FP_CHECK(lvmps_handle_retire(table, &bad) == LV_OK, "cleanup derived");
    }

    /* Invalid derive arguments. */
    {
        lv_handle_spec badspec = make_spec(owner_a, 0, LV_MODE_RESTRICTED);
        lv_handle bad;
        memset(&bad, 0xEE, sizeof(bad));
        FP_CHECK(lvmps_handle_derive(NULL, &root, &spec, &bad) == LV_E_INTERNAL,
                 "derive NULL table");
        FP_CHECK(lvmps_handle_derive(table, NULL, &spec, &bad) == LV_E_INTERNAL,
                 "derive NULL parent");
        FP_CHECK(lvmps_handle_derive(table, &root, NULL, &bad) == LV_E_INTERNAL,
                 "derive NULL spec");
        FP_CHECK(lvmps_handle_derive(table, &root, &spec, NULL) == LV_E_INTERNAL,
                 "derive NULL out");
        FP_CHECK(lvmps_handle_derive(table, &root, &badspec, &bad) == LV_E_INTERNAL,
                 "derive invalid child spec");
        FP_CHECK(bad.issuance_domain == UINT64_C(0xEEEEEEEEEEEEEEEE),
                 "failed derive leaves *out");
    }

    FP_CHECK(lvmps_handle_derive(table, &root, &child_spec, &child1) == LV_OK,
             "derive child1");
    FP_CHECK(lvmps_handle_derive(table, &root, &child_spec, &child2) == LV_OK,
             "derive child2");
    FP_CHECK(lvmps_handle_derive(table, &child1, &child_spec, &grand1) == LV_OK,
             "derive grandchild1");
    FP_CHECK(lvmps_handle_derive(table, &child2, &child_spec, &grand2) == LV_OK,
             "derive grandchild2");

    FP_CHECK(child1.flags == LV_HANDLE_FLAG_DERIVED, "child1 derived flag");
    FP_CHECK(lvmps_handle_resolve(table, &child1, &info) == LV_OK,
             "resolve child1");
    FP_CHECK(info.has_parent == 1u && info.depth == 1u, "child1 parent/depth");
    FP_CHECK(memcmp(&info.parent, &root, sizeof(root)) == 0,
             "child1 exact parent token");
    FP_CHECK(cell_eq(info.owner, owner_b),
             "child owner comes from spec.owner");
    FP_CHECK(lvmps_handle_resolve(table, &grand1, &info) == LV_OK &&
                 info.has_parent == 1u && info.depth == 2u &&
                 memcmp(&info.parent, &child1, sizeof(child1)) == 0,
             "grandchild1 parent/depth");

    /* Owner check applies to the child's owner, not the parent's. */
    FP_CHECK(lvmps_handle_require(table, &child1, 5, LV_MODE_RESTRICTED,
                                  &owner_a, &info, &diag) == LV_E_OWNER_MISMATCH,
             "parent owner is not child owner");
    FP_CHECK(lvmps_handle_require(table, &child1, 5, LV_MODE_RESTRICTED,
                                  &owner_b, &info, &diag) == LV_OK,
             "child owner accepted");

    /* Retiring an intermediate node invalidates only its subtree. */
    FP_CHECK(lvmps_handle_retire(table, &child1) == LV_OK, "retire child1");
    FP_CHECK(lvmps_handle_resolve(table, &child1, &info) == LV_E_STALE_HANDLE,
             "child1 stale");
    FP_CHECK(lvmps_handle_resolve(table, &grand1, &info) == LV_E_STALE_HANDLE,
             "grandchild1 cascade stale");
    FP_CHECK(lvmps_handle_retire(table, &grand1) == LV_E_STALE_HANDLE,
             "retiring cascaded grandchild is stale");
    FP_CHECK(lvmps_handle_resolve(table, &root, &info) == LV_OK, "root live");
    FP_CHECK(lvmps_handle_resolve(table, &child2, &info) == LV_OK,
             "sibling subtree child2 live");
    FP_CHECK(lvmps_handle_resolve(table, &grand2, &info) == LV_OK,
             "sibling subtree grandchild2 live");
    FP_CHECK(lvmps_handle_resolve(table, &sibling, &info) == LV_OK,
             "unrelated sibling live");

    /* Retiring the root invalidates every remaining descendant transitively. */
    FP_CHECK(lvmps_handle_retire(table, &root) == LV_OK, "retire root");
    FP_CHECK(lvmps_handle_resolve(table, &root, &info) == LV_E_STALE_HANDLE,
             "root stale");
    FP_CHECK(lvmps_handle_resolve(table, &child2, &info) == LV_E_STALE_HANDLE,
             "child2 cascade stale");
    FP_CHECK(lvmps_handle_resolve(table, &grand2, &info) == LV_E_STALE_HANDLE,
             "grandchild2 cascade stale");
    FP_CHECK(lvmps_handle_resolve(table, &sibling, &info) == LV_OK,
             "unrelated sibling survives root retire");
    FP_CHECK(lvmps_handle_retire(table, &child2) == LV_E_STALE_HANDLE,
             "cascaded child2 retire is stale");
    FP_CHECK(lvmps_handle_retire(table, &grand2) == LV_E_STALE_HANDLE,
             "cascaded grandchild2 retire is stale");
    FP_CHECK(lvmps_handle_retire(table, &sibling) == LV_OK, "retire sibling");

    /* Unrestricted parent may derive restricted or unrestricted children;
     * unrestricted children stay unrestricted without escalation artefacts. */
    {
        lv_handle_table *t2 = new_table(8);
        lv_handle uroot;
        lv_handle uchild;
        lv_handle rchild;
        lv_handle_spec uspec = make_spec(owner_a, 6, LV_MODE_UNRESTRICTED);
        lv_handle_spec rspec = make_spec(owner_a, 6, LV_MODE_RESTRICTED);
        lv_handle_spec uspec2 = make_spec(owner_a, 6, LV_MODE_UNRESTRICTED);

        if (t2 == NULL) {
            FP_CHECK(0, "t2 create failed");
            return;
        }
        memset(&uroot, 0, sizeof(uroot));
        memset(&uchild, 0, sizeof(uchild));
        memset(&rchild, 0, sizeof(rchild));
        FP_CHECK(lvmps_handle_issue(t2, &uspec, &uroot) == LV_OK, "issue uroot");
        FP_CHECK(lvmps_handle_derive(t2, &uroot, &uspec2, &uchild) == LV_OK,
                 "unrestricted -> unrestricted derive");
        FP_CHECK(lvmps_handle_derive(t2, &uroot, &rspec, &rchild) == LV_OK,
                 "unrestricted -> restricted derive (narrowing)");
        FP_CHECK(uchild.mode == LV_MODE_UNRESTRICTED &&
                     rchild.mode == LV_MODE_RESTRICTED,
                 "derived child modes");
        FP_CHECK(lvmps_handle_resolve(t2, &rchild, &info) == LV_OK &&
                     info.mode == LV_MODE_RESTRICTED &&
                     info.parent.resource_id == uroot.resource_id,
                 "narrowed child retains unrestricted parent link");
        FP_CHECK(lvmps_handle_require(t2, &uchild, 6, LV_MODE_UNRESTRICTED,
                                      &owner_a, &info, &diag) == LV_OK,
                 "unrestricted child requires unrestricted mode");
        FP_CHECK(lvmps_handle_require(t2, &uchild, 6, LV_MODE_RESTRICTED,
                                      &owner_a, &info, &diag) == LV_E_OUT_OF_SCOPE,
                 "unrestricted child rejected under restricted expectation");
    }

    /* Deep chain: 100 levels cascade completely, one pass. */
    {
        lv_handle_table *chain = new_table(256);
        lv_handle nodes[101];
        lv_handle_spec cs = make_spec(owner_a, 5, LV_MODE_RESTRICTED);
        unsigned i;
        int ok = 1;

        if (chain == NULL) {
            FP_CHECK(0, "chain table create failed");
            return;
        }
        memset(nodes, 0, sizeof(nodes));
        if (lvmps_handle_issue(chain, &cs, &nodes[0]) != LV_OK) {
            ok = 0;
        }
        for (i = 1; i <= 100 && ok; ++i) {
            if (lvmps_handle_derive(chain, &nodes[i - 1u], &cs, &nodes[i]) != LV_OK) {
                ok = 0;
            }
        }
        FP_CHECK(ok, "chain of 101 handles derived");
        if (ok) {
            if (lvmps_handle_resolve(chain, &nodes[100], &info) != LV_OK ||
                info.depth != 100u || info.has_parent != 1u) {
                ok = 0;
            }
            FP_CHECK(ok, "deepest node depth=100");
            FP_CHECK(lvmps_handle_retire(chain, &nodes[0]) == LV_OK,
                     "retire chain root");
            for (i = 0; i <= 100; ++i) {
                if (lvmps_handle_resolve(chain, &nodes[i], &info) !=
                    LV_E_STALE_HANDLE) {
                    ok = 0;
                }
            }
            FP_CHECK(ok, "all 101 chain nodes stale after root retire");
            /* Slots are reusable after cascade. */
            {
                lv_handle fresh;
                memset(&fresh, 0, sizeof(fresh));
                FP_CHECK(lvmps_handle_issue(chain, &cs, &fresh) == LV_OK,
                         "issue after full cascade");
                FP_CHECK(lvmps_handle_resolve(chain, &fresh, &info) == LV_OK,
                         "fresh handle resolves after cascade");
            }
        }
    }
}

static void test_cross_table_isolation(void)
{
    lv_handle_table *t1;
    lv_handle_table *t2;
    lv_handle h1;
    lv_handle h2;
    lv_handle_spec spec = make_spec(make_cell(1, 1, 1), 2, LV_MODE_RESTRICTED);
    lv_obj_info info;
    lv_diag diag;

    /* Both tables are created with identical configuration (same domain, epoch,
     * boot generation and capacity): tokens must still not cross tables. */
    memset(g_storage, 0, sizeof(g_storage));
    {
        lv_arena *arena = NULL;
        lv_handle_config cfg = make_cfg(4);
        if (lvmps_arena_create(g_storage, sizeof(g_storage), &arena) != LV_OK ||
            lvmps_handle_table_create(arena, &cfg, &t1) != LV_OK ||
            lvmps_handle_table_create(arena, &cfg, &t2) != LV_OK) {
            FP_CHECK(0, "two tables create failed");
            return;
        }
    }
    memset(&h1, 0, sizeof(h1));
    memset(&h2, 0, sizeof(h2));
    FP_CHECK(lvmps_handle_issue(t1, &spec, &h1) == LV_OK, "issue on t1");
    FP_CHECK(lvmps_handle_issue(t2, &spec, &h2) == LV_OK, "issue on t2");
    FP_CHECK(memcmp(&h1, &h2, sizeof(h1)) != 0,
             "tokens from identical-config tables must differ");

    FP_CHECK(lvmps_handle_resolve(t2, &h1, &info) == LV_E_STALE_HANDLE,
             "cross-table resolve rejected");
    FP_CHECK(lvmps_handle_require(t2, &h1, 0, LVMPS_MODE_ANY, NULL, &info,
                                  &diag) == LV_E_STALE_HANDLE,
             "cross-table require rejected");
    FP_CHECK(diag_is(&diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE),
             "cross-table diag");
    FP_CHECK(lvmps_handle_retire(t2, &h1) == LV_E_STALE_HANDLE,
             "cross-table retire rejected");
    FP_CHECK(lvmps_handle_resolve(t1, &h1, &info) == LV_OK,
             "t1 handle survives cross-table retire attempt");
    FP_CHECK(lvmps_handle_resolve(t2, &h2, &info) == LV_OK,
             "t2 handle still live");
    FP_CHECK(lvmps_handle_retire(t2, &h2) == LV_OK, "retire t2 handle");
    FP_CHECK(lvmps_handle_resolve(t1, &h1, &info) == LV_OK,
             "t1 handle unaffected by t2 retire");
}

/* ---------------------------------------------------------- concurrency */

typedef struct churn_arg {
    lv_handle_table *table;
    unsigned thread_index;
    unsigned iterations;
    unsigned errors;
    unsigned full_retries;
    unsigned cascades;
} churn_arg;

static void *churn_main(void *opaque)
{
    churn_arg *arg = (churn_arg *)opaque;
    lv_cell_id owner = make_cell(1, arg->thread_index + 1u, 1);
    lv_handle_spec spec = make_spec(owner, 10u + arg->thread_index,
                                    LV_MODE_RESTRICTED);
    unsigned i;

    for (i = 0; i < arg->iterations; ++i) {
        lv_handle parent;
        lv_handle child;
        lv_obj_info info;
        lv_err rc;

        memset(&parent, 0, sizeof(parent));
        rc = lvmps_handle_issue(arg->table, &spec, &parent);
        if (rc == LV_E_ARENA_FULL) {
            arg->full_retries++;
            fp_test_sleep_ms(0);
            continue;
        }
        if (rc != LV_OK) {
            arg->errors++;
            continue;
        }
        rc = lvmps_handle_resolve(arg->table, &parent, &info);
        if (rc != LV_OK || info.resource_id != parent.resource_id ||
            info.generation != parent.generation || info.has_parent != 0 ||
            info.depth != 0 || !cell_eq(info.owner, owner) ||
            info.type != 10u + arg->thread_index) {
            arg->errors++;
        }
        memset(&child, 0, sizeof(child));
        rc = lvmps_handle_derive(arg->table, &parent, &spec, &child);
        if (rc == LV_E_ARENA_FULL) {
            /* Capacity exhausted by concurrent live handles: retire parent. */
            if (lvmps_handle_retire(arg->table, &parent) != LV_OK) {
                arg->errors++;
            }
            if (lvmps_handle_resolve(arg->table, &parent, &info) !=
                LV_E_STALE_HANDLE) {
                arg->errors++;
            }
            continue;
        }
        if (rc != LV_OK) {
            arg->errors++;
            (void)lvmps_handle_retire(arg->table, &parent);
            continue;
        }
        arg->cascades++;
        if (lvmps_handle_resolve(arg->table, &child, &info) != LV_OK ||
            info.has_parent != 1u || info.depth != 1u ||
            info.flags != LV_HANDLE_FLAG_DERIVED ||
            memcmp(&info.parent, &parent, sizeof(parent)) != 0 ||
            !cell_eq(info.owner, owner)) {
            arg->errors++;
        }
        if (lvmps_handle_retire(arg->table, &parent) != LV_OK) {
            arg->errors++;
        }
        if (lvmps_handle_resolve(arg->table, &parent, &info) !=
            LV_E_STALE_HANDLE) {
            arg->errors++;
        }
        if (lvmps_handle_resolve(arg->table, &child, &info) !=
            LV_E_STALE_HANDLE) {
            arg->errors++;
        }
        if (lvmps_handle_retire(arg->table, &child) != LV_E_STALE_HANDLE) {
            arg->errors++;
        }
    }
    return NULL;
}

static void test_concurrency(void)
{
    enum { THREADS = 8, ITERS = 600 };
    pthread_t threads[THREADS];
    churn_arg args[THREADS];
    lv_handle_table *table = new_table(12);
    unsigned i;
    unsigned errors = 0;
    unsigned full = 0;
    unsigned cascades = 0;

    if (table == NULL) {
        FP_CHECK(0, "concurrency table create failed");
        return;
    }
    fp_test_watchdog(30);
    for (i = 0; i < THREADS; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].table = table;
        args[i].thread_index = i;
        args[i].iterations = ITERS;
        if (pthread_create(&threads[i], NULL, churn_main, &args[i]) != 0) {
            FP_CHECK(0, "pthread_create %u", i);
        }
    }
    for (i = 0; i < THREADS; ++i) {
        (void)pthread_join(threads[i], NULL);
        errors += args[i].errors;
        full += args[i].full_retries;
        cascades += args[i].cascades;
    }
    fp_test_watchdog_cancel();
    FP_CHECK(errors == 0, "concurrent churn errors=%u", errors);
    FP_CHECK(cascades > 0, "concurrent derives exercised");
    (void)full;

    /* All handles were retired (or never issued): the table is reusable. */
    {
        lv_handle_spec spec = make_spec(make_cell(9, 9, 9), 1, LV_MODE_RESTRICTED);
        lv_handle handles[12];
        unsigned ok = 0;

        memset(handles, 0, sizeof(handles));
        for (i = 0; i < 12; ++i) {
            if (lvmps_handle_issue(table, &spec, &handles[i]) == LV_OK) {
                ok++;
            }
        }
        FP_CHECK(ok == 12u, "all 12 slots reusable after churn: %u", ok);
        {
            lv_handle extra;
            memset(&extra, 0, sizeof(extra));
            FP_CHECK(lvmps_handle_issue(table, &spec, &extra) == LV_E_ARENA_FULL,
                     "13th issue full");
        }
        for (i = 0; i < 12; ++i) {
            FP_CHECK(lvmps_handle_retire(table, &handles[i]) == LV_OK,
                     "retire %u", i);
        }
    }
}

typedef struct race_arg {
    lv_handle_table *table;
    lv_handle children[4];
    atomic_int *stop;
    atomic_int *retired;
    atomic_int *stale_seen;
    atomic_int *success_after_stale;
    atomic_int *successes;
} race_arg;

static void *race_resolver(void *opaque)
{
    race_arg *arg = (race_arg *)opaque;
    int local_stale = 0;
    unsigned i = 0;

    while (atomic_load_explicit(arg->stop, memory_order_acquire) == 0) {
        lv_handle child = arg->children[i % 4u];
        lv_obj_info info;
        lv_err rc = lvmps_handle_resolve(arg->table, &child, &info);

        if (rc == LV_OK) {
            if (local_stale != 0) {
                atomic_fetch_add_explicit(arg->success_after_stale, 1,
                                          memory_order_relaxed);
            }
            if (info.has_parent != 1u || info.depth != 1u ||
                info.flags != LV_HANDLE_FLAG_DERIVED) {
                atomic_fetch_add_explicit(arg->success_after_stale, 1,
                                          memory_order_relaxed);
            }
            atomic_fetch_add_explicit(arg->successes, 1, memory_order_relaxed);
        } else if (rc == LV_E_STALE_HANDLE) {
            local_stale = 1;
            atomic_fetch_add_explicit(arg->stale_seen, 1, memory_order_relaxed);
        } else {
            atomic_fetch_add_explicit(arg->success_after_stale, 1,
                                      memory_order_relaxed);
        }
        i++;
    }
    return NULL;
}

static void test_cascade_race(void)
{
    enum { RESOLVERS = 4 };
    lv_handle_table *table = new_table(8);
    lv_cell_id owner = make_cell(2, 2, 2);
    lv_handle_spec spec = make_spec(owner, 3, LV_MODE_RESTRICTED);
    lv_handle root;
    race_arg arg;
    pthread_t threads[RESOLVERS];
    atomic_int stop;
    atomic_int retired;
    atomic_int stale_seen;
    atomic_int success_after_stale;
    atomic_int successes;
    unsigned i;
    int all_stale = 1;

    if (table == NULL) {
        FP_CHECK(0, "race table create failed");
        return;
    }
    memset(&arg, 0, sizeof(arg));
    memset(&root, 0, sizeof(root));
    atomic_init(&stop, 0);
    atomic_init(&retired, 0);
    atomic_init(&stale_seen, 0);
    atomic_init(&success_after_stale, 0);
    atomic_init(&successes, 0);
    arg.table = table;
    arg.stop = &stop;
    arg.retired = &retired;
    arg.stale_seen = &stale_seen;
    arg.success_after_stale = &success_after_stale;
    arg.successes = &successes;

    if (lvmps_handle_issue(table, &spec, &root) != LV_OK) {
        FP_CHECK(0, "race root issue failed");
        return;
    }
    for (i = 0; i < 4; ++i) {
        memset(&arg.children[i], 0, sizeof(arg.children[i]));
        if (lvmps_handle_derive(table, &root, &spec, &arg.children[i]) != LV_OK) {
            FP_CHECK(0, "race child derive %u failed", i);
            return;
        }
    }

    fp_test_watchdog(30);
    for (i = 0; i < RESOLVERS; ++i) {
        if (pthread_create(&threads[i], NULL, race_resolver, &arg) != 0) {
            FP_CHECK(0, "resolver pthread_create %u", i);
        }
    }
    /* Let resolvers observe live children, then retire the root while they
     * keep resolving: every subsequent resolve must fail closed. */
    fp_test_sleep_ms(5);
    FP_CHECK(lvmps_handle_retire(table, &root) == LV_OK, "race retire root");
    atomic_store_explicit(&retired, 1, memory_order_release);
    fp_test_sleep_ms(5);
    atomic_store_explicit(&stop, 1, memory_order_release);
    for (i = 0; i < RESOLVERS; ++i) {
        (void)pthread_join(threads[i], NULL);
    }
    fp_test_watchdog_cancel();

    for (i = 0; i < 4; ++i) {
        lv_obj_info info;
        if (lvmps_handle_resolve(table, &arg.children[i], &info) !=
            LV_E_STALE_HANDLE) {
            all_stale = 0;
        }
    }
    FP_CHECK(all_stale, "all children stale after concurrent retire");
    FP_CHECK(atomic_load(&stale_seen) > 0, "resolvers observed stale state");
    FP_CHECK(atomic_load(&success_after_stale) == 0,
             "no success after stale observed (torn reads=%d)",
             atomic_load(&success_after_stale));
    FP_CHECK(atomic_load(&successes) > 0,
             "resolvers observed live children before retire");
}

static void test_generation_reuse_and_long_chain(void)
{
    /* Reuse after cascade: retire a subtree and verify reused slots get new
     * resource ids and higher generations while old tokens stay stale. */
    lv_handle_table *table = new_table(4);
    lv_cell_id owner = make_cell(3, 3, 3);
    lv_handle_spec spec = make_spec(owner, 2, LV_MODE_RESTRICTED);
    lv_handle root;
    lv_handle child;
    lv_handle reused;
    lv_obj_info info;
    int i;

    if (table == NULL) {
        FP_CHECK(0, "reuse table create failed");
        return;
    }
    memset(&root, 0, sizeof(root));
    memset(&child, 0, sizeof(child));
    memset(&reused, 0, sizeof(reused));
    FP_CHECK(lvmps_handle_issue(table, &spec, &root) == LV_OK, "issue root");
    FP_CHECK(lvmps_handle_derive(table, &root, &spec, &child) == LV_OK,
             "derive child");
    FP_CHECK(lvmps_handle_retire(table, &root) == LV_OK, "retire root");
    /* Two slots are free now; issue enough handles to reuse both. */
    {
        lv_handle h[2];
        int ok = 1;
        memset(h, 0, sizeof(h));
        for (i = 0; i < 2; ++i) {
            if (lvmps_handle_issue(table, &spec, &h[i]) != LV_OK) {
                ok = 0;
            }
        }
        FP_CHECK(ok, "reissue after cascade");
        for (i = 0; i < 2; ++i) {
            if (lvmps_handle_resolve(table, &h[i], &info) != LV_OK) {
                ok = 0;
            }
            if (h[i].resource_id == root.resource_id ||
                h[i].resource_id == child.resource_id) {
                ok = 0;
            }
            if (h[i].generation < 2u) {
                /* Both old slots were issued once before reuse. */
                ok = 0;
            }
        }
        FP_CHECK(ok, "reused slots have new resource ids and higher generations");
        FP_CHECK(lvmps_handle_resolve(table, &root, &info) == LV_E_STALE_HANDLE &&
                     lvmps_handle_resolve(table, &child, &info) ==
                         LV_E_STALE_HANDLE,
                 "old subclass tokens remain stale after slot reuse");
        for (i = 0; i < 2; ++i) {
            (void)lvmps_handle_retire(table, &h[i]);
        }
    }
    (void)reused;
}

int main(void)
{
    test_config_and_validation();
    test_issue_resolve_and_owner();
    test_tampering();
    test_capacity_and_aba();
    test_derive_and_cascade();
    test_cross_table_isolation();
    test_concurrency();
    test_cascade_race();
    test_generation_reuse_and_long_chain();
    return fp_test_done("fp_handle");
}
