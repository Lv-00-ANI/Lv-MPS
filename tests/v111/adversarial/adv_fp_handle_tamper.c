/* M0.A1 adversarial: exhaustive token tampering, ABA churn and cascade
 * counterexample search.
 *
 * Searches for a token mutation that is still accepted, a reused slot whose
 * old token resolves, a cascade that misses a descendant or invalidates a
 * non-descendant, or a cross-table token that is accepted. Any counterexample
 * prints details and exits non-zero; exit 0 means none was found.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char g_storage[1u << 20];
static unsigned failures = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__, __LINE__);   \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static lv_handle_config make_cfg(uint32_t cap)
{
    lv_handle_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.issuance_domain = 0xabcdu;
    cfg.boot_generation = lvmps_boot_generation();
    cfg.pool_epoch = 0x1234u;
    cfg.capacity = cap;
    return cfg;
}

static lv_handle_spec make_spec(uint64_t instance, uint32_t type, uint32_t mode)
{
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner.realm = 1u;
    spec.owner.instance = instance;
    spec.owner.generation = 1u;
    spec.type = type;
    spec.mode = mode;
    return spec;
}

static lv_handle_table *new_table(lv_arena **arena_out, uint32_t cap)
{
    lv_handle_config cfg = make_cfg(cap);
    lv_arena *arena = NULL;
    lv_handle_table *table = NULL;

    memset(g_storage, 0, sizeof(g_storage));
    if (lvmps_arena_create(g_storage, sizeof(g_storage), &arena) != LV_OK) {
        return NULL;
    }
    if (lvmps_handle_table_create(arena, &cfg, &table) != LV_OK) {
        return NULL;
    }
    if (arena_out != NULL) {
        *arena_out = arena;
    }
    return table;
}

static void test_exhaustive_tampering(void)
{
    lv_handle_table *table = new_table(NULL, 8u);
    lv_handle live;
    lv_handle_spec spec = make_spec(7u, 9u, LV_MODE_RESTRICTED);
    unsigned byte;
    unsigned bit;

    CHECK(table != NULL, "table create");
    if (table == NULL) {
        return;
    }
    memset(&live, 0, sizeof(live));
    CHECK(lvmps_handle_issue(table, &spec, &live) == LV_OK, "issue live");

    /* Every single-bit mutation of every one of the 48 token bytes. */
    for (byte = 0; byte < sizeof(lv_handle); ++byte) {
        for (bit = 0; bit < 8u; ++bit) {
            lv_handle mutated = live;
            lv_obj_info info;
            lv_diag diag;
            unsigned char *bytes = (unsigned char *)&mutated;
            lv_err rc;

            bytes[byte] ^= (unsigned char)(1u << bit);
            memset(&info, 0xEE, sizeof(info));
            memset(&diag, 0, sizeof(diag));
            rc = lvmps_handle_resolve(table, &mutated, &info);
            CHECK(rc == LV_E_STALE_HANDLE,
                  "byte=%u bit=%u mutated resolve rc=%u", byte, bit, rc);
            CHECK(info.owner.realm == UINT64_C(0xEEEEEEEEEEEEEEEE),
                  "byte=%u bit=%u mutated resolve wrote out", byte, bit);

            memset(&info, 0xEE, sizeof(info));
            rc = lvmps_handle_require(table, &mutated, 9u, LV_MODE_RESTRICTED,
                                      NULL, &info, &diag);
            CHECK(rc == LV_E_STALE_HANDLE &&
                      diag.status == LV_E_STALE_HANDLE &&
                      diag.reason == LV_REASON_HANDLE_STALE,
                  "byte=%u bit=%u mutated require rc=%u", byte, bit, rc);
            CHECK(info.owner.realm == UINT64_C(0xEEEEEEEEEEEEEEEE),
                  "byte=%u bit=%u mutated require wrote out", byte, bit);

            rc = lvmps_handle_retire(table, &mutated);
            CHECK(rc == LV_E_STALE_HANDLE,
                  "byte=%u bit=%u mutated retire rc=%u", byte, bit, rc);
        }
        /* After mutating an entire byte's bits, the genuine token stays live. */
        {
            lv_obj_info info;
            CHECK(lvmps_handle_resolve(table, &live, &info) == LV_OK,
                  "live token broke after mutating byte %u", byte);
        }
    }

    /* The live token is still the only valid one; retire then stale. */
    {
        lv_obj_info info;
        CHECK(lvmps_handle_resolve(table, &live, &info) == LV_OK,
              "live token valid after exhaustive mutations");
        CHECK(lvmps_handle_retire(table, &live) == LV_OK, "retire live");
        CHECK(lvmps_handle_resolve(table, &live, &info) == LV_E_STALE_HANDLE,
              "retired token still resolves");
    }
}

static void test_aba_churn(void)
{
    lv_handle_table *table = new_table(NULL, 1u);
    lv_handle history[200];
    lv_handle_spec spec = make_spec(3u, 5u, LV_MODE_RESTRICTED);
    unsigned i;
    uint64_t previous_rid = 0;
    uint32_t previous_gen = 0;
    int all_ok = 1;

    CHECK(table != NULL, "aba table create");
    if (table == NULL) {
        return;
    }
    memset(history, 0, sizeof(history));
    for (i = 0; i < 200u; ++i) {
        lv_handle h;
        lv_obj_info info;

        memset(&h, 0, sizeof(h));
        if (lvmps_handle_issue(table, &spec, &h) != LV_OK) {
            all_ok = 0;
            break;
        }
        if (h.generation != i + 1u || h.resource_id <= previous_rid ||
            h.resource_id == 0u) {
            all_ok = 0;
            break;
        }
        previous_rid = h.resource_id;
        previous_gen = h.generation;
        history[i] = h;
        if (lvmps_handle_resolve(table, &h, &info) != LV_OK ||
            info.generation != h.generation ||
            info.resource_id != h.resource_id) {
            all_ok = 0;
            break;
        }
        if (lvmps_handle_retire(table, &h) != LV_OK) {
            all_ok = 0;
            break;
        }
    }
    CHECK(all_ok, "200 ABA churn rounds broke monotonic gen/resource id");
    CHECK(previous_gen == 200u, "final generation=%u", previous_gen);

    /* Every historical token must remain stale, including after a fresh issue
     * has reused the only slot again. */
    {
        lv_handle fresh;
        lv_obj_info info;
        unsigned stale_bad = 0;

        for (i = 0; i < 200u; ++i) {
            if (lvmps_handle_resolve(table, &history[i], &info) !=
                LV_E_STALE_HANDLE) {
                stale_bad++;
            }
        }
        CHECK(stale_bad == 0, "%u historical tokens still resolve", stale_bad);

        memset(&fresh, 0, sizeof(fresh));
        CHECK(lvmps_handle_issue(table, &spec, &fresh) == LV_OK, "fresh issue");
        CHECK(fresh.generation == 201u && fresh.resource_id > previous_rid,
              "fresh token generation=%u rid=%llu", fresh.generation,
              (unsigned long long)fresh.resource_id);
        stale_bad = 0;
        for (i = 0; i < 200u; ++i) {
            if (lvmps_handle_resolve(table, &history[i], &info) !=
                LV_E_STALE_HANDLE) {
                stale_bad++;
            }
        }
        CHECK(stale_bad == 0,
              "%u historical tokens resurrected after slot reuse", stale_bad);
        CHECK(lvmps_handle_resolve(table, &fresh, &info) == LV_OK,
              "fresh token resolves");
    }
}

static void test_interior_cascade(void)
{
    enum { DEPTH = 200 };
    lv_handle_table *table = new_table(NULL, 256u);
    lv_handle nodes[DEPTH + 1];
    lv_handle_spec spec = make_spec(11u, 4u, LV_MODE_RESTRICTED);
    unsigned i;
    lv_obj_info info;
    int ok = 1;

    CHECK(table != NULL, "cascade table create");
    if (table == NULL) {
        return;
    }
    memset(nodes, 0, sizeof(nodes));
    if (lvmps_handle_issue(table, &spec, &nodes[0]) != LV_OK) {
        ok = 0;
    }
    for (i = 1; i <= DEPTH && ok; ++i) {
        if (lvmps_handle_derive(table, &nodes[i - 1u], &spec, &nodes[i]) != LV_OK) {
            ok = 0;
        }
    }
    CHECK(ok, "derive chain of %d", DEPTH + 1);
    if (!ok) {
        return;
    }

    /* Retire the middle node: ancestors and unrelated nodes stay live, every
     * strict descendant becomes stale in one call. */
    CHECK(lvmps_handle_retire(table, &nodes[100]) == LV_OK, "retire node 100");
    for (i = 0; i <= DEPTH; ++i) {
        lv_err rc = lvmps_handle_resolve(table, &nodes[i], &info);
        if (i < 100u) {
            CHECK(rc == LV_OK, "ancestor node %u became stale rc=%u", i, rc);
            if (i > 0u) {
                CHECK(info.depth == i && info.has_parent == 1u &&
                          memcmp(&info.parent, &nodes[i - 1u],
                                 sizeof(lv_handle)) == 0,
                      "ancestor node %u parent link wrong", i);
            }
        } else {
            CHECK(rc == LV_E_STALE_HANDLE, "descendant node %u still live", i);
        }
    }

    /* Root retirement invalidates the remaining chain. */
    CHECK(lvmps_handle_retire(table, &nodes[0]) == LV_OK, "retire root");
    for (i = 0; i <= DEPTH; ++i) {
        CHECK(lvmps_handle_resolve(table, &nodes[i], &info) ==
                  LV_E_STALE_HANDLE,
              "node %u live after root retire", i);
    }
    /* All 201 slots were released; together with the 55 never-issued slots
     * the full capacity of 256 must now be usable, and the 257th issue must
     * report capacity exhaustion. */
    {
        lv_handle fresh[256];
        unsigned ok_count = 0;
        unsigned j;

        memset(fresh, 0, sizeof(fresh));
        for (j = 0; j < 256u; ++j) {
            if (lvmps_handle_issue(table, &spec, &fresh[j]) == LV_OK) {
                ok_count++;
            }
        }
        CHECK(ok_count == 256u, "only %u/256 slots reusable after cascade",
              ok_count);
        for (j = 0; j < 256u; ++j) {
            CHECK(lvmps_handle_resolve(table, &fresh[j], &info) == LV_OK,
                  "fresh handle %u not resolvable", j);
        }
        {
            lv_handle extra;
            memset(&extra, 0, sizeof(extra));
            CHECK(lvmps_handle_issue(table, &spec, &extra) == LV_E_ARENA_FULL,
                  "capacity 256 accepted a 257th handle");
        }
    }
}

static void test_cross_table(void)
{
    lv_arena *arena = NULL;
    lv_handle_table *table = new_table(&arena, 4u);
    lv_handle_table *table2 = NULL;
    lv_handle_config cfg = make_cfg(4u);
    lv_handle h;
    lv_handle h2;
    lv_handle_spec spec = make_spec(2u, 2u, LV_MODE_RESTRICTED);
    lv_obj_info info;

    CHECK(table != NULL && arena != NULL, "cross table setup");
    if (table == NULL || arena == NULL) {
        return;
    }
    CHECK(lvmps_handle_table_create(arena, &cfg, &table2) == LV_OK &&
              table2 != NULL,
          "second identical-config table create");
    if (table2 == NULL) {
        return;
    }
    memset(&h, 0, sizeof(h));
    memset(&h2, 0, sizeof(h2));
    CHECK(lvmps_handle_issue(table, &spec, &h) == LV_OK, "issue on table 1");
    CHECK(lvmps_handle_issue(table2, &spec, &h2) == LV_OK, "issue on table 2");
    CHECK(memcmp(&h, &h2, sizeof(h)) != 0,
          "identical-config tables issued identical tokens");
    CHECK(lvmps_handle_resolve(table2, &h, &info) == LV_E_STALE_HANDLE,
          "table 2 accepted table 1 token");
    CHECK(lvmps_handle_retire(table2, &h) == LV_E_STALE_HANDLE,
          "table 2 retired table 1 token");
    CHECK(lvmps_handle_resolve(table, &h, &info) == LV_OK,
          "table 1 token broken by cross-table attempt");
    CHECK(lvmps_handle_resolve(table2, &h2, &info) == LV_OK,
          "table 2 own token broken");
}

int main(void)
{
    test_exhaustive_tampering();
    test_aba_churn();
    test_interior_cascade();
    test_cross_table();

    if (failures != 0) {
        fprintf(stderr, "adv_fp_handle_tamper: %u counterexample(s)\n",
                failures);
        return 1;
    }
    printf("adv_fp_handle_tamper: PASS (384 bit mutations, 200 ABA rounds, "
           "201-node cascade, cross-table)\n");
    return 0;
}
