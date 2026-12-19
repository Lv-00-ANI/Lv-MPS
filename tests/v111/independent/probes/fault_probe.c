#include "probe_common.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void fill_rec(probe_fault_record *r, const char *kind, const char *phase,
                     const char *ev, uint32_t mode, uint32_t effective,
                     uint32_t disposed) {
  memset(r, 0, sizeof(*r));
  r->mode = mode;
  r->effective = effective;
  r->disposed = disposed;
  snprintf(r->kind, sizeof(r->kind), "%s", kind);
  snprintf(r->phase, sizeof(r->phase), "%s", phase);
  snprintf(r->evidence, sizeof(r->evidence), "%s", ev);
}

static int rec_eq(const probe_fault_record *a, const probe_fault_record *b) {
  return a->id == b->id && a->mode == b->mode && a->effective == b->effective &&
         a->disposed == b->disposed && strcmp(a->kind, b->kind) == 0 &&
         strcmp(a->phase, b->phase) == 0 && strcmp(a->evidence, b->evidence) == 0;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P04", argc, argv);
  const probe_api *api = probe_api_get();
  const probe_fault_api *F = &api->fault;
  const int real_backend = strstr(r.backend, "real") != NULL;

  /* F1: emit and read back fields */
  {
    probe_fault_store *fs = NULL;
    probe_rc crc = F->fault_create(NULL, 4, &fs);
    probe_fault_record in, out;
    fill_rec(&in, "denied", "pre-effect", "ev-1", PROBE_MODE_RESTRICTED, 0, 1);
    uint64_t id = 0;
    probe_rc erc = F->fault_emit(fs, &in, &id);
    memset(&out, 0, sizeof(out));
    probe_rc grc = F->fault_get(fs, 0, &out);
    int ok = crc == PROBE_OK && erc == PROBE_OK && id != 0 && F->fault_count(fs) == 1 &&
             grc == PROBE_OK && out.id == id && out.mode == in.mode &&
             out.effective == in.effective && out.disposed == in.disposed &&
             strcmp(out.kind, in.kind) == 0 && strcmp(out.phase, in.phase) == 0 &&
             strcmp(out.evidence, in.evidence) == 0;
    probe_check(&r, "F1_emit_read_fields", ok,
                "emit=%s id=%llu get=%s count=%zu kind=%s phase=%s",
                probe_rc_str(erc), (unsigned long long)id, probe_rc_str(grc),
                F->fault_count(fs), out.kind, out.phase);
    F->fault_destroy(fs);
  }

  /* F2/F3: full => reject, records untouched, no overwrite/truncation */
  {
    probe_fault_store *fs = NULL;
    probe_rc crc = F->fault_create(NULL, 2, &fs);
    probe_fault_record in, snap[2], out[2], third;
    for (int i = 0; i < 2; ++i) {
      char ev[32];
      snprintf(ev, sizeof(ev), "seed-%d", i);
      fill_rec(&in, "denied", "pre-effect", ev, PROBE_MODE_RESTRICTED, 0, 0);
      F->fault_emit(fs, &in, NULL);
    }
    for (int i = 0; i < 2; ++i) F->fault_get(fs, (size_t)i, &snap[i]);
    fill_rec(&third, "unjudged", "pre-effect", "overflow", PROBE_MODE_RESTRICTED, 0, 0);
    uint64_t id3 = 0;
    probe_rc full = F->fault_emit(fs, &third, &id3);
    size_t cnt = F->fault_count(fs);
    for (int i = 0; i < 2; ++i) F->fault_get(fs, (size_t)i, &out[i]);
    int unchanged = rec_eq(&snap[0], &out[0]) && rec_eq(&snap[1], &out[1]);
    int ok = crc == PROBE_OK && full == PROBE_EFULL && id3 == 0 && cnt == 2 && unchanged;
    probe_check(&r, "F2_full_reject_no_overwrite", ok,
                "emit_full=%s id=%llu count=%zu unchanged=%d",
                probe_rc_str(full), (unsigned long long)id3, cnt, unchanged);
    /* F3: repeated emits never shrink/alter */
    probe_rc r2 = F->fault_emit(fs, &third, NULL);
    probe_rc r3 = F->fault_emit(fs, &third, NULL);
    size_t cnt2 = F->fault_count(fs);
    for (int i = 0; i < 2; ++i) F->fault_get(fs, (size_t)i, &out[i]);
    int unchanged2 = rec_eq(&snap[0], &out[0]) && rec_eq(&snap[1], &out[1]);
    probe_check(&r, "F3_cannot_delete_or_suppress", r2 == PROBE_EFULL && r3 == PROBE_EFULL &&
                cnt2 == 2 && unchanged2,
                "retry=%s/%s count=%zu unchanged=%d", probe_rc_str(r2),
                probe_rc_str(r3), cnt2, unchanged2);
    F->fault_destroy(fs);
  }

  /* F5: persistence: flush/close/reopen; append preserves prefix and order.
   * M0 public fault log is an in-memory arena log; durable persistence is M6a
   * (O4 public-contract note), so this abstract-port case is model-only. */
  if (!real_backend) {
    char path[128];
    snprintf(path, sizeof(path), "/tmp/lvmps-m0v-fault-%ld.bin", (long)getpid());
    remove(path);
    probe_fault_store *fs = NULL, *fs2 = NULL, *fs3 = NULL;
    probe_fault_record in, orig[3], back[4];
    probe_rc crc = F->fault_create(path, 4, &fs);
    for (int i = 0; i < 3; ++i) {
      char ev[32];
      snprintf(ev, sizeof(ev), "persist-%d", i);
      fill_rec(&in, i == 1 ? "unjudged" : "denied", "pre-effect", ev,
               PROBE_MODE_RESTRICTED, 0, (uint32_t)(i % 2));
      F->fault_emit(fs, &in, NULL);
      F->fault_get(fs, (size_t)i, &orig[i]);
    }
    probe_rc fl = F->fault_flush(fs);
    F->fault_destroy(fs);
    probe_rc rp = F->fault_reopen(path, &fs2);
    size_t c2 = fs2 ? F->fault_count(fs2) : 0;
    int same = (c2 == 3);
    for (int i = 0; i < 3 && same; ++i) {
      F->fault_get(fs2, (size_t)i, &back[i]);
      if (!rec_eq(&orig[i], &back[i])) same = 0;
    }
    /* append after reopen */
    fill_rec(&in, "quota", "pre-effect", "post-reopen", PROBE_MODE_UNRESTRICTED, 0, 0);
    probe_rc ap = fs2 ? F->fault_emit(fs2, &in, NULL) : PROBE_EIO;
    probe_rc fl2 = fs2 ? F->fault_flush(fs2) : PROBE_EIO;
    if (fs2) F->fault_destroy(fs2);
    probe_rc rp2 = F->fault_reopen(path, &fs3);
    size_t c3 = fs3 ? F->fault_count(fs3) : 0;
    int prefix = (c3 == 4);
    for (int i = 0; i < 3 && prefix; ++i) {
      F->fault_get(fs3, (size_t)i, &back[i]);
      if (!rec_eq(&orig[i], &back[i])) prefix = 0;
    }
    int order = prefix;
    if (fs3 && c3 == 4) {
      probe_fault_record last;
      F->fault_get(fs3, 3, &last);
      if (last.id <= orig[2].id || strcmp(last.kind, "quota") != 0 ||
          strcmp(last.evidence, "post-reopen") != 0) order = 0;
    }
    int ok = crc == PROBE_OK && fl == PROBE_OK && rp == PROBE_OK && c2 == 3 && same &&
             ap == PROBE_OK && fl2 == PROBE_OK && rp2 == PROBE_OK && c3 == 4 &&
             prefix && order;
    probe_check(&r, "F5_persistence_reopen_append", ok,
                "flush=%s reopen=%s count=%zu same=%d append=%s reopen2=%s count=%zu prefix=%d order=%d",
                probe_rc_str(fl), probe_rc_str(rp), c2, same, probe_rc_str(ap),
                probe_rc_str(rp2), c3, prefix, order);
    if (fs3) F->fault_destroy(fs3);
    remove(path);
  }

  /* F6: zero/small capacity and empty flush */
  {
    probe_fault_store *fs = NULL, *fs1 = NULL;
    probe_fault_record in;
    fill_rec(&in, "denied", "pre-effect", "cap0", PROBE_MODE_RESTRICTED, 0, 0);
    probe_rc c0 = F->fault_create(NULL, 0, &fs);
    probe_rc e0 = c0 == PROBE_OK ? F->fault_emit(fs, &in, NULL) : PROBE_EFULL;
    probe_rc fl0 = c0 == PROBE_OK ? F->fault_flush(fs) : PROBE_OK;
    /* Model: create succeeds with capacity 0 and all emits fail. Real public
     * contract: cfg.capacity >= 1, so create fails with EINVAL. */
    int ok = real_backend ? (c0 == PROBE_EINVAL && fs == NULL)
                          : (c0 == PROBE_OK && e0 == PROBE_EFULL && F->fault_count(fs) == 0 &&
                             F->fault_capacity(fs) == 0 && fl0 == PROBE_OK);
    probe_rc c1 = F->fault_create(NULL, 1, &fs1);
    probe_rc e1 = F->fault_emit(fs1, &in, NULL);
    probe_rc e2 = F->fault_emit(fs1, &in, NULL);
    ok = ok && c1 == PROBE_OK && e1 == PROBE_OK && e2 == PROBE_EFULL &&
         F->fault_count(fs1) == 1;
    probe_check(&r, "F6_zero_small_capacity", ok,
                "cap0 create=%s emit=%s flush=%s cap=%zu; cap1 emit1=%s emit2=%s count=%zu",
                probe_rc_str(c0), probe_rc_str(e0), probe_rc_str(fl0),
                fs ? F->fault_capacity(fs) : 0, probe_rc_str(e1), probe_rc_str(e2),
                F->fault_count(fs1));
    F->fault_destroy(fs);
    F->fault_destroy(fs1);
  }

  /* F7: invalid inputs and bounded text */
  {
    probe_fault_store *fs = NULL;
    probe_fault_record in, out;
    probe_rc crc = F->fault_create(NULL, 2, &fs);
    probe_rc null_fs = F->fault_emit(NULL, &in, NULL);
    probe_rc null_rec = F->fault_emit(fs, NULL, NULL);
    memset(&in, 0, sizeof(in));
    in.mode = PROBE_MODE_RESTRICTED;
    snprintf(in.kind, sizeof(in.kind), "denied");
    snprintf(in.phase, sizeof(in.phase), "pre-effect");
    memset(in.evidence, 'x', sizeof(in.evidence) - 1);
    in.evidence[sizeof(in.evidence) - 1] = '\0';
    probe_rc erc = F->fault_emit(fs, &in, NULL);
    memset(&out, 0, sizeof(out));
    probe_rc grc = F->fault_get(fs, 0, &out);
    probe_rc oor = F->fault_get(fs, 9, &out);
    int bounded = grc == PROBE_OK && out.evidence[PROBE_TEXT_MAX - 1] == '\0' &&
                  strlen(out.evidence) <= PROBE_TEXT_MAX - 1;
    int ok = crc == PROBE_OK && null_fs == PROBE_EINVAL && null_rec == PROBE_EINVAL &&
             erc == PROBE_OK && bounded && oor == PROBE_ENOTFOUND;
    probe_check(&r, "F7_invalid_inputs_bounded", ok,
                "null_fs=%s null_rec=%s emit=%s get=%s bounded=%d oor=%s",
                probe_rc_str(null_fs), probe_rc_str(null_rec), probe_rc_str(erc),
                probe_rc_str(grc), bounded, probe_rc_str(oor));
    F->fault_destroy(fs);
  }

  /* F8: independent instances */
  {
    probe_fault_store *a = NULL, *b = NULL;
    probe_fault_record in;
    fill_rec(&in, "denied", "pre-effect", "iso", PROBE_MODE_RESTRICTED, 0, 0);
    probe_rc ca = F->fault_create(NULL, 4, &a);
    probe_rc cb = F->fault_create(NULL, 4, &b);
    F->fault_emit(a, &in, NULL);
    F->fault_emit(a, &in, NULL);
    F->fault_emit(b, &in, NULL);
    int ok = ca == PROBE_OK && cb == PROBE_OK && F->fault_count(a) == 2 &&
             F->fault_count(b) == 1;
    probe_check(&r, "F8_multi_instance_isolation", ok, "count_a=%zu count_b=%zu",
                F->fault_count(a), F->fault_count(b));
    F->fault_destroy(a);
    F->fault_destroy(b);
  }

  /* F9: append order / monotonic ids */
  {
    probe_fault_store *fs = NULL;
    probe_fault_record in, rec;
    probe_rc crc = F->fault_create(NULL, 8, &fs);
    uint64_t last_id = 0;
    int ok = crc == PROBE_OK;
    for (int i = 0; i < 5 && ok; ++i) {
      char ev[32];
      snprintf(ev, sizeof(ev), "order-%d", i);
      fill_rec(&in, "denied", "pre-effect", ev, PROBE_MODE_RESTRICTED, 0, 0);
      uint64_t id = 0;
      if (F->fault_emit(fs, &in, &id) != PROBE_OK || id <= last_id) ok = 0;
      last_id = id;
      F->fault_get(fs, (size_t)i, &rec);
      if (strcmp(rec.evidence, ev) != 0) ok = 0;
    }
    probe_check(&r, "F9_append_order", ok, "count=%zu last_id=%llu",
                F->fault_count(fs), (unsigned long long)last_id);
    F->fault_destroy(fs);
  }

  return probe_run_finish(&r);
}