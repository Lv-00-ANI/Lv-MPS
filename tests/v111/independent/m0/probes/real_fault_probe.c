/* M0-P13 real-ABI fault-fact log probe.
 *
 * Public header: <lvmps/kernel/fault.h>. Independent oracle: O4 public-contract
 * note + O8 (no delete API), D13 12.5 / I-S2, MPS-52 M0 basis.
 * Covers: append-only bounded log in arena, no delete/overwrite, reserved
 * slots for CRITICAL facts, evidence bounds, full fail-closed with named reason,
 * error classes, two-log isolation. Durable persistence is M6a (not M0).
 */
#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include "probe_common.h"

#include <stdint.h>
#include <string.h>

static _Alignas(64) unsigned char g_store_a[1 << 20];

static void base_record(lv_fault_record *rec, const char *ev, uint32_t phase,
                        uint32_t flags) {
  memset(rec, 0, sizeof(*rec));
  rec->subject.realm = 1;
  rec->subject.instance = 2;
  rec->subject.generation = 3;
  rec->mode = LV_MODE_RESTRICTED;
  rec->phase = phase;
  rec->reason = LV_REASON_AUTH_DENIED;
  rec->default_disposition = LV_FAULT_DISPOSITION_BLOCK;
  rec->actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
  rec->flags = flags;
  rec->evidence.kind = LV_EVIDENCE_VERDICT;
  rec->evidence.data = (const uint8_t *)ev;
  rec->evidence.len = ev ? strlen(ev) : 0;
}

static int record_same(const lv_fault_record *a, const lv_fault_record *b) {
  return a->fault_id == b->fault_id && a->boot_generation == b->boot_generation &&
         a->phase == b->phase && a->mode == b->mode && a->reason == b->reason &&
         a->default_disposition == b->default_disposition &&
         a->actual_disposition == b->actual_disposition && a->flags == b->flags &&
         a->subject.realm == b->subject.realm &&
         a->subject.instance == b->subject.instance &&
         a->subject.generation == b->subject.generation &&
         a->evidence.len == b->evidence.len &&
         (a->evidence.len == 0 ||
          memcmp(a->evidence.data, b->evidence.data, a->evidence.len) == 0);
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P13", argc, argv);

  lv_arena *a = NULL;
  lv_err ar = lvmps_arena_create(g_store_a, sizeof(g_store_a), &a);

  /* F1: create/emit/read/find/count + assigned fields */
  {
    lv_fault_log *log = NULL;
    lv_fault_log_config cfg = {4u, 0u};
    lv_err lc = lvmps_fault_log_create(a, &cfg, &log);
    lv_fault_record in, out, found;
    base_record(&in, "ev-1", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_diag diag;
    lv_err er = lvmps_fault_emit(log, &in, &diag);
    uint32_t count = 0;
    lv_err cr = lvmps_fault_count(log, &count);
    memset(&out, 0, sizeof(out));
    lv_err gr = lvmps_fault_get(log, 0, &out);
    memset(&found, 0, sizeof(found));
    lv_err fr = lvmps_fault_find(log, in.fault_id, &found);
    int ok = ar == LV_OK && lc == LV_OK && er == LV_OK && cr == LV_OK && count == 1 &&
             gr == LV_OK && fr == LV_OK && in.fault_id != 0 &&
             in.boot_generation == lvmps_boot_generation() &&
             in.occurred_at.boot_generation == lvmps_boot_generation() &&
             in.occurred_at.ns != 0 && out.fault_id == in.fault_id &&
             out.boot_generation == in.boot_generation &&
             out.evidence.len == 4 && out.evidence.data != NULL &&
             memcmp(out.evidence.data, "ev-1", 4) == 0 &&
             out.evidence.digest == lvmps_fnv1a64("ev-1", 4) &&
             record_same(&out, &found) && out.phase == LV_FAULT_PHASE_BLOCKED &&
             out.mode == LV_MODE_RESTRICTED && out.reason == LV_REASON_AUTH_DENIED &&
             out.default_disposition == LV_FAULT_DISPOSITION_BLOCK &&
             out.actual_disposition == LV_FAULT_DISPOSITION_BLOCK;
    probe_check(&r, "F1_emit_read_find_fields", ok,
                "create=%s emit=%s count=%s n=%u get=%s find=%s id=%llu ev_len=%zu digest_ok=%d",
                lvmps_err_name(lc), lvmps_err_name(er), lvmps_err_name(cr), count,
                lvmps_err_name(gr), lvmps_err_name(fr),
                (unsigned long long)in.fault_id, out.evidence.len,
                out.evidence.digest == lvmps_fnv1a64("ev-1", 4));
    (void)diag;
  }

  /* F2: reserved slots: non-critical limited to C-R; CRITICAL may use reserved */
  {
    lv_arena *ra = NULL;
    lv_fault_log *log = NULL;
    _Alignas(64) static unsigned char rstore[1 << 20];
    lv_err rar = lvmps_arena_create(rstore, sizeof(rstore), &ra);
    lv_fault_log_config cfg = {3u, 1u}; /* C=3, R=1: non-critical limit 2 */
    lv_err lc = rar == LV_OK ? lvmps_fault_log_create(ra, &cfg, &log) : rar;
    lv_fault_record in;
    lv_diag diag;
    base_record(&in, "n1", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err n1 = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "n2", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err n2 = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "n3", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err n3 = lvmps_fault_emit(log, &in, &diag);
    int full_reason_ok = n3 == LV_E_ARENA_FULL && diag.reason == LV_REASON_FAULT_LOG_FULL;
    base_record(&in, "crit", LV_FAULT_PHASE_UNKNOWN, LV_FAULT_FLAG_CRITICAL);
    lv_err ce = lvmps_fault_emit(log, &in, &diag);
    uint32_t count = 0;
    lv_err cr = lvmps_fault_count(log, &count);
    base_record(&in, "n4", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err n4 = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "c2", LV_FAULT_PHASE_BLOCKED, LV_FAULT_FLAG_CRITICAL);
    lv_err c2 = lvmps_fault_emit(log, &in, &diag);
    lv_fault_record got[3];
    memset(got, 0, sizeof(got));
    for (uint32_t i = 0; i < 3; ++i) lvmps_fault_get(log, i, &got[i]);
    int ok = lc == LV_OK && n1 == LV_OK && n2 == LV_OK && n3 == LV_E_ARENA_FULL &&
             full_reason_ok && ce == LV_OK && cr == LV_OK && count == 3 &&
             n4 == LV_E_ARENA_FULL && c2 == LV_E_ARENA_FULL &&
             got[2].flags == LV_FAULT_FLAG_CRITICAL && got[2].phase == LV_FAULT_PHASE_UNKNOWN &&
             got[0].evidence.len == 2 && got[1].evidence.len == 2;
    probe_check(&r, "F2_reserved_slots_critical", ok,
                "n1=%s n2=%s n3=%s full_reason=%s critical=%s count=%u n4=%s c2=%s crit_flags=0x%x",
                lvmps_err_name(n1), lvmps_err_name(n2), lvmps_err_name(n3),
                lvmps_err_name(diag.reason == LV_REASON_FAULT_LOG_FULL ? LV_OK : LV_E_INTERNAL),
                lvmps_err_name(ce), count, lvmps_err_name(n4), lvmps_err_name(c2), got[2].flags);
  }

  /* F3: full log rejects and leaves every existing record byte-for-byte unchanged */
  {
    lv_arena *ra = NULL;
    lv_fault_log *log = NULL;
    _Alignas(64) static unsigned char fstore[1 << 18];
    lv_err rar = lvmps_arena_create(fstore, sizeof(fstore), &ra);
    lv_fault_log_config cfg = {2u, 0u};
    lv_err lc = rar == LV_OK ? lvmps_fault_log_create(ra, &cfg, &log) : rar;
    lv_fault_record in, before[2], after[2];
    lv_diag diag;
    for (int i = 0; i < 2; ++i) {
      char ev[16];
      snprintf(ev, sizeof(ev), "seed-%d", i);
      base_record(&in, ev, LV_FAULT_PHASE_BLOCKED, 0u);
      lvmps_fault_emit(log, &in, &diag);
    }
    for (int i = 0; i < 2; ++i) lvmps_fault_get(log, (uint32_t)i, &before[i]);
    base_record(&in, "overflow", LV_FAULT_PHASE_EFFECTIVE, 0u);
    lv_err full = lvmps_fault_emit(log, &in, &diag);
    for (int i = 0; i < 2; ++i) lvmps_fault_get(log, (uint32_t)i, &after[i]);
    uint32_t count = 0;
    lvmps_fault_count(log, &count);
    int ok = lc == LV_OK && full == LV_E_ARENA_FULL && diag.reason == LV_REASON_FAULT_LOG_FULL &&
             count == 2 && record_same(&before[0], &after[0]) && record_same(&before[1], &after[1]);
    probe_check(&r, "F3_full_reject_no_overwrite_or_delete", ok,
                "full_emit=%s reason=%s count=%u unchanged=%d/%d",
                lvmps_err_name(full), lvmps_reason_name(diag.reason), count,
                record_same(&before[0], &after[0]), record_same(&before[1], &after[1]));
  }

  /* F4: evidence bounds: 256 accepted, 257 rejected; empty evidence ok */
  {
    lv_arena *ra = NULL;
    lv_fault_log *log = NULL;
    _Alignas(64) static unsigned char estore[1 << 20];
    lv_err rar = lvmps_arena_create(estore, sizeof(estore), &ra);
    lv_fault_log_config cfg = {4u, 0u};
    lv_err lc = rar == LV_OK ? lvmps_fault_log_create(ra, &cfg, &log) : rar;
    static uint8_t big[300];
    memset(big, 'A', sizeof(big));
    lv_fault_record in;
    lv_diag diag;
    base_record(&in, NULL, LV_FAULT_PHASE_BLOCKED, 0u);
    in.evidence.data = big; in.evidence.len = 256u;
    lv_err e256 = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, NULL, LV_FAULT_PHASE_BLOCKED, 0u);
    in.evidence.data = big; in.evidence.len = 257u;
    uint32_t count_before = 0;
    lvmps_fault_count(log, &count_before);
    lv_err e257 = lvmps_fault_emit(log, &in, &diag);
    uint32_t count_after = 0;
    lvmps_fault_count(log, &count_after);
    base_record(&in, NULL, LV_FAULT_PHASE_BLOCKED, 0u);
    in.evidence.data = NULL; in.evidence.len = 0u;
    lv_err e0 = lvmps_fault_emit(log, &in, &diag);
    lv_fault_record out;
    memset(&out, 0, sizeof(out));
    lvmps_fault_get(log, 0, &out);
    int ok = lc == LV_OK && e256 == LV_OK && e257 == LV_E_INTERNAL &&
             count_before == 1 && count_after == 1 && e0 == LV_OK &&
             out.evidence.len == 256 && out.evidence.digest == lvmps_fnv1a64(big, 256);
    probe_check(&r, "F4_evidence_bounds_and_invalid", ok,
                "e256=%s e257=%s count_after_257=%u empty=%s stored_len=%zu",
                lvmps_err_name(e256), lvmps_err_name(e257), count_after,
                lvmps_err_name(e0), out.evidence.len);
  }

  /* F5: invalid records fail closed with E_INTERNAL and append nothing */
  {
    lv_arena *ra = NULL;
    lv_fault_log *log = NULL;
    _Alignas(64) static unsigned char vstore[1 << 18];
    lv_err rar = lvmps_arena_create(vstore, sizeof(vstore), &ra);
    lv_fault_log_config cfg = {4u, 0u};
    lv_err lc = rar == LV_OK ? lvmps_fault_log_create(ra, &cfg, &log) : rar;
    lv_fault_record in;
    lv_diag diag;
    static uint8_t big[300];
    memset(big, 'B', sizeof(big));
    lv_err r_bad_phase, r_bad_mode, r_bad_subject, r_bad_flags, r_bad_disp, r_bad_ev;
    base_record(&in, "x", 99u, 0u); r_bad_phase = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "x", LV_FAULT_PHASE_BLOCKED, 0u); in.mode = 7u; r_bad_mode = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "x", LV_FAULT_PHASE_BLOCKED, 0u); in.subject.realm = 0; r_bad_subject = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "x", LV_FAULT_PHASE_BLOCKED, 0u); in.flags = 0x10u; r_bad_flags = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "x", LV_FAULT_PHASE_BLOCKED, 0u); in.default_disposition = 99u; r_bad_disp = lvmps_fault_emit(log, &in, &diag);
    base_record(&in, "x", LV_FAULT_PHASE_BLOCKED, 0u); in.evidence.data = big; in.evidence.len = 257u; r_bad_ev = lvmps_fault_emit(log, &in, &diag);
    uint32_t count = 0;
    lv_err cr = lvmps_fault_count(log, &count);
    lv_err null_log = lvmps_fault_emit(NULL, &in, &diag);
    lv_err null_rec = lvmps_fault_emit(log, NULL, &diag);
    int ok = lc == LV_OK && r_bad_phase == LV_E_INTERNAL && r_bad_mode == LV_E_INTERNAL &&
             r_bad_subject == LV_E_INTERNAL && r_bad_flags == LV_E_INTERNAL &&
             r_bad_disp == LV_E_INTERNAL && r_bad_ev == LV_E_INTERNAL &&
             null_log == LV_E_INTERNAL && null_rec == LV_E_INTERNAL && cr == LV_OK && count == 0;
    probe_check(&r, "F5_invalid_records_no_append", ok,
                "phase=%s mode=%s subject=%s flags=%s disp=%s ev=%s null=%s/%s count=%u",
                lvmps_err_name(r_bad_phase), lvmps_err_name(r_bad_mode),
                lvmps_err_name(r_bad_subject), lvmps_err_name(r_bad_flags),
                lvmps_err_name(r_bad_disp), lvmps_err_name(r_bad_ev),
                lvmps_err_name(null_log), lvmps_err_name(null_rec), count);
  }

  /* F6: invalid config fails closed; NULL args safe */
  {
    lv_fault_log *log = NULL;
    lv_fault_log_config c0 = {0u, 0u}, ceq = {2u, 2u}, cbig = {2u, 3u}, cok = {2u, 1u};
    lv_err e0 = lvmps_fault_log_create(a, &c0, &log);
    lv_err eeq = lvmps_fault_log_create(a, &ceq, &log);
    lv_err ebig = lvmps_fault_log_create(a, &cbig, &log);
    lv_err enull_a = lvmps_fault_log_create(NULL, &cok, &log);
    lv_err enull_c = lvmps_fault_log_create(a, NULL, &log);
    lv_err enull_o = lvmps_fault_log_create(a, &cok, NULL);
    lv_err eok = lvmps_fault_log_create(a, &cok, &log);
    uint32_t count = 0;
    lv_err cr = lvmps_fault_count(log, &count);
    int ok = e0 == LV_E_INTERNAL && eeq == LV_E_INTERNAL && ebig == LV_E_INTERNAL &&
             enull_a == LV_E_INTERNAL && enull_c == LV_E_INTERNAL && enull_o == LV_E_INTERNAL &&
             eok == LV_OK && cr == LV_OK && count == 0;
    probe_check(&r, "F6_invalid_create_config", ok,
                "cap0=%s reserved_eq=%s reserved_gt=%s null=%s/%s/%s ok=%s",
                lvmps_err_name(e0), lvmps_err_name(eeq), lvmps_err_name(ebig),
                lvmps_err_name(enull_a), lvmps_err_name(enull_c), lvmps_err_name(enull_o),
                lvmps_err_name(eok));
  }

  /* F7: two logs in separate arenas are independent */
  {
    lv_fault_log *l1 = NULL, *l2 = NULL;
    lv_fault_log_config cfg = {4u, 0u};
    _Alignas(64) static unsigned char s1[1 << 18], s2[1 << 18];
    lv_arena *a1 = NULL, *a2 = NULL;
    lv_err r1 = lvmps_arena_create(s1, sizeof(s1), &a1);
    lv_err r2 = lvmps_arena_create(s2, sizeof(s2), &a2);
    lv_err c1 = r1 == LV_OK ? lvmps_fault_log_create(a1, &cfg, &l1) : r1;
    lv_err c2 = r2 == LV_OK ? lvmps_fault_log_create(a2, &cfg, &l2) : r2;
    lv_fault_record in;
    lv_diag diag;
    base_record(&in, "one", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err e1 = lvmps_fault_emit(l1, &in, &diag);
    base_record(&in, "two", LV_FAULT_PHASE_BLOCKED, 0u);
    lv_err e2 = lvmps_fault_emit(l2, &in, &diag);
    uint32_t n1 = 0, n2 = 0;
    lvmps_fault_count(l1, &n1);
    lvmps_fault_count(l2, &n2);
    lv_fault_record g1, g2;
    memset(&g1, 0, sizeof(g1)); memset(&g2, 0, sizeof(g2));
    lvmps_fault_get(l1, 0, &g1); lvmps_fault_get(l2, 0, &g2);
    int ok = r1 == LV_OK && r2 == LV_OK && c1 == LV_OK && c2 == LV_OK &&
             e1 == LV_OK && e2 == LV_OK && n1 == 1 && n2 == 1 &&
             g1.evidence.len == 3 && g2.evidence.len == 3 &&
             memcmp(g1.evidence.data, "one", 3) == 0 && memcmp(g2.evidence.data, "two", 3) == 0;
    probe_check(&r, "F7_two_logs_independent", ok, "counts=%u/%u ev=%.*s/%.*s",
                n1, n2, (int)g1.evidence.len, (const char *)g1.evidence.data,
                (int)g2.evidence.len, (const char *)g2.evidence.data);
  }

  /* F8: monotonic ids + order + lookup error classes */
  {
    lv_fault_log *log = NULL;
    lv_fault_log_config cfg = {8u, 0u};
    _Alignas(64) static unsigned char ostore[1 << 18];
    lv_arena *oa = NULL;
    lv_err r1 = lvmps_arena_create(ostore, sizeof(ostore), &oa);
    lv_err lc = r1 == LV_OK ? lvmps_fault_log_create(oa, &cfg, &log) : r1;
    uint64_t last_id = 0;
    int ok = lc == LV_OK;
    for (int i = 0; i < 5 && ok; ++i) {
      char ev[16];
      snprintf(ev, sizeof(ev), "ord-%d", i);
      lv_fault_record in;
      lv_diag diag;
      base_record(&in, ev, LV_FAULT_PHASE_BLOCKED, 0u);
      lv_err er = lvmps_fault_emit(log, &in, &diag);
      if (er != LV_OK || in.fault_id <= last_id) ok = 0;
      last_id = in.fault_id;
      lv_fault_record got;
      memset(&got, 0, sizeof(got));
      if (lvmps_fault_get(log, (uint32_t)i, &got) != LV_OK ||
          got.fault_id != in.fault_id || got.evidence.len != strlen(ev) ||
          memcmp(got.evidence.data, ev, got.evidence.len) != 0) ok = 0;
    }
    lv_fault_record probe_out;
    memset(&probe_out, 0, sizeof(probe_out));
    lv_err oor = lvmps_fault_get(log, 9u, &probe_out);
    lv_err missing = lvmps_fault_find(log, last_id + 100u, &probe_out);
    lv_err null_get = lvmps_fault_get(NULL, 0u, &probe_out);
    lv_err null_find = lvmps_fault_find(log, last_id, NULL);
    int ok2 = oor == LV_E_OUT_OF_SCOPE && missing == LV_E_STALE_HANDLE &&
              null_get == LV_E_INTERNAL && null_find == LV_E_INTERNAL;
    probe_check(&r, "F8_order_and_lookup_errors", ok && ok2,
                "order_ids_ok=%d last_id=%llu get_oob=%s find_missing=%s null=%s/%s",
                ok, (unsigned long long)last_id, lvmps_err_name(oor),
                lvmps_err_name(missing), lvmps_err_name(null_get), lvmps_err_name(null_find));
  }

  return probe_run_finish(&r);
}
