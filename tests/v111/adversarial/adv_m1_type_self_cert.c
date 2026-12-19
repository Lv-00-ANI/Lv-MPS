/* lv-MPS v1.11 adversarial test (M1.B): self-certification and base-root
 * spoofing attempts are rejected; the sealed base root and type registry do
 * not change, while a valid rooted user type still registers (control). */
#include "unit/m1_type_test_util.h"

static void fill_ck(lv_checker_ops *ops, const char *id, uint64_t type_id,
                    const lv_checker_dep *dep) {
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_CHECKER_API_VERSION;
    ops->path_class = (uint32_t)LV_CHECKER_FAST;
    ops->version = 1u;
    ops->checker_id = id;
    ops->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    ops->type_id = type_id;
    ops->type_version = 1u;
    ops->content_hash = lvmps_fnv1a64(id, strlen(id)) ^ UINT64_C(0xAD5E1F);
    if (ops->content_hash == 0u) {
        ops->content_hash = 1u;
    }
    ops->budget.steps = 1024u;
    ops->budget.bytes = 4096u;
    ops->budget.depth = 8u;
    ops->dependencies = dep;
    ops->dependency_count = dep != NULL ? 1u : 0u;
    ops->check = m1ty_check_legal;
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    lv_type_record base_mem;
    lv_checker_dep mem_dep;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_type_record rec;
    lv_err err;
    lv_err e1;
    lv_err e2;
    memset(&tc, 0, sizeof(tc));

    err = m1ty_env_start(&e, 1, 0);
    m1ty_check(&tc, "fixture_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "adv_m1_type_self_cert");
    }
    memset(&base_mem, 0, sizeof(base_mem));
    base_mem.struct_size = (uint32_t)sizeof(base_mem);
    err = e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_mem,
                         &e.diag);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&mem_dep, 0, sizeof(mem_dep));
    mem_dep.checker_id = base_mem.checker.checker_id;
    mem_dep.checker_id_hash = base_mem.checker.checker_id_hash;
    mem_dep.min_version = base_mem.checker.checker_version;

    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);

    /* User checker in the reserved base namespace or bound to a base id. */
    {
        lv_checker_ops ops;
        lv_checker_registration creg;
        lv_checker_record crec;
        lv_checker_dep dep = mem_dep;
        memset(&creg, 0, sizeof(creg));
        creg.struct_size = (uint32_t)sizeof(creg);
        creg.origin = (uint32_t)LV_TYPE_ORIGIN_USER;
        memset(&crec, 0, sizeof(crec));
        crec.struct_size = (uint32_t)sizeof(crec);

        fill_ck(&ops, LVMPS_BASE_CHECKER_MEMORY_ID, UINT64_C(0x3800), &dep);
        creg.ops = &ops;
        e1 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
        fill_ck(&ops, "user.m1ty.checker.basebind", LV_BASE_TYPE_MEMORY, &dep);
        creg.ops = &ops;
        e2 = e.ts->register_checker(e.ts->ctx, &creg, &crec, &e.diag);
        m1ty_check(&tc, "reserved_base_namespace_and_base_binding_rejected",
                   e1 == LV_E_OUT_OF_SCOPE && e2 == LV_E_OUT_OF_SCOPE,
                   "namespace=%s basebind=%s", lvmps_err_name(e1),
                   lvmps_err_name(e2));
    }

    /* User BASE_ROOT claim with an otherwise valid checker binding. */
    {
        m1ty_pair pair;
        lv_type_registration treg;
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_err se = m1ty_add_pair(&e, UINT64_C(0x3801), 0x3801u, "ctl",
                                  m1ty_check_legal, NULL, &pair);
        if (se == LV_OK) {
            se = m1ty_build_minimal_model("user.m1ty.type.ctl", model,
                                          sizeof(model), &mlen, &mhash);
        }
        if (se == LV_OK) {
            lv_err ce;
            m1ty_fill_type_registration(&treg, UINT64_C(0x3801), 0x3801u,
                                        pair.type_name, pair.checker_id,
                                        pair.checker.checker_id_hash, 1u,
                                        model, mlen, mhash, NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            treg.flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
            memset(&rec, 0, sizeof(rec));
            rec.struct_size = (uint32_t)sizeof(rec);
            ce = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "user_base_root_claim_rejected",
                       ce == LV_E_OUT_OF_SCOPE, "err=%s", lvmps_err_name(ce));
        } else {
            m1ty_check(&tc, "user_base_root_claim_rejected", 0,
                       "control setup err=%s", lvmps_err_name(se));
        }
    }

    /* Forged tag collision: a different type id reusing a registered tag. */
    {
        uint8_t model[M1TY_MODEL_BYTES];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_err se = m1ty_build_minimal_model("user.m1ty.tag.ctl", model,
                                             sizeof(model), &mlen, &mhash);
        if (se == LV_OK) {
            memset(&rec, 0, sizeof(rec));
            rec.struct_size = (uint32_t)sizeof(rec);
            se = m1ty_add_custom_type(&e, UINT64_C(0x3802), 0x3801u, "tagclash",
                                      model, mlen, mhash, &rec);
            m1ty_check(&tc, "tag_collision_across_type_ids_rejected",
                       se == LV_E_TYPE_MISMATCH, "err=%s", lvmps_err_name(se));
        } else {
            m1ty_check(&tc, "tag_collision_across_type_ids_rejected", 0,
                       "setup err=%s", lvmps_err_name(se));
        }
    }

    /* Root counters unchanged by every rejected escalation attempt. */
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    {
        lv_type_record got;
        lv_err g;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        g = e.ts->get_type(e.ts->ctx, UINT64_C(0x3802), 1u, &got, &e.diag);
        m1ty_check(&tc, "base_root_and_registry_unchanged_by_attacks",
                   after.base_checker_count == before.base_checker_count &&
                       after.base_type_count == before.base_type_count &&
                       after.type_count == before.type_count + 1u &&
                       g == LV_E_OUT_OF_SCOPE,
                   "bc=%u->%u bt=%u->%u types=%u->%u forged_get=%s",
                   before.base_checker_count, after.base_checker_count,
                   before.base_type_count, after.base_type_count,
                   before.type_count, after.type_count, lvmps_err_name(g));
    }

    /* Control: a valid rooted user pair still registers after the attacks. */
    {
        m1ty_pair ctl;
        lv_err se = m1ty_add_pair(&e, UINT64_C(0x3803), 0x3803u, "validctl",
                                  m1ty_check_legal, NULL, &ctl);
        m1ty_check(&tc, "valid_rooted_user_pair_still_registers",
                   se == LV_OK &&
                       ctl.type.origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
                       (ctl.type.flags & (uint32_t)LV_TYPE_FLAG_BASE_ROOT) == 0u,
                   "err=%s", lvmps_err_name(se));
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "adv_m1_type_self_cert");
}
