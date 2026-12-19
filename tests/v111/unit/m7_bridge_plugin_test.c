/* M7 unit: Python user plugin adapter (business role) + handover state.
 *
 * Covers: real CPython plugin load/identity binding; init/fini lifecycle
 * (init failure still runs fini; fini failure is retryable and not swallowed);
 * explicit outcome mapping (missing/invalid outcome -> UNKNOWN; exception ->
 * UNKNOWN + EFFECT_UNKNOWN); writeback capacity; handle echo/accounting;
 * unload stale handles and in-flight E_DRAINING; state export/import; drain/
 * abort/commit/retire primitives; detach blocked while a plugin is active.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/plugin.h>

#include "internal/bridge/bridge_service.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

static char g_trace[256];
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

static void knob_setup(void)
{
    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-knobs-%ld.txt",
                   (long)getpid());
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    knob_clear();
}

static void trace_setup(void)
{
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7-plugin-trace-%ld.txt",
                   (long)getpid());
    (void)unlink(g_trace);
    (void)setenv("LVMPS_M7_TRACE_FILE", g_trace, 1);
}

static void trace_reset(void)
{
    (void)unlink(g_trace);
}

static int trace_count(const char *word)
{
    FILE *f = fopen(g_trace, "r");
    char line[128];
    int n = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[len - 1u] = '\0';
            len -= 1u;
        }
        if (strcmp(line, word) == 0) {
            n += 1;
        }
    }
    (void)fclose(f);
    return n;
}

static void knobs_clear(void)
{
    knob_clear();
}

static lv_cell_id test_cell(void)
{
    lv_cell_id c;
    c.realm = 0x7001u;
    c.instance = 0x7002u;
    c.generation = 1u;
    return c;
}

static void spec_fill(lv_bridge_python_plugin_spec *spec, const char *path,
                      const char *id, uint32_t version)
{
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = (uint32_t)sizeof(*spec);
    spec->path = path;
    spec->class_name = NULL;
    spec->plugin_id = id;
    spec->plugin_id_hash = 0u;
    spec->plugin_version = version;
    spec->timeout_ms = 3000u;
    spec->cell = test_cell();
}

static lv_err load_plugin(lv_bridge_ops *ops, const char *file,
                          const char *id, uint32_t version,
                          lv_bridge_python_plugin **out, lv_diag *diag)
{
    lv_bridge_python_plugin_spec spec;
    char path[512];

    (void)snprintf(path, sizeof(path), "%s/%s", example_dir(), file);
    spec_fill(&spec, path, id, version);
    return lvmps_bridge_python_plugin_load(ops, &spec, out, diag);
}

static void make_user_call(lv_user_call *call, const uint8_t *args,
                           size_t args_len, uint8_t *outbuf, size_t outcap)
{
    memset(call, 0, sizeof(*call));
    call->struct_size = (uint32_t)sizeof(*call);
    call->mode = (uint32_t)LV_MODE_RESTRICTED;
    call->effect_kind = 0u;
    call->op.issuance_domain = 11u;
    call->op.boot_generation = 22u;
    call->op.sequence = 33u;
    call->subject = test_cell();
    call->args.ptr = args;
    call->args.len = args_len;
    call->args_codec = args_len == 0u ? 0u : (uint32_t)LVMPS_CODEC_VERSION;
    call->out.buf = outbuf;
    call->out.cap = outcap;
    call->timeout_ms = 0u;
}

static lv_err call_delta(lv_bridge_python_plugin *plugin, int64_t delta,
                         uint8_t *outbuf, size_t outcap,
                         lv_user_call_result *res, lv_diag *diag)
{
    uint8_t arg[16];
    lv_bytes_out enc;
    lv_user_call call;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    (void)lvmps_bridge_value_encode_int(delta, &enc);
    make_user_call(&call, arg, enc.len, outbuf, outcap);
    return lvmps_bridge_python_plugin_call(plugin, &call, res, diag);
}

static int64_t decode_call_int(const uint8_t *buf, size_t len)
{
    int64_t v = -999;
    (void)lvmps_bridge_value_decode_int((lv_bytes_in){buf, len}, &v);
    return v;
}

static void test_load_and_calls(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    lv_user_call_result res;
    uint8_t out[64];
    lv_bridge_python_plugin_info info;
    lv_bridge_stats stats;
    char path[512];

    knobs_clear();
    trace_reset();

    /* load errors: wrong id / version / missing file / bad class */
    (void)snprintf(path, sizeof(path), "%s/no_such_plugin.py", example_dir());
    {
        lv_bridge_python_plugin_spec spec;
        spec_fill(&spec, path, "example.py.business", 1u);
        err = lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag);
        CHECK(err == LV_E_NOT_READY && p == NULL,
              "missing plugin file -> E_NOT_READY (err=%u)", err);
    }
    err = load_plugin(ops, "py_business.py", "example.py.wrong", 1u, &p, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH && p == NULL,
          "wrong plugin id rejected (err=%u)", err);
    err = load_plugin(ops, "py_business.py", "example.py.business", 2u, &p,
                      &diag);
    CHECK(err == LV_E_TYPE_MISMATCH && p == NULL &&
              diag.reason == LV_REASON_VERSION_MISMATCH,
          "wrong plugin version rejected (err=%u reason=%u)", err, diag.reason);
    {
        lv_bridge_python_plugin_spec spec;
        spec_fill(&spec, path, "example.py.business", 1u);
        spec.path = "examples/v111/python/py_business.py";
        spec.class_name = "NoSuchClass";
        err = lvmps_bridge_python_plugin_load(ops, &spec, &p, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH && p == NULL,
              "missing class rejected (err=%u)", err);
    }

    /* init failure: fini is still called for partial-init cleanup */
    knob_set("LVMPS_M7_PY_INIT_FAIL", "1");
    err = load_plugin(ops, "py_business.py", "example.py.business", 1u, &p,
                      &diag);
    CHECK(err == LV_E_UNJUDGED && p == NULL &&
              (diag.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "init failure rejected with EFFECT_UNKNOWN (err=%u flags=%u)", err,
          diag.flags);
    CHECK(trace_count("init") == 1 && trace_count("fini") == 1,
          "init failure still ran fini (init=%d fini=%d)", trace_count("init"),
          trace_count("fini"));
    knob_clear();
    trace_reset();

    /* successful load */
    err = load_plugin(ops, "py_business.py", "example.py.business", 1u, &p,
                      &diag);
    CHECK(err == LV_OK && p != NULL, "plugin load (err=%u)", err);
    if (err != LV_OK || p == NULL) {
        return;
    }
    CHECK(trace_count("init") == 1, "init called once");
    memset(&info, 0, sizeof(info));
    err = lvmps_bridge_python_plugin_info(p, &info, &diag);
    CHECK(err == LV_OK && info.state == (uint32_t)LV_PLUGIN_ACTIVE &&
              info.role == (uint32_t)LV_BRIDGE_PY_ROLE_BUSINESS &&
              info.plugin_version == 1u && info.inflight == 0u &&
              info.plugin_id_hash ==
                  lvmps_fnv1a64("example.py.business",
                                strlen("example.py.business")),
          "plugin info (err=%u state=%u role=%u)", err, info.state, info.role);
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(ops, &stats);
    CHECK(stats.active_plugins == 1u, "active_plugins 1 (got %u)",
          stats.active_plugins);

    /* detach is blocked while a plugin is active */
    err = ops->fini(ops->ctx);
    CHECK(err == LV_E_NOT_READY, "detach blocked while plugin active (err=%u)",
          err);

    /* business calls: 5 then -2 -> 3; explicit outcome and evidence digest */
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 5, out, sizeof(out), &res, &diag);
    CHECK(err == LV_OK && res.status == LV_OK &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED &&
              res.reason == LV_REASON_NONE &&
              decode_call_int(out, 9u) == 5,
          "call delta 5 -> 5 (err=%u outcome=%u)", err, res.outcome);
    CHECK(res.evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
              res.evidence.digest != 0u && res.evidence.len == 0u &&
              res.evidence.data == NULL,
          "evidence carried as digest only");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, -2, out, sizeof(out), &res, &diag);
    CHECK(err == LV_OK && decode_call_int(out, 9u) == 3,
          "call delta -2 -> 3 (err=%u)", err);

    /* writeback too small: ARENA_FULL required len, NOT_PERFORMED + EFFECT_UNKNOWN,
     * no bytes written, call.out.len set */
    {
        uint8_t small[64];
        lv_user_call call;
        uint8_t arg[16];
        lv_bytes_out enc;
        memset(small, 0xEE, sizeof(small));
        memset(&enc, 0, sizeof(enc));
        enc.buf = arg;
        enc.cap = sizeof(arg);
        (void)lvmps_bridge_value_encode_int(1, &enc);
        make_user_call(&call, arg, enc.len, small, 3u);
        lv_bridge_stats sb;
        lv_bridge_stats sa;
        memset(&sb, 0, sizeof(sb));
        (void)lvmps_bridge_session_stats(ops, &sb);
        memset(&res, 0, sizeof(res));
        err = lvmps_bridge_python_plugin_call(p, &call, &res, &diag);
        memset(&sa, 0, sizeof(sa));
        (void)lvmps_bridge_session_stats(ops, &sa);
        CHECK(err == LV_E_ARENA_FULL && res.status == LV_E_ARENA_FULL &&
                  res.reason == LV_REASON_CAPACITY &&
                  res.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED &&
                  (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
                  call.out.len == 9u,
              "short plugin output: ARENA_FULL required=9 outcome=NOT_PERFORMED (err=%u len=%zu outcome=%u)",
              err, call.out.len, res.outcome);
        CHECK(small[0] == 0xEEu && small[1] == 0xEEu && small[2] == 0xEEu,
              "short plugin output wrote no bytes");
        CHECK(sa.writeback_short == sb.writeback_short + 1u &&
                  sa.failures == sb.failures + 1u,
              "plugin writeback-short increments writeback_short and failures (short %llu->%llu failures %llu->%llu)",
              (unsigned long long)sb.writeback_short,
              (unsigned long long)sa.writeback_short,
              (unsigned long long)sb.failures,
              (unsigned long long)sa.failures);
    }

    /* exception -> UNKNOWN + EFFECT_UNKNOWN */
    knob_set("LVMPS_M7_PY_CALL_RAISE", "1");
    {
        lv_bridge_stats sb;
        lv_bridge_stats sa;
        memset(&sb, 0, sizeof(sb));
        (void)lvmps_bridge_session_stats(ops, &sb);
        memset(&res, 0, sizeof(res));
        err = call_delta(p, 1, out, sizeof(out), &res, &diag);
        memset(&sa, 0, sizeof(sa));
        (void)lvmps_bridge_session_stats(ops, &sa);
        CHECK(sa.failures == sb.failures + 1u,
              "plugin exception increments session failures (before=%llu after=%llu)",
              (unsigned long long)sb.failures, (unsigned long long)sa.failures);
    }
    CHECK(err == LV_E_UNJUDGED && res.status == LV_E_UNJUDGED &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_UNKNOWN &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u &&
              res.diag.detail != NULL &&
              strstr(res.diag.detail, "ValueError") != NULL,
          "plugin exception -> UNKNOWN/EFFECT_UNKNOWN (err=%u outcome=%u)",
          err, res.outcome);
    knob_clear();

    /* explicit outcome mappings */
    knob_set("LVMPS_M7_PY_CALL_OUTCOME", "not_performed");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_OK && res.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
          "explicit not_performed outcome preserved (err=%u outcome=%u)", err,
          res.outcome);
    knob_set("LVMPS_M7_PY_CALL_OUTCOME", "partial");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_OK && res.outcome == (uint32_t)LV_USER_OUTCOME_PARTIAL,
          "explicit partial outcome preserved (err=%u outcome=%u)", err,
          res.outcome);
    knob_set("LVMPS_M7_PY_CALL_OUTCOME", "performed");
    knob_set("LVMPS_M7_PY_CALL_STATUS", "255");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_INTERNAL && res.status == LV_E_INTERNAL &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED,
          "explicit non-OK status preserved (err=%u outcome=%u)", err,
          res.outcome);
    knob_clear();
    knob_clear();

    /* malformed results -> UNKNOWN, fail closed */
    knob_set("LVMPS_M7_PY_CALL_NO_DICT", "1");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_UNJUDGED &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_UNKNOWN &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
          "non-dict call result -> UNKNOWN (err=%u outcome=%u)", err,
          res.outcome);
    knob_clear();
    knob_set("LVMPS_M7_PY_CALL_NO_OUTCOME", "1");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_UNJUDGED &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_UNKNOWN,
          "missing outcome -> UNKNOWN (err=%u outcome=%u)", err, res.outcome);
    knob_clear();
    knob_set("LVMPS_M7_PY_CALL_BAD_OUTCOME", "1");
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 0, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_UNJUDGED &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_UNKNOWN,
          "unknown outcome string -> UNKNOWN (err=%u outcome=%u)", err,
          res.outcome);
    knob_clear();

    /* invalid user call shape is rejected before Python runs */
    {
        lv_user_call call;
        make_user_call(&call, NULL, 0u, out, sizeof(out));
        call.mode = 99u;
        memset(&res, 0, sizeof(res));
        err = lvmps_bridge_python_plugin_call(p, &call, &res, &diag);
        CHECK(err == LV_E_INTERNAL &&
                  res.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
              "invalid user call mode rejected (err=%u outcome=%u)", err,
              res.outcome);
    }

    /* state export/import */
    {
        uint8_t state[64];
        lv_bytes_out so;
        lv_bytes_in si;
        uint8_t decoded[32];
        lv_bytes_out ds;
        lv_bridge_python_plugin *p2 = NULL;

        memset(&so, 0, sizeof(so));
        so.buf = state;
        so.cap = 3u;
        err = lvmps_bridge_python_plugin_export_state(p, &so, &diag);
        CHECK(err == LV_E_ARENA_FULL && so.len > 3u,
              "state export short buffer required=%zu (err=%u)", so.len, err);
        so.buf = state;
        so.cap = sizeof(state);
        err = lvmps_bridge_python_plugin_export_state(p, &so, &diag);
        CHECK(err == LV_OK && so.len > 0u, "state export (err=%u len=%zu)", err,
              so.len);
        memset(&ds, 0, sizeof(ds));
        ds.buf = decoded;
        ds.cap = sizeof(decoded);
        err = lvmps_bridge_value_decode_bytes((lv_bytes_in){state, so.len}, &ds);
        CHECK(err == LV_OK && ds.len == 8u,
              "exported state is BYTES(8) (err=%u len=%zu)", err, ds.len);

        err = load_plugin(ops, "py_business.py", "example.py.business", 1u, &p2,
                          &diag);
        CHECK(err == LV_OK && p2 != NULL, "second plugin load (err=%u)", err);
        if (p2 != NULL) {
            si.ptr = state;
            si.len = so.len;
            err = lvmps_bridge_python_plugin_import_state(p2, si, &diag);
            CHECK(err == LV_OK, "state import into second instance (err=%u)", err);
            memset(&res, 0, sizeof(res));
            err = call_delta(p2, 1, out, sizeof(out), &res, &diag);
            /* Export captured counter=4: the short-writeback call +1 executed
             * before writeback failed, and the bridge reports EFFECT_UNKNOWN
             * rather than pretending no effect happened. */
            CHECK(err == LV_OK && decode_call_int(out, 9u) == 5,
                  "imported counter continues (4 + 1 = 5, got %lld)",
                  (long long)decode_call_int(out, 9u));
            {
                uint8_t badstate[2];
                badstate[0] = 0u;
                badstate[1] = 0u;
                memset(&res, 0, sizeof(res));
                err = lvmps_bridge_python_plugin_import_state(
                    p2, (lv_bytes_in){badstate, sizeof(badstate)}, &diag);
                CHECK(err == LV_E_TYPE_MISMATCH,
                      "malformed state rejected (err=%u)", err);
            }
            /* state containing a live Handle is rejected */
            {
                uint8_t hb[64];
                lv_handle h;
                size_t off = 0u;
                memset(&h, 0, sizeof(h));
                h.issuance_domain = 1u;
                h.boot_generation = 2u;
                h.pool_epoch = 3u;
                h.resource_id = 4u;
                h.generation = 1u;
                h.type = 0x3001u;
                h.mode = (uint32_t)LV_MODE_RESTRICTED;
                h.flags = 0u;
                hb[off++] = (uint8_t)LV_VALUE_HANDLE;
                {
                    const uint64_t u64s[4] = {h.issuance_domain,
                                              h.boot_generation, h.pool_epoch,
                                              h.resource_id};
                    const uint32_t u32s[4] = {h.generation, h.type, h.mode,
                                              h.flags};
                    unsigned i;
                    unsigned j;
                    for (i = 0u; i < 4u; ++i) {
                        for (j = 0u; j < 8u; ++j) {
                            hb[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
                        }
                    }
                    for (i = 0u; i < 4u; ++i) {
                        for (j = 0u; j < 4u; ++j) {
                            hb[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
                        }
                    }
                }
                err = lvmps_bridge_python_plugin_import_state(
                    p2, (lv_bytes_in){hb, off}, &diag);
                CHECK(err == LV_E_TYPE_MISMATCH,
                      "state with live Handle rejected (err=%u)", err);
            }
            err = lvmps_bridge_python_plugin_unload(p2, &diag);
            CHECK(err == LV_OK, "second plugin unload (err=%u)", err);
        }
    }
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload plugin p at end of load/call tests (err=%u)",
          err);
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(ops, &stats);
    CHECK(stats.active_plugins == 0u && stats.outstanding_handles == 0u,
          "no active plugins/handles after load/call tests (active=%u auth=%u)",
          stats.active_plugins, stats.outstanding_handles);
    (void)diag;
}

typedef struct inflight_arg {
    lv_bridge_python_plugin *plugin;
    lv_err err;
    lv_user_call_result res;
    uint8_t out[64];
} inflight_arg;

static void *inflight_worker(void *arg)
{
    inflight_arg *a = (inflight_arg *)arg;
    lv_diag diag;

    memset(&a->res, 0, sizeof(a->res));
    memset(&diag, 0, sizeof(diag));
    a->err = call_delta(a->plugin, 2, a->out, sizeof(a->out), &a->res, &diag);
    return NULL;
}

static void test_unload_and_inflight(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    uint8_t out[64];
    lv_user_call_result res;

    knobs_clear();
    trace_reset();
    err = load_plugin(ops, "py_business.py", "example.py.business", 1u, &p,
                      &diag);
    CHECK(err == LV_OK && p != NULL, "load for inflight test (err=%u)", err);
    if (p == NULL) {
        return;
    }

    /* drain stops new calls; abort resumes */
    err = lvmps_bridge_python_plugin_drain(p, &diag);
    CHECK(err == LV_OK, "drain with no in-flight calls (err=%u)", err);
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 1, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_DRAINING &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED &&
              (res.flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) == 0u,
          "call while draining rejected before execution (err=%u outcome=%u)",
          err, res.outcome);
    err = lvmps_bridge_python_plugin_abort(p, &diag);
    CHECK(err == LV_OK, "abort clears draining (err=%u)", err);
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 1, out, sizeof(out), &res, &diag);
    CHECK(err == LV_OK, "call after abort works (err=%u)", err);

    /* prepare/commit/retire methods run and report failures */
    err = lvmps_bridge_python_plugin_prepare(p, &diag);
    CHECK(err == LV_OK, "prepare (err=%u)", err);
    err = lvmps_bridge_python_plugin_commit(p, &diag);
    CHECK(err == LV_OK, "commit (err=%u)", err);
    err = lvmps_bridge_python_plugin_retire(p, &diag);
    CHECK(err == LV_OK, "retire (err=%u)", err);
    knob_set("LVMPS_M7_PY_COMMIT_FAIL", "1");
    err = lvmps_bridge_python_plugin_commit(p, &diag);
    CHECK(err == LV_E_UNJUDGED, "commit failure reported (err=%u)", err);
    knob_clear();
    knob_set("LVMPS_M7_PY_ABORT_FAIL", "1");
    err = lvmps_bridge_python_plugin_abort(p, &diag);
    CHECK(err == LV_E_UNJUDGED, "abort failure reported (err=%u)", err);
    knob_clear();

    /* in-flight unload -> E_DRAINING; after join unload succeeds */
    {
        pthread_t th;
        inflight_arg ia;
        lv_bridge_python_plugin_info info;

        memset(&ia, 0, sizeof(ia));
        ia.plugin = p;
        ia.err = LV_E_INTERNAL;
        knob_set("LVMPS_M7_PY_CALL_SLEEP", "0.25");
        CHECK(pthread_create(&th, NULL, inflight_worker, &ia) == 0,
              "worker thread started");
        {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 60000000L;
            (void)nanosleep(&ts, NULL);
        }
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_E_DRAINING,
              "unload during in-flight call -> E_DRAINING (err=%u)", err);
        memset(&info, 0, sizeof(info));
        err = lvmps_bridge_python_plugin_info(p, &info, &diag);
        CHECK(err == LV_OK && info.state == (uint32_t)LV_PLUGIN_ACTIVE &&
                  info.inflight == 1u,
              "plugin stays ACTIVE with inflight=1 (state=%u inflight=%u)",
              info.state, info.inflight);
        (void)pthread_join(th, NULL);
        knob_clear();
        CHECK(ia.err == LV_OK &&
                  ia.res.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED &&
                  decode_call_int(ia.out, 9u) == 3,
              "in-flight call completed while unload was refused (err=%u outcome=%u)",
              ia.err, ia.res.outcome);
    }

    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload (err=%u)", err);
    {
        lv_bridge_python_plugin_info info;
        memset(&info, 0, sizeof(info));
        err = lvmps_bridge_python_plugin_info(p, &info, &diag);
        CHECK(err == LV_OK && info.state == (uint32_t)LV_PLUGIN_UNLOADED,
              "info reports UNLOADED (err=%u state=%u)", err, info.state);
    }
    memset(&res, 0, sizeof(res));
    err = call_delta(p, 1, out, sizeof(out), &res, &diag);
    CHECK(err == LV_E_STALE_HANDLE &&
              res.outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
          "call after unload -> E_STALE_HANDLE (err=%u)", err);
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_E_STALE_HANDLE, "second unload -> E_STALE_HANDLE (err=%u)",
          err);

    /* fini failure is reported, retryable, and the plugin is not usable */
    {
        lv_bridge_python_plugin *q = NULL;
        lv_bridge_python_plugin_info info;
        err = load_plugin(ops, "py_business.py", "example.py.business", 1u, &q,
                          &diag);
        CHECK(err == LV_OK && q != NULL, "load for fini failure (err=%u)", err);
        if (q != NULL) {
            knob_set("LVMPS_M7_PY_FINI_FAIL", "1");
            err = lvmps_bridge_python_plugin_unload(q, &diag);
            CHECK(err == LV_E_UNJUDGED,
                  "fini failure reported, not swallowed (err=%u)", err);
            memset(&info, 0, sizeof(info));
            err = lvmps_bridge_python_plugin_info(q, &info, &diag);
            CHECK(err == LV_OK &&
                      info.state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED,
                  "state UNLOAD_FAILED after fini failure (state=%u)",
                  info.state);
            memset(&res, 0, sizeof(res));
            err = call_delta(q, 1, out, sizeof(out), &res, &diag);
            CHECK(err == LV_E_NOT_READY,
                  "UNLOAD_FAILED plugin rejects calls (err=%u)", err);
            knob_clear();
            err = lvmps_bridge_python_plugin_unload(q, &diag);
            CHECK(err == LV_OK, "unload retry after fini failure (err=%u)", err);
            memset(&info, 0, sizeof(info));
            err = lvmps_bridge_python_plugin_info(q, &info, &diag);
            CHECK(err == LV_OK && info.state == (uint32_t)LV_PLUGIN_UNLOADED,
                  "state UNLOADED after retry (state=%u)", info.state);
        }
    }
}

static void test_handle_echo(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    uint8_t out[256];
    lv_user_call_result res;
    lv_handle h;
    uint8_t arg[128];
    size_t off = 0u;
    uint64_t u64s[4];
    uint32_t u32s[4];
    unsigned i;
    unsigned j;
    lv_bridge_stats stats;

    knobs_clear();
    err = load_plugin(ops, "py_echo_plugin.py", "example.py.echo", 1u, &p,
                      &diag);
    CHECK(err == LV_OK && p != NULL, "load echo plugin (err=%u)", err);
    if (p == NULL) {
        return;
    }
    memset(&h, 0, sizeof(h));
    h.issuance_domain = UINT64_C(0x2122232425262728);
    h.boot_generation = lvmps_boot_generation();
    h.pool_epoch = UINT64_C(0x0102030405060708);
    h.resource_id = UINT64_C(0x1112131415161718);
    h.generation = 2u;
    h.type = 0x3001u;
    h.mode = (uint32_t)LV_MODE_RESTRICTED;
    h.flags = (uint32_t)LV_HANDLE_FLAG_DERIVED;
    arg[off++] = (uint8_t)LV_VALUE_HANDLE;
    u64s[0] = h.issuance_domain;
    u64s[1] = h.boot_generation;
    u64s[2] = h.pool_epoch;
    u64s[3] = h.resource_id;
    u32s[0] = h.generation;
    u32s[1] = h.type;
    u32s[2] = h.mode;
    u32s[3] = h.flags;
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 8u; ++j) {
            arg[off++] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            arg[off++] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
    {
        lv_user_call call;
        make_user_call(&call, arg, off, out, sizeof(out));
        memset(&res, 0, sizeof(res));
        err = lvmps_bridge_python_plugin_call(p, &call, &res, &diag);
        CHECK(err == LV_OK && res.outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED &&
                  call.out.len == off && memcmp(out, arg, off) == 0,
              "handle echo through plugin call (err=%u len=%zu)", err,
              call.out.len);
    }
    memset(&stats, 0, sizeof(stats));
    (void)lvmps_bridge_session_stats(ops, &stats);
    CHECK(stats.outstanding_handles == 0u,
          "plugin handle echo leaves account balanced (outstanding=%u)",
          stats.outstanding_handles);
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload echo plugin (err=%u)", err);
}

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_err err;
    const char *dir = example_dir();

    (void)setenv("PYTHONPATH", dir, 1);
    knob_setup();
    trace_setup();

    err = lvmps_bridge_python_session_open(&ops);
    CHECK(err == LV_OK && ops != NULL, "python session open (err=%u)", err);
    if (err != LV_OK || ops == NULL) {
        return 1;
    }
    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "python session init (err=%u)", err);

    test_load_and_calls(ops);
    test_handle_echo(ops);
    test_unload_and_inflight(ops);

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "session fini after plugins unloaded (err=%u)", err);
    err = lvmps_bridge_python_session_close(ops);
    CHECK(err == LV_OK, "session close (err=%u)", err);

    (void)unlink(g_trace);
    (void)unlink(g_knobs);
    (void)printf("m7 bridge python plugin checks: %d checks, %d failed\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
