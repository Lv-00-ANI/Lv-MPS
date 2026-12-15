#ifndef LV_LOADER_H
#define LV_LOADER_H
#include "runtime/runtime.h"
typedef struct {
  void *library, *object;
  const lv_value_plugin *ops;
  bool opened;
} lv_loaded;
bool lv_definition_valid(const lv_definition *d);
bool lv_definition_equal(const lv_definition *a, const lv_definition *b);
lv_err lv_load(const lv_definition *d, const lv_source *s, lv_loaded *out);
lv_err lv_unload(lv_loaded *module);
lv_err lv_python_load(const lv_definition *d, const char *path, lv_loaded *out);
/* Control projection into one local authority, never called by business code.
 */
void lv_cell_policy(lv_cell *cell, uint64_t mask);
lv_err lv_cell_release_service(lv_cell **cell);
lv_err lv_cell_switch_service(lv_cell *c, uint64_t gen, const lv_source *src,
                              uint64_t mask, bool commit);
#endif
