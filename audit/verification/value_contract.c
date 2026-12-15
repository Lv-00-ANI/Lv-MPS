/* External consumer probe. No loader internals or runtime test hooks. */
#include "runtime/runtime.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s failed\n", __LINE__, #expr); return 1; } } while (0)
static const lv_definition def = {
 .id = "check.counter", .major =1, .codec =1, .semantics =27, .count =2,
 .methods = {{"peek", "counter",1,1, false}, {"add", "counter",1,1, true}}
};
static unsigned entered, opened, closed;
static lv_err start(void **ctx) { *ctx = &entered; ++opened; return LV_OK; }
static lv_err accept(void *ctx, const lv_value *state) {
 return ctx && state->len ==1 ? LV_OK : E_TYPE_MISMATCH;
}
static lv_err apply(void *ctx, uint32_t op, const lv_value *arg,
 const lv_value *state, const lv_value *dep, lv_result *out) {
 (void)dep;
 if (!ctx || arg->len !=1 || state->len !=1) return E_INTERNAL;
 ++entered;
 out->next = *state;
 /*254: propose an illegal read-only write.255: fail after staging. */
 if (op ==1 || arg->bytes[0] ==254) out->next.bytes[0] += arg->bytes[0];
 out->output = out->next;
 return arg->bytes[0] ==255 ? E_INTERNAL : LV_OK;
}
static lv_err finish(void *ctx) { if (!ctx) return E_INTERNAL; ++closed; return LV_OK; }
static const lv_value_plugin plugin = {LV_VALUE_ABI, &def, start, accept, apply, finish};
static const lv_source source = {.language = LV_STATIC, .linked = &plugin};

static int unchanged(lv_cell *cell, uint64_t task, uint8_t expected, uint64_t used) {
 lv_cell_view view;
 lv_task_view task_view;
 return lv_cell_status(cell, &view) == LV_OK && view.used == used && !view.inflight &&
 lv_cell_task(cell, task, &task_view) == LV_OK && task_view.value.len ==1 &&
 task_view.value.bytes[0] == expected;
}
int main(void) {
 lv_arena *arena = lv_arena_create(65536);
 CHECK(arena);
 lv_cs *rw = lv_cs_create(arena,2), *ro = lv_cs_create(arena,2);
 CHECK(rw && ro);
 CHECK(lv_cs_set(rw,"counter",3,"plugin")==LV_OK);
 CHECK(lv_cs_set(ro,"counter",1,"task")==LV_OK);
 const lv_cell_spec spec = {7,8,9,12,&def,rw,source,2,2};
 lv_cell *c = NULL;
 CHECK(lv_cell_create(&spec,&c)==LV_OK && c);
 struct timespec now;
 CHECK(clock_gettime(CLOCK_MONOTONIC,&now)==0);
 lv_grant g = {7,8,9,1,42,1,6,((uint64_t)now.tv_sec+60)*1000000000u,rw};
 CHECK(lv_cell_bind(c,&g,0)==LV_OK);
 lv_grant k=g; k.group=2; k.rights=ro;
 CHECK(lv_cell_bind(c,&k,0)==LV_OK);
 lv_task_ref j={7,8,1,42,1,1}, rd={7,8,2,42,1,2};
 lv_plan plan={.mask=3,.initial={1,{10}}};
 CHECK(lv_cell_spawn(c,&j,&plan)==LV_OK);
 plan.mask=1; plan.initial.bytes[0]=77;
 CHECK(lv_cell_spawn(c,&rd,&plan)==LV_OK);
 lv_value input={1,{3}}, out={1,{111}};
 CHECK(lv_cell_invoke(c,&rd,1,1,&input,&out)==E_OUT_OF_SCOPE);
 CHECK(!entered && unchanged(c,2,77,0) && out.bytes[0]==111);
 CHECK(lv_cell_invoke(c,&j,1,1,&input,&out)==LV_OK);
 CHECK(entered==1 && out.bytes[0]==13 && unchanged(c,1,13,1));
 input.bytes[0]=254;
 CHECK(lv_cell_invoke(c,&rd,1,0,&input,&out)==E_TYPE_MISMATCH);
 CHECK(entered==2 && unchanged(c,2,77,1) && out.bytes[0]==13);
 input.bytes[0]=255;
 CHECK(lv_cell_invoke(c,&j,1,1,&input,&out)==E_INTERNAL);
 CHECK(entered==3 && unchanged(c,1,13,1) && out.bytes[0]==13);
 input.bytes[0]=1;
 CHECK(lv_cell_prepare(c,1,&source)==LV_OK);
 CHECK(lv_cell_invoke(c,&j,1,1,&input,&out)!=LV_OK && entered==3);
 CHECK(lv_cell_fence(c,1)==LV_OK);
 g.revision=2;g.rights=ro;
 CHECK(lv_cell_bind(c,&g,1)==LV_OK);
 CHECK(lv_cell_decide(c,2,false)==LV_OK);
 CHECK(lv_cell_retire(c)==LV_OK);
 CHECK(lv_cell_invoke(c,&j,3,1,&input,&out)!=LV_OK);
 j.revision=2;
 CHECK(lv_cell_invoke(c,&j,1,0,&input,&out)==E_STALE_HANDLE);
 CHECK(lv_cell_invoke(c,&j,3,1,&input,&out)==E_OUT_OF_SCOPE);
 CHECK(entered==3 && unchanged(c,1,13,1));
 CHECK(lv_cell_invoke(c,&rd,3,0,&input,&out)==LV_OK && out.bytes[0]==77);
 CHECK(lv_cell_stop(c,&rd)==LV_OK && lv_cell_stop(c,&j)==LV_OK);
 CHECK(lv_cell_close(&c)==LV_OK && !c && opened==2 && closed==2);
 lv_arena_destroy(arena);
 puts("PASS: independent consumer: authority, isolation, rejection, rollback");
 return 0;
}
