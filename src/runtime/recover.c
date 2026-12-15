#include "runtime/recover.h"
#include <string.h>
/* Scratch includes the bounded layer decoder and canonical verification copy.
 */
static lv_err reconstruct(lv_store *store, const lv_store_instance *pin,
                          lv_start_mode mode, lv_start_report *report,
                          lv_arena *a, lv_cs **out) {
  lv_store_instance inst;
  lv_err e = lv_store_instance_get(store, pin->id, &inst);
  if (e != LV_OK)
    return e;
  if (inst.type_id != pin->type_id || inst.type_version != pin->type_version ||
      memcmp(inst.snapshot_hash, pin->snapshot_hash, sizeof inst.snapshot_hash))
    return E_TYPE_MISMATCH;
  lv_store_registry *r = lv_store_registry_create(a, 1);
  if (!r)
    return E_ARENA_FULL;
  e = lv_store_registry_add(r, &inst);
  if (e != LV_OK)
    return e;
  /* Distinguish missing authoritative material from missing cache. */
  e = lv_store_constraints(store, a, inst.snapshot_hash, out);
  if (e != LV_OK)
    return e;
  e = lv_store_cache_verify(store, a, r, inst.id, &report->diff);
  if (e == E_STALE_HANDLE && mode == LV_COLD_START) {
    e = lv_store_cache_build(store, a, r, inst.id);
    if (e != LV_OK)
      return e;
    e = lv_store_cache_verify(store, a, r, inst.id, &report->diff);
    report->rebuilt = e == LV_OK;
  }
  return e;
}
lv_err lv_protocols_restore(lv_protocols *s, lv_control t, uint64_t key,
                            uint64_t artifact, lv_store *store,
                            const lv_store_instance *pin,
                            const lv_cell_spec *fresh, lv_start_mode mode,
                            lv_start_report *rep, lv_cell **out) {
  if (!out || !rep)
    return E_INTERNAL;
  *out = NULL;
  *rep = (lv_start_report){.diff.first_diff = SIZE_MAX};
  if (!s || !store || !pin || !fresh || !fresh->definition ||
      !memchr(pin->id, 0, sizeof pin->id) || !pin->id[0] || fresh->ceiling ||
      fresh->realm != t.realm || fresh->definition->semantics != pin->type_id ||
      fresh->definition->major != pin->type_version ||
      (mode != LV_VERIFY_MIGRATION && mode != LV_COLD_START))
    return E_TYPE_MISMATCH;
  lv_err check = lv_protocols_authority(s, t);
  if (check != LV_OK)
    return check;
  lv_arena *a = lv_arena_create(8u << 20);
  if (!a)
    return E_ARENA_FULL;
  lv_cs *rules = NULL;
  lv_err e = reconstruct(store, pin, mode, rep, a, &rules);
  if (e == LV_OK) {
    lv_cell_spec spec = *fresh;
    spec.ceiling = rules;
    e = lv_protocols_attach(s, t, key, artifact, &spec, out);
  }
  lv_arena_destroy(a);
  return e;
}
