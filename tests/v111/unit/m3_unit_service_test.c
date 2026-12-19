/* M3.2 MPS-21 unit service tests: lifecycle/configuration, D13 A.4 atomicity
 * vs reference depth, canonical content hash, immutability/idempotency,
 * atomic/flow entry rules and local error mappings, list/get/analyze/stats,
 * capacity and multi-instance isolation.
 */
#include "unit/m3_unit_test_util.h"

#include <stdint.h>
#include <string.h>

#define REALM_A UINT64_C(7)
#define REALM_B UINT64_C(8)

static void copy_unit(m3u_unit *dst, const m3u_unit *src)
{
    *dst = *src;
    m3u_done(dst);
}

/* Expect a rejected register_unit call with exact status/reason/detail and no
 * registry side effect (unit count and registrations unchanged). */
static int expect_reg_fail(m3u_test *t, m3u_env *e, lv_unit_declaration *d,
                           lv_err xerr, lv_reason xreason, const char *xdetail,
                           const char *name)
{
    lv_unit_record rec;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag dg;
    lv_err err;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&dg, 0, sizeof(dg));
    (void)m3u_stats(e, &s0);
    err = e->ops->register_unit(e->ops->ctx, d, &rec, &dg);
    (void)m3u_stats(e, &s1);
    return m3u_check(t, err == xerr && dg.reason == xreason &&
                            dg.detail != NULL &&
                            strcmp(dg.detail, xdetail) == 0 &&
                            s1.units == s0.units &&
                            s1.registrations == s0.registrations,
                     name, "err=%s reason=%s detail=%s units=%u->%u regs=%llu->%llu",
                     lvmps_err_name(err), lvmps_reason_name(dg.reason),
                     dg.detail != NULL ? dg.detail : "?",
                     s0.units, s1.units,
                     (unsigned long long)s0.registrations,
                     (unsigned long long)s1.registrations);
}

static int expect_get_ok(m3u_test *t, m3u_env *e, const char *id,
                         uint64_t ver, uint32_t layer, uint32_t atomic,
                         uint32_t root_face, uint64_t reach_count,
                         const char *name)
{
    lv_unit_record rec;
    lv_err err = m3u_get(e, id, ver, &rec);
    return m3u_check(t, err == LV_OK && rec.layer_valid == 1u &&
                            rec.layer == layer && rec.atomic == atomic &&
                            rec.root_face_id == root_face &&
                            rec.reachable_count == reach_count &&
                            rec.struct_size == (uint32_t)sizeof(rec),
                     name,
                     "err=%s layer=%u(valid=%u want %u) atomic=%u(want %u) "
                     "root=%u(want %u) reach=%llu(want %llu)",
                     lvmps_err_name(err), rec.layer, rec.layer_valid, layer,
                     rec.atomic, atomic, rec.root_face_id, root_face,
                     (unsigned long long)rec.reachable_count,
                     (unsigned long long)reach_count);
}

/* ---- A.4: atomicity vs reference depth and immutability ------------------ */

static void test_a4(m3u_test *t, m3u_env *e)
{
    static const char *const names[5] = {"H.sha", "Check.eq", "W.write",
                                         "L.log", "P.param"};
    static const uint32_t fids[5] = {1u, 1u, 1u, 1u, 1u};
    static const uint64_t rules[5] = {0x101u, 0x102u, 0x103u, 0x104u, 0x105u};
    static const char *const ids[5] = {"H", "Check", "W", "L", "P"};
    lv_unit_record rec;
    lv_unit_record h1_rec, h2_rec, f1_rec, f2_rec;
    lv_unit_record recs[5];
    m3u_unit u;
    m3u_unit f;
    m3u_unit h2;
    m3u_unit f2;
    m3u_unit h3;
    m3u_unit f3;
    m3u_reach rr[5];
    uint64_t reach_hash;
    uint64_t f_reach_ids[5];
    uint32_t i;
    lv_err err;

    for (i = 0u; i < 5u; ++i) {
        m3u_atomic(&u, REALM_A, ids[i], 1u, fids[i], rules[i], names[i]);
        err = m3u_reg(e, &u, &recs[i]);
        m3u_check(t, err == LV_OK, "a4_register_leaf", "i=%u err=%s detail=%s",
                  i, lvmps_err_name(err),
                  e->diag.detail != NULL ? e->diag.detail : "?");
        m3u_check(t, recs[i].content_hash == m3u_model_content_hash(&u.decl) &&
                        recs[i].content_hash != 0u,
                  "a4_leaf_hash_matches_model", "i=%u hash=%llu model=%llu", i,
                  (unsigned long long)recs[i].content_hash,
                  (unsigned long long)m3u_model_content_hash(&u.decl));
        m3u_check(t, recs[i].layer_valid == 0u && recs[i].layer == 0u &&
                        recs[i].atomic == 1u && recs[i].root_face_id == 0u,
                  "a4_leaf_local_record", "i=%u", i);
    }
    for (i = 0u; i < 5u; ++i) {
        (void)expect_get_ok(t, e, ids[i], 1u, 0u, 1u, 0u, 0u, "a4_leaf_layer0");
        (void)m3u_get(e, ids[i], 1u, &rec);
        m3u_check(t, rec.reachable_hash == LVMPS_UNIT_REACHABLE_HASH_EMPTY,
                  "a4_leaf_empty_reachable_hash", "i=%u hash=%llu", i,
                  (unsigned long long)rec.reachable_hash);
    }

    /* F: root orchestrates H(order1), Check(order2), W(order3), refs L. */
    m3u_flow(&f, REALM_A, "F", 1u, 0x10u, "F.root");
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "H", 1u, 1u, 1u, 0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "Check", 1u, 1u,
                   2u, 0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "W", 1u, 1u, 3u, 0u);
    (void)m3u_edge(&f, (uint32_t)LV_UNIT_EDGE_REFERENCES, "L", 1u, 1u, 0u, 0u);
    m3u_done(&f);
    err = m3u_reg(e, &f, &f1_rec);
    m3u_check(t, err == LV_OK && f1_rec.content_hash == m3u_model_content_hash(&f.decl),
              "a4_f_register_hash", "err=%s", lvmps_err_name(err));
    (void)expect_get_ok(t, e, "F", 1u, 1u, 0u, 0x10u, 4u, "a4_f_layer1");
    (void)m3u_get(e, "F", 1u, &f1_rec);
    m3u_check(t, f1_rec.orchestrates_count == 3u &&
                    f1_rec.reference_count == 1u &&
                    f1_rec.entry_count == 1u && f1_rec.face_count == 1u,
              "a4_f_counts", "orch=%u ref=%u", f1_rec.orchestrates_count,
              f1_rec.reference_count);
    /* Step work order must be H(1), Check(2), W(3). */
    {
        uint32_t orders[3] = {0u, 0u, 0u};
        const char *steps[3] = {NULL, NULL, NULL};
        uint32_t k;
        for (k = 0u; k < f1_rec.edge_count; ++k) {
            const lv_unit_edge *ed = &f1_rec.edges[k];
            if (ed->kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES &&
                ed->order >= 1u && ed->order <= 3u) {
                orders[ed->order - 1u] = ed->order;
                steps[ed->order - 1u] = ed->target_unit_id;
            }
        }
        m3u_check(t, orders[0] == 1u && orders[1] == 2u && orders[2] == 3u &&
                        steps[0] != NULL && strcmp(steps[0], "H") == 0 &&
                        steps[1] != NULL && strcmp(steps[1], "Check") == 0 &&
                        steps[2] != NULL && strcmp(steps[2], "W") == 0,
                  "a4_f_step_order", "steps=%s,%s,%s",
                  steps[0] ? steps[0] : "?", steps[1] ? steps[1] : "?",
                  steps[2] ? steps[2] : "?");
    }
    for (i = 0u; i < 4u; ++i) {
        static const char *const rids[4] = {"H", "Check", "W", "L"};
        rr[i].id = rids[i];
        rr[i].ver = 1u;
        rr[i].hash = recs[i == 0u ? 0u : (i == 1u ? 1u : (i == 2u ? 2u : 3u))].content_hash;
    }
    reach_hash = m3u_model_reachable_hash(rr, 4u);
    m3u_check(t, f1_rec.reachable_hash == reach_hash && reach_hash != 0u,
              "a4_f_reachable_hash_model",
              "hash=%llu model=%llu",
              (unsigned long long)f1_rec.reachable_hash,
              (unsigned long long)reach_hash);
    m3u_check(t, f1_rec.reachable_hash != LVMPS_UNIT_REACHABLE_HASH_EMPTY,
              "a4_f_reachable_nonempty", "hash=%llu",
              (unsigned long long)f1_rec.reachable_hash);

    /* H v2 adds read-only REFERENCES -> P. Still atomic; layer becomes 1. */
    m3u_unit_init(&h2, REALM_A, "H", 2u);
    (void)m3u_face(&h2, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, rules[0], names[0], names[0]);
    (void)m3u_entry(&h2, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    (void)m3u_edge(&h2, (uint32_t)LV_UNIT_EDGE_REFERENCES, "P", 1u, 1u, 0u, 0u);
    m3u_done(&h2);
    err = m3u_reg(e, &h2, &h2_rec);
    m3u_check(t, err == LV_OK &&
                    h2_rec.content_hash == m3u_model_content_hash(&h2.decl) &&
                    h2_rec.content_hash != recs[0].content_hash,
              "a4_h2_register", "err=%s", lvmps_err_name(err));
    (void)m3u_get(e, "H", 2u, &h2_rec);
    m3u_check(t, h2_rec.layer_valid == 1u && h2_rec.layer == 1u &&
                    h2_rec.atomic == 1u && h2_rec.root_face_id == 0u &&
                    h2_rec.orchestrates_count == 0u &&
                    h2_rec.reference_count == 1u &&
                    h2_rec.reachable_count == 1u,
              "a4_h2_layer1_still_atomic",
              "layer=%u atomic=%u root=%u orch=%u ref=%u reach=%llu",
              h2_rec.layer, h2_rec.atomic, h2_rec.root_face_id,
              h2_rec.orchestrates_count, h2_rec.reference_count,
              (unsigned long long)h2_rec.reachable_count);
    {
        m3u_reach hr[1];
        hr[0].id = "P";
        hr[0].ver = 1u;
        hr[0].hash = recs[4].content_hash;
        m3u_check(t, h2_rec.reachable_hash == m3u_model_reachable_hash(hr, 1u),
                  "a4_h2_reachable_hash", "hash=%llu",
                  (unsigned long long)h2_rec.reachable_hash);
    }

    /* F v2 orchestrates H v2 + Check + W, references L: layer 2, still flow. */
    m3u_flow(&f2, REALM_A, "F", 2u, 0x10u, "F.root");
    (void)m3u_edge(&f2, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "H", 2u, 1u, 1u, 0u);
    (void)m3u_edge(&f2, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "Check", 1u, 1u,
                   2u, 0u);
    (void)m3u_edge(&f2, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "W", 1u, 1u, 3u,
                   0u);
    (void)m3u_edge(&f2, (uint32_t)LV_UNIT_EDGE_REFERENCES, "L", 1u, 1u, 0u, 0u);
    m3u_done(&f2);
    err = m3u_reg(e, &f2, &f2_rec);
    m3u_check(t, err == LV_OK &&
                    f2_rec.content_hash == m3u_model_content_hash(&f2.decl),
              "a4_f2_register", "err=%s", lvmps_err_name(err));
    (void)m3u_get(e, "F", 2u, &f2_rec);
    m3u_check(t, f2_rec.layer_valid == 1u && f2_rec.layer == 2u &&
                    f2_rec.atomic == 0u && f2_rec.root_face_id == 0x10u &&
                    f2_rec.orchestrates_count == 3u &&
                    f2_rec.reachable_count == 5u,
              "a4_f2_layer2_still_flow",
              "layer=%u atomic=%u root=%u reach=%llu", f2_rec.layer,
              f2_rec.atomic, f2_rec.root_face_id,
              (unsigned long long)f2_rec.reachable_count);
    /* F2 reachable set = H2, Check, W, L, P (not F2/H v1). */
    {
        m3u_reach fr[5];
        const char *rids[5] = {"H", "Check", "W", "L", "P"};
        uint64_t rvers[5] = {2u, 1u, 1u, 1u, 1u};
        uint64_t rhashes[5];
        uint32_t k;
        rhashes[0] = h2_rec.content_hash;
        rhashes[1] = recs[1].content_hash;
        rhashes[2] = recs[2].content_hash;
        rhashes[3] = recs[3].content_hash;
        rhashes[4] = recs[4].content_hash;
        for (k = 0u; k < 5u; ++k) {
            fr[k].id = rids[k];
            fr[k].ver = rvers[k];
            fr[k].hash = rhashes[k];
        }
        m3u_check(t, f2_rec.reachable_hash == m3u_model_reachable_hash(fr, 5u),
                  "a4_f2_reachable_hash",
                  "hash=%llu model=%llu",
                  (unsigned long long)f2_rec.reachable_hash,
                  (unsigned long long)m3u_model_reachable_hash(fr, 5u));
    }
    /* Step order unchanged by depth change. */
    {
        uint32_t found[3] = {0u, 0u, 0u};
        uint32_t k;
        for (k = 0u; k < f2_rec.edge_count; ++k) {
            const lv_unit_edge *ed = &f2_rec.edges[k];
            if (ed->kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES &&
                ed->order >= 1u && ed->order <= 3u) {
                if (ed->order == 1u && strcmp(ed->target_unit_id, "H") == 0 &&
                    ed->target_unit_version == 2u) {
                    found[0] = 1u;
                }
                if (ed->order == 2u && strcmp(ed->target_unit_id, "Check") == 0) {
                    found[1] = 1u;
                }
                if (ed->order == 3u && strcmp(ed->target_unit_id, "W") == 0) {
                    found[2] = 1u;
                }
            }
        }
        m3u_check(t, found[0] == 1u && found[1] == 1u && found[2] == 1u,
                  "a4_f2_step_order_unchanged", "found=%u,%u,%u", found[0],
                  found[1], found[2]);
    }

    /* Old versions remain intact and immutable. */
    (void)m3u_get(e, "H", 1u, &h1_rec);
    (void)m3u_get(e, "F", 1u, &f1_rec);
    m3u_check(t, h1_rec.layer == 0u && h1_rec.atomic == 1u &&
                    h1_rec.content_hash == recs[0].content_hash &&
                    f1_rec.layer == 1u && f1_rec.atomic == 0u &&
                    f1_rec.reachable_count == 4u,
              "a4_old_versions_retained", "h1.layer=%u f1.layer=%u",
              h1_rec.layer, f1_rec.layer);
    m3u_check(t, h1_rec.content_hash != h2_rec.content_hash &&
                    f1_rec.content_hash != f2_rec.content_hash,
              "a4_versions_distinct_hashes", "h=%llu/%llu f=%llu/%llu",
              (unsigned long long)h1_rec.content_hash,
              (unsigned long long)h2_rec.content_hash,
              (unsigned long long)f1_rec.content_hash,
              (unsigned long long)f2_rec.content_hash);

    /* H v3 removes REFERENCES -> P (fresh immutable version): back to layer 0.
     */
    m3u_atomic(&h3, REALM_A, "H", 3u, 1u, rules[0], names[0]);
    err = m3u_reg(e, &h3, &rec);
    m3u_check(t, err == LV_OK && rec.content_hash == m3u_model_content_hash(&h3.decl),
              "a4_h3_register", "err=%s", lvmps_err_name(err));
    (void)expect_get_ok(t, e, "H", 3u, 0u, 1u, 0u, 0u,
                        "a4_h3_back_to_layer0_atomic");
    m3u_flow(&f3, REALM_A, "F", 3u, 0x10u, "F.root");
    (void)m3u_edge(&f3, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "H", 3u, 1u, 1u, 0u);
    (void)m3u_edge(&f3, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "Check", 1u, 1u,
                   2u, 0u);
    (void)m3u_edge(&f3, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "W", 1u, 1u, 3u,
                   0u);
    (void)m3u_edge(&f3, (uint32_t)LV_UNIT_EDGE_REFERENCES, "L", 1u, 1u, 0u, 0u);
    m3u_done(&f3);
    err = m3u_reg(e, &f3, &rec);
    m3u_check(t, err == LV_OK, "a4_f3_register", "err=%s", lvmps_err_name(err));
    (void)expect_get_ok(t, e, "F", 3u, 1u, 0u, 0x10u, 4u,
                        "a4_f3_back_to_layer1_flow");
    /* H v2 / F v2 remain with their earlier layers after H v3/F v3 exist. */
    (void)expect_get_ok(t, e, "H", 2u, 1u, 1u, 0u, 1u,
                        "a4_h2_still_layer1_after_h3");
    (void)expect_get_ok(t, e, "F", 2u, 2u, 0u, 0x10u, 5u,
                        "a4_f2_still_layer2_after_f3");
    (void)expect_get_ok(t, e, "H", 1u, 0u, 1u, 0u, 0u,
                        "a4_h1_still_layer0_after_h3");
    (void)expect_get_ok(t, e, "F", 1u, 1u, 0u, 0x10u, 4u,
                        "a4_f1_still_layer1_after_f3");
    (void)reach_hash;
    (void)f_reach_ids;
}

/* ---- idempotency, canonical order independence, conflict ---------------- */

static void test_immutability(m3u_test *t, m3u_env *e)
{
    m3u_unit u;
    m3u_unit shuf;
    m3u_unit bad;
    lv_unit_record r1;
    lv_unit_record r2;
    lv_unit_stats st0;
    lv_unit_stats st1;
    lv_err err;

    /* Faces in descending id order, entries/edges in unsorted order. */
    m3u_unit_init(&shuf, REALM_A, "S", 1u);
    (void)m3u_face(&shuf, 3u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x33u, "S.third", "S.third.sig");
    (void)m3u_face(&shuf, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x31u, "S.first", "S.first.sig");
    (void)m3u_face(&shuf, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x32u, "S.second", "S.second.sig");
    (void)m3u_entry(&shuf, 3u, (uint32_t)LV_UNIT_ENTRY_AUX);
    /* AUX 3 is actually a DOMAIN face (invalid). Use a CONTROL face 4. */
    (void)m3u_face(&shuf, 4u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "S.ctl", "S.ctl.sig");
    shuf.entries[0].face_id = 4u;
    (void)m3u_entry(&shuf, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    (void)m3u_edge(&shuf, (uint32_t)LV_UNIT_EDGE_REFERENCES, "A", 1u, 1u, 0u, 0u);
    (void)m3u_edge(&shuf, (uint32_t)LV_UNIT_EDGE_REFERENCES, "B", 1u, 1u, 0u, 0u);
    m3u_done(&shuf);
    (void)m3u_stats(e, &st0);
    err = m3u_reg(e, &shuf, &r1);
    (void)m3u_stats(e, &st1);
    m3u_check(t, err == LV_OK && r1.content_hash == m3u_model_content_hash(&shuf.decl) &&
                    r1.face_count == 4u && r1.entry_count == 2u &&
                    r1.edge_count == 2u && r1.content_hash != 0u,
              "canonical_shuffled_register", "err=%s detail=%s",
              lvmps_err_name(err),
              e->diag.detail != NULL ? e->diag.detail : "?");
    m3u_check(t, st1.units == st0.units + 1u &&
                    st1.registrations == st0.registrations + 1u,
              "registrations_counts_successful_calls", "units=%u regs=%llu",
              st1.units, (unsigned long long)st1.registrations);

    /* Same key, canonical content equal, different input order + identical
     * strings: idempotent, returns existing record, counts as registration. */
    m3u_unit_init(&u, REALM_A, "S", 1u);
    (void)m3u_face(&u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x31u, "S.first", "S.first.sig");
    (void)m3u_face(&u, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x32u, "S.second", "S.second.sig");
    (void)m3u_face(&u, 3u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x33u, "S.third", "S.third.sig");
    (void)m3u_face(&u, 4u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "S.ctl", "S.ctl.sig");
    (void)m3u_entry(&u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    (void)m3u_entry(&u, 4u, (uint32_t)LV_UNIT_ENTRY_AUX);
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "B", 1u, 1u, 0u, 0u);
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "A", 1u, 1u, 0u, 0u);
    m3u_done(&u);
    err = m3u_reg(e, &u, &r2);
    m3u_check(t, err == LV_OK && r2.content_hash == r1.content_hash &&
                    r2.unit_version == 1u && r2.face_count == 4u,
              "idempotent_same_key_same_content", "err=%s hash=%llu/%llu",
              lvmps_err_name(err), (unsigned long long)r2.content_hash,
              (unsigned long long)r1.content_hash);
    (void)m3u_stats(e, &st0);
    /* A.4 registered 10 units/10 registrations; S + idempotent S -> 11/12. */
    m3u_check(t, st0.units == 11u && st0.registrations == 12u,
              "idempotent_stats", "units=%u regs=%llu", st0.units,
              (unsigned long long)st0.registrations);

    /* Same key, different content (changed expected hash) -> unit.duplicate. */
    bad = u;
    m3u_done(&bad);
    bad.decl.expected_reachable_hash = 0x1234u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_VERSION_MISMATCH,
                          LVMPS_DETAIL_UNIT_DUPLICATE,
                          "duplicate_key_different_content");
    /* Same key in another realm is different canonical content -> duplicate. */
    bad = u;
    m3u_done(&bad);
    bad.decl.realm = REALM_B;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_VERSION_MISMATCH,
                          LVMPS_DETAIL_UNIT_DUPLICATE,
                          "duplicate_key_other_realm");
    /* Original still unchanged. */
    (void)m3u_get(e, "S", 1u, &r2);
    m3u_check(t, r2.content_hash == r1.content_hash && r2.realm == REALM_A &&
                    r2.face_count == 4u,
              "duplicate_conflict_preserves_original", "hash=%llu realm=%llu",
              (unsigned long long)r2.content_hash,
              (unsigned long long)r2.realm);
    /* New version with a small structural change is accepted. */
    bad = u;
    m3u_done(&bad);
    bad.decl.unit_version = 2u;
    err = m3u_reg(e, &bad, &r1);
    m3u_check(t, err == LV_OK && r1.content_hash != r2.content_hash &&
                    r1.unit_version == 2u && r1.unit_id != NULL &&
                    strcmp(r1.unit_id, "S") == 0,
              "new_version_accepted", "err=%s", lvmps_err_name(err));
}

/* ---- atomic / flow shapes and local error mapping ----------------------- */

static void test_local_rules(m3u_test *t, m3u_env *e)
{
    m3u_unit u;
    m3u_unit base;
    m3u_unit bad;
    m3u_unit other;
    lv_unit_record rec;
    lv_unit_stats st;
    lv_err err;
    char long_id[128];
    char long_name[80];
    char long_sig[220];
    char ctrl_name[] = {0x01, 'b', 'a', 'd', 0};

    memset(long_id, 'x', sizeof(long_id) - 1u);
    long_id[sizeof(long_id) - 1u] = '\0';
    memset(long_name, 'n', sizeof(long_name) - 1u);
    long_name[sizeof(long_name) - 1u] = '\0';
    memset(long_sig, 's', sizeof(long_sig) - 1u);
    long_sig[sizeof(long_sig) - 1u] = '\0';

    /* Valid atomic unit with extra PUBLIC DOMAIN face, AUX CONTROL face and a
     * PRIVATE DOMAIN face: all allowed. */
    m3u_unit_init(&u, REALM_A, "multi", 1u);
    (void)m3u_face(&u, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x201u, "m.atomic", "m.atomic");
    (void)m3u_face(&u, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x202u, "m.extra", "m.extra");
    (void)m3u_face(&u, 5u, (uint32_t)LV_UNIT_FACE_PRIVATE,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x203u, "m.hidden", "m.hidden");
    (void)m3u_face(&u, 7u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "m.cancel", "m.cancel");
    (void)m3u_entry(&u, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
    (void)m3u_entry(&u, 7u, (uint32_t)LV_UNIT_ENTRY_AUX);
    m3u_done(&u);
    err = m3u_reg(e, &u, &rec);
    m3u_check(t, err == LV_OK && rec.atomic == 1u && rec.root_face_id == 0u &&
                    rec.face_count == 4u && rec.entry_count == 2u &&
                    rec.orchestrates_count == 0u,
              "atomic_multi_face_aux_private_valid", "err=%s detail=%s",
              lvmps_err_name(err),
              e->diag.detail != NULL ? e->diag.detail : "?");

    /* Valid flow with extra ORCHESTRATION? no: ROOT unique; add AUX CONTROL. */
    m3u_flow(&base, REALM_A, "flowx", 1u, 0x20u, "flowx.root");
    (void)m3u_face(&base, 0x21u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "flowx.cancel",
                   "flowx.cancel");
    (void)m3u_entry(&base, 0x21u, (uint32_t)LV_UNIT_ENTRY_AUX);
    (void)m3u_edge(&base, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u, 1u,
                   1u, 0u);
    (void)m3u_edge(&base, (uint32_t)LV_UNIT_EDGE_REFERENCES, "multi", 1u, 2u,
                   0u, 0u);
    m3u_done(&base);
    err = m3u_reg(e, &base, &rec);
    m3u_check(t, err == LV_OK && rec.atomic == 0u && rec.root_face_id == 0x20u &&
                    rec.orchestrates_count == 1u &&
                    rec.reference_count == 1u,
              "flow_with_aux_ref_valid", "err=%s detail=%s",
              lvmps_err_name(err),
              e->diag.detail != NULL ? e->diag.detail : "?");

    /* A target for ORCHESTRATES steps used by local root-rule negatives. */
    m3u_atomic(&other, REALM_A, "tgt", 1u, 1u, 0x300u, "tgt.op");
    err = m3u_reg(e, &other, &rec);
    m3u_check(t, err == LV_OK, "local_negative_target_registered", "err=%s",
              lvmps_err_name(err));

    /* ---- args errors (E_INTERNAL/unit.args) ---- */
    {
        m3u_unit a;
        m3u_unit orig;
        m3u_atomic(&a, REALM_A, "args", 1u, 1u, 0x400u, "args.op");
        orig = a;
        copy_unit(&a, &orig);
        a.decl.struct_size = 8u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_decl_struct_size");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.flags = 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_decl_flags");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.reserved = 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_decl_reserved");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.reserved2 = 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_decl_reserved2");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.unit_id = "";
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_empty_unit_id");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.unit_id = long_id;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_oversize_unit_id");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.unit_version = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_zero_version");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.realm = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_zero_realm");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.face_count = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_zero_faces");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.face_count = LVMPS_UNIT_FACE_MAX + 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_too_many_faces");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.entry_count = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_zero_entries");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.entry_count = LVMPS_UNIT_ENTRY_MAX + 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_too_many_entries");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = LVMPS_UNIT_EDGE_MAX + 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_too_many_edges");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.faces = NULL;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_null_faces");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.entries = NULL;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_null_entries");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        a.decl.edges = NULL;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_null_edges");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].struct_size = 4u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_struct_size");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].flags = 2u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_flags");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].reserved = 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_reserved");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].face_id = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_zero_id");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].name = "";
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_empty_name");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].name = long_name;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_oversize_name");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].signature = long_sig;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS,
                              "args_face_oversize_signature");
        a = orig;
        copy_unit(&a, &orig);
        a.faces[0].name = ctrl_name;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_face_non_ascii_name");
        a = orig;
        copy_unit(&a, &orig);
        a.entries[0].struct_size = 4u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS,
                              "args_entry_struct_size");
        a = orig;
        copy_unit(&a, &orig);
        a.entries[0].flags = 1u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_entry_flags");
        a = orig;
        copy_unit(&a, &orig);
        a.entries[0].face_id = 0u;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_entry_zero_face");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        memset(&a.edges[0], 0, sizeof(a.edges[0]));
        a.edges[0].struct_size = (uint32_t)sizeof(a.edges[0]);
        a.edges[0].kind = (uint32_t)LV_UNIT_EDGE_REFERENCES;
        a.edges[0].target_unit_id = "multi";
        a.edges[0].target_unit_version = 1u;
        a.edges[0].target_face_id = 1u;
        a.edges[0].flags = 1u;
        a.decl.edges = a.edges;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_edge_flags");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        memset(&a.edges[0], 0, sizeof(a.edges[0]));
        a.edges[0].struct_size = (uint32_t)sizeof(a.edges[0]);
        a.edges[0].kind = (uint32_t)LV_UNIT_EDGE_REFERENCES;
        a.edges[0].target_unit_id = "multi";
        a.edges[0].target_unit_version = 1u;
        a.edges[0].target_face_id = 1u;
        a.edges[0].reserved = 1u;
        a.decl.edges = a.edges;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_edge_reserved");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        memset(&a.edges[0], 0, sizeof(a.edges[0]));
        a.edges[0].struct_size = (uint32_t)sizeof(a.edges[0]);
        a.edges[0].kind = (uint32_t)LV_UNIT_EDGE_REFERENCES;
        a.edges[0].target_unit_id = "";
        a.edges[0].target_unit_version = 1u;
        a.edges[0].target_face_id = 1u;
        a.decl.edges = a.edges;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS, "args_edge_empty_target");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        memset(&a.edges[0], 0, sizeof(a.edges[0]));
        a.edges[0].struct_size = (uint32_t)sizeof(a.edges[0]);
        a.edges[0].kind = (uint32_t)LV_UNIT_EDGE_REFERENCES;
        a.edges[0].target_unit_id = "multi";
        a.edges[0].target_unit_version = 0u;
        a.edges[0].target_face_id = 1u;
        a.decl.edges = a.edges;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS,
                              "args_edge_zero_target_version");
        a = orig;
        copy_unit(&a, &orig);
        a.decl.edge_count = 1u;
        memset(&a.edges[0], 0, sizeof(a.edges[0]));
        a.edges[0].struct_size = (uint32_t)sizeof(a.edges[0]);
        a.edges[0].kind = (uint32_t)LV_UNIT_EDGE_REFERENCES;
        a.edges[0].target_unit_id = "multi";
        a.edges[0].target_unit_version = 1u;
        a.edges[0].target_face_id = 0u;
        a.decl.edges = a.edges;
        (void)expect_reg_fail(t, e, &a.decl, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_DETAIL_UNIT_ARGS,
                              "args_edge_zero_target_face");
        /* NULL decl / out are rejected without touching the registry. */
        err = e->ops->register_unit(e->ops->ctx, NULL, &rec, &e->diag);
        m3u_check(t, err == LV_E_INTERNAL && e->diag.detail != NULL &&
                        strcmp(e->diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "args_null_decl", "err=%s", lvmps_err_name(err));
        err = e->ops->register_unit(e->ops->ctx, &orig.decl, NULL, &e->diag);
        m3u_check(t, err == LV_E_INTERNAL && e->diag.detail != NULL &&
                        strcmp(e->diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "args_null_out", "err=%s", lvmps_err_name(err));
    }

    /* ---- face / rule semantics (E_TYPE_MISMATCH) ---- */
    m3u_atomic(&base, REALM_A, "badface", 1u, 1u, 0x500u, "bf.op");
    bad = base;
    m3u_done(&bad);
    (void)m3u_face(&bad, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "bf.dup", "bf.dupsig");
    m3u_done(&bad);
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE,
                          "face_duplicate_id");
    bad = base;
    m3u_done(&bad);
    (void)m3u_face(&bad, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x501u, "bf.op", "bf.other");
    m3u_done(&bad);
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE,
                          "face_duplicate_name");
    bad = base;
    m3u_done(&bad);
    (void)m3u_face(&bad, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                   (uint32_t)LV_UNIT_FACE_DOMAIN, 0x501u, "bf.other", "bf.op");
    m3u_done(&bad);
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE,
                          "face_duplicate_signature");
    bad = base;
    m3u_done(&bad);
    bad.faces[0].visibility = 9u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE,
                          "face_bad_visibility");
    bad = base;
    m3u_done(&bad);
    bad.faces[0].kind = 9u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE,
                          "face_bad_kind");
    bad = base;
    m3u_done(&bad);
    bad.faces[0].rule_id = 0u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_RULE,
                          "rule_domain_zero");
    bad = base;
    m3u_done(&bad);
    {
        /* ORCH face with non-zero rule_id + ROOT + one step. */
        m3u_unit ob;
        m3u_flow(&ob, REALM_A, "badrule", 1u, 1u, "br.root");
        ob.faces[0].rule_id = 0x777u;
        (void)m3u_edge(&ob, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&ob);
        (void)expect_reg_fail(t, e, &ob.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_RULE,
                              "rule_orchestration_nonzero");
    }
    {
        /* Two DOMAIN faces with the same rule_id. */
        m3u_unit db;
        m3u_unit_init(&db, REALM_A, "badrule2", 1u);
        (void)m3u_face(&db, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x600u, "db.one", "db.one");
        (void)m3u_face(&db, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x600u, "db.two", "db.two");
        (void)m3u_entry(&db, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        m3u_done(&db);
        (void)expect_reg_fail(t, e, &db.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_RULE,
                              "rule_duplicate_in_unit");
    }

    /* ---- entry structural errors ---- */
    bad = base;
    m3u_done(&bad);
    bad.entries[0].role = 7u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_ENTRY,
                          "entry_invalid_role");
    bad = base;
    m3u_done(&bad);
    bad.entries[0].face_id = 9u;
    (void)expect_reg_fail(t, e, &bad.decl, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_ENTRY,
                          "entry_unknown_face");

    /* ---- edge semantics ---- */
    {
        m3u_unit eb;
        m3u_atomic(&eb, REALM_A, "badedges", 1u, 1u, 0x700u, "be.op");
        eb.nx = 1u;
        memset(&eb.edges[0], 0, sizeof(eb.edges[0]));
        eb.edges[0].struct_size = (uint32_t)sizeof(eb.edges[0]);
        eb.edges[0].kind = 9u;
        eb.edges[0].target_unit_id = "multi";
        eb.edges[0].target_unit_version = 1u;
        eb.edges[0].target_face_id = 1u;
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_EDGE,
                              "edge_bad_kind");
        eb = base;
        m3u_done(&eb);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 0u, 0u);
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_UNIT_EDGE_ORDER,
                              "edge_orchestrates_order_zero");
        eb = base;
        m3u_done(&eb);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_REFERENCES, "multi", 1u, 1u,
                       1u, 0u);
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_UNIT_EDGE_ORDER,
                              "edge_references_order_nonzero");
        eb = base;
        m3u_done(&eb);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "tgt", 1u, 1u,
                       1u, 0u);
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_UNIT_EDGE_ORDER,
                              "edge_orchestrates_duplicate_order");
        eb = base;
        m3u_done(&eb);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_REFERENCES, "badface", 1u,
                       1u, 0u, 0u);
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE,
                              "edge_self_reference_cycle");
        eb = base;
        m3u_done(&eb);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_REFERENCES, "multi", 1u, 1u,
                       0u, 0u);
        (void)m3u_edge(&eb, (uint32_t)LV_UNIT_EDGE_REFERENCES, "multi", 1u, 1u,
                       0u, 0u);
        m3u_done(&eb);
        (void)expect_reg_fail(t, e, &eb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_EDGE,
                              "edge_duplicate");
    }

    /* ---- root / atomic / entry role violations (E_OUT_OF_SCOPE) ---- */
    {
        m3u_unit rb;
        /* ORCHESTRATES edge but no ROOT entry -> root_missing. */
        m3u_unit_init(&rb, REALM_A, "rootmiss", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, "rm.root",
                       "rm.root");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x800u, "rm.op", "rm.op");
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ROOT_MISSING,
                              "root_missing");
        /* Two ROOT entries on two ORCH faces + a step -> root_duplicate. */
        m3u_flow(&rb, REALM_A, "rootdup", 1u, 1u, "rd.root1");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, "rd.root2",
                       "rd.root2");
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_ROOT);
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ROOT_DUPLICATE,
                              "root_duplicate");
        /* ROOT but no ORCHESTRATES step -> root_empty. */
        m3u_flow(&rb, REALM_A, "rootempty", 1u, 1u, "re.root");
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ROOT_EMPTY, "root_empty");
        /* ROOT bound to a PUBLIC DOMAIN face -> root_domain. */
        m3u_unit_init(&rb, REALM_A, "rootdom", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x900u, "rdom.op",
                       "rdom.op");
        (void)m3u_entry(&rb, 1u, (uint32_t)LV_UNIT_ENTRY_ROOT);
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ROOT_DOMAIN, "root_domain");
        /* Atomic unit with only AUX entry -> atomic_entry. */
        m3u_unit_init(&rb, REALM_A, "atomicmiss", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "am.ctl", "am.ctl");
        (void)m3u_entry(&rb, 1u, (uint32_t)LV_UNIT_ENTRY_AUX);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ATOMIC_ENTRY,
                              "atomic_without_atomic_entry");
        /* Two ATOMIC entries -> atomic_entry. */
        m3u_unit_init(&rb, REALM_A, "atomicdup", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x910u, "ad.one", "ad.one");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x911u, "ad.two", "ad.two");
        (void)m3u_entry(&rb, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ATOMIC_ENTRY,
                              "atomic_duplicate_entries");
        /* ATOMIC entry bound to an ORCHESTRATION face -> atomic_entry. */
        m3u_unit_init(&rb, REALM_A, "atomicorch", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, "ao.root",
                       "ao.root");
        (void)m3u_entry(&rb, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ATOMIC_ENTRY,
                              "atomic_entry_on_orchestration");
        /* Flow with an ATOMIC entry -> atomic_entry. */
        m3u_flow(&rb, REALM_A, "flowatomic", 1u, 1u, "fa.root");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x920u, "fa.op", "fa.op");
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_DETAIL_UNIT_ATOMIC_ENTRY,
                              "atomic_entry_in_flow");
        /* AUX entry bound to a DOMAIN face -> unit.entry. */
        m3u_atomic(&rb, REALM_A, "auxdom", 1u, 1u, 0x930u, "aux.op");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x931u, "aux.op2",
                       "aux.op2");
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_AUX);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY,
                              "aux_on_domain_face");
        /* Hidden second ORCHESTRATION face -> unit.entry (atomic). */
        m3u_atomic(&rb, REALM_A, "hiddenorch", 1u, 1u, 0x940u, "ho.op");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, "ho.root",
                       "ho.root");
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY,
                              "atomic_hidden_orchestration_face");
        /* Second ORCHESTRATION face in a flow -> unit.entry. */
        m3u_flow(&rb, REALM_A, "flowtwoorch", 1u, 1u, "ft.root1");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_ORCHESTRATION, 0u, "ft.root2",
                       "ft.root2");
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY,
                              "flow_second_orchestration_face");
        /* ROOT bound to a PRIVATE ORCHESTRATION face -> unit.entry. */
        m3u_flow(&rb, REALM_A, "privroot", 1u, 1u, "pr.root");
        rb.faces[0].visibility = (uint32_t)LV_UNIT_FACE_PRIVATE;
        (void)m3u_edge(&rb, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "multi", 1u,
                       1u, 1u, 0u);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY,
                              "root_on_private_face");
        /* Duplicate AUX binding of one CONTROL face -> unit.entry (E_TYPE). */
        m3u_unit_init(&rb, REALM_A, "auxdup", 1u);
        (void)m3u_face(&rb, 1u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_DOMAIN, 0x950u, "ax.op",
                       "ax.op");
        (void)m3u_face(&rb, 2u, (uint32_t)LV_UNIT_FACE_PUBLIC,
                       (uint32_t)LV_UNIT_FACE_CONTROL, 0u, "ax.ctl", "ax.ctl");
        (void)m3u_entry(&rb, 1u, (uint32_t)LV_UNIT_ENTRY_ATOMIC);
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_AUX);
        (void)m3u_entry(&rb, 2u, (uint32_t)LV_UNIT_ENTRY_AUX);
        m3u_done(&rb);
        (void)expect_reg_fail(t, e, &rb.decl, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_ENTRY,
                              "aux_duplicate_face_binding");
    }

    /* reject counters populated in categories. */
    (void)m3u_stats(e, &st);
    m3u_check(t, st.face_rejects > 0u && st.rule_rejects > 0u &&
                    st.root_rejects > 0u && st.atomic_entry_rejects > 0u &&
                    st.target_rejects > 0u && st.cycle_rejects > 0u,
              "local_reject_counters",
              "face=%llu rule=%llu root=%llu atomic=%llu target=%llu cycle=%llu",
              (unsigned long long)st.face_rejects,
              (unsigned long long)st.rule_rejects,
              (unsigned long long)st.root_rejects,
              (unsigned long long)st.atomic_entry_rejects,
              (unsigned long long)st.target_rejects,
              (unsigned long long)st.cycle_rejects);
}

/* ---- list / analyze / stats / capacity / multi-instance ----------------- */

static void test_queries(m3u_test *t)
{
    m3u_env e;
    m3u_env e2;
    m3u_unit ua;
    m3u_unit ub;
    m3u_unit uf;
    m3u_unit uc;
    lv_unit_record rec;
    lv_unit_record list[8];
    lv_unit_analysis_row rows[8];
    lv_unit_analysis_report report;
    lv_unit_key filter[3];
    lv_unit_stats st;
    size_t n = 0u;
    size_t rn = 0u;
    lv_err err;
    m3u_reach rr[2];
    uint64_t rhash;
    lv_unit_record ra;
    lv_unit_record rb;
    lv_unit_record rf;

    err = m3u_start_max(&e, 128u);
    m3u_check(t, err == LV_OK, "q_start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }
    m3u_atomic(&ua, REALM_A, "u.a", 1u, 1u, 0xA01u, "ua.op");
    m3u_atomic(&ub, REALM_A, "u.b", 1u, 1u, 0xA02u, "ub.op");
    m3u_atomic(&uc, REALM_B, "u.c", 1u, 1u, 0xA03u, "uc.op");
    err = m3u_reg(&e, &ua, &ra);
    err = (err == LV_OK) ? m3u_reg(&e, &ub, &rb) : err;
    err = (err == LV_OK) ? m3u_reg(&e, &uc, &rf) : err;
    m3u_check(t, err == LV_OK, "q_register_leaves", "err=%s", lvmps_err_name(err));
    /* F declared with order-2 step before order-1 step to exercise step order. */
    m3u_flow(&uf, REALM_A, "u.f", 1u, 1u, "uf.root");
    (void)m3u_edge(&uf, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "u.b", 1u, 1u, 2u,
                   0u);
    (void)m3u_edge(&uf, (uint32_t)LV_UNIT_EDGE_ORCHESTRATES, "u.a", 1u, 1u, 1u,
                   0u);
    m3u_done(&uf);
    err = m3u_reg(&e, &uf, &rf);
    m3u_check(t, err == LV_OK, "q_register_flow", "err=%s detail=%s",
              lvmps_err_name(err),
              e.diag.detail != NULL ? e.diag.detail : "?");

    /* ---- list ---- */
    err = m3u_list(&e, REALM_A, list, 8u, &n);
    m3u_check(t, err == LV_OK && n == 3u, "list_realm_a", "err=%s n=%zu",
              lvmps_err_name(err), n);
    m3u_check(t, n >= 3u && strcmp(list[0].unit_id, "u.a") == 0 &&
                    strcmp(list[1].unit_id, "u.b") == 0 &&
                    strcmp(list[2].unit_id, "u.f") == 0,
              "list_sorted", "ids=%s,%s,%s",
              n >= 1u && list[0].unit_id ? list[0].unit_id : "?",
              n >= 2u && list[1].unit_id ? list[1].unit_id : "?",
              n >= 3u && list[2].unit_id ? list[2].unit_id : "?");
    m3u_check(t, list[0].layer_valid == 0u && list[0].layer == 0u &&
                    list[0].reachable_count == 0u &&
                    list[0].reachable_hash == 0u &&
                    list[2].atomic == 0u && list[2].root_face_id == 1u,
              "list_local_fields_no_layer", "f.layer_valid=%u f.atomic=%u",
              list[2].layer_valid, list[2].atomic);
    err = m3u_list(&e, REALM_B, list, 8u, &n);
    m3u_check(t, err == LV_OK && n == 1u && strcmp(list[0].unit_id, "u.c") == 0,
              "list_realm_b", "err=%s n=%zu", lvmps_err_name(err), n);
    err = m3u_list(&e, 0u, list, 8u, &n);
    m3u_check(t, err == LV_OK && n == 4u, "list_all_realms", "err=%s n=%zu",
              lvmps_err_name(err), n);
    m3u_check(t, n >= 4u && strcmp(list[0].unit_id, "u.a") == 0 &&
                    strcmp(list[1].unit_id, "u.b") == 0 &&
                    strcmp(list[2].unit_id, "u.c") == 0 &&
                    strcmp(list[3].unit_id, "u.f") == 0,
              "list_all_realms_sorted", "ids=%s,%s,%s,%s",
              n >= 1u ? list[0].unit_id : "?", n >= 2u ? list[1].unit_id : "?",
              n >= 3u ? list[2].unit_id : "?", n >= 4u ? list[3].unit_id : "?");
    err = m3u_list(&e, 99u, list, 8u, &n);
    m3u_check(t, err == LV_OK && n == 0u, "list_empty_realm", "err=%s n=%zu",
              lvmps_err_name(err), n);
    err = m3u_list(&e, REALM_A, list, 2u, &n);
    m3u_check(t, err == LV_E_ARENA_FULL && n == 3u &&
                    e.diag.reason == LV_REASON_CAPACITY &&
                    e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CAPACITY) == 0 &&
                    strcmp(list[0].unit_id, "u.a") == 0 &&
                    strcmp(list[1].unit_id, "u.b") == 0,
              "list_short_buffer", "err=%s n=%zu detail=%s",
              lvmps_err_name(err), n,
              e.diag.detail != NULL ? e.diag.detail : "?");
    err = m3u_list(&e, REALM_A, NULL, 0u, &n);
    m3u_check(t, err == LV_E_ARENA_FULL && n == 3u, "list_count_only",
              "err=%s n=%zu", lvmps_err_name(err), n);
    err = e.ops->list_units(e.ops->ctx, REALM_A, NULL, 1u, &n, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "list_null_out_with_cap", "err=%s", lvmps_err_name(err));
    err = e.ops->list_units(e.ops->ctx, REALM_A, list, 8u, NULL, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "list_null_out_count", "err=%s", lvmps_err_name(err));

    /* ---- get ---- */
    err = m3u_get(&e, "u.a", 1u, &rec);
    m3u_check(t, err == LV_OK && rec.layer_valid == 1u && rec.layer == 0u &&
                    rec.reachable_hash == LVMPS_UNIT_REACHABLE_HASH_EMPTY,
              "get_atomic_leaf", "err=%s", lvmps_err_name(err));
    err = m3u_get(&e, "u.f", 1u, &rec);
    rr[0].id = "u.a";
    rr[0].ver = 1u;
    rr[0].hash = ra.content_hash;
    rr[1].id = "u.b";
    rr[1].ver = 1u;
    rr[1].hash = rb.content_hash;
    rhash = m3u_model_reachable_hash(rr, 2u);
    m3u_check(t, err == LV_OK && rec.layer == 1u && rec.atomic == 0u &&
                    rec.reachable_count == 2u && rec.reachable_hash == rhash &&
                    rec.orchestrates_count == 2u,
              "get_flow_layer_reachable", "err=%s layer=%u reach=%llu hash=%llu model=%llu",
              lvmps_err_name(err), rec.layer,
              (unsigned long long)rec.reachable_count,
              (unsigned long long)rec.reachable_hash,
              (unsigned long long)rhash);
    err = m3u_get(&e, "nope", 1u, &rec);
    m3u_check(t, err == LV_E_OUT_OF_SCOPE &&
                    e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                    e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_UNKNOWN) == 0 &&
                    rec.layer_valid == 0u,
              "get_unknown_unit", "err=%s reason=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason));
    {
        lv_unit_key bk;
        lv_err e1;
        memset(&bk, 0, sizeof(bk));
        bk.struct_size = (uint32_t)sizeof(bk);
        bk.unit_id = "u.a";
        bk.unit_version = 1u;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e1 = e.ops->get_unit(e.ops->ctx, NULL, &rec, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "get_null_key", "err=%s", lvmps_err_name(e1));
        e1 = e.ops->get_unit(e.ops->ctx, &bk, NULL, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "get_null_out", "err=%s", lvmps_err_name(e1));
        bk.struct_size = 8u;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e1 = e.ops->get_unit(e.ops->ctx, &bk, &rec, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "get_bad_key_size", "err=%s",
                  lvmps_err_name(e1));
        bk.struct_size = (uint32_t)sizeof(bk);
        bk.flags = 1u;
        e1 = e.ops->get_unit(e.ops->ctx, &bk, &rec, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "get_bad_key_flags", "err=%s",
                  lvmps_err_name(e1));
        bk.flags = 0u;
        bk.unit_version = 0u;
        e1 = e.ops->get_unit(e.ops->ctx, &bk, &rec, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "get_zero_key_version", "err=%s",
                  lvmps_err_name(e1));
    }

    /* ---- analyze: full realm ---- */
    err = m3u_analyze(&e, REALM_A, NULL, 0u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 3u &&
                    report.struct_size == (uint32_t)sizeof(report) &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                    report.result == (uint32_t)LV_OK &&
                    report.reason == (uint32_t)LV_REASON_NONE &&
                    report.realm == REALM_A && report.unit_count == 3u &&
                    report.edge_count == 2u && report.cycle_count == 0u &&
                    report.max_layer == 1u && report.max_reachable == 2u &&
                    report.failed_unit_id == NULL &&
                    report.failed_unit_version == 0u &&
                    report.failed_content_hash == 0u &&
                    report.failed_face_id == 0u &&
                    report.failed_edge_index == 0u,
              "analyze_realm_a_report",
              "err=%s rn=%zu flags=%u result=%u uc=%llu ec=%llu ml=%llu mr=%llu",
              lvmps_err_name(err), rn, report.flags, report.result,
              (unsigned long long)report.unit_count,
              (unsigned long long)report.edge_count,
              (unsigned long long)report.max_layer,
              (unsigned long long)report.max_reachable);
    m3u_check(t, rn == 3u && strcmp(rows[0].unit_id, "u.a") == 0 &&
                    strcmp(rows[1].unit_id, "u.b") == 0 &&
                    strcmp(rows[2].unit_id, "u.f") == 0 &&
                    rows[0].layer == 0u && rows[1].layer == 0u &&
                    rows[2].layer == 1u && rows[2].atomic == 0u &&
                    rows[2].root_face_id == 1u && rows[2].layer_valid == 1u &&
                    rows[2].reachable_count == 2u &&
                    rows[2].reachable_hash == rhash &&
                    rows[0].struct_size == (uint32_t)sizeof(rows[0]) &&
                    rows[0].flags == 0u && rows[0].reachable_hash ==
                                              LVMPS_UNIT_REACHABLE_HASH_EMPTY,
              "analyze_rows_sorted_fields", "rn=%zu", rn);
    err = m3u_analyze(&e, REALM_B, NULL, 0u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 1u && report.unit_count == 1u &&
                    report.edge_count == 0u && report.max_layer == 0u &&
                    report.max_reachable == 0u,
              "analyze_realm_b", "err=%s rn=%zu", lvmps_err_name(err), rn);
    err = m3u_analyze(&e, 0u, NULL, 0u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 4u && report.unit_count == 4u &&
                    report.edge_count == 2u && report.max_layer == 1u,
              "analyze_all_realms", "err=%s rn=%zu", lvmps_err_name(err), rn);

    /* ---- analyze: filters (selected + reachable closure) ---- */
    memset(&filter[0], 0, sizeof(filter[0]));
    filter[0].struct_size = (uint32_t)sizeof(filter[0]);
    filter[0].unit_id = "u.f";
    filter[0].unit_version = 1u;
    err = m3u_analyze(&e, REALM_A, filter, 1u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 3u && report.unit_count == 3u &&
                    strcmp(rows[0].unit_id, "u.a") == 0 &&
                    strcmp(rows[2].unit_id, "u.f") == 0,
              "analyze_filter_closure", "err=%s rn=%zu", lvmps_err_name(err), rn);
    filter[1] = filter[0];
    err = m3u_analyze(&e, REALM_A, filter, 2u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 3u, "analyze_filter_duplicate_key",
              "err=%s rn=%zu", lvmps_err_name(err), rn);
    filter[0].unit_id = "u.a";
    err = m3u_analyze(&e, REALM_A, filter, 1u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_OK && rn == 1u && report.unit_count == 1u,
              "analyze_filter_single", "err=%s rn=%zu", lvmps_err_name(err), rn);
    /* More filter keys than registry capacity: duplicates are deduplicated
     * (selected buffer never overflows; graph is still selected + closure). */
    {
        lv_unit_key many[300];
        uint32_t k;
        for (k = 0u; k < 300u; ++k) {
            memset(&many[k], 0, sizeof(many[k]));
            many[k].struct_size = (uint32_t)sizeof(many[k]);
            many[k].unit_id = "u.f";
            many[k].unit_version = 1u;
        }
        err = m3u_analyze(&e, REALM_A, many, 300u, rows, 8u, &rn, &report);
        m3u_check(t, err == LV_OK && rn == 3u && report.unit_count == 3u &&
                        report.max_layer == 1u,
                  "analyze_filter_many_duplicates", "err=%s rn=%zu",
                  lvmps_err_name(err), rn);
    }
    /* Unknown filter key. */
    filter[0].unit_id = "missing";
    filter[0].unit_version = 9u;
    err = m3u_analyze(&e, REALM_A, filter, 1u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                    report.result == (uint32_t)LV_E_OUT_OF_SCOPE &&
                    report.reason == (uint32_t)LV_REASON_MISSING_COVERAGE &&
                    report.failed_unit_id != NULL &&
                    strcmp(report.failed_unit_id, "missing") == 0 &&
                    report.failed_unit_version == 9u &&
                    report.failed_content_hash == 0u &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                    e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_UNKNOWN) == 0,
              "analyze_filter_unknown", "err=%s rn=%zu failed=%s/%llu",
              lvmps_err_name(err), rn,
              report.failed_unit_id != NULL ? report.failed_unit_id : "?",
              (unsigned long long)report.failed_unit_version);
    /* Filter key from another realm under realm A is unknown. */
    filter[0].unit_id = "u.c";
    filter[0].unit_version = 1u;
    err = m3u_analyze(&e, REALM_A, filter, 1u, rows, 8u, &rn, &report);
    m3u_check(t, err == LV_E_OUT_OF_SCOPE && rn == 0u &&
                    report.failed_unit_id != NULL &&
                    strcmp(report.failed_unit_id, "u.c") == 0,
              "analyze_filter_other_realm_unknown", "err=%s",
              lvmps_err_name(err));

    /* ---- analyze: rows capacity ---- */
    err = m3u_analyze(&e, REALM_A, NULL, 0u, rows, 1u, &rn, &report);
    m3u_check(t, err == LV_E_ARENA_FULL && rn == 3u &&
                    report.result == (uint32_t)LV_E_ARENA_FULL &&
                    report.reason == (uint32_t)LV_REASON_CAPACITY &&
                    report.unit_count == 3u && report.edge_count == 2u &&
                    report.max_layer == 1u && report.max_reachable == 2u &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                    strcmp(rows[0].unit_id, "u.a") == 0 &&
                    e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_CAPACITY) == 0,
              "analyze_rows_short", "err=%s rn=%zu result=%u",
              lvmps_err_name(err), rn, report.result);
    err = m3u_analyze(&e, REALM_A, NULL, 0u, NULL, 0u, &rn, &report);
    m3u_check(t, err == LV_E_ARENA_FULL && rn == 3u &&
                    report.unit_count == 3u && report.result ==
                                                   (uint32_t)LV_E_ARENA_FULL,
              "analyze_rows_null_report_only", "err=%s rn=%zu", lvmps_err_name(err),
              rn);
    /* ---- analyze: argument errors ---- */
    {
        lv_unit_analysis_request req;
        lv_unit_analysis_report rep;
        lv_err e1;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        e1 = e.ops->analyze_units(e.ops->ctx, NULL, rows, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && rep.result == (uint32_t)LV_E_INTERNAL &&
                        rep.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                        rn == 0u && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "analyze_null_request", "err=%s rep.result=%u",
                  lvmps_err_name(e1), rep.result);
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, &rn, NULL, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "analyze_null_report", "err=%s", lvmps_err_name(e1));
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, NULL, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL &&
                        rep.result == (uint32_t)LV_E_INTERNAL &&
                        rep.reason == (uint32_t)LV_REASON_INTERNAL &&
                        rep.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                        e.diag.detail != NULL &&
                        strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
                  "analyze_null_out_row_count", "err=%s rep.result=%u",
                  lvmps_err_name(e1), rep.result);
        e1 = e.ops->analyze_units(e.ops->ctx, &req, NULL, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && rep.result == (uint32_t)LV_E_INTERNAL,
                  "analyze_rows_null_with_cap", "err=%s", lvmps_err_name(e1));
        req.struct_size = 8u;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        rn = 99u;
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL && rep.result == (uint32_t)LV_E_INTERNAL &&
                        rn == 0u,
                  "analyze_bad_request_size", "err=%s", lvmps_err_name(e1));
        req.struct_size = (uint32_t)sizeof(req);
        req.flags = 1u;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "analyze_bad_request_flags", "err=%s",
                  lvmps_err_name(e1));
        req.flags = 0u;
        req.filter_count = 1u;
        req.filter = NULL;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "analyze_null_filter", "err=%s",
                  lvmps_err_name(e1));
        req.filter_count = 0u;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = 4u;
        e1 = e.ops->analyze_units(e.ops->ctx, &req, rows, 8u, &rn, &rep, &e.diag);
        m3u_check(t, e1 == LV_E_INTERNAL, "analyze_bad_report_size", "err=%s",
                  lvmps_err_name(e1));
    }

    /* ---- stats accounting ---- */
    /* Completed analyze calls: realm A, realm B, all, filter F, duplicate
     * filter, filter A, 300-key filter, rows short, rows NULL = 9; units
     * summed: 3 + 1 + 4 + 3 + 3 + 1 + 3 + 3 + 3 = 24. */
    err = m3u_stats(&e, &st);
    m3u_check(t, err == LV_OK && st.struct_size == (uint32_t)sizeof(st) &&
                    st.flags == 0u && st.units == 4u && st.realms == 2u &&
                    st.atomic_units == 3u && st.flow_units == 1u &&
                    st.registrations == 4u && st.analyses == 9u &&
                    st.analysis_units == 24u && st.cycle_rejects == 0u &&
                    st.depth_rejects == 0u && st.root_rejects == 0u &&
                    st.atomic_entry_rejects == 0u && st.face_rejects == 0u &&
                    st.rule_rejects == 0u && st.reachable_rejects == 0u &&
                    st.target_rejects == 0u && st.duplicate_rejects == 0u &&
                    st.capacity_rejects == 0u,
              "stats_accounting",
              "units=%u realms=%u atomic=%u flow=%u regs=%llu analyses=%llu "
              "aunits=%llu rejects=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu",
              st.units, st.realms, st.atomic_units, st.flow_units,
              (unsigned long long)st.registrations,
              (unsigned long long)st.analyses,
              (unsigned long long)st.analysis_units,
              (unsigned long long)st.cycle_rejects,
              (unsigned long long)st.depth_rejects,
              (unsigned long long)st.root_rejects,
              (unsigned long long)st.atomic_entry_rejects,
              (unsigned long long)st.face_rejects,
              (unsigned long long)st.rule_rejects,
              (unsigned long long)st.reachable_rejects,
              (unsigned long long)st.target_rejects,
              (unsigned long long)st.duplicate_rejects,
              (unsigned long long)st.capacity_rejects);
    err = e.ops->stats(e.ops->ctx, NULL, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "stats_null_out", "err=%s", lvmps_err_name(err));

    /* ---- capacity (fresh instance, max_units = 2) ---- */
    err = m3u_start_max(&e2, 2u);
    m3u_check(t, err == LV_OK, "cap_start", "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        m3u_unit a2;
        m3u_unit b2;
        m3u_unit c2;
        lv_unit_record r;
        lv_unit_stats s;
        m3u_atomic(&a2, REALM_A, "c.a", 1u, 1u, 0xB01u, "ca.op");
        m3u_atomic(&b2, REALM_A, "c.b", 1u, 1u, 0xB02u, "cb.op");
        m3u_atomic(&c2, REALM_A, "c.c", 1u, 1u, 0xB03u, "cc.op");
        err = m3u_reg(&e2, &a2, &r);
        err = (err == LV_OK) ? m3u_reg(&e2, &b2, &r) : err;
        m3u_check(t, err == LV_OK, "cap_fill", "err=%s", lvmps_err_name(err));
        err = m3u_reg(&e2, &c2, &r);
        m3u_check(t, err == LV_E_POOL_FULL && e2.diag.reason == LV_REASON_CAPACITY &&
                        e2.diag.detail != NULL &&
                        strcmp(e2.diag.detail, LVMPS_DETAIL_UNIT_CAPACITY) == 0,
                  "cap_third_rejected", "err=%s detail=%s", lvmps_err_name(err),
                  e2.diag.detail != NULL ? e2.diag.detail : "?");
        err = m3u_reg(&e2, &a2, &r);
        m3u_check(t, err == LV_OK, "cap_idempotent_when_full", "err=%s",
                  lvmps_err_name(err));
        /* Existing key with different content is duplicate, not capacity. */
        {
            m3u_unit bad2 = a2;
            m3u_done(&bad2);
            bad2.decl.expected_reachable_hash = 0x77u;
            err = m3u_reg(&e2, &bad2, &r);
            m3u_check(t, err == LV_E_TYPE_MISMATCH &&
                            e2.diag.reason == LV_REASON_VERSION_MISMATCH &&
                            e2.diag.detail != NULL &&
                            strcmp(e2.diag.detail, LVMPS_DETAIL_UNIT_DUPLICATE) == 0,
                      "cap_existing_conflict_not_capacity", "err=%s detail=%s",
                      lvmps_err_name(err),
                      e2.diag.detail != NULL ? e2.diag.detail : "?");
        }
        err = m3u_stats(&e2, &s);
        m3u_check(t, err == LV_OK && s.units == 2u && s.registrations == 3u &&
                        s.capacity_rejects == 1u && s.duplicate_rejects == 1u,
                  "cap_stats", "units=%u regs=%llu cap=%llu dup=%llu", s.units,
                  (unsigned long long)s.registrations,
                  (unsigned long long)s.capacity_rejects,
                  (unsigned long long)s.duplicate_rejects);
        m3u_stop(&e2);
    }

    /* ---- multi-instance isolation (fresh instance e2) ---- */
    err = m3u_start(&e2);
    m3u_check(t, err == LV_OK, "iso_start", "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        lv_unit_stats s;
        lv_unit_record r;
        m3u_unit a_alt;
        err = m3u_stats(&e2, &s);
        m3u_check(t, err == LV_OK && s.units == 0u && s.registrations == 0u &&
                        s.analyses == 0u,
                  "iso_other_instance_empty", "err=%s units=%u", lvmps_err_name(err),
                  s.units);
        err = m3u_get(&e2, "u.a", 1u, &r);
        m3u_check(t, err == LV_E_OUT_OF_SCOPE && e2.diag.reason ==
                                               LV_REASON_MISSING_COVERAGE,
                  "iso_other_instance_unknown", "err=%s", lvmps_err_name(err));
        /* Same key as e's u.a but different content is accepted independently. */
        m3u_atomic(&a_alt, REALM_A, "u.a", 1u, 1u, 0xA01u, "ua.other");
        err = m3u_reg(&e2, &a_alt, &r);
        m3u_check(t, err == LV_OK && r.content_hash == m3u_model_content_hash(&a_alt.decl),
                  "iso_same_key_different_instance", "err=%s", lvmps_err_name(err));
        err = m3u_get(&e, "u.a", 1u, &r);
        m3u_check(t, err == LV_OK && r.content_hash == ra.content_hash,
                  "iso_original_unaffected", "err=%s", lvmps_err_name(err));
        m3u_stop(&e2);
    }
    m3u_stop(&e);
}

/* ---- lifecycle and configuration ---------------------------------------- */

static void test_lifecycle(m3u_test *t)
{
    m3u_env e;
    lv_unit_config cfg;
    lv_unit_record rec;
    lv_unit_key key;
    lv_unit_stats st;
    lv_unit_analysis_report report;
    lv_unit_analysis_request req;
    size_t n = 0u;
    lv_err err;
    lv_err errs[6];

    memset(&e, 0, sizeof(e));
    err = lvmps_arena_create(e.storage, sizeof(e.storage), &e.arena);
    m3u_check(t, err == LV_OK, "lifecycle_arena_create", "err=%s",
              lvmps_err_name(err));
    err = lvmps_unit_service_create(NULL, &e.ops);
    m3u_check(t, err == LV_E_INTERNAL && e.ops == NULL, "create_null_state",
              "err=%s", lvmps_err_name(err));
    err = lvmps_unit_service_create(&e.state, NULL);
    m3u_check(t, err == LV_E_INTERNAL && e.state == NULL, "create_null_ops",
              "err=%s", lvmps_err_name(err));
    err = lvmps_unit_service_create(&e.state, &e.ops);
    m3u_check(t, err == LV_OK && e.state != NULL && e.ops != NULL &&
                    e.ops->api_version == LVMPS_UNIT_API_VERSION &&
                    e.ops->struct_size == (uint32_t)sizeof(lv_unit_ops) &&
                    e.ops->ctx == e.state && e.ops->configure != NULL &&
                    e.ops->register_unit != NULL && e.ops->get_unit != NULL &&
                    e.ops->list_units != NULL && e.ops->analyze_units != NULL &&
                    e.ops->stats != NULL,
              "create_ops_abi", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return;
    }

    /* Unconfigured: every op except configure returns E_NOT_READY. */
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "x";
    key.unit_version = 1u;
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    {
        static const char *const det = "unit.internal";
        errs[0] = e.ops->get_unit(e.ops->ctx, &key, &rec, &e.diag);
        m3u_check(t, errs[0] == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY &&
                        e.diag.detail != NULL && strcmp(e.diag.detail, det) == 0,
                  "unconfigured_get", "err=%s reason=%s", lvmps_err_name(errs[0]),
                  lvmps_reason_name(e.diag.reason));
        errs[1] = e.ops->list_units(e.ops->ctx, REALM_A, NULL, 0u, &n, &e.diag);
        m3u_check(t, errs[1] == LV_E_NOT_READY && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, det) == 0,
                  "unconfigured_list", "err=%s", lvmps_err_name(errs[1]));
        errs[2] = e.ops->analyze_units(e.ops->ctx, &req, NULL, 0u, &n, &report,
                                       &e.diag);
        m3u_check(t, errs[2] == LV_E_NOT_READY &&
                        e.diag.reason == LV_REASON_NOT_READY,
                  "unconfigured_analyze", "err=%s", lvmps_err_name(errs[2]));
        errs[3] = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m3u_check(t, errs[3] == LV_E_NOT_READY && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, det) == 0,
                  "unconfigured_stats", "err=%s", lvmps_err_name(errs[3]));
        errs[4] = e.ops->register_unit(e.ops->ctx, NULL, &rec, &e.diag);
        m3u_check(t, errs[4] == LV_E_NOT_READY && e.diag.detail != NULL &&
                        strcmp(e.diag.detail, det) == 0,
                  "unconfigured_register", "err=%s", lvmps_err_name(errs[4]));
    }

    /* Bad configuration attempts leave the service unconfigured. */
    err = e.ops->configure(e.ops->ctx, NULL, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "configure_null", "err=%s", lvmps_err_name(err));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = 8u;
    cfg.arena = e.arena;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL, "configure_bad_size", "err=%s",
              lvmps_err_name(err));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.flags = 1u;
    cfg.arena = e.arena;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL, "configure_bad_flags", "err=%s",
              lvmps_err_name(err));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.reserved = 1u;
    cfg.arena = e.arena;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL, "configure_bad_reserved", "err=%s",
              lvmps_err_name(err));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = NULL;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL && e.diag.detail != NULL &&
                    strcmp(e.diag.detail, LVMPS_DETAIL_UNIT_ARGS) == 0,
              "configure_null_arena", "err=%s", lvmps_err_name(err));
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e.arena;
    cfg.max_units = LVMPS_UNIT_MAX_UNITS + 1u;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_INTERNAL, "configure_too_many_units", "err=%s",
              lvmps_err_name(err));
    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m3u_check(t, err == LV_E_NOT_READY, "failed_configure_stays_unconfigured",
              "err=%s", lvmps_err_name(err));

    /* Valid configure (max_units 0 = default 256). */
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e.arena;
    cfg.max_units = 0u;
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_OK && e.diag.status == LV_OK, "configure_ok",
              "err=%s", lvmps_err_name(err));
    err = e.ops->configure(e.ops->ctx, &cfg, &e.diag);
    m3u_check(t, err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY &&
                    e.diag.detail != NULL &&
                    strcmp(e.diag.detail, "unit.internal") == 0,
              "configure_second_call_rejected", "err=%s detail=%s",
              lvmps_err_name(err),
              e.diag.detail != NULL ? e.diag.detail : "?");
    err = e.ops->configure(e.ops->ctx, NULL, &e.diag);
    m3u_check(t, err == LV_E_NOT_READY, "configure_second_call_bad_cfg",
              "err=%s", lvmps_err_name(err));

    err = e.ops->stats(e.ops->ctx, &st, &e.diag);
    m3u_check(t, err == LV_OK && st.units == 0u && st.analyses == 0u,
              "configured_stats_empty", "err=%s", lvmps_err_name(err));

    /* destroy tolerates NULL; ops become unusable afterwards. */
    lvmps_unit_service_destroy(NULL);
    lvmps_unit_service_destroy(e.state);
    e.state = NULL;
    e.ops = NULL;
    (void)errs;
}

int main(void)
{
    m3u_test t;
    m3u_env e;
    lv_err err;

    m3u_test_init(&t, "m3_unit_service");
    test_lifecycle(&t);

    err = m3u_start(&e);
    m3u_check(&t, err == LV_OK, "main_start", "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        test_a4(&t, &e);
        test_immutability(&t, &e);
        m3u_stop(&e);
    }

    err = m3u_start(&e);
    m3u_check(&t, err == LV_OK, "rules_start", "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        test_local_rules(&t, &e);
        m3u_stop(&e);
    }

    test_queries(&t);
    return m3u_finish(&t);
}
