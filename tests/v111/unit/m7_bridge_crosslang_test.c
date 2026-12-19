/* M7 unit: C<->Python business replacement (bridge-level handover helper).
 *
 * Real C user plugin (examples/v111/python/c_business.c via dlopen, public
 * user plugin ABI) and real Python plugin (py_business.py via the bridge).
 * Covers: C-only and Python-only baselines produce identical business outputs;
 * C->Python commit, Python->C commit, state transfer via versioned bytes;
 * abort/exception before commit restores the old baseline (old service still
 * works); a failed old-abort is not reported as rollback; retire failure after
 * commit retains responsibility (committed=1, retire_pending=1) and is not
 * rolled back.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/plugin.h>

#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_service.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_checks = 0;
static int g_fail = 0;

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

static const char *example_dir(void)
{
    const char *d = getenv("LVMPS_M7_EXAMPLE_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "examples/v111/python";
}

static const char *build_dir(void)
{
    const char *d = getenv("LVMPS_V111_BUILD_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "/var/tmp/lv-mps-m7/v111";
}

static char g_knobs[256];
static char g_knob_names[16][64];
static char g_knob_vals[16][128];
static int g_knob_n = 0;

static void knob_write(void)
{
    FILE *f = fopen(g_knobs, "w");
    int i;

    if (f == NULL) {
        return;
    }
    for (i = 0; i < g_knob_n; ++i) {
        (void)fprintf(f, "%s=%s\n", g_knob_names[i], g_knob_vals[i]);
    }
    (void)fclose(f);
}

static void knob_set(const char *name, const char *value)
{
    int i;

    for (i = 0; i < g_knob_n; ++i) {
        if (strcmp(g_knob_names[i], name) == 0) {
            (void)snprintf(g_knob_vals[i], sizeof(g_knob_vals[i]), "%s", value);
            knob_write();
            return;
        }
    }
    if (g_knob_n < 16) {
        (void)snprintf(g_knob_names[g_knob_n], sizeof(g_knob_names[0]), "%s",
                       name);
        (void)snprintf(g_knob_vals[g_knob_n], sizeof(g_knob_vals[0]), "%s",
                       value);
        g_knob_n += 1;
        knob_write();
    }
}

static void knob_clear(void)
{
    g_knob_n = 0;
    knob_write();
}

/* ------------------------------------------------------------- C plugin */

typedef const lv_user_plugin_desc *(*c_entry_fn)(void);
typedef size_t (*c_export_fn)(const void *, uint8_t *);
typedef int (*c_import_fn)(void *, const uint8_t *, size_t);
typedef uint64_t (*c_counter_fn)(const void *);

typedef struct c_plugin {
    void *dl;
    const lv_user_plugin_desc *desc;
    c_export_fn export_fn;
    c_import_fn import_fn;
    c_counter_fn counter_fn;
    void *state;
    lv_cell_id cell;
} c_plugin;

static lv_err c_plugin_open(c_plugin *cp, lv_cell_id cell, int64_t initial,
                            lv_diag *diag)
{
    char path[512];
    lv_user_plugin_env env;
    lv_err err;

    memset(cp, 0, sizeof(*cp));
    (void)snprintf(path, sizeof(path), "%s/examples/c_business.so", build_dir());
    cp->dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (cp->dl == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                "m7.test", dlerror());
    }
    {
        c_entry_fn entry = (c_entry_fn)dlsym(cp->dl, "lvmps_user_plugin_v1");
        if (entry == NULL) {
            return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH, "m7.test",
                                    "C business entry symbol missing");
        }
        cp->desc = entry();
    }
    cp->export_fn = (c_export_fn)dlsym(cp->dl, "lvmps_m7_c_business_export");
    cp->import_fn = (c_import_fn)dlsym(cp->dl, "lvmps_m7_c_business_import");
    cp->counter_fn = (c_counter_fn)dlsym(cp->dl, "lvmps_m7_c_business_counter");
    if (cp->desc == NULL || cp->export_fn == NULL || cp->import_fn == NULL ||
        cp->counter_fn == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, "m7.test",
                                "C business symbols incomplete");
    }
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.cell = cell;
    env.plugin_id = cp->desc->plugin_id;
    env.plugin_id_hash = cp->desc->plugin_id_hash;
    env.plugin_version = cp->desc->version;
    err = cp->desc->init(&env, &cp->state);
    if (err != LV_OK || cp->state == NULL) {
        return bridge_fail_diag(NULL, diag, err != LV_OK ? err : LV_E_INTERNAL,
                                LV_REASON_INTERNAL, "m7.test",
                                "C business init failed");
    }
    cp->cell = cell;
    if (initial != 0) {
        uint8_t st[8];
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            st[i] = (uint8_t)(((uint64_t)initial >> (8u * i)) & 0xFFu);
        }
        (void)cp->import_fn(cp->state, st, 8u);
    }
    return LV_OK;
}

static void c_plugin_close(c_plugin *cp)
{
    if (cp->desc != NULL && cp->desc->fini != NULL && cp->state != NULL) {
        (void)cp->desc->fini(cp->state);
    }
    cp->state = NULL;
    if (cp->dl != NULL) {
        (void)dlclose(cp->dl);
        cp->dl = NULL;
    }
}

static lv_err c_plugin_call(c_plugin *cp, int64_t delta, int64_t *out_value,
                            lv_diag *diag)
{
    uint8_t arg[16];
    uint8_t out[16];
    lv_bytes_out enc;
    lv_user_call call;
    lv_user_call_result res;
    lv_err err;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    err = lvmps_bridge_value_encode_int(delta, &enc);
    if (err != LV_OK) {
        return err;
    }
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.effect_kind = 0u;
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.subject = cp->cell;
    call.args.ptr = arg;
    call.args.len = enc.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(&res, 0, sizeof(res));
    err = cp->desc->call(cp->state, &call, &res);
    if (err != LV_OK) {
        return bridge_fail_diag(NULL, diag, err, LV_REASON_INTERNAL, "m7.test",
                                "C business call failed");
    }
    if (res.outcome != (uint32_t)LV_USER_OUTCOME_PERFORMED ||
        call.out.len != 9u) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "m7.test", "C business outcome/output invalid");
    }
    err = lvmps_bridge_value_decode_int((lv_bytes_in){out, call.out.len},
                                        out_value);
    return err;
}

/* --------------------------------------------------------- C endpoint */

typedef struct c_endpoint {
    c_plugin *cp;
    int prepared;
    int drained;
    int committed;
    int retired;
    int abort_calls;
    int commit_calls;
    int retire_calls;
} c_endpoint;

static int g_c_commit_fail = 0;
static int g_c_abort_fail = 0;
static int g_c_retire_fail = 0;
static int g_c_import_fail = 0;

static lv_err c_ep_prepare(void *ctx, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    e->prepared = 1;
    if (diag != NULL) {
        (void)bridge_diag_fill(NULL, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, "m7.test", 1u, NULL);
    }
    return LV_OK;
}

static lv_err c_ep_drain(void *ctx, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    e->drained = 1;
    if (diag != NULL) {
        (void)bridge_diag_fill(NULL, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, "m7.test", 1u, NULL);
    }
    return LV_OK;
}

static lv_err c_ep_fence(void *ctx, lv_diag *diag)
{
    /* drain() already enforces quiescence for the old endpoint; a candidate
     * endpoint has no in-flight callbacks, so fence only requires that the
     * endpoint was prepared. */
    c_endpoint *e = (c_endpoint *)ctx;
    (void)diag;
    return e->prepared ? LV_OK : LV_E_NOT_READY;
}

static lv_err c_ep_export(void *ctx, lv_bytes_out *out, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    uint8_t raw[8];
    size_t n;

    n = e->cp->export_fn(e->cp->state, raw);
    if (n != 8u) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                "m7.test", "C export failed");
    }
    return lvmps_bridge_value_encode_bytes((lv_bytes_in){raw, 8u}, out);
}

static lv_err c_ep_import(void *ctx, lv_bytes_in state, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    uint8_t raw[8];
    lv_bytes_out dec;
    lv_err err;

    if (g_c_import_fail) {
        return bridge_fail_diag(NULL, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, "m7.test",
                                "C import failure injected");
    }
    memset(&dec, 0, sizeof(dec));
    dec.buf = raw;
    dec.cap = sizeof(raw);
    err = lvmps_bridge_value_decode_bytes(state, &dec);
    if (err != LV_OK || dec.len != 8u) {
        return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, "m7.test",
                                "C import state malformed");
    }
    if (!e->cp->import_fn(e->cp->state, raw, 8u)) {
        return bridge_fail_diag(NULL, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, "m7.test",
                                "C import rejected state");
    }
    return LV_OK;
}

static lv_err c_ep_commit(void *ctx, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    e->commit_calls += 1;
    if (g_c_commit_fail) {
        return bridge_fail_diag(NULL, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, "m7.test",
                                "C commit failure injected");
    }
    e->committed = 1;
    return LV_OK;
}

static lv_err c_ep_abort(void *ctx, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    e->abort_calls += 1;
    if (g_c_abort_fail) {
        return bridge_fail_diag(NULL, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, "m7.test",
                                "C abort failure injected");
    }
    e->drained = 0;
    return LV_OK;
}

static lv_err c_ep_retire(void *ctx, lv_diag *diag)
{
    c_endpoint *e = (c_endpoint *)ctx;
    e->retire_calls += 1;
    if (g_c_retire_fail) {
        return bridge_fail_diag(NULL, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, "m7.test",
                                "C retire failure injected");
    }
    e->retired = 1;
    return LV_OK;
}

static void c_ep_init(c_endpoint *e, c_plugin *cp)
{
    memset(e, 0, sizeof(*e));
    e->cp = cp;
}

static void c_ep_fill(lv_bridge_endpoint_ops *ops, c_endpoint *e)
{
    memset(ops, 0, sizeof(*ops));
    ops->struct_size = (uint32_t)sizeof(*ops);
    ops->api_version = LVMPS_BRIDGE_SERVICE_API_VERSION;
    ops->ctx = e;
    ops->prepare = c_ep_prepare;
    ops->drain = c_ep_drain;
    ops->fence = c_ep_fence;
    ops->export_state = c_ep_export;
    ops->import_state = c_ep_import;
    ops->commit = c_ep_commit;
    ops->abort = c_ep_abort;
    ops->retire = c_ep_retire;
}

/* ---------------------------------------------------------- Python side */

static lv_err load_py(lv_bridge_ops *ops, lv_bridge_python_plugin **out,
                      lv_diag *diag)
{
    lv_bridge_python_plugin_spec spec;
    char path[512];

    (void)snprintf(path, sizeof(path), "%s/py_business.py", example_dir());
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.plugin_id = "example.py.business";
    spec.plugin_version = 1u;
    spec.timeout_ms = 3000u;
    spec.cell.realm = 0x7001u;
    spec.cell.instance = 0x7002u;
    spec.cell.generation = 1u;
    return lvmps_bridge_python_plugin_load(ops, &spec, out, diag);
}

static lv_err py_call_delta(lv_bridge_python_plugin *p, int64_t delta,
                            int64_t *out_value, lv_diag *diag)
{
    uint8_t arg[16];
    uint8_t out[16];
    lv_bytes_out enc;
    lv_user_call call;
    lv_user_call_result res;
    lv_err err;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    err = lvmps_bridge_value_encode_int(delta, &enc);
    if (err != LV_OK) {
        return err;
    }
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.op.issuance_domain = 11u;
    call.op.boot_generation = 22u;
    call.op.sequence = 33u;
    call.subject.realm = 0x7001u;
    call.subject.instance = 0x7002u;
    call.subject.generation = 1u;
    call.args.ptr = arg;
    call.args.len = enc.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(&res, 0, sizeof(res));
    err = lvmps_bridge_python_plugin_call(p, &call, &res, diag);
    if (err != LV_OK || res.outcome != (uint32_t)LV_USER_OUTCOME_PERFORMED) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    return lvmps_bridge_value_decode_int((lv_bytes_in){out, call.out.len},
                                         out_value);
}

static void test_baselines_and_commit(lv_bridge_ops *ops)
{
    c_plugin c1;
    c_endpoint e1;
    lv_bridge_endpoint_ops c_ops;
    lv_bridge_endpoint_ops py_ops;
    lv_bridge_python_plugin *py = NULL;
    lv_diag diag;
    lv_err err;
    int64_t v = 0;
    lv_bridge_handover_result hr;
    lv_bridge_python_plugin_info info;
    uint8_t cstate[8];
    uint8_t pstate[64];
    lv_bytes_out pso;

    knob_clear();
    g_c_commit_fail = 0;
    g_c_abort_fail = 0;
    g_c_retire_fail = 0;
    g_c_import_fail = 0;
    memset(&diag, 0, sizeof(diag));
    err = c_plugin_open(&c1, (lv_cell_id){0x7001u, 0x7002u, 1u}, 0, &diag);
    CHECK(err == LV_OK, "C business plugin open (err=%u)", err);
    if (err != LV_OK) {
        return;
    }
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "python business plugin load (err=%u)",
          err);
    if (py == NULL) {
        c_plugin_close(&c1);
        return;
    }

    /* C-only and Python-only baselines produce identical outputs */
    err = c_plugin_call(&c1, 5, &v, &diag);
    CHECK(err == LV_OK && v == 5, "C baseline 0+5=5 (err=%u v=%lld)", err,
          (long long)v);
    err = py_call_delta(py, 5, &v, &diag);
    CHECK(err == LV_OK && v == 5, "Python baseline 0+5=5 (err=%u v=%lld)", err,
          (long long)v);
    err = c_plugin_call(&c1, 7, &v, &diag);
    CHECK(err == LV_OK && v == 12, "C baseline 5+7=12 (err=%u v=%lld)", err,
          (long long)v);
    err = py_call_delta(py, 7, &v, &diag);
    CHECK(err == LV_OK && v == 12, "Python baseline 5+7=12 (err=%u v=%lld)",
          err, (long long)v);

    /* Both state representations match byte-for-byte. */
    CHECK(c1.export_fn(c1.state, cstate) == 8u, "C state export");
    memset(&pso, 0, sizeof(pso));
    pso.buf = pstate;
    pso.cap = sizeof(pstate);
    err = lvmps_bridge_python_plugin_export_state(py, &pso, &diag);
    CHECK(err == LV_OK && pso.len > 0u, "Python state export (err=%u)", err);
    {
        uint8_t pbytes[8];
        lv_bytes_out ds;
        memset(&ds, 0, sizeof(ds));
        ds.buf = pbytes;
        ds.cap = sizeof(pbytes);
        err = lvmps_bridge_value_decode_bytes((lv_bytes_in){pstate, pso.len},
                                              &ds);
        CHECK(err == LV_OK && ds.len == 8u &&
                  memcmp(pbytes, cstate, 8u) == 0,
              "C and Python state bytes match (err=%u len=%zu)", err, ds.len);
    }

    /* C -> Python commit: Python takes over the C counter (12). */
    c_ep_init(&e1, &c1);
    c_ep_fill(&c_ops, &e1);
    err = lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    CHECK(err == LV_OK, "python endpoint getter (err=%u)", err);
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&c_ops, &py_ops, &hr);
    CHECK(err == LV_OK && hr.committed == 1u && hr.retire_pending == 0u &&
              hr.rollback_ok == 0u &&
              hr.stage == (uint32_t)LV_BRIDGE_HANDOVER_RETIRE_OLD,
          "C->Python handover committed (err=%u committed=%u stage=%u)",
          err, hr.committed, hr.stage);
    CHECK(e1.prepared == 1 && e1.drained == 1 && e1.retired == 1 &&
              e1.commit_calls == 0,
          "old C endpoint drained/retired (retired=%d)", e1.retired);
    memset(&info, 0, sizeof(info));
    err = lvmps_bridge_python_plugin_info(py, &info, &diag);
    CHECK(err == LV_OK && info.state == (uint32_t)LV_PLUGIN_ACTIVE &&
              info.draining == 0u,
          "candidate Python plugin active/not draining after commit (draining=%u)",
          info.draining);
    err = py_call_delta(py, 3, &v, &diag);
    CHECK(err == LV_OK && v == 15, "Python continues from imported 12 + 3 = 15 (v=%lld)",
          (long long)v);
    CHECK(c1.counter_fn(c1.state) == 12u,
          "retired C state is not mutated by Python calls (counter=%llu)",
          (unsigned long long)c1.counter_fn(c1.state));
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload first Python plugin (err=%u)", err);
    c_plugin_close(&c1);
}

static void test_py_to_c_commit(lv_bridge_ops *ops)
{
    c_plugin c2;
    c_endpoint e2;
    lv_bridge_endpoint_ops c_ops;
    lv_bridge_endpoint_ops py_ops;
    lv_bridge_python_plugin *py = NULL;
    lv_diag diag;
    lv_err err;
    int64_t v = 0;
    lv_bridge_handover_result hr;
    lv_user_call_result res;

    knob_clear();
    memset(&diag, 0, sizeof(diag));
    err = c_plugin_open(&c2, (lv_cell_id){0x7001u, 0x7002u, 1u}, 0, &diag);
    CHECK(err == LV_OK, "C2 plugin open (err=%u)", err);
    if (err != LV_OK) {
        return;
    }
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "Python plugin load for py->C (err=%u)",
          err);
    if (py == NULL) {
        c_plugin_close(&c2);
        return;
    }
    err = py_call_delta(py, 21, &v, &diag);
    CHECK(err == LV_OK && v == 21, "Python-only baseline 21 (v=%lld)", (long long)v);
    c_ep_init(&e2, &c2);
    c_ep_fill(&c_ops, &e2);
    err = lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    CHECK(err == LV_OK, "python endpoint getter for py->C (err=%u)", err);
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&py_ops, &c_ops, &hr);
    CHECK(err == LV_OK && hr.committed == 1u && hr.retire_pending == 0u,
          "Python->C handover committed (err=%u committed=%u)", err,
          hr.committed);
    CHECK(c2.counter_fn(c2.state) == 21u, "C took over Python counter 21 (got %llu)",
          (unsigned long long)c2.counter_fn(c2.state));
    err = c_plugin_call(&c2, 4, &v, &diag);
    CHECK(err == LV_OK && v == 25, "C continues 21 + 4 = 25 (v=%lld)",
          (long long)v);
    /* Old Python plugin was drained: new calls are rejected, unload works. */
    memset(&res, 0, sizeof(res));
    err = py_call_delta(py, 1, &v, &diag);
    CHECK(err == LV_E_DRAINING, "drained old Python plugin rejects calls (err=%u)",
          err);
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload drained old Python plugin (err=%u)", err);
    c_plugin_close(&c2);
}

static void test_abort_and_failures(lv_bridge_ops *ops)
{
    c_plugin c3;
    c_endpoint e3;
    lv_bridge_endpoint_ops c_ops;
    lv_bridge_endpoint_ops py_ops;
    lv_bridge_python_plugin *py = NULL;
    lv_diag diag;
    lv_err err;
    int64_t v = 0;
    lv_bridge_handover_result hr;

    knob_clear();
    g_c_commit_fail = 0;
    g_c_abort_fail = 0;
    g_c_retire_fail = 0;
    g_c_import_fail = 0;
    memset(&diag, 0, sizeof(diag));

    /* 1) candidate import exception: abort both; old C baseline usable. */
    err = c_plugin_open(&c3, (lv_cell_id){0x7001u, 0x7002u, 1u}, 20, &diag);
    CHECK(err == LV_OK, "C3 open (err=%u)", err);
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "Python load for abort (err=%u)", err);
    if (err != LV_OK || py == NULL) {
        c_plugin_close(&c3);
        return;
    }
    c_ep_init(&e3, &c3);
    c_ep_fill(&c_ops, &e3);
    err = lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    CHECK(err == LV_OK, "endpoint getter for abort (err=%u)", err);
    knob_set("LVMPS_M7_PY_IMPORT_FAIL", "1");
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&c_ops, &py_ops, &hr);
    CHECK(err == LV_E_UNJUDGED && hr.committed == 0u && hr.rollback_ok == 1u &&
              hr.retire_pending == 0u &&
              hr.stage == (uint32_t)LV_BRIDGE_HANDOVER_EXPORT_STATE,
          "candidate import exception aborts cleanly (err=%u committed=%u rollback=%u stage=%u)",
          err, hr.committed, hr.rollback_ok, hr.stage);
    CHECK(e3.drained == 0 && e3.abort_calls == 1 && e3.retired == 0,
          "old C aborted and restored (drained=%d abort=%d)", e3.drained,
          e3.abort_calls);
    err = c_plugin_call(&c3, 1, &v, &diag);
    CHECK(err == LV_OK && v == 21, "old C baseline still works after abort (v=%lld)",
          (long long)v);
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload candidate after abort (err=%u)", err);

    /* 2) candidate commit failure: abort both; old C baseline usable. */
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "Python load for commit failure (err=%u)",
          err);
    c_ep_init(&e3, &c3);
    c_ep_fill(&c_ops, &e3);
    (void)lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    knob_set("LVMPS_M7_PY_COMMIT_FAIL", "1");
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&c_ops, &py_ops, &hr);
    CHECK(err == LV_E_UNJUDGED && hr.committed == 0u && hr.rollback_ok == 1u &&
              hr.stage == (uint32_t)LV_BRIDGE_HANDOVER_FENCE,
          "candidate commit failure aborts cleanly (err=%u committed=%u rollback=%u stage=%u)",
          err, hr.committed, hr.rollback_ok, hr.stage);
    CHECK(e3.drained == 0, "old C restored after commit failure");
    err = c_plugin_call(&c3, 1, &v, &diag);
    CHECK(err == LV_OK && v == 22, "old C still works after commit failure (v=%lld)",
          (long long)v);
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload candidate after commit failure (err=%u)", err);

    /* 3) old abort failure: rollback_ok=0 and error preserved (no false claim). */
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "Python load for old abort failure (err=%u)",
          err);
    c_ep_init(&e3, &c3);
    c_ep_fill(&c_ops, &e3);
    (void)lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    knob_set("LVMPS_M7_PY_IMPORT_FAIL", "1");
    g_c_abort_fail = 1;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&c_ops, &py_ops, &hr);
    CHECK(err == LV_E_UNJUDGED && hr.committed == 0u && hr.rollback_ok == 0u &&
              e3.drained == 1,
          "failed old abort is reported, not claimed as rollback (err=%u rollback=%u drained=%d)",
          err, hr.rollback_ok, e3.drained);
    knob_clear();
    g_c_abort_fail = 0;
    /* old C is still drained (its abort failed); manual abort restores it */
    e3.drained = 0;
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload candidate after failed rollback (err=%u)", err);

    /* 4) retire failure after commit: committed=1, retire_pending=1, no rollback. */
    err = load_py(ops, &py, &diag);
    CHECK(err == LV_OK && py != NULL, "Python load for retire failure (err=%u)",
          err);
    c_ep_init(&e3, &c3);
    c_ep_fill(&c_ops, &e3);
    (void)lvmps_bridge_python_plugin_endpoint(py, &py_ops);
    g_c_retire_fail = 1;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_bridge_handover_run(&c_ops, &py_ops, &hr);
    CHECK(err == LV_E_UNJUDGED && hr.committed == 1u &&
              hr.retire_pending == 1u && hr.rollback_ok == 0u &&
              hr.stage == (uint32_t)LV_BRIDGE_HANDOVER_COMMIT,
          "retire failure after commit keeps committed=1/retire_pending=1 (err=%u committed=%u pending=%u)",
          err, hr.committed, hr.retire_pending);
    err = py_call_delta(py, 1, &v, &diag);
    CHECK(err == LV_OK && v == 23, "committed candidate remains responsible/usable (v=%lld)",
          (long long)v);
    g_c_retire_fail = 0;
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(py, &diag);
    CHECK(err == LV_OK, "unload committed Python plugin (err=%u)", err);
    c_plugin_close(&c3);
}

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_err err;
    const char *dir = example_dir();

    (void)setenv("PYTHONPATH", dir, 1);
    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-cross-knobs-%ld.txt",
                   (long)getpid());
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    knob_clear();

    err = lvmps_bridge_python_session_open(&ops);
    CHECK(err == LV_OK && ops != NULL, "session open (err=%u)", err);
    if (err != LV_OK || ops == NULL) {
        return 1;
    }
    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "session init (err=%u)", err);

    test_baselines_and_commit(ops);
    test_py_to_c_commit(ops);
    test_abort_and_failures(ops);

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "session fini (err=%u)", err);
    err = lvmps_bridge_python_session_close(ops);
    CHECK(err == LV_OK, "session close (err=%u)", err);
    (void)unlink(g_knobs);

    (void)printf("m7 bridge cross-language handover checks: %d checks, %d failed\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
