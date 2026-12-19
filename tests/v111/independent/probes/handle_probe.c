#include "probe_common.h"

#include <stdint.h>
#include <string.h>

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P02", argc, argv);
  const probe_api *api = probe_api_get();
  const probe_handle_api *H = &api->handle;
  int o1 = 0x1111, o2 = 0x2222, sentinel = 0x7777;

  /* H1: create / resolve returns original target */
  {
    probe_handle_table *t = NULL;
    probe_handle h = {0};
    void *out = NULL;
    probe_rc crc = H->handle_table_create(4, &t);
    probe_rc rc = crc == PROBE_OK ? H->handle_create(t, 7, PROBE_MODE_RESTRICTED, &o1, &h) : crc;
    probe_rc rrc = rc == PROBE_OK ? H->handle_resolve(t, h, 7, PROBE_MODE_RESTRICTED, &out) : rc;
    int ok = crc == PROBE_OK && rc == PROBE_OK && h.raw != 0 && rrc == PROBE_OK && out == &o1;
    probe_check(&r, "H1_create_resolve", ok, "create=%s token=0x%llx resolve=%s target=%p",
                probe_rc_str(rc), (unsigned long long)h.raw, probe_rc_str(rrc), out);
    if (t) H->handle_table_destroy(t);
  }

  /* H2: capacity failure leaves existing handle valid */
  {
    probe_handle_table *t = NULL;
    probe_handle a = {0}, b = {0};
    void *out = NULL;
    probe_rc crc = H->handle_table_create(1, &t);
    probe_rc arc = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &a) : crc;
    probe_rc brc = H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o2, &b);
    probe_rc rrc = H->handle_resolve(t, a, 1, PROBE_MODE_RESTRICTED, &out);
    size_t live = H->handle_live_count(t), cap = H->handle_capacity(t);
    int ok = crc == PROBE_OK && arc == PROBE_OK && brc != PROBE_OK && b.raw == 0 &&
             rrc == PROBE_OK && out == &o1 && live == 1 && cap == 1;
    probe_check(&r, "H2_capacity_failure", ok,
                "createA=%s createB=%s live=%zu cap=%zu resolveA=%s", probe_rc_str(arc),
                probe_rc_str(brc), live, cap, probe_rc_str(rrc));
    if (t) H->handle_table_destroy(t);
  }

  /* H3: after release stale handle rejected and out_target NOT written */
  {
    probe_handle_table *t = NULL;
    probe_handle a = {0};
    void *out = &sentinel;
    probe_rc crc = H->handle_table_create(2, &t);
    probe_rc arc = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &a) : crc;
    probe_rc rel = H->handle_release(t, a);
    probe_rc rrc = H->handle_resolve(t, a, 1, PROBE_MODE_RESTRICTED, &out);
    size_t live = H->handle_live_count(t);
    int ok = crc == PROBE_OK && arc == PROBE_OK && rel == PROBE_OK && rrc != PROBE_OK &&
             out == &sentinel && live == 0;
    probe_check(&r, "H3_release_invalidates_no_target_access", ok,
                "release=%s resolve_after=%s out_untouched=%d live=%zu",
                probe_rc_str(rel), probe_rc_str(rrc), out == &sentinel, live);
    if (t) H->handle_table_destroy(t);
  }

  /* H4: ABA — slot reuse must reject old token, accept new token */
  {
    probe_handle_table *t = NULL;
    probe_handle a = {0}, b = {0};
    void *out = &sentinel;
    probe_rc crc = H->handle_table_create(1, &t);
    probe_rc arc = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &a) : crc;
    probe_rc rel = H->handle_release(t, a);
    probe_rc brc = H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o2, &b);
    probe_rc oldr = H->handle_resolve(t, a, 1, PROBE_MODE_RESTRICTED, &out);
    void *out2 = &sentinel;
    probe_rc newr = H->handle_resolve(t, b, 1, PROBE_MODE_RESTRICTED, &out2);
    int ok = crc == PROBE_OK && arc == PROBE_OK && rel == PROBE_OK && brc == PROBE_OK &&
             b.raw != 0 && b.raw != a.raw && oldr != PROBE_OK && out == &sentinel &&
             newr == PROBE_OK && out2 == &o2;
    probe_check(&r, "H4_aba_slot_reuse", ok,
                "A=0x%llx B=0x%llx old_resolve=%s out_untouched=%d new_resolve=%s target=%p",
                (unsigned long long)a.raw, (unsigned long long)b.raw,
                probe_rc_str(oldr), out == &sentinel, probe_rc_str(newr), out2);
    if (t) H->handle_table_destroy(t);
  }

  /* H5: 64 churn rounds; every old token stays invalid */
  {
    probe_handle_table *t = NULL;
    probe_handle tokens[65];
    memset(tokens, 0, sizeof(tokens));
    probe_rc crc = H->handle_table_create(1, &t);
    int ok = crc == PROBE_OK;
    int first_bad = -1;
    for (int i = 0; i < 64 && ok; ++i) {
      probe_handle h = {0};
      probe_rc arc = H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &h);
      if (arc != PROBE_OK || h.raw == 0) { ok = 0; first_bad = i; break; }
      tokens[i] = h;
      probe_rc rel = H->handle_release(t, h);
      if (rel != PROBE_OK) { ok = 0; first_bad = i; break; }
    }
    if (ok) {
      probe_handle cur = {0};
      probe_rc arc = H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o2, &cur);
      if (arc != PROBE_OK) ok = 0;
      for (int i = 0; i < 64 && ok; ++i) {
        void *out = &sentinel;
        probe_rc rrc = H->handle_resolve(t, tokens[i], 1, PROBE_MODE_RESTRICTED, &out);
        if (rrc == PROBE_OK || out != &sentinel) { ok = 0; first_bad = i; }
      }
      if (ok) {
        void *out = NULL;
        probe_rc rrc = H->handle_resolve(t, cur, 1, PROBE_MODE_RESTRICTED, &out);
        if (rrc != PROBE_OK || out != &o2) ok = 0;
      }
    }
    probe_check(&r, "H5_generation_churn", ok, "churn rounds=64 first_bad=%d", first_bad);
    if (t) H->handle_table_destroy(t);
  }

  /* H6: kind tag mismatch rejected, no target access */
  {
    probe_handle_table *t = NULL;
    probe_handle h = {0};
    void *out = &sentinel;
    probe_rc crc = H->handle_table_create(2, &t);
    probe_rc arc = crc == PROBE_OK ? H->handle_create(t, 7, PROBE_MODE_RESTRICTED, &o1, &h) : crc;
    probe_rc wrong = H->handle_resolve(t, h, 8, PROBE_MODE_RESTRICTED, &out);
    void *out2 = NULL;
    probe_rc right = H->handle_resolve(t, h, 7, PROBE_MODE_RESTRICTED, &out2);
    int ok = crc == PROBE_OK && arc == PROBE_OK && wrong == PROBE_ETYPE &&
             out == &sentinel && right == PROBE_OK && out2 == &o1;
    probe_check(&r, "H6_kind_mismatch", ok, "wrong_kind=%s out_untouched=%d right=%s",
                probe_rc_str(wrong), out == &sentinel, probe_rc_str(right));
    if (t) H->handle_table_destroy(t);
  }

  /* H7: mode tag enforced both directions */
  {
    probe_handle_table *t = NULL;
    probe_handle hr = {0}, hu = {0};
    void *out = &sentinel;
    probe_rc crc = H->handle_table_create(4, &t);
    probe_rc r1 = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &hr) : crc;
    probe_rc r2 = H->handle_create(t, 1, PROBE_MODE_UNRESTRICTED, &o2, &hu);
    probe_rc bad1 = H->handle_resolve(t, hr, 1, PROBE_MODE_UNRESTRICTED, &out);
    int bad1_ok = bad1 == PROBE_EMODE && out == &sentinel;
    void *out2 = &sentinel;
    probe_rc bad2 = H->handle_resolve(t, hu, 1, PROBE_MODE_RESTRICTED, &out2);
    int bad2_ok = bad2 == PROBE_EMODE && out2 == &sentinel;
    void *o_r = NULL, *o_u = NULL;
    probe_rc ok1 = H->handle_resolve(t, hr, 1, PROBE_MODE_RESTRICTED, &o_r);
    probe_rc ok2 = H->handle_resolve(t, hu, 1, PROBE_MODE_UNRESTRICTED, &o_u);
    int ok = crc == PROBE_OK && r1 == PROBE_OK && r2 == PROBE_OK && bad1_ok && bad2_ok &&
             ok1 == PROBE_OK && o_r == &o1 && ok2 == PROBE_OK && o_u == &o2;
    probe_check(&r, "H7_mode_tag_enforced", ok,
                "restricted-as-unrestricted=%s unrestricted-as-restricted=%s ok1=%s ok2=%s",
                probe_rc_str(bad1), probe_rc_str(bad2), probe_rc_str(ok1), probe_rc_str(ok2));
    if (t) H->handle_table_destroy(t);
  }

  /* H8: cross-table token rejected */
  {
    probe_handle_table *t1 = NULL, *t2 = NULL;
    probe_handle h1 = {0}, h2 = {0};
    void *out = &sentinel;
    probe_rc c1 = H->handle_table_create(2, &t1);
    probe_rc c2 = H->handle_table_create(2, &t2);
    probe_rc a1 = c1 == PROBE_OK ? H->handle_create(t1, 1, PROBE_MODE_RESTRICTED, &o1, &h1) : c1;
    probe_rc a2 = c2 == PROBE_OK ? H->handle_create(t2, 1, PROBE_MODE_RESTRICTED, &o2, &h2) : c2;
    probe_rc cross = H->handle_resolve(t2, h1, 1, PROBE_MODE_RESTRICTED, &out);
    int ok = c1 == PROBE_OK && c2 == PROBE_OK && a1 == PROBE_OK && a2 == PROBE_OK &&
             cross != PROBE_OK && out == &sentinel;
    probe_check(&r, "H8_cross_table_isolation", ok, "cross_resolve=%s out_untouched=%d",
                probe_rc_str(cross), out == &sentinel);
    if (t1) H->handle_table_destroy(t1);
    if (t2) H->handle_table_destroy(t2);
  }

  /* H9: malformed / forged tokens rejected */
  {
    probe_handle_table *t = NULL;
    probe_handle good = {0};
    probe_rc crc = H->handle_table_create(4, &t);
    probe_rc g = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &good) : crc;
    probe_handle zero = {0};
    probe_handle ones = {~0ULL};
    probe_handle flip = {good.raw ^ 1ULL};
    probe_handle badslot = {(good.raw & 0xffffffff00000000ULL) | ((uint64_t)99 << 32) | (good.raw & 0xffffffffULL)};
    void *outs[4] = {&sentinel, &sentinel, &sentinel, &sentinel};
    probe_rc r0 = H->handle_resolve(t, zero, 1, PROBE_MODE_RESTRICTED, &outs[0]);
    probe_rc r1 = H->handle_resolve(t, ones, 1, PROBE_MODE_RESTRICTED, &outs[1]);
    probe_rc r2 = H->handle_resolve(t, flip, 1, PROBE_MODE_RESTRICTED, &outs[2]);
    probe_rc r3 = H->handle_resolve(t, badslot, 1, PROBE_MODE_RESTRICTED, &outs[3]);
    int untouched = outs[0] == &sentinel && outs[1] == &sentinel &&
                    outs[2] == &sentinel && outs[3] == &sentinel;
    int ok = crc == PROBE_OK && g == PROBE_OK && r0 != PROBE_OK && r1 != PROBE_OK &&
             r2 != PROBE_OK && r3 != PROBE_OK && untouched;
    probe_check(&r, "H9_malformed_tokens", ok, "zero=%s ones=%s flip=%s badslot=%s untouched=%d",
                probe_rc_str(r0), probe_rc_str(r1), probe_rc_str(r2), probe_rc_str(r3), untouched);
    if (t) H->handle_table_destroy(t);
  }

  /* H10: double release rejected, other handle unaffected */
  {
    probe_handle_table *t = NULL;
    probe_handle a = {0}, b = {0};
    probe_rc crc = H->handle_table_create(4, &t);
    probe_rc a1 = crc == PROBE_OK ? H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o1, &a) : crc;
    probe_rc b1 = H->handle_create(t, 1, PROBE_MODE_RESTRICTED, &o2, &b);
    probe_rc rel1 = H->handle_release(t, a);
    probe_rc rel2 = H->handle_release(t, a);
    void *out = NULL;
    probe_rc br = H->handle_resolve(t, b, 1, PROBE_MODE_RESTRICTED, &out);
    size_t live = H->handle_live_count(t);
    int ok = crc == PROBE_OK && a1 == PROBE_OK && b1 == PROBE_OK && rel1 == PROBE_OK &&
             rel2 != PROBE_OK && br == PROBE_OK && out == &o2 && live == 1;
    probe_check(&r, "H10_double_release", ok, "release1=%s release2=%s live=%zu",
                probe_rc_str(rel1), probe_rc_str(rel2), live);
    if (t) H->handle_table_destroy(t);
  }

  /* H11 (exploratory, --concurrency): only meaningful if public ABI declares
   * the handle table thread-safe. Not counted by default. */
  {
    int run_conc = 0;
    for (int i = 1; i < argc; ++i) if (strcmp(argv[i], "--concurrency") == 0) run_conc = 1;
    if (run_conc) {
      probe_blocked_case(&r, "H11_concurrency_pending_contract",
                         "thread-safety declaration not yet frozen; enable after ABI confirms and adapter maps it");
    }
  }

  return probe_run_finish(&r);
}
