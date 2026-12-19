/* M0-P12 real-ABI fixed-point probe: bounded arena + handle/identity table.
 *
 * Uses ONLY public headers <lvmps/...> and the built v111 library.
 * Independent oracle: oracle/O1-arena.md + O2-handle.md public-contract notes,
 * D13 v1.11 I2, P-013 D1/D4. No implementation internals or expected table.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include "probe_common.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define STORAGE_BYTES (1u << 20)

static _Alignas(64) unsigned char g_mem_a[STORAGE_BYTES];
static _Alignas(64) unsigned char g_mem_b[STORAGE_BYTES];

static int mem_is_zero(const void *p, size_t n) {
  const unsigned char *b = (const unsigned char *)p;
  for (size_t i = 0; i < n; ++i) if (b[i] != 0) return 0;
  return 1;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P12", argc, argv);

  /* ---------------- arena ---------------- */

  /* A1: create in caller 64B-aligned storage; capacity > 0 and <= storage */
  size_t cap = 0;
  {
    lv_arena *a = NULL;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    cap = a ? lvmps_arena_capacity(a) : 0;
    int ok = rc == LV_OK && a != NULL && lvmps_arena_used(a) == 0 && cap > 0 && cap <= 4096;
    probe_check(&r, "A1_create_used_capacity", ok, "rc=%s used=%zu cap=%zu", lvmps_err_name(rc),
                a ? lvmps_arena_used(a) : 0, cap);
    if (a) lvmps_arena_rewind(a, 0);
  }

  /* A2: alignments 1..64 powers of two; addresses aligned; used reflects bytes */
  {
    static const size_t aligns[] = {1, 2, 4, 8, 16, 32, 64};
    lv_arena *a = NULL;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    int ok = rc == LV_OK;
    char detail[256] = "all alignments ok";
    for (size_t i = 0; ok && i < sizeof(aligns) / sizeof(aligns[0]); ++i) {
      void *p = NULL;
      lv_err arc = lvmps_arena_alloc(a, 33, aligns[i], &p);
      if (arc != LV_OK || p == NULL || ((uintptr_t)p % aligns[i]) != 0 ||
          (i == 0 && lvmps_arena_used(a) < 33)) {
        ok = 0;
        snprintf(detail, sizeof(detail), "align=%zu rc=%s p=%p used=%zu", aligns[i],
                 lvmps_err_name(arc), p, lvmps_arena_used(a));
      }
    }
    probe_check(&r, "A2_alloc_alignments", ok, "%s", detail);
  }

  /* A3: exact fill reaches capacity; next byte fails strongly */
  {
    lv_arena *a = NULL;
    void *p = NULL, *q = (void *)0x1;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    size_t c = a ? lvmps_arena_capacity(a) : 0;
    lv_err frc = (rc == LV_OK && c > 0) ? lvmps_arena_alloc(a, c, 1, &p) : LV_E_INTERNAL;
    size_t used1 = a ? lvmps_arena_used(a) : 0;
    lv_err qrc = lvmps_arena_alloc(a, 1, 1, &q);
    int ok = rc == LV_OK && frc == LV_OK && p != NULL && used1 == c && qrc == LV_E_ARENA_FULL &&
             q == (void *)0x1 && lvmps_arena_used(a) == c;
    probe_check(&r, "A3_exact_fill_then_fail", ok, "cap=%zu fill=%s used=%zu extra=%s out_unchanged=%d",
                c, lvmps_err_name(frc), used1, lvmps_err_name(qrc), q == (void *)0x1);
  }

  /* A4: over-capacity and huge requests fail, out unchanged, prior bytes intact */
  {
    lv_arena *a = NULL;
    void *p = NULL, *q = (void *)0x1, *h = (void *)0x2;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    size_t c = a ? lvmps_arena_capacity(a) : 0;
    lv_err prc = (rc == LV_OK && c > 16) ? lvmps_arena_alloc(a, 16, 8, &p) : LV_E_INTERNAL;
    if (prc == LV_OK && p) memset(p, 0x5a, 16);
    size_t used1 = a ? lvmps_arena_used(a) : 0;
    lv_err qrc = lvmps_arena_alloc(a, c + 1, 1, &q);
    lv_err hrc = lvmps_arena_alloc(a, ((size_t)-1) / 2, 1, &h);
    size_t used2 = a ? lvmps_arena_used(a) : 0;
    int intact = p != NULL && ((unsigned char *)p)[0] == 0x5a && ((unsigned char *)p)[15] == 0x5a;
    int ok = rc == LV_OK && prc == LV_OK && qrc == LV_E_ARENA_FULL && hrc == LV_E_ARENA_FULL &&
             q == (void *)0x1 && h == (void *)0x2 && used1 == used2 && used1 <= c && intact;
    probe_check(&r, "A4_over_capacity_no_fallback", ok,
                "cap=%zu used=%zu alloc(cap+1)=%s alloc(huge)=%s intact=%d",
                c, used1, lvmps_err_name(qrc), lvmps_err_name(hrc), intact);
  }

  /* A5: zero-length allocation returns valid aligned pointer, consumes nothing */
  {
    lv_arena *a = NULL;
    void *z = NULL, *q = NULL;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    lv_err zrc = lvmps_arena_alloc(a, 0, 64, &z);
    size_t used0 = lvmps_arena_used(a);
    lv_err qrc = lvmps_arena_alloc(a, 16, 8, &q);
    int ok = rc == LV_OK && zrc == LV_OK && z != NULL && ((uintptr_t)z % 64) == 0 &&
             used0 == 0 && qrc == LV_OK && q != NULL;
    probe_check(&r, "A5_zero_length_valid_no_consume", ok,
                "alloc0=%s z=%p aligned=%d used=%zu followup=%s", lvmps_err_name(zrc), z,
                z && ((uintptr_t)z % 64) == 0, used0, lvmps_err_name(qrc));
  }

  /* A6: mark/rewind reuse; invalid marks fail closed */
  {
    lv_arena *a = NULL;
    void *p1 = NULL, *p2 = NULL;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    size_t c = a ? lvmps_arena_capacity(a) : 0;
    lv_err a1 = lvmps_arena_alloc(a, 64, 8, &p1);
    size_t mark = lvmps_arena_mark(a);
    lv_err a2 = lvmps_arena_alloc(a, 64, 8, &p2);
    size_t used_before = lvmps_arena_used(a);
    lv_err rw = lvmps_arena_rewind(a, mark);
    size_t used_mark = lvmps_arena_used(a);
    lv_err bad1 = lvmps_arena_rewind(a, used_before + 1);
    lv_err bad2 = lvmps_arena_rewind(a, (size_t)-1);
    lv_err rw0 = lvmps_arena_rewind(a, 0);
    size_t used_after_rw0 = lvmps_arena_used(a);
    void *full = NULL;
    lv_err fill = lvmps_arena_alloc(a, c, 1, &full);
    int ok = rc == LV_OK && a1 == LV_OK && a2 == LV_OK && mark == 64 &&
             used_before >= 128 && rw == LV_OK && used_mark == mark && bad1 == LV_E_INTERNAL &&
             bad2 == LV_E_INTERNAL && rw0 == LV_OK && used_after_rw0 == 0 &&
             fill == LV_OK && full != NULL && lvmps_arena_used(a) == c;
    probe_check(&r, "A6_mark_rewind_reuse", ok,
                "a1=%s a2=%s rw=%s bad=%s/%s rw0=%s fill=%s full=%p mark=%zu before=%zu after_rewind=%zu used=%zu",
                lvmps_err_name(a1), lvmps_err_name(a2), lvmps_err_name(rw),
                lvmps_err_name(bad1), lvmps_err_name(bad2), lvmps_err_name(rw0),
                lvmps_err_name(fill), full, mark, used_before, used_mark,
                lvmps_arena_used(a));
  }

  /* A7: invalid arguments fail closed (E_INTERNAL), out unchanged */
  {
    lv_arena *a = NULL;
    void *p = (void *)0x1;
    lv_arena *misaligned = NULL;
    lv_err bad_mem = lvmps_arena_create(g_mem_a + 1, 4096, &misaligned);
    lv_err short_mem = lvmps_arena_create(g_mem_a, 128, &misaligned);
    lv_err null_mem = lvmps_arena_create(NULL, 4096, &misaligned);
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    lv_err null_out = lvmps_arena_alloc(a, 8, 8, NULL);
    lv_err al0 = lvmps_arena_alloc(a, 8, 0, &p);
    lv_err al3 = lvmps_arena_alloc(a, 8, 3, &p);
    lv_err al128 = lvmps_arena_alloc(a, 8, 128, &p);
    lv_err null_arena = lvmps_arena_alloc(NULL, 8, 8, &p);
    int ok = bad_mem == LV_E_INTERNAL && short_mem == LV_E_ARENA_FULL &&
             null_mem == LV_E_INTERNAL && misaligned == NULL && rc == LV_OK &&
             null_out == LV_E_INTERNAL && al0 == LV_E_INTERNAL && al3 == LV_E_INTERNAL &&
             al128 == LV_E_INTERNAL && null_arena == LV_E_INTERNAL &&
             p == (void *)0x1 && lvmps_arena_used(a) == 0;
    probe_check(&r, "A7_invalid_arguments", ok,
                "bad_mem=%s short=%s null_mem=%s align0=%s align3=%s align128=%s used=%zu",
                lvmps_err_name(bad_mem), lvmps_err_name(short_mem), lvmps_err_name(null_mem),
                lvmps_err_name(al0), lvmps_err_name(al3), lvmps_err_name(al128),
                a ? lvmps_arena_used(a) : 0);
  }

  /* A8: two arenas independent; exhaustion of one does not affect the other */
  {
    lv_arena *a = NULL, *b = NULL;
    void *pa = NULL, *pb = NULL;
    lv_err ca = lvmps_arena_create(g_mem_a, 4096, &a);
    lv_err cb = lvmps_arena_create(g_mem_b, 2048, &b);
    size_t capp_a = a ? lvmps_arena_capacity(a) : 0;
    lv_err fa = (ca == LV_OK && capp_a > 0) ? lvmps_arena_alloc(a, capp_a, 1, &pa) : LV_E_INTERNAL;
    lv_err fb = lvmps_arena_alloc(b, 64, 8, &pb);
    lv_err over = lvmps_arena_alloc(a, 1, 1, NULL);
    int ok = ca == LV_OK && cb == LV_OK && fa == LV_OK && fb == LV_OK &&
             lvmps_arena_used(a) == capp_a && lvmps_arena_used(b) == 64 &&
             lvmps_arena_capacity(b) > 0 && lvmps_arena_capacity(b) <= 2048 &&
             over == LV_E_INTERNAL;
    probe_check(&r, "A8_multi_instance_isolation", ok, "a_used=%zu b_used=%zu b_cap=%zu",
                lvmps_arena_used(a), lvmps_arena_used(b), lvmps_arena_capacity(b));
  }

  /* A9: non-overlapping stable allocations; prior bytes intact */
  {
    lv_arena *a = NULL;
    unsigned char *b0 = NULL, *b1 = NULL, *b2 = NULL;
    lv_err rc = lvmps_arena_create(g_mem_a, 4096, &a);
    lv_err r0 = rc == LV_OK ? lvmps_arena_alloc(a, 64, 64, (void **)&b0) : rc;
    lv_err r1 = lvmps_arena_alloc(a, 64, 64, (void **)&b1);
    lv_err r2 = lvmps_arena_alloc(a, 64, 64, (void **)&b2);
    int ok = rc == LV_OK && r0 == LV_OK && r1 == LV_OK && r2 == LV_OK &&
             b0 && b1 && b2 && b0 != b1 && b1 != b2 && b0 != b2;
    if (ok) {
      memset(b0, 0x11, 64); memset(b1, 0x22, 64); memset(b2, 0x33, 64);
      for (int i = 0; i < 64; ++i)
        if (b0[i] != 0x11 || b1[i] != 0x22 || b2[i] != 0x33) { ok = 0; break; }
      const unsigned char *ps[3] = {b0, b1, b2};
      for (int i = 0; i < 3 && ok; ++i)
        for (int j = i + 1; j < 3 && ok; ++j)
          if (!(ps[i] + 64 <= ps[j] || ps[j] + 64 <= ps[i])) ok = 0;
    }
    probe_check(&r, "A9_no_overlap_stable", ok, "r0=%s r1=%s r2=%s used=%zu",
                lvmps_err_name(r0), lvmps_err_name(r1), lvmps_err_name(r2),
                a ? lvmps_arena_used(a) : 0);
  }

  /* ---------------- handle / identity table ---------------- */

  static _Alignas(64) unsigned char hmem[STORAGE_BYTES];
  _Alignas(64) static unsigned char hmem2[STORAGE_BYTES];
  lv_arena *ha = NULL, *hb = NULL;
  lv_handle_table *ht = NULL, *ht2 = NULL;
  lv_err hrc0 = lvmps_arena_create(hmem, STORAGE_BYTES, &ha);
  lv_err hrc1 = lvmps_arena_create(hmem2, STORAGE_BYTES, &hb);
  lv_cell_id owner = {1, 2, 3};
  lv_cell_id other = {9, 9, 9};
  lv_handle_config hc;
  memset(&hc, 0, sizeof(hc));
  hc.issuance_domain = 1;
  hc.boot_generation = lvmps_boot_generation();
  hc.pool_epoch = 1;
  hc.capacity = 32;
  lv_err htc = (hrc0 == LV_OK && hrc1 == LV_OK) ? lvmps_handle_table_create(ha, &hc, &ht) : LV_E_INTERNAL;
  lv_err htc2 = (hrc0 == LV_OK && hrc1 == LV_OK) ? lvmps_handle_table_create(hb, &hc, &ht2) : LV_E_INTERNAL;
  probe_check(&r, "H0_table_setup", hrc0 == LV_OK && hrc1 == LV_OK && htc == LV_OK && htc2 == LV_OK &&
              lvmps_boot_generation() != 0,
              "arena=%s/%s table=%s/%s boot_gen=%llu", lvmps_err_name(hrc0),
              lvmps_err_name(hrc1), lvmps_err_name(htc), lvmps_err_name(htc2),
              (unsigned long long)lvmps_boot_generation());
  if (!ht || !ht2) return probe_run_finish(&r);

  lv_handle_spec spec;
  memset(&spec, 0, sizeof(spec));
  spec.owner = owner;
  spec.type = 7;
  spec.mode = LV_MODE_RESTRICTED;
  spec.flags = 0;

  /* H1: issue/resolve/require + labels */
  {
    lv_handle h;
    lv_obj_info info;
    lv_diag diag;
    memset(&h, 0, sizeof(h));
    lv_err rc = lvmps_handle_issue(ht, &spec, &h);
    lv_err rr = lvmps_handle_resolve(ht, &h, &info);
    lv_err q1 = lvmps_handle_require(ht, &h, 7, LV_MODE_RESTRICTED, &owner, &info, &diag);
    int ok = rc == LV_OK && rr == LV_OK && q1 == LV_OK && info.type == 7 &&
             info.mode == LV_MODE_RESTRICTED && info.owner.realm == owner.realm &&
             info.owner.instance == owner.instance && info.owner.generation == owner.generation &&
             info.resource_id != 0 && info.generation != 0 && info.has_parent == 0 &&
             h.issuance_domain == 1 && h.boot_generation == hc.boot_generation &&
             h.pool_epoch == 1 && h.type == 7 && h.mode == LV_MODE_RESTRICTED;
    probe_check(&r, "H1_issue_resolve_require", ok,
                "issue=%s resolve=%s require=%s type=%u mode=%u resource=%llu gen=%u",
                lvmps_err_name(rc), lvmps_err_name(rr), lvmps_err_name(q1), info.type,
                info.mode, (unsigned long long)info.resource_id, info.generation);
    /* label mismatches on the same live handle */
    lv_obj_info o2;
    lv_diag d2;
    lv_err type_bad = lvmps_handle_require(ht, &h, 8, LV_MODE_RESTRICTED, &owner, &o2, &d2);
    lv_err mode_bad = lvmps_handle_require(ht, &h, 7, LV_MODE_UNRESTRICTED, &owner, &o2, &d2);
    lv_err owner_bad = lvmps_handle_require(ht, &h, 7, LV_MODE_RESTRICTED, &other, &o2, &d2);
    lv_err any_ok = lvmps_handle_require(ht, &h, 0, LVMPS_MODE_ANY, NULL, &o2, &d2);
    probe_check(&r, "H2_type_mode_owner_labels", type_bad == LV_E_TYPE_MISMATCH &&
                mode_bad == LV_E_OUT_OF_SCOPE && owner_bad == LV_E_OWNER_MISMATCH &&
                any_ok == LV_OK && o2.has_parent == 0,
                "type_bad=%s mode_bad=%s owner_bad=%s any=%s", lvmps_err_name(type_bad),
                lvmps_err_name(mode_bad), lvmps_err_name(owner_bad), lvmps_err_name(any_ok));
  }

  /* H3: capacity failure leaves existing handles valid */
  {
    lv_handle_table *ct = NULL;
    lv_arena *ca = NULL;
    lv_handle hs[2];
    memset(hs, 0, sizeof(hs));
    lv_handle_config c;
    memset(&c, 0, sizeof(c));
    c.issuance_domain = 2; c.boot_generation = lvmps_boot_generation(); c.pool_epoch = 3; c.capacity = 2;
    lv_err ac = lvmps_arena_create(hmem2, STORAGE_BYTES, &ca); /* separate arena in hmem2 */
    lv_err tc = ac == LV_OK ? lvmps_handle_table_create(ca, &c, &ct) : ac;
    lv_err i1 = tc == LV_OK ? lvmps_handle_issue(ct, &spec, &hs[0]) : tc;
    lv_err i2 = lvmps_handle_issue(ct, &spec, &hs[1]);
    lv_handle third;
    memset(&third, 0, sizeof(third));
    lv_err i3 = lvmps_handle_issue(ct, &spec, &third);
    lv_obj_info info;
    lv_err r1 = lvmps_handle_resolve(ct, &hs[0], &info);
    int ok = ac == LV_OK && tc == LV_OK && i1 == LV_OK && i2 == LV_OK && i3 == LV_E_ARENA_FULL &&
             third.resource_id == 0 && r1 == LV_OK && info.type == 7;
    probe_check(&r, "H3_capacity_failure", ok, "arena=%s table=%s issue=%s/%s third=%s old_valid=%s",
                lvmps_err_name(ac), lvmps_err_name(tc), lvmps_err_name(i1), lvmps_err_name(i2),
                lvmps_err_name(i3), lvmps_err_name(r1));
    (void)ct; /* arena storage persists in hmem2 for process lifetime */
  }

  /* H4: retire => stale (resolve/require/retire); ABA slot reuse yields different token */
  {
    lv_handle_table *ct = NULL;
    lv_arena *ca = NULL;
    lv_handle h1, h2;
    memset(&h1, 0, sizeof(h1)); memset(&h2, 0, sizeof(h2));
    lv_handle_config c;
    memset(&c, 0, sizeof(c));
    c.issuance_domain = 3; c.boot_generation = lvmps_boot_generation(); c.pool_epoch = 5; c.capacity = 1;
    _Alignas(64) static unsigned char cstore[1 << 16];
    lv_err ac = lvmps_arena_create(cstore, sizeof(cstore), &ca);
    lv_err tc = ac == LV_OK ? lvmps_handle_table_create(ca, &c, &ct) : ac;
    lv_err i1 = tc == LV_OK ? lvmps_handle_issue(ct, &spec, &h1) : tc;
    lv_err rel = lvmps_handle_retire(ct, &h1);
    lv_obj_info info;
    lv_diag diag;
    lv_err stale_resolve = lvmps_handle_resolve(ct, &h1, &info);
    lv_err stale_require = lvmps_handle_require(ct, &h1, 7, LV_MODE_RESTRICTED, &owner, &info, &diag);
    lv_err stale_retire = lvmps_handle_retire(ct, &h1);
    lv_err i2 = lvmps_handle_issue(ct, &spec, &h2);
    lv_err r2 = lvmps_handle_resolve(ct, &h2, &info);
    lv_err old_again = lvmps_handle_resolve(ct, &h1, &info);
    int different = (h1.resource_id != h2.resource_id) || (h1.generation != h2.generation);
    int ok = ac == LV_OK && tc == LV_OK && i1 == LV_OK && rel == LV_OK &&
             stale_resolve == LV_E_STALE_HANDLE && stale_require == LV_E_STALE_HANDLE &&
             stale_retire == LV_E_STALE_HANDLE && i2 == LV_OK && r2 == LV_OK &&
             old_again == LV_E_STALE_HANDLE && different;
    probe_check(&r, "H4_retire_stale_and_aba_reuse", ok,
                "retire=%s stale=%s/%s/%s reuse=%s new_resolve=%s old_again=%s token_diff=%d",
                lvmps_err_name(rel), lvmps_err_name(stale_resolve), lvmps_err_name(stale_require),
                lvmps_err_name(stale_retire), lvmps_err_name(i2), lvmps_err_name(r2),
                lvmps_err_name(old_again), different);
  }

  /* H5: token field tampering rejected (every field participates) */
  {
    lv_handle h;
    memset(&h, 0, sizeof(h));
    lv_err rc = lvmps_handle_issue(ht, &spec, &h);
    struct { const char *name; lv_handle t; } taps[6];
    lv_handle a;
    memcpy(&a, &h, sizeof(a)); a.issuance_domain ^= 1; taps[0].name = "domain"; taps[0].t = a;
    memcpy(&a, &h, sizeof(a)); a.boot_generation ^= 1; taps[1].name = "boot_gen"; taps[1].t = a;
    memcpy(&a, &h, sizeof(a)); a.pool_epoch ^= 1; taps[2].name = "pool_epoch"; taps[2].t = a;
    memcpy(&a, &h, sizeof(a)); a.resource_id ^= 1; taps[3].name = "resource_id"; taps[3].t = a;
    memcpy(&a, &h, sizeof(a)); a.generation ^= 1; taps[4].name = "generation"; taps[4].t = a;
    memcpy(&a, &h, sizeof(a)); a.type ^= 1; taps[5].name = "type"; taps[5].t = a;
    int ok = rc == LV_OK, rejected = 0;
    char bad[128] = "all rejected";
    for (int i = 0; i < 6; ++i) {
      lv_obj_info info;
      lv_diag diag;
      lv_err q = lvmps_handle_require(ht, &taps[i].t, 0, LVMPS_MODE_ANY, NULL, &info, &diag);
      if (q == LV_E_STALE_HANDLE) rejected++;
      else { ok = 0; snprintf(bad, sizeof(bad), "field %s rc=%s", taps[i].name, lvmps_err_name(q)); }
    }
    lv_handle zero;
    memset(&zero, 0, sizeof(zero));
    lv_obj_info info; lv_diag diag;
    lv_err zrc = lvmps_handle_require(ht, &zero, 0, LVMPS_MODE_ANY, NULL, &info, &diag);
    ok = ok && rejected == 6 && zrc == LV_E_STALE_HANDLE;
    probe_check(&r, "H5_token_tamper_rejected", ok, "rejected=%d/6 zero=%s %s",
                rejected, lvmps_err_name(zrc), bad);
  }

  /* H6: derive parent link, restricted escalation rejected, parent retire cascades */
  {
    lv_handle parent, child, child2, grand;
    memset(&parent, 0, sizeof(parent)); memset(&child, 0, sizeof(child));
    memset(&child2, 0, sizeof(child2)); memset(&grand, 0, sizeof(grand));
    lv_err p = lvmps_handle_issue(ht, &spec, &parent);
    lv_handle_spec cs;
    memset(&cs, 0, sizeof(cs));
    cs.owner = owner; cs.type = 9; cs.mode = LV_MODE_RESTRICTED; cs.flags = 0;
    lv_err d1 = lvmps_handle_derive(ht, &parent, &cs, &child);
    lv_obj_info info;
    lv_err r1 = lvmps_handle_resolve(ht, &child, &info);
    int parent_ok = r1 == LV_OK && info.has_parent == 1 && info.depth == 1 &&
                    info.parent.resource_id == parent.resource_id && info.type == 9 &&
                    (child.flags & LV_HANDLE_FLAG_DERIVED) != 0 && info.owner.realm == owner.realm;
    /* restricted parent must not derive an unrestricted child */
    cs.mode = LV_MODE_UNRESTRICTED;
    lv_handle badchild;
    memset(&badchild, 0, sizeof(badchild));
    lv_err esc = lvmps_handle_derive(ht, &parent, &cs, &badchild);
    /* grandchild of restricted parent is allowed restricted */
    cs.mode = LV_MODE_RESTRICTED; cs.type = 10;
    lv_err d2 = lvmps_handle_derive(ht, &child, &cs, &grand);
    lv_err r2 = lvmps_handle_resolve(ht, &grand, &info);
    int depth_ok = d2 == LV_OK && r2 == LV_OK && info.depth == 2;
    /* parent retire cascades to child and grandchild */
    lv_err rel = lvmps_handle_retire(ht, &parent);
    lv_err cstale = lvmps_handle_resolve(ht, &child, &info);
    lv_err gstale = lvmps_handle_resolve(ht, &grand, &info);
    int ok = p == LV_OK && d1 == LV_OK && parent_ok && esc == LV_E_OUT_OF_SCOPE &&
             badchild.resource_id == 0 && depth_ok && rel == LV_OK &&
             cstale == LV_E_STALE_HANDLE && gstale == LV_E_STALE_HANDLE;
    probe_check(&r, "H6_derive_link_escalation_cascade", ok,
                "issue=%s derive=%s parent_link=%d escalation=%s depth2=%d cascade=%s/%s",
                lvmps_err_name(p), lvmps_err_name(d1), parent_ok, lvmps_err_name(esc),
                depth_ok, lvmps_err_name(cstale), lvmps_err_name(gstale));
    (void)child2;
  }

  /* H7: cross-table token rejected; foreign domain/table isolation */
  {
    lv_handle h;
    memset(&h, 0, sizeof(h));
    lv_err rc = lvmps_handle_issue(ht, &spec, &h);
    lv_obj_info info;
    lv_err cross = lvmps_handle_resolve(ht2, &h, &info);
    lv_err cross_req = lvmps_handle_require(ht2, &h, 0, LVMPS_MODE_ANY, NULL, &info, NULL);
    probe_check(&r, "H7_cross_table_isolation", rc == LV_OK && cross == LV_E_STALE_HANDLE &&
                cross_req == LV_E_STALE_HANDLE,
                "issue=%s cross_resolve=%s cross_require=%s", lvmps_err_name(rc),
                lvmps_err_name(cross), lvmps_err_name(cross_req));
  }

  /* H8: invalid issue specs / invalid table config fail closed */
  {
    lv_handle_spec bad = spec;
    lv_handle h;
    memset(&h, 0, sizeof(h));
    bad.type = 0;
    lv_err t0 = lvmps_handle_issue(ht, &bad, &h);
    bad = spec; bad.mode = 99;
    lv_err m99 = lvmps_handle_issue(ht, &bad, &h);
    bad = spec; bad.flags = 1;
    lv_err f1 = lvmps_handle_issue(ht, &bad, &h);
    bad = spec; bad.owner.realm = 0;
    lv_err o0 = lvmps_handle_issue(ht, &bad, &h);
    lv_handle_table *bt = NULL;
    lv_handle_config bc = hc; bc.capacity = 0;
    lv_err bc0 = lvmps_handle_table_create(ha, &bc, &bt);
    bc = hc; bc.issuance_domain = 0;
    lv_err bd0 = lvmps_handle_table_create(ha, &bc, &bt);
    int ok = t0 == LV_E_INTERNAL && m99 == LV_E_INTERNAL && f1 == LV_E_INTERNAL &&
             o0 == LV_E_INTERNAL && bc0 == LV_E_INTERNAL && bd0 == LV_E_INTERNAL &&
             h.resource_id == 0 && bt == NULL;
    probe_check(&r, "H8_invalid_specs_config", ok,
                "type0=%s mode99=%s flags1=%s owner0=%s cap0=%s domain0=%s",
                lvmps_err_name(t0), lvmps_err_name(m99), lvmps_err_name(f1),
                lvmps_err_name(o0), lvmps_err_name(bc0), lvmps_err_name(bd0));
  }

  (void)mem_is_zero;
  return probe_run_finish(&r);
}
