#include "runtime/outbox_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
/* Versioned little-endian records. The receipt repeats the entire intent;
 * validation compares canonical bytes instead of trusting a hash match. */
#define WIRE_MAX (LV_VALUE_MAX + 160)
static void number(uint8_t *wire, size_t *n, uint64_t x) {
  for (unsigned i = 0; i < 8; i++)
    wire[(*n)++] = (uint8_t)(x >> (8 * i));
}
static uint64_t value(const uint8_t *wire, size_t *n) {
  uint64_t x = 0;
  for (unsigned i = 0; i < 8; i++)
    x |= (uint64_t)wire[(*n)++] << (8 * i);
  return x;
}
static uint64_t digest(const uint8_t *p, size_t n) {
  uint64_t h = UINT64_C(14695981039346656037);
  while (n--) {
    h ^= *p++;
    h *= UINT64_C(1099511628211);
  }
  return h;
}
static size_t encode(uint8_t *wire, const lv_delivery *r) {
  const uint64_t fields[] = {1,
                             r->operation,
                             r->generation,
                             r->owner,
                             r->destination,
                             r->disposition,
                             r->task.realm,
                             r->task.instance,
                             r->task.group,
                             r->task.subject,
                             r->task.revision,
                             r->task.task,
                             r->method,
                             r->impact,
                             r->resolution,
                             r->evidence,
                             r->payload.len};
  size_t n = 0;
  for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; i++)
    number(wire, &n, fields[i]);
  memcpy(wire + n, r->payload.bytes, r->payload.len);
  n += r->payload.len;
  uint64_t h = digest(wire, n);
  number(wire, &n, h);
  return n;
}
static lv_err decode(const uint8_t *wire, size_t n, lv_delivery *r) {
  if (n < 18 * 8)
    return E_INTERNAL;
  size_t off = 0;
  uint64_t f[17];
  for (unsigned i = 0; i < 17; i++)
    f[i] = value(wire, &off);
  if (f[0] != 1 || !f[1] || !f[2] || !f[3] || !f[4] || !f[5] ||
      f[12] >= LV_OP_MAX || !f[13] || f[13] > UINT32_MAX ||
      f[14] >= RES__COUNT || f[16] > LV_VALUE_MAX || n != off + f[16] + 8)
    return E_INTERNAL;
  *r = (lv_delivery){.operation = f[1],
                     .generation = f[2],
                     .owner = f[3],
                     .destination = f[4],
                     .disposition = f[5],
                     .task = {f[6], f[7], f[8], f[9], f[10], f[11]},
                     .method = f[12],
                     .impact = f[13],
                     .resolution = f[14],
                     .evidence = f[15],
                     .payload.len = f[16]};
  memcpy(r->payload.bytes, wire + off, r->payload.len);
  off += r->payload.len;
  return digest(wire, n - 8) == value(wire, &off) ? LV_OK : E_INTERNAL;
}
static void name(char path[64], uint64_t id, const char *kind) {
  snprintf(path, 64, "outbox/%s/%016" PRIx64, kind, id);
}
static lv_err save(lv_store_fs_io *fs, const lv_delivery *r, const char *kind,
                   bool once) {
  uint8_t wire[WIRE_MAX];
  size_t n = encode(wire, r);
  char path[64];
  name(path, r->operation, kind);
  if (once)
    return lv_store_io_fs_claim(fs, path, wire, n);
  return lv_store_io_fs_face(fs)->write(fs, path, wire, n);
}
static lv_err load(lv_store_fs_io *fs, uint64_t id, const char *kind,
                   lv_delivery *r) {
  uint8_t wire[WIRE_MAX];
  char path[64];
  size_t n;
  name(path, id, kind);
  lv_err e = lv_store_io_fs_face(fs)->read(fs, path, wire, sizeof wire, &n);
  if (e != LV_OK)
    return e;
  if (decode(wire, n, r) != LV_OK || r->operation != id)
    return E_INTERNAL;
  return LV_OK;
}
lv_err lv_route_check(const lv_route *v) {
  if (!v || !v->store || !v->owner || !v->destination || !v->disposition ||
      !v->send || !v->compensate || !v->impact)
    return E_OUT_OF_SCOPE;
  lv_effect effect = {EFF_PLUGIN_CALL, false, false, BOUNDARY_OUT,
                      v->impact,       false, true};
  return lv_effect_validate(&effect);
}
static bool matches(const lv_route *v, const lv_delivery *r) {
  return v->owner == r->owner && v->destination == r->destination &&
         v->impact == r->impact && v->disposition == r->disposition;
}
lv_err lv_delivery_read(lv_store_fs_io *fs, uint64_t id, lv_delivery *out) {
  if (!fs || !id || !out)
    return E_TYPE_MISMATCH;
  lv_delivery intent, receipt;
  lv_err e = load(fs, id, "intent", &intent);
  if (e != LV_OK)
    return e;
  if (intent.resolution != RES_UNKNOWN || intent.evidence)
    return E_INTERNAL;
  e = load(fs, id, "receipt", &receipt);
  if (e == E_STALE_HANDLE) {
    *out = intent;
    return LV_OK;
  }
  if (e != LV_OK || !receipt.evidence || receipt.resolution == RES_UNKNOWN)
    return E_INTERNAL;
  intent.resolution = receipt.resolution;
  intent.evidence = receipt.evidence;
  uint8_t a[WIRE_MAX], b[WIRE_MAX];
  size_t n = encode(a, &intent);
  if (encode(b, &receipt) != n || memcmp(a, b, n))
    return E_INTERNAL;
  *out = receipt;
  return LV_OK;
}
lv_err lv_delivery_claim(const lv_route *v, const lv_delivery *r) {
  lv_err e = save(v->store, r, "intent", true);
  if (e == LV_OK)
    return LV_OK;
  lv_delivery old;
  if (lv_delivery_read(v->store, r->operation, &old) != LV_OK)
    return e;
  old.evidence = 0;
  old.resolution = RES_UNKNOWN;
  uint8_t a[WIRE_MAX], b[WIRE_MAX];
  size_t n = encode(a, r);
  return encode(b, &old) == n && !memcmp(a, b, n) ? E_NOT_READY
                                                  : E_TYPE_MISMATCH;
}
lv_err lv_delivery_resolve(const lv_route *v, uint64_t id, lv_resolution result,
                           uint64_t evidence) {
  if (lv_route_check(v) != LV_OK || !evidence ||
      (result != RES_COMMITTED && result != RES_ROLLED_BACK))
    return E_TYPE_MISMATCH;
  lv_delivery r;
  lv_err e = lv_delivery_read(v->store, id, &r);
  if (e != LV_OK)
    return e;
  if (!matches(v, &r))
    return E_OWNER_MISMATCH;
  if (r.resolution != RES_UNKNOWN &&
      (result != r.resolution || r.evidence != evidence))
    return E_TYPE_MISMATCH;
  r.resolution = result;
  r.evidence = evidence;
  return save(v->store, &r, "receipt", false);
}
lv_err lv_delivery_compensate(const lv_route *v, uint64_t id) {
  if (lv_route_check(v) != LV_OK)
    return E_OUT_OF_SCOPE;
  lv_delivery r;
  lv_err e = lv_delivery_read(v->store, id, &r);
  if (e != LV_OK)
    return e;
  if (!matches(v, &r))
    return E_OWNER_MISMATCH;
  if (r.resolution != RES_UNKNOWN)
    return E_NOT_READY;
  if (save(v->store, &r, "compensation", true) != LV_OK)
    return E_NOT_READY;
  uint64_t evidence = v->compensate(&r, v->ctx);
  return evidence ? lv_delivery_resolve(v, id, RES_ROLLED_BACK, evidence)
                  : E_UNJUDGED;
}
typedef struct {
  lv_store_fs_io *fs;
  lv_pending_fn visit;
  void *ctx;
} scan;
static lv_err inspect(void *arg, const char *path, size_t len) {
  scan *s = arg;
  uint64_t id;
  char canonical[64];
  if (sscanf(path, "outbox/intent/%16" SCNx64, &id) != 1)
    return E_INTERNAL;
  name(canonical, id, "intent");
  if (strcmp(canonical, path))
    return E_INTERNAL;
  lv_delivery r;
  lv_err e = lv_delivery_read(s->fs, id, &r);
  if (e != LV_OK)
    return e;
  return r.resolution == RES_UNKNOWN ? s->visit(&r, s->ctx) : LV_OK;
}
lv_err lv_delivery_pending(lv_store_fs_io *fs, lv_pending_fn visit, void *ctx) {
  if (!fs || !visit)
    return E_INTERNAL;
  scan s = {fs, visit, ctx};
  return lv_store_io_fs_face(fs)->list(fs, "outbox/intent/", inspect, &s);
}
