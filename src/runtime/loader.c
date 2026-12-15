#include "runtime/loader.h"
#include <dlfcn.h>
#include <string.h>
static bool named(const char *s) { return *s && memchr(s, 0, LV_NAME_MAX); }
bool lv_definition_valid(const lv_definition *d) {
  if (!d || !named(d->id) || !d->major || !d->codec || !d->semantics ||
      !d->count || d->count > LV_OP_MAX)
    return false;
  for (unsigned i = 0; i < d->count; i++) {
    const lv_method *m = &d->methods[i];
    if (!named(m->name) || !named(m->target) || m->max_in > LV_VALUE_MAX ||
        m->max_out > LV_VALUE_MAX)
      return false;
    for (unsigned j = 0; j < i; j++)
      if (!strcmp(m->name, d->methods[j].name))
        return false;
  }
  return true;
}
bool lv_definition_equal(const lv_definition *a, const lv_definition *b) {
  if (!lv_definition_valid(a) || !lv_definition_valid(b) ||
      strcmp(a->id, b->id) || a->major != b->major || a->minor != b->minor ||
      a->codec != b->codec || a->semantics != b->semantics ||
      a->count != b->count)
    return false;
  for (unsigned i = 0; i < a->count; i++) {
    const lv_method *x = &a->methods[i], *y = &b->methods[i];
    if (strcmp(x->name, y->name) || strcmp(x->target, y->target) ||
        x->mutates != y->mutates || x->max_in != y->max_in ||
        x->max_out != y->max_out)
      return false;
  }
  return true;
}
lv_err lv_load(const lv_definition *d, const lv_source *s, lv_loaded *out) {
  *out = (lv_loaded){0};
  if (!s)
    return E_INTERNAL;
  if (s->language != LV_STATIC && (!s->path || s->path[0] != '/'))
    return E_OUT_OF_SCOPE;
  if (s->language == LV_PYTHON)
    return lv_python_load(d, s->path, out);
  if (s->language == LV_NATIVE) {
    out->library = dlopen(s->path, RTLD_NOW | RTLD_LOCAL);
    if (!out->library)
      return E_NOT_READY;
    out->ops = dlsym(out->library, "lv_mps_value_v2");
  } else if (s->language == LV_STATIC)
    out->ops = s->linked;
  else
    return E_TYPE_MISMATCH;
  const lv_value_plugin *p = out->ops;
  if (!p || p->abi != LV_VALUE_ABI || !p->init || !p->fini || !p->apply ||
      !p->accept || !lv_definition_equal(d, p->definition))
    return E_TYPE_MISMATCH;
  lv_err e = p->init(&out->object);
  out->opened = e == LV_OK || out->object != NULL;
  return e;
}
lv_err lv_unload(lv_loaded *m) {
  if (m->opened) {
    lv_err e = m->ops->fini(m->object);
    if (e != LV_OK)
      return e;
    m->opened = false;
    m->object = NULL;
  }
  if (m->library && dlclose(m->library))
    return E_INTERNAL;
  *m = (lv_loaded){0};
  return LV_OK;
}
