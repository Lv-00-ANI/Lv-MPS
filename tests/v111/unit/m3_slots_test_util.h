/* M3.B slots/handover implementation-side test utility (public ABI only).
 *
 * Builds a real minimal host (arena, handle table, CellCore, kernel plugin
 * loader), loads the REAL kplug_slots_handover.so wrapper through the kernel
 * plugin loader, resolves lvmps_slots_ops_v1 and lvmps_handover_ops_v1 and
 * configures both on the same instance. No private implementation headers or
 * internal symbols are used (except where a test explicitly notes otherwise).
 * Handover callbacks (revalidate/probe/state_export/state_restore) are real
 * configured callbacks whose return values and reported counts are controlled
 * by the test hooks below.
 */
#ifndef M3_SLOTS_TEST_UTIL_H
#define M3_SLOTS_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/protocol.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define M3SH_REALM UINT64_C(0x4D33484D)
#define M3SH_DOMAIN UINT64_C(0x4D33484D)
#define M3SH_ARENA_BYTES (4u * 1024u * 1024u)
#define M3SH_PATH_MAX 512u
#define M3SH_PLUGIN_ID "kplug.slots_handover"
#define M3SH_PLUGIN_ID_HASH UINT64_C(0xabb7924f91a856bd)
#define M3SH_PLUGIN_VERSION 1u
#define M3SH_PROTO_VERSION 1u
#define M3SH_PROTO_CONTENT UINT64_C(0x1111222233334444)
#define M3SH_PROTO_INTERFACE UINT64_C(0x5555666677778888)

typedef struct m3sh_result {
    int passed;
    int failed;
} m3sh_result;

static inline void m3sh_check(m3sh_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m3sh_check(m3sh_result *r, const char *name, int cond,
                              const char *fmt, ...) {
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m3sh_finish(const m3sh_result *r, const char *probe) {
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline int m3sh_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline lv_op_id m3sh_op(uint64_t seq) {
    lv_op_id op;
    op.issuance_domain = M3SH_DOMAIN;
    op.boot_generation = 1u;
    op.sequence = seq;
    return op;
}

static inline void m3sh_sleep_us(int us) {
    struct timespec ts;
    ts.tv_sec = (time_t)(us / 1000000);
    ts.tv_nsec = (long)(us % 1000000) * 1000L;
    (void)nanosleep(&ts, NULL);
}

static inline lv_evidence m3sh_ev(uint64_t tag) {
    static const uint8_t bytes[4] = {1u, 2u, 3u, 4u};
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev.version = 1u;
    ev.data = bytes;
    ev.len = sizeof(bytes);
    ev.digest = tag;
    return ev;
}

/* ------------------------------------------------------------- test hooks */

typedef struct m3sh_hooks {
    pthread_mutex_t lock;
    int reval_calls;
    uint32_t reval_points[16];
    int reval_override[8]; /* indexed by lv_handover_point (1..5) */
    lv_err reval_ret_at[8];
    lv_tri reval_verdict_at[8];
    lv_err reval_status_at[8];
    lv_reason reval_reason_at[8];
    lv_err reval_ret;
    lv_tri reval_verdict;
    lv_err reval_status;
    lv_reason reval_reason;
    int probe_calls;
    lv_err probe_ret;
    uint64_t old_in_flight;
    uint64_t old_pending_writes;
    uint64_t old_background;
    uint64_t new_in_flight;
    uint64_t new_pending_writes;
    uint64_t new_background;
    int export_calls;
    lv_err export_ret;
    size_t export_len;
    uint8_t export_data[128];
    int restore_calls;
    uint32_t restore_phase[8];
    int restore_abort_ctl_valid[8];
    size_t restore_len[8];
    uint8_t restore_seen[8][128];
    lv_err restore_ret;
    int revalidate_sleep_us;
    int reentrant_reads;
    int reentrant_ok;
    int reentrant_mutation; /* 1: commit during FENCE; 2: fence during ABORT */
    lv_err reentrant_mut_ret;
    const lv_slots_ops *slots_ops;
    const lv_handover_ops *ho_ops;
} m3sh_hooks;

static inline void m3sh_hooks_init(m3sh_hooks *h) {
    size_t i;
    memset(h, 0, sizeof(*h));
    pthread_mutex_init(&h->lock, NULL);
    h->reval_ret = LV_OK;
    h->reval_verdict = LV_TRI_LEGAL;
    h->reval_status = LV_OK;
    h->reval_reason = LV_REASON_NONE;
    for (i = 0u; i < 8u; ++i) {
        h->reval_ret_at[i] = LV_OK;
        h->reval_verdict_at[i] = LV_TRI_LEGAL;
        h->reval_status_at[i] = LV_OK;
        h->reval_reason_at[i] = LV_REASON_NONE;
    }
    h->probe_ret = LV_OK;
    h->export_ret = LV_OK;
    h->restore_ret = LV_OK;
    h->export_len = 8u;
    memcpy(h->export_data, "STATE-V1", 8u);
}

static inline void m3sh_hooks_reset(m3sh_hooks *h) {
    const lv_slots_ops *so = h->slots_ops;
    const lv_handover_ops *ho = h->ho_ops;
    int reentrant = h->reentrant_reads;
    m3sh_hooks_init(h);
    h->slots_ops = so;
    h->ho_ops = ho;
    h->reentrant_reads = reentrant;
}

static inline void m3sh_set_reval(m3sh_hooks *h) {
    /* default LEGAL */
    h->reval_override[0] = 0;
    h->reval_ret = LV_OK;
    h->reval_verdict = LV_TRI_LEGAL;
    h->reval_status = LV_OK;
    h->reval_reason = LV_REASON_NONE;
}

static inline void m3sh_set_point(m3sh_hooks *h, uint32_t point,
                                  lv_err ret, lv_tri verdict, lv_err status,
                                  lv_reason reason) {
    h->reval_override[point] = 1;
    h->reval_ret_at[point] = ret;
    h->reval_verdict_at[point] = verdict;
    h->reval_status_at[point] = status;
    h->reval_reason_at[point] = reason;
}

static inline lv_err m3sh_cb_revalidate(void *ctx, const lv_handover_info *info,
                                        const lv_handover_compat *compat,
                                        uint32_t point,
                                        lv_hook_decision *out) {
    m3sh_hooks *h = (m3sh_hooks *)ctx;
    lv_err ret;
    lv_tri verdict;
    lv_err status;
    lv_reason reason;
    int reentrant;
    int reentrant_mut;
    int sleep_us;
    (void)compat;
    memset(out, 0, sizeof(*out));
    lvmps_diag_clear(&out->diag);
    out->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    out->evidence.version = 1u;
    out->evidence.digest = UINT64_C(0x51A7E5);
    pthread_mutex_lock(&h->lock);
    if (h->reval_calls < 16) {
        h->reval_points[h->reval_calls] = point;
    }
    h->reval_calls++;
    if (point <= 5u && h->reval_override[point] != 0) {
        ret = h->reval_ret_at[point];
        verdict = h->reval_verdict_at[point];
        status = h->reval_status_at[point];
        reason = h->reval_reason_at[point];
    } else {
        ret = h->reval_ret;
        verdict = h->reval_verdict;
        status = h->reval_status;
        reason = h->reval_reason;
    }
    reentrant = h->reentrant_reads;
    reentrant_mut = h->reentrant_mutation;
    sleep_us = h->revalidate_sleep_us;
    pthread_mutex_unlock(&h->lock);
    if (reentrant != 0) {
        lv_handover_info gi;
        lv_slot_binding b;
        lv_diag rd;
        memset(&gi, 0, sizeof(gi));
        memset(&b, 0, sizeof(b));
        lvmps_diag_clear(&rd);
        if (info != NULL && info->handover_id != 0u &&
            h->ho_ops != NULL &&
            h->ho_ops->get(h->ho_ops->ctx, info->handover_id, &gi, &rd) ==
                LV_OK) {
            h->reentrant_ok++;
        }
        if (info != NULL && h->slots_ops != NULL &&
            h->slots_ops->get_binding(h->slots_ops->ctx, info->slot_id, &b,
                                      &rd) == LV_OK) {
            h->reentrant_ok++;
        }
    }
    if (reentrant_mut == 1 && point == (uint32_t)LV_HANDOVER_POINT_FENCE &&
        info != NULL && info->handover_id != 0u && h->ho_ops != NULL) {
        lv_handover_commit c;
        lv_handover_info ci;
        lv_diag md;
        lv_err me;
        memset(&c, 0, sizeof(c));
        memset(&ci, 0, sizeof(ci));
        lvmps_diag_clear(&md);
        c.struct_size = (uint32_t)sizeof(c);
        c.control.struct_size = (uint32_t)sizeof(c.control);
        c.control.op = m3sh_op(7777u);
        c.control.actor = info->old_provider;
        c.control.auth_version = 1u;
        c.decision_op = m3sh_op(7778u);
        c.decision_evidence = m3sh_ev(UINT64_C(0xD1));
        me = h->ho_ops->commit(h->ho_ops->ctx, info->handover_id, &c, &ci,
                               &md);
        pthread_mutex_lock(&h->lock);
        h->reentrant_mut_ret = me;
        pthread_mutex_unlock(&h->lock);
    } else if (reentrant_mut == 2 &&
               point == (uint32_t)LV_HANDOVER_POINT_ABORT && info != NULL &&
               info->handover_id != 0u && h->ho_ops != NULL) {
        lv_handover_fence fc;
        lv_handover_info fi;
        lv_diag md;
        lv_err me;
        memset(&fc, 0, sizeof(fc));
        memset(&fi, 0, sizeof(fi));
        lvmps_diag_clear(&md);
        fc.struct_size = (uint32_t)sizeof(fc);
        fc.control.struct_size = (uint32_t)sizeof(fc.control);
        fc.control.op = m3sh_op(8888u);
        fc.control.actor = info->old_provider;
        fc.control.auth_version = 1u;
        fc.takeover_evidence = m3sh_ev(UINT64_C(0x7A4E));
        me = h->ho_ops->fence(h->ho_ops->ctx, info->handover_id, &fc, &fi,
                              &md);
        pthread_mutex_lock(&h->lock);
        h->reentrant_mut_ret = me;
        pthread_mutex_unlock(&h->lock);
    }
    if (sleep_us > 0) {
        m3sh_sleep_us(sleep_us);
    }
    out->verdict = verdict;
    out->status = status;
    out->reason = reason;
    return ret;
}

static inline lv_err m3sh_cb_probe(void *ctx, const lv_handover_info *info,
                                   lv_handover_counts *out) {
    m3sh_hooks *h = (m3sh_hooks *)ctx;
    (void)info;
    pthread_mutex_lock(&h->lock);
    h->probe_calls++;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->old_in_flight = h->old_in_flight;
    out->old_pending_writes = h->old_pending_writes;
    out->old_background = h->old_background;
    out->new_in_flight = h->new_in_flight;
    out->new_pending_writes = h->new_pending_writes;
    out->new_background = h->new_background;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 3u;
    out->evidence.digest = UINT64_C(0xB0B3);
    pthread_mutex_unlock(&h->lock);
    return h->probe_ret;
}

static inline lv_err m3sh_cb_export(void *ctx, const lv_handover_info *info,
                                    lv_bytes_out *out, lv_diag *diag) {
    m3sh_hooks *h = (m3sh_hooks *)ctx;
    (void)info;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    pthread_mutex_lock(&h->lock);
    h->export_calls++;
    if (h->export_ret != LV_OK) {
        lv_err e = h->export_ret;
        pthread_mutex_unlock(&h->lock);
        return e;
    }
    if (out->buf == NULL || out->cap < h->export_len) {
        out->len = h->export_len;
        pthread_mutex_unlock(&h->lock);
        return h->export_len == 0u && out->buf == NULL ? LV_OK
                                                       : LV_E_ARENA_FULL;
    }
    if (h->export_len > 0u) {
        memcpy(out->buf, h->export_data, h->export_len);
    }
    out->len = h->export_len;
    pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

static inline lv_err m3sh_cb_restore(void *ctx, const lv_handover_info *info,
                                     lv_bytes_in state, lv_diag *diag) {
    m3sh_hooks *h = (m3sh_hooks *)ctx;
    int i;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    pthread_mutex_lock(&h->lock);
    i = h->restore_calls < 8 ? h->restore_calls : 7;
    h->restore_phase[i] = info->phase;
    h->restore_abort_ctl_valid[i] =
        lvmps_op_id_valid(info->abort_ctl.op) ? 1 : 0;
    h->restore_len[i] = state.len <= 128u ? state.len : 128u;
    if (state.ptr != NULL && h->restore_len[i] > 0u) {
        memcpy(h->restore_seen[i], state.ptr, h->restore_len[i]);
    }
    h->restore_calls++;
    {
        lv_err e = h->restore_ret;
        pthread_mutex_unlock(&h->lock);
        return e;
    }
}

/* ------------------------------------------------------------------- env */

typedef struct m3sh_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    const lv_slots_ops *slots;
    const lv_handover_ops *handover;
    m3sh_hooks hooks;
    lv_diag diag;
} m3sh_env;

static inline const char *m3sh_kplug_dir(void) {
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return LVMPS_V111_KPLUG_DIR;
}

/* Copy the real wrapper .so to a unique temp path so a second loaded mapping
 * (independent wrapper statics and independent service instance) can be
 * created in the same process. Returns 0 on success; caller unlinks dst. */
static inline int m3sh_copy_plugin(const char *src_name, char *dst,
                                   size_t cap) {
    char src[M3SH_PATH_MAX];
    unsigned char buf[8192];
    FILE *in;
    FILE *out;
    size_t n;
    (void)snprintf(src, sizeof(src), "%s/%s", m3sh_kplug_dir(), src_name);
    (void)snprintf(dst, cap, "/var/tmp/m3-sh-%ld-%s", (long)getpid(), src_name);
    in = fopen(src, "rb");
    if (in == NULL) {
        return -1;
    }
    out = fopen(dst, "wb");
    if (out == NULL) {
        (void)fclose(in);
        return -1;
    }
    while ((n = fread(buf, 1u, sizeof(buf), in)) > 0u) {
        if (fwrite(buf, 1u, n, out) != n) {
            (void)fclose(in);
            (void)fclose(out);
            return -1;
        }
    }
    (void)fclose(in);
    if (fclose(out) != 0) {
        return -1;
    }
    return 0;
}

static inline lv_err m3sh_start_unconfigured(m3sh_env *e) {
    char path[M3SH_PATH_MAX];
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    void *sym = NULL;
    lv_slots_ops *(*sentry)(void) = NULL;
    lv_handover_ops *(*hentry)(void) = NULL;
    lv_err err;

    memset(e, 0, sizeof(*e));
    m3sh_hooks_init(&e->hooks);
    lvmps_diag_clear(&e->diag);
    e->arena_mem = aligned_alloc(64u, M3SH_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M3SH_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M3SH_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 64u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M3SH_REALM;
    ccfg.max_cells = 64u;
    ccfg.flags = 0u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = NULL;
    lcfg.faults = NULL;
    lcfg.judge = NULL;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = M3SH_DOMAIN;
    lcfg.max_plugins = 8u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_slots_handover.so",
                   m3sh_kplug_dir());
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = M3SH_PLUGIN_ID;
    spec.expected_id_hash = M3SH_PLUGIN_ID_HASH;
    spec.expected_version = M3SH_PLUGIN_VERSION;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 8u;
    spec.cell_quota_units = 128u;
    memset(&e->rec, 0, sizeof(e->rec));
    err = lvmps_plugin_loader_load(e->loader, path, &spec, &e->rec, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      LVMPS_SLOTS_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    _Static_assert(sizeof(sentry) == sizeof(sym), "fnptr size");
    memcpy(&sentry, &sym, sizeof(sentry));
    sym = NULL;
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      LVMPS_HANDOVER_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    _Static_assert(sizeof(hentry) == sizeof(sym), "fnptr size");
    memcpy(&hentry, &sym, sizeof(hentry));
    e->slots = sentry();
    e->handover = hentry();
    if (e->slots == NULL || e->handover == NULL) {
        return LV_E_INTERNAL;
    }
    e->hooks.slots_ops = e->slots;
    e->hooks.ho_ops = e->handover;
    return LV_OK;
}

static inline lv_err m3sh_start(m3sh_env *e, uint32_t max_slots,
                                uint32_t max_leases, uint32_t max_backends,
                                uint32_t max_handovers) {
    lv_slots_config scfg;
    lv_handover_config hcfg2;
    lv_err err = m3sh_start_unconfigured(e);
    if (err != LV_OK) {
        return err;
    }
    memset(&scfg, 0, sizeof(scfg));
    scfg.struct_size = (uint32_t)sizeof(scfg);
    scfg.arena = e->arena;
    scfg.cells = e->cells;
    scfg.gate = NULL;
    scfg.faults = NULL;
    scfg.max_slots = max_slots;
    scfg.max_leases = max_leases;
    scfg.max_backends = max_backends;
    err = e->slots->configure(e->slots->ctx, &scfg, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg2, 0, sizeof(hcfg2));
    hcfg2.struct_size = (uint32_t)sizeof(hcfg2);
    hcfg2.arena = e->arena;
    hcfg2.cells = e->cells;
    hcfg2.gate = NULL;
    hcfg2.faults = NULL;
    hcfg2.revalidate = m3sh_cb_revalidate;
    hcfg2.revalidate_ctx = &e->hooks;
    hcfg2.probe = m3sh_cb_probe;
    hcfg2.probe_ctx = &e->hooks;
    hcfg2.state_export = m3sh_cb_export;
    hcfg2.state_restore = m3sh_cb_restore;
    hcfg2.state_ctx = &e->hooks;
    hcfg2.max_handovers = max_handovers;
    err = e->handover->configure(e->handover->ctx, &hcfg2, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    return LV_OK;
}

static inline void m3sh_stop(m3sh_env *e) {
    if (e->loader != NULL && e->rec.load_id != 0u) {
        (void)lvmps_plugin_loader_unload(e->loader, e->rec.load_id, &e->diag);
        e->rec.load_id = 0u;
    }
    e->slots = NULL;
    e->handover = NULL;
    free(e->arena_mem);
    e->arena_mem = NULL;
}

/* Create a root Cell and drive it to RUNNING. */
static inline lv_err m3sh_make_cell(m3sh_env *e, lv_cell_id *out) {
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 128u;
    err = lvmps_cell_core_add(e->cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline lv_err m3sh_create_slot(m3sh_env *e, const char *key,
                                      const char *protocol_id,
                                      uint64_t *out_slot) {
    lv_slot_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.realm = M3SH_REALM;
    spec.service_key = key;
    spec.protocol_id = protocol_id;
    return e->slots->create_slot(e->slots->ctx, &spec, out_slot, &e->diag);
}

static inline lv_err m3sh_bind(m3sh_env *e, uint64_t slot_id,
                               lv_cell_id provider, uint32_t provider_kind,
                               uint32_t handover_class, uint64_t expected_epoch,
                               lv_op_id op, lv_slot_binding *out) {
    lv_slot_bind_spec spec;
    lv_slot_binding tmp;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.slot_id = slot_id;
    spec.provider = provider;
    spec.provider_kind = provider_kind;
    spec.handover_class = handover_class;
    spec.protocol_version = M3SH_PROTO_VERSION;
    spec.content_hash = M3SH_PROTO_CONTENT;
    spec.interface_hash = M3SH_PROTO_INTERFACE;
    spec.expected_slot_epoch = expected_epoch;
    spec.op = op;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    return e->slots->bind(e->slots->ctx, &spec,
                          out != NULL ? out : &tmp, &e->diag);
}

static inline lv_err m3sh_acquire(m3sh_env *e, uint64_t slot_id,
                                  lv_cell_id consumer, uint32_t flags,
                                  uint64_t expected_gen, uint64_t required_bgen,
                                  lv_slot_lease *out) {
    lv_slot_acquire_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.flags = flags;
    req.slot_id = slot_id;
    req.consumer = consumer;
    req.expected_binding_gen = expected_gen;
    req.required_backend_gen = required_bgen;
    return e->slots->acquire(e->slots->ctx, &req, out, &e->diag);
}

static inline lv_handover_control m3sh_ctl(lv_op_id op, lv_cell_id actor) {
    lv_handover_control c;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    c.op = op;
    c.actor = actor;
    c.auth_version = 7u;
    c.control_gen = 3u;
    c.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    c.evidence.version = 1u;
    c.evidence.digest = UINT64_C(0xC07);
    return c;
}

/* Fill a baseline declaration for a handover class. */
static inline void m3sh_fill_baseline(lv_handover_baseline_decl *b,
                                      uint32_t old_class) {
    memset(b, 0, sizeof(*b));
    b->struct_size = (uint32_t)sizeof(*b);
    if (old_class == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        b->format = 1u;
        b->digest_algo = (uint32_t)LVMPS_HANDOVER_DIGEST_FNV1A64;
        b->scope = (uint32_t)LV_HANDOVER_BASELINE_STATE;
    } else {
        b->format = 0u;
        b->digest_algo = (uint32_t)LVMPS_HANDOVER_DIGEST_NONE;
        b->scope = 0u;
    }
    b->exclusions = "none";
}

/* Fill an ordinary compatible declaration for the current binding. */
static inline void m3sh_fill_compat(const lv_slot_binding *b,
                                    lv_handover_compat *c,
                                    uint32_t new_class) {
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->flags = (uint32_t)LV_HANDOVER_COMPAT_NONE;
    c->old_mode = (uint32_t)LV_MODE_RESTRICTED;
    c->new_mode = (uint32_t)LV_MODE_RESTRICTED;
    c->old_handover_class = b->handover_class;
    c->new_handover_class = new_class;
    c->old_type_pin.struct_size = (uint32_t)sizeof(lv_type_pin);
    c->old_type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    c->old_type_pin.type_id = 0x101u;
    c->old_type_pin.type_version = 1u;
    c->old_type_pin.content_hash = UINT64_C(0xA11CE);
    c->new_type_pin = c->old_type_pin;
    c->old_auth_version = 11u;
    c->new_auth_version = 11u;
    c->old_constraint_version = 12u;
    c->new_constraint_version = 12u;
    c->old_disposal_version = 13u;
    c->new_disposal_version = 13u;
    c->old_protocol_version = b->protocol_version;
    c->new_protocol_version = b->protocol_version;
    c->old_protocol_content_hash = b->content_hash;
    c->new_protocol_content_hash = b->content_hash;
    c->old_protocol_interface_hash = b->interface_hash;
    c->new_protocol_interface_hash = b->interface_hash;
}

static inline void m3sh_fill_prepare(const lv_slot_binding *b,
                                     lv_handover_prepare *p,
                                     lv_cell_id candidate,
                                     uint32_t candidate_kind,
                                     uint32_t new_class,
                                     lv_handover_control ctl) {
    memset(p, 0, sizeof(*p));
    p->struct_size = (uint32_t)sizeof(*p);
    p->slot_id = b->slot_id;
    p->expected_binding_gen = b->binding_gen;
    p->candidate = candidate;
    p->candidate_kind = candidate_kind;
    p->handover_class = b->handover_class;
    m3sh_fill_compat(b, &p->compat, new_class);
    m3sh_fill_baseline(&p->baseline, b->handover_class);
    p->control = ctl;
    p->candidate_evidence = m3sh_ev(UINT64_C(0xCA4D));
}

/* Bind a slot to a direct provider with the standard protocol identity. */
static inline lv_err m3sh_setup_direct(m3sh_env *e, const char *key,
                                       lv_cell_id provider, uint64_t *out_slot,
                                       lv_slot_binding *out_binding) {
    lv_slot_binding b;
    lv_err err;
    err = m3sh_create_slot(e, key, "m3.demo", out_slot);
    if (err != LV_OK) {
        return err;
    }
    err = m3sh_bind(e, *out_slot, provider, (uint32_t)LV_PROVIDER_DIRECT,
                    (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 0u,
                    m3sh_op(1u), &b);
    if (err == LV_OK && out_binding != NULL) {
        *out_binding = b;
    }
    return err;
}

static inline lv_err m3sh_prepare(m3sh_env *e, const lv_slot_binding *b,
                                  lv_cell_id candidate, uint32_t new_class,
                                  lv_op_id op, lv_cell_id actor,
                                  lv_handover_prepare *spec_out,
                                  lv_handover_info *info_out) {
    lv_handover_prepare p;
    lv_handover_info info;
    lv_err err;
    m3sh_fill_prepare(b, &p, candidate, (uint32_t)LV_PROVIDER_DIRECT,
                      new_class, m3sh_ctl(op, actor));
    if (spec_out != NULL) {
        *spec_out = p;
    }
    memset(&info, 0, sizeof(info));
    err = e->handover->prepare(e->handover->ctx, &p, &info, &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

static inline lv_err m3sh_drain(m3sh_env *e, uint64_t handover_id,
                                lv_op_id op, lv_cell_id actor,
                                lv_handover_info *info_out) {
    lv_handover_control ctl = m3sh_ctl(op, actor);
    lv_handover_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    err = e->handover->drain(e->handover->ctx, handover_id, &ctl, &info,
                             &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

static inline lv_err m3sh_fence(m3sh_env *e, uint64_t handover_id,
                                lv_op_id op, lv_cell_id actor,
                                lv_handover_info *info_out) {
    lv_handover_fence f;
    lv_handover_info info;
    lv_err err;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.control = m3sh_ctl(op, actor);
    f.takeover_evidence = m3sh_ev(UINT64_C(0x7A4E));
    memset(&info, 0, sizeof(info));
    err = e->handover->fence(e->handover->ctx, handover_id, &f, &info,
                             &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

static inline lv_err m3sh_commit(m3sh_env *e, uint64_t handover_id,
                                 lv_op_id op, lv_cell_id actor,
                                 lv_handover_info *info_out) {
    lv_handover_commit c;
    lv_handover_info info;
    lv_err err;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    c.control = m3sh_ctl(op, actor);
    c.decision_op = m3sh_op(op.sequence + 1000u);
    c.decision_evidence = m3sh_ev(UINT64_C(0xDEC1));
    memset(&info, 0, sizeof(info));
    err = e->handover->commit(e->handover->ctx, handover_id, &c, &info,
                              &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

static inline lv_err m3sh_abort(m3sh_env *e, uint64_t handover_id,
                                lv_op_id op, lv_cell_id actor,
                                lv_handover_info *info_out) {
    lv_handover_abort a;
    lv_handover_info info;
    lv_err err;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    a.control = m3sh_ctl(op, actor);
    a.reason = LV_REASON_NOT_READY;
    a.candidate_stopped_evidence = m3sh_ev(UINT64_C(0x5709));
    a.cleanup_evidence = m3sh_ev(UINT64_C(0xC1EA));
    memset(&info, 0, sizeof(info));
    err = e->handover->abort(e->handover->ctx, handover_id, &a, &info,
                             &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

static inline lv_err m3sh_retire(m3sh_env *e, uint64_t handover_id,
                                 lv_op_id op, lv_cell_id actor,
                                 lv_handover_info *info_out) {
    lv_handover_retire r;
    lv_handover_info info;
    lv_err err;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.control = m3sh_ctl(op, actor);
    r.cleanup_evidence = m3sh_ev(UINT64_C(0xC1E4));
    memset(&info, 0, sizeof(info));
    err = e->handover->retire(e->handover->ctx, handover_id, &r, &info,
                              &e->diag);
    if (info_out != NULL) {
        *info_out = info;
    }
    return err;
}

#endif /* M3_SLOTS_TEST_UTIL_H */
