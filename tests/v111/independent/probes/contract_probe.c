/* M0-P11 public contract-helper probe (real ABI, linked against the built
 * v111 library). Covers only M0.1 pure helpers declared in public headers:
 * names, tri-state lattice, ID validity, time/deadline, FNV-1a, ABI
 * compatibility, runtime info, diag clear, mechanism-table capability checks.
 * It does NOT exercise arena/handle/gate/fault/loader mechanisms (those are
 * covered by P01-P05 once the A lane lands; model runs are not acceptance).
 *
 * Independent oracle: D13 v1.11 Appendix B.1 / common.h/abi.h/control.h
 * contracts + published FNV-1a test vectors. No implementation expectation
 * table is used.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/control.h>
#include <lvmps/kernel/mechanism.h>

#include "probe_common.h"

#include <string.h>

static lv_err stub_admit(lv_gate *g, const lv_gate_request *r, lv_ticket *t, lv_diag *d) {
  (void)g; (void)r; (void)t; (void)d; return LV_E_INTERNAL;
}
static lv_err stub_finish(lv_gate *g, const lv_ticket *t, const lv_finish_report *r, lv_diag *d) {
  (void)g; (void)t; (void)r; (void)d; return LV_E_INTERNAL;
}
static lv_err stub_fault(lv_fault_log *l, lv_fault_record *r, lv_diag *d) {
  (void)l; (void)r; (void)d; return LV_E_INTERNAL;
}
static lv_err stub_arena(lv_arena *a, size_t s, size_t al, void **o) {
  (void)a; (void)s; (void)al; (void)o; return LV_E_INTERNAL;
}
static lv_err stub_require(lv_handle_table *t, const lv_handle *h, uint32_t ty,
                           uint32_t m, const lv_cell_id *a, lv_obj_info *o, lv_diag *d) {
  (void)t; (void)h; (void)ty; (void)m; (void)a; (void)o; (void)d; return LV_E_INTERNAL;
}
static lv_err stub_mono(lv_mono_time *o) { (void)o; return LV_E_INTERNAL; }
static lv_err stub_wall(lv_wall_time *o) { (void)o; return LV_E_INTERNAL; }
static lv_err stub_decide(lv_judge *j, const lv_judge_request *r, lv_verdict *v, lv_diag *d) {
  (void)j; (void)r; (void)v; (void)d; return LV_E_INTERNAL;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P11", argc, argv);

  /* C1: versions + runtime info */
  {
    lv_versions v;
    memset(&v, 0, sizeof(v));
    lvmps_versions(&v);
    lv_runtime_info ri;
    memset(&ri, 0, sizeof(ri));
    lvmps_runtime_info(&ri);
    lv_versions v2;
    memset(&v2, 0, sizeof(v2));
    lvmps_versions(&v2);
    int ok = v.abi_major == LVMPS_ABI_MAJOR && v.abi_minor == LVMPS_ABI_MINOR &&
             v.abi_patch == LVMPS_ABI_PATCH && v.image_format == LVMPS_IMAGE_FORMAT_VERSION &&
             v.codec_version == LVMPS_CODEC_VERSION &&
             v.type_schema_version == LVMPS_TYPE_SCHEMA_VERSION &&
             ri.interface_hash != 0 && ri.interface_hash == lvmps_interface_hash() &&
             memcmp(&ri.versions, &v2, sizeof(v)) == 0 &&
             ri.control_api_version == LVMPS_CONTROL_API_VERSION &&
             (ri.build_flags & LV_BUILD_FLAG_RESERVED_MASK) == 0 &&
             (ri.build_flags & LV_BUILD_FLAG_DEV) != 0;
    probe_check(&r, "C1_versions_runtime_info", ok,
                "abi=%u.%u.%u image=%u codec=%u schema=%u hash=%llx build_flags=0x%x",
                v.abi_major, v.abi_minor, v.abi_patch, v.image_format, v.codec_version,
                v.type_schema_version, (unsigned long long)ri.interface_hash, ri.build_flags);
  }

  /* C2: ABI pack/compat: same major, provider minor >= required; no ordering inference */
  {
    uint32_t p10 = lvmps_abi_pack(1, 0), p11 = lvmps_abi_pack(1, 1), p20 = lvmps_abi_pack(2, 0);
    int ok = LVMPS_ABI_CURRENT == lvmps_abi_pack(LVMPS_ABI_MAJOR, LVMPS_ABI_MINOR) &&
             lvmps_abi_compatible(p10, p10) && lvmps_abi_compatible(p11, p10) &&
             !lvmps_abi_compatible(p10, p11) && !lvmps_abi_compatible(p20, p10) &&
             !lvmps_abi_compatible(lvmps_abi_pack(0, 5), lvmps_abi_pack(0, 0)) &&
             !lvmps_abi_compatible(p10, lvmps_abi_pack(1, 0xffff)) &&
             lvmps_abi_compatible(lvmps_abi_pack(1, 0xffff), p10);
    probe_check(&r, "C2_abi_compat", ok, "p10=0x%x p11=0x%x p20=0x%x", p10, p11, p20);
  }

  /* C3: tri-state lattice (independent truth table from D13/common.h) */
  {
    static const lv_tri vals[3] = {LV_TRI_LEGAL, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE};
    /* conjunction: PROBLEM absorbing; UNDECIDABLE absorbing LEGAL; LEGAL neutral */
    static const lv_tri want[3][3] = {
        {LV_TRI_LEGAL, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE},
        {LV_TRI_PROBLEM, LV_TRI_PROBLEM, LV_TRI_PROBLEM},
        {LV_TRI_UNDECIDABLE, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE},
    };
    int ok = 1;
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        if (lvmps_tri_and(vals[i], vals[j]) != want[i][j]) ok = 0;
    lv_tri inv1 = lvmps_tri_and((lv_tri)99, LV_TRI_LEGAL);
    lv_tri inv2 = lvmps_tri_and(LV_TRI_PROBLEM, (lv_tri)99);
    ok = ok && inv1 == LV_TRI_UNDECIDABLE && inv2 == LV_TRI_UNDECIDABLE;
    probe_check(&r, "C3_tri_lattice_fail_closed", ok,
                "invalid+LEGAL=%s PROBLEM+invalid=%s", lvmps_tri_name(inv1), lvmps_tri_name(inv2));
  }

  /* C4: closed error names + unknown fail-closed names + reason names */
  {
    int ok = strcmp(lvmps_err_name(LV_OK), "LV_OK") == 0 &&
             strcmp(lvmps_err_name(LV_E_STALE_HANDLE), "E_STALE_HANDLE") == 0 &&
             strcmp(lvmps_err_name(LV_E_ARENA_FULL), "E_ARENA_FULL") == 0 &&
             strcmp(lvmps_err_name(LV_E_INTERNAL), "E_INTERNAL") == 0 &&
             strcmp(lvmps_err_name((lv_err)99), "E_UNKNOWN") == 0 &&
             strcmp(lvmps_tri_name(LV_TRI_UNDECIDABLE), "UNDECIDABLE") == 0 &&
             strcmp(lvmps_tri_name((lv_tri)99), "TRI_UNKNOWN") == 0 &&
             strcmp(lvmps_reason_name(LV_REASON_OUT_OF_SCOPE), "OUT_OF_SCOPE") == 0 &&
             strcmp(lvmps_reason_name(LV_REASON_FAULT_LOG_FULL), "FAULT_LOG_FULL") == 0 &&
             strcmp(lvmps_reason_name((lv_reason)999), "REASON_UNKNOWN") == 0 &&
             lvmps_err_name(LV_E_OUT_OF_SCOPE) != NULL &&
             lvmps_reason_name(LV_REASON_MODE_VIOLATION) != NULL;
    probe_check(&r, "C4_names_unknown_safe", ok,
                "err99=%s tri99=%s reason999=%s", lvmps_err_name((lv_err)99),
                lvmps_tri_name((lv_tri)99), lvmps_reason_name((lv_reason)999));
  }

  /* C5: IDs */
  {
    lv_cell_id cgood = {1, 2, 3}, cbad1 = {0, 2, 3}, cbad2 = {1, 0, 3}, cbad3 = {1, 2, 0};
    lv_op_id ogood = {4, 5, 6}, obad1 = {0, 5, 6}, obad2 = {4, 0, 6}, obad3 = {4, 5, 0};
    int ok = lvmps_cell_id_valid(cgood) && !lvmps_cell_id_valid(cbad1) &&
             !lvmps_cell_id_valid(cbad2) && !lvmps_cell_id_valid(cbad3) &&
             lvmps_op_id_valid(ogood) && !lvmps_op_id_valid(obad1) &&
             !lvmps_op_id_valid(obad2) && !lvmps_op_id_valid(obad3);
    probe_check(&r, "C5_id_validity", ok, "cell all-nonzero only; op all-nonzero only");
  }

  /* C6: time compare / deadline; boot generation mismatch fails closed */
  {
    lv_mono_time a = {100, 7}, b = {200, 7}, c = {100, 8}, d = {100, 7};
    int ord = 99;
    lv_err r1 = lvmps_time_compare(a, b, &ord);
    int o1 = ord;
    lv_err r2 = lvmps_time_compare(b, a, &ord);
    int o2 = ord;
    lv_err r3 = lvmps_time_compare(a, d, &ord);
    int o3 = ord;
    ord = 42;
    lv_err r4 = lvmps_time_compare(a, c, &ord);
    int o4 = ord;
    lv_err r5 = lvmps_time_compare(a, b, NULL);
    bool exp = true;
    lv_err e1 = lvmps_deadline_expired(a, a, &exp);
    bool x1 = exp;
    exp = true;
    lv_err e2 = lvmps_deadline_expired(a, b, &exp);
    bool x2 = exp;
    exp = true;
    lv_err e3 = lvmps_deadline_expired(a, c, &exp);
    bool x3 = exp;
    lv_err e4 = lvmps_deadline_expired(a, b, NULL);
    int ok = r1 == LV_OK && o1 == -1 && r2 == LV_OK && o2 == 1 && r3 == LV_OK && o3 == 0 &&
             r4 == LV_E_LEASE_EXPIRED && o4 == 0 && r5 == LV_E_INTERNAL &&
             e1 == LV_OK && x1 && e2 == LV_OK && !x2 && e3 == LV_E_LEASE_EXPIRED && !x3 &&
             e4 == LV_E_INTERNAL;
    probe_check(&r, "C6_time_deadline_boot_generation", ok,
                "cmp(-1,1,0)=%d/%d/%d boot_mismatch=%s out=%d; closed=%d open=%d expired_at_equal=%d",
                o1, o2, o3, probe_rc_str(r4), o4, e2 == LV_OK, x2, x1);
  }

  /* C7: FNV-1a published test vectors + NULL handling */
  {
    uint64_t e = lvmps_fnv1a64("", 0);
    uint64_t a = lvmps_fnv1a64("a", 1);
    uint64_t f = lvmps_fnv1a64("foobar", 6);
    uint64_t n1 = lvmps_fnv1a64(NULL, 3);
    uint64_t n0 = lvmps_fnv1a64(NULL, 0);
    int ok = e == UINT64_C(0xcbf29ce484222325) &&
             a == UINT64_C(0xaf63dc4c8601ec8c) &&
             f == UINT64_C(0x85944171f73967e8) && n1 == 0 &&
             n0 == UINT64_C(0xcbf29ce484222325) &&
             lvmps_fnv1a64("abc", 3) != lvmps_fnv1a64("abd", 3);
    probe_check(&r, "C7_fnv1a64_vectors", ok, "empty=%llx a=%llx foobar=%llx null3=%llx",
                (unsigned long long)e, (unsigned long long)a, (unsigned long long)f,
                (unsigned long long)n1);
  }

  /* C8: diag clear */
  {
    lv_diag d;
    memset(&d, 0xAB, sizeof(d));
    lvmps_diag_clear(&d);
    lvmps_diag_clear(NULL);
    int ok = d.status == LV_OK && d.reason == LV_REASON_NONE &&
             d.budget_kind == LV_BUDGET_NONE && d.flags == 0 &&
             d.component_version == 0 && d.line == 0 && d.component == NULL &&
             d.detail == NULL && d.location == NULL;
    probe_check(&r, "C8_diag_clear", ok, "status=%u reason=%u flags=%u ptrs_null=%d",
                d.status, d.reason, d.flags, d.component == NULL && d.detail == NULL);
  }

  /* C9: mechanism_has fail-closed capability checks */
  {
    lv_mechanism_table t;
    memset(&t, 0, sizeof(t));
    int ok = !lvmps_mechanism_has(NULL, 0);
    const uint64_t all_bits = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
                              LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH |
                              LV_MECH_FAULT_EMIT | LV_MECH_CLOCK_MONO |
                              LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    t.api_version = LVMPS_MECHANISM_API_VERSION;
    t.struct_size = sizeof(t);
    t.capability_mask = all_bits;
    t.arena_alloc = stub_arena;
    t.handle_require = stub_require;
    t.gate_admit = stub_admit;
    t.gate_finish = stub_finish;
    t.fault_emit = stub_fault;
    t.clock_mono = stub_mono;
    t.clock_wall = stub_wall;
    t.judge_decide = stub_decide;
    int s_all = lvmps_mechanism_has(&t, 0) && lvmps_mechanism_has(&t, all_bits);
    /* Unknown/undefined capability bits must fail closed even when advertised. */
    uint64_t saved_mask = t.capability_mask;
    t.capability_mask = ~0ULL;
    int s_unknown_bit = !lvmps_mechanism_has(&t, (uint64_t)1 << 8);
    t.capability_mask = saved_mask;
    t.capability_mask &= ~LV_MECH_GATE_ADMIT;
    int s_missing = !lvmps_mechanism_has(&t, LV_MECH_GATE_ADMIT) &&
                    lvmps_mechanism_has(&t, LV_MECH_ARENA_ALLOC);
    t.capability_mask = ~0ULL;
    t.gate_finish = NULL;
    int s_nullfn = !lvmps_mechanism_has(&t, LV_MECH_GATE_FINISH) &&
                   lvmps_mechanism_has(&t, LV_MECH_GATE_ADMIT);
    t.api_version = 99;
    int s_badver = !lvmps_mechanism_has(&t, 0);
    t.api_version = LVMPS_MECHANISM_API_VERSION;
    t.struct_size = 8;
    int s_short = !lvmps_mechanism_has(&t, 0);
    ok = ok && s_all && s_unknown_bit && s_missing && s_nullfn && s_badver && s_short;
    probe_check(&r, "C9_mechanism_capabilities_fail_closed", ok,
                "NULL=false; all=%d unknownbit=%d missing=%d nullfn=%d badver=%d short=%d",
                s_all, s_unknown_bit, s_missing, s_nullfn, s_badver, s_short);
  }

  return probe_run_finish(&r);
}
