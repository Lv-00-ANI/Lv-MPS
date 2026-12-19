#include "probe_common.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P01", argc, argv);
  const probe_api *api = probe_api_get();
  const probe_arena_api *A = &api->arena;

  /* A1: create / used / capacity */
  {
    probe_arena *a = NULL;
    probe_rc rc = A->arena_create(256, &a);
    int ok = rc == PROBE_OK && a != NULL && A->arena_used(a) == 0 &&
             A->arena_capacity(a) == 256;
    probe_check(&r, "A1_create_used_capacity", ok,
                "create rc=%s used=%zu capacity=%zu", probe_rc_str(rc),
                a ? A->arena_used(a) : 0, a ? A->arena_capacity(a) : 0);
    if (a) A->arena_destroy(a);
  }

  /* A2: alignment */
  {
    static const size_t aligns[] = {1, 8, 16, 64};
    int ok = 1;
    char detail[256] = {0};
    for (size_t i = 0; i < 4; ++i) {
      probe_arena *a = NULL;
      void *p = NULL;
      probe_rc rc = A->arena_create(4096, &a);
      probe_rc arc = rc == PROBE_OK ? A->arena_alloc(a, 33, aligns[i], &p) : rc;
      if (rc != PROBE_OK || arc != PROBE_OK || !p ||
          ((uintptr_t)p % aligns[i]) != 0 || A->arena_used(a) < 33) {
        ok = 0;
        snprintf(detail, sizeof(detail), "align=%zu rc=%s arc=%s p=%p used=%zu",
                 aligns[i], probe_rc_str(rc), probe_rc_str(arc), p,
                 a ? A->arena_used(a) : 0);
        if (a) A->arena_destroy(a);
        break;
      }
      A->arena_destroy(a);
    }
    probe_check(&r, "A2_alloc_alignment", ok, "%s", ok ? "all alignments honored" : detail);
  }

  /* A3: exact fill then one more byte must fail */
  {
    probe_arena *a = NULL;
    void *p = NULL, *q = NULL;
    probe_rc rc = A->arena_create(256, &a);
    probe_rc arc = rc == PROBE_OK ? A->arena_alloc(a, 256, 16, &p) : rc;
    size_t used_after = A->arena_used(a);
    probe_rc qrc = A->arena_alloc(a, 1, 1, &q);
    int ok = rc == PROBE_OK && arc == PROBE_OK && p != NULL &&
             used_after == 256 && qrc != PROBE_OK && q == NULL &&
             A->arena_used(a) == 256 && A->arena_capacity(a) == 256;
    probe_check(&r, "A3_exact_fill_then_fail", ok,
                "fill rc=%s used=%zu; extra rc=%s q=%p used_after=%zu", probe_rc_str(arc),
                used_after, probe_rc_str(qrc), q, A->arena_used(a));
    if (a) A->arena_destroy(a);
  }

  /* A4: over-capacity / huge request must fail, no heap fallback, existing bytes intact */
  {
    probe_arena *a = NULL;
    void *p = NULL, *q = NULL, *huge = NULL;
    probe_rc rc = A->arena_create(256, &a);
    probe_rc prc = rc == PROBE_OK ? A->arena_alloc(a, 64, 8, &p) : rc;
    if (prc == PROBE_OK && p) memset(p, 0x5a, 64);
    probe_rc qrc = A->arena_alloc(a, 257, 1, &q);
    size_t used1 = A->arena_used(a);
    probe_rc hrc = A->arena_alloc(a, ((size_t)-1) / 2, 1, &huge);
    int intact = (p != NULL) && (prc == PROBE_OK) && ((unsigned char *)p)[0] == 0x5a &&
                 ((unsigned char *)p)[63] == 0x5a;
    int ok = rc == PROBE_OK && prc == PROBE_OK && qrc != PROBE_OK && q == NULL &&
             hrc != PROBE_OK && huge == NULL && used1 == A->arena_used(a) &&
             used1 <= 256 && intact;
    probe_check(&r, "A4_over_capacity_no_fallback", ok,
                "cap=128 used=%zu alloc(129)=%s alloc(huge)=%s intact=%d", used1,
                probe_rc_str(qrc), probe_rc_str(hrc), intact);
    if (a) A->arena_destroy(a);
  }

  /* A5: zero-length allocation must not corrupt state */
  {
    probe_arena *a = NULL;
    void *p = (void *)0x1, *q = NULL;
    probe_rc rc = A->arena_create(256, &a);
    probe_rc zrc = rc == PROBE_OK ? A->arena_alloc(a, 0, 8, &p) : rc;
    size_t used_after = A->arena_used(a);
    probe_rc qrc = A->arena_alloc(a, 16, 8, &q);
    int ok = rc == PROBE_OK && (zrc == PROBE_OK || zrc == PROBE_EINVAL) &&
             used_after == 0 && qrc == PROBE_OK && q != NULL &&
             A->arena_used(a) >= 16;
    probe_check(&r, "A5_zero_length_safe", ok,
                "alloc(0)=%s p=%p used=%zu followup=%s", probe_rc_str(zrc), p,
                used_after, probe_rc_str(qrc));
    if (a) A->arena_destroy(a);
  }

  /* A6: reset makes capacity reusable */
  {
    probe_arena *a = NULL;
    void *p = NULL, *q = NULL;
    probe_rc rc = A->arena_create(256, &a);
    probe_rc f1 = rc == PROBE_OK ? A->arena_alloc(a, 256, 8, &p) : rc;
    probe_rc rrc = A->arena_reset(a);
    size_t after_reset = A->arena_used(a);
    probe_rc f2 = A->arena_alloc(a, 256, 8, &q);
    int ok = rc == PROBE_OK && f1 == PROBE_OK && rrc == PROBE_OK &&
             after_reset == 0 && f2 == PROBE_OK && q != NULL &&
             A->arena_used(a) == 256;
    probe_check(&r, "A6_reset_reuse", ok,
                "fill=%s reset=%s used_after_reset=%zu refill=%s used=%zu",
                probe_rc_str(f1), probe_rc_str(rrc), after_reset,
                probe_rc_str(f2), A->arena_used(a));
    if (a) A->arena_destroy(a);
  }

  /* A7: invalid arguments are rejected without side effects */
  {
    probe_arena *a = NULL;
    void *p = (void *)0x1;
    probe_rc rc = A->arena_create(256, &a);
    probe_rc null_out = A->arena_alloc(a, 8, 8, NULL);
    probe_rc align0 = A->arena_alloc(a, 8, 0, &p);
    probe_rc align3 = A->arena_alloc(a, 8, 3, &p);
    probe_rc null_arena = A->arena_alloc(NULL, 8, 8, &p);
    int ok = rc == PROBE_OK && null_out == PROBE_EINVAL &&
             align0 == PROBE_EINVAL && align3 == PROBE_EINVAL &&
             null_arena == PROBE_EINVAL && A->arena_used(a) == 0;
    probe_check(&r, "A7_invalid_arguments", ok,
                "null_out=%s align0=%s align3=%s null_arena=%s used=%zu",
                probe_rc_str(null_out), probe_rc_str(align0), probe_rc_str(align3),
                probe_rc_str(null_arena), a ? A->arena_used(a) : 0);
    if (a) A->arena_destroy(a);
  }

  /* A8: two arenas are independent */
  {
    probe_arena *a = NULL, *b = NULL;
    void *p = NULL, *q = NULL;
    probe_rc rc1 = A->arena_create(256, &a);
    probe_rc rc2 = A->arena_create(256, &b);
    probe_rc f1 = A->arena_alloc(a, 256, 8, &p);
    probe_rc f2 = A->arena_alloc(b, 32, 8, &q);
    int ok = rc1 == PROBE_OK && rc2 == PROBE_OK && f1 == PROBE_OK &&
             f2 == PROBE_OK && A->arena_used(a) == 256 && A->arena_used(b) == 32 &&
             A->arena_capacity(a) == 256 && A->arena_capacity(b) == 256;
    probe_check(&r, "A8_multi_instance_isolation", ok,
                "a used=%zu b used=%zu f1=%s f2=%s", A->arena_used(a),
                A->arena_used(b), probe_rc_str(f1), probe_rc_str(f2));
    if (a) A->arena_destroy(a);
    if (b) A->arena_destroy(b);
  }

  /* A9: allocations are non-overlapping and stable; existing bytes intact */
  {
    probe_arena *a = NULL;
    unsigned char *b0 = NULL, *b1 = NULL, *b2 = NULL;
    probe_rc rc = A->arena_create(512, &a);
    probe_rc r0 = rc == PROBE_OK ? A->arena_alloc(a, 64, 64, (void **)&b0) : rc;
    probe_rc r1 = A->arena_alloc(a, 64, 64, (void **)&b1);
    probe_rc r2 = A->arena_alloc(a, 64, 64, (void **)&b2);
    int ok = rc == PROBE_OK && r0 == PROBE_OK && r1 == PROBE_OK && r2 == PROBE_OK &&
             b0 && b1 && b2 && b0 != b1 && b1 != b2 && b0 != b2;
    if (ok) {
      memset(b0, 0x11, 64);
      memset(b1, 0x22, 64);
      memset(b2, 0x33, 64);
      for (int i = 0; i < 64; ++i) {
        if (b0[i] != 0x11 || b1[i] != 0x22 || b2[i] != 0x33) { ok = 0; break; }
      }
      /* non-overlap by address intervals */
      const unsigned char *ptrs[3] = {b0, b1, b2};
      for (int i = 0; i < 3 && ok; ++i)
        for (int j = i + 1; j < 3 && ok; ++j)
          if (!(ptrs[i] + 64 <= ptrs[j] || ptrs[j] + 64 <= ptrs[i])) ok = 0;
    }
    probe_check(&r, "A9_no_overlap_stable", ok,
                "rc=%s/%s/%s b0=%p b1=%p b2=%p used=%zu", probe_rc_str(r0),
                probe_rc_str(r1), probe_rc_str(r2), (void *)b0, (void *)b1,
                (void *)b2, a ? A->arena_used(a) : 0);
    if (a) A->arena_destroy(a);
  }

  return probe_run_finish(&r);
}