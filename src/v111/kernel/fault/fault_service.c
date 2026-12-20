/* lv-MPS v1.11 full fault facts: kplug.faults service (M6a.A).
 *
 * Implements LVMPS_FAULTS_OPS_SYMBOL ("lvmps_faults_ops_v1") and the M0 ->
 * M6a disposition helper declared in kernel/fault.h. Facts and audit records
 * are append-only; there is no delete/clear/suppress operation. The M0 minimal
 * log (cell/fault_log.c) is unchanged; ingest_minimal projects unseen M0
 * records as lossy MINIMAL_PROJECTION facts.
 *
 * Local report codec (LVMPS_FAULT_RECORD_VERSION_M6A, journal payload for
 * LV_LOG_KIND_FAULT): little-endian, no padding, fixed scalar order:
 *   magic u32 ("LFF1" = 0x3146464c), format u32 (=2), record_version u32,
 *   flags/mode/phase/reason/category/effect_state/default_action/actual_action/
 *   fallback_used (u32 each), fault_id/related_fault_id/boot_generation u64,
 *   subject/domain/task (3*u64 each), execution_generation u64, op (3*u64),
 *   commit_ref/boundary_ref/rule_ref/type_id/type_version/type_content_hash/
 *   checker_id_hash u64, checker_version/checker_flags u32,
 *   constraint_view_id/constraint_version/auth_ref/effect_ref/disposal_ref/
 *   outbox_ref/pending_ref/affected_inflight/affected_outbox/affected_pending/
 *   disposition_plugin_id_hash u64, disposition_plugin_version/path/api/
 *   report_state/report_durability/report_required u32, report_op u64,
 *   occurred_at (ns,boot u64), occurred_wall (i64 sec,u32 ns), response_deadline
 *   (ns,boot u64), report_deadline (ns,boot u64), component_id_hash u64,
 *   component_version u32, evidence_kind/version/flags u32, evidence_len u32 +
 *   bytes, detail_len u32 + bytes. The encoder is deterministic for a given
 *   fact. Its digest is an FNV-1a traceability value, not a security primitive.
 *
 * ASCII-only by contract.
 */
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include "../../internal/fault/fault_internal.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS_COMPONENT "lvmps.kernel.faults"
#define FS_COMPONENT_VERSION 1u
#define FS_MAGIC UINT32_C(0x3146464c)

const lv_faults_ops *lvmps_faults_ops_v1(void);

typedef struct fs_fact {
    lv_fault_fact f;
    uint8_t ev[LVMPS_FAULT_EVIDENCE_MAX];
    char detail[LVMPS_FAULT_DETAIL_MAX + 1u];
    uint32_t report_state;
    uint32_t report_durability;
    uint64_t report_op;
    uint32_t report_attempts;
    uint32_t last_store_outcome;
    uint32_t external_queued;
    uint32_t external_confirmed;
    uint64_t outbox_ref;
} fs_fact;

typedef struct fs_audit {
    lv_fault_audit_record a;
    uint8_t ev[LVMPS_FAULT_EVIDENCE_MAX];
    char source[LVMPS_FAULT_SOURCE_MAX + 1u];
    char detail[LVMPS_FAULT_DETAIL_MAX + 1u];
    char diag_component[64];
    char diag_detail[LVMPS_FAULT_DETAIL_MAX + 1u];
    char diag_location[64];
} fs_audit;

typedef struct fs_counters {
    uint64_t emit_rejected_full;
    uint64_t minimal_ingested;
    uint64_t plugin_invocations;
    uint64_t plugin_failures;
    uint64_t external_queued;
    uint64_t report_attempts_failed;
} fs_counters;

struct lv_faults {
    lv_faults_config cfg;
    pthread_mutex_t lock;
    fs_fact *facts;
    fs_audit *audits;
    uint32_t fact_count;
    uint32_t audit_count;
    uint64_t next_fault_id;
    uint64_t next_audit_id;
    uint64_t next_audit_boot;
    /* M10 C1: capacity reserved for gate-origin full-field facts (and their
     * DETECTED/report audits). Ordinary callers cannot consume these slots. */
    uint32_t gate_reserved_facts;
    uint32_t gate_reserved_audits;
    fs_counters ctr;
};

static uint32_t fs_fact_limit(const lv_faults *s, int use_reserved)
{
    if (use_reserved != 0) {
        return s->cfg.max_facts;
    }
    return s->cfg.max_facts - s->gate_reserved_facts;
}

static uint32_t fs_audit_limit(const lv_faults *s, int use_reserved)
{
    if (use_reserved != 0) {
        return s->cfg.max_audits;
    }
    return s->cfg.max_audits - s->gate_reserved_audits;
}

static lv_err fs_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail, uint32_t line)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->component = FS_COMPONENT;
        diag->component_version = FS_COMPONENT_VERSION;
        diag->detail = detail;
        diag->line = line;
    }
    return err;
}

static void fs_ok(lv_diag *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_OK;
        diag->reason = LV_REASON_NONE;
        diag->component = FS_COMPONENT;
        diag->component_version = FS_COMPONENT_VERSION;
    }
}

static int fs_mode_valid(uint32_t mode)
{
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

static int fs_phase_valid(uint32_t phase)
{
    return phase == (uint32_t)LV_FAULT_PHASE_BLOCKED ||
           phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
           phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN ||
           phase == (uint32_t)LV_FAULT_PHASE_BYPASS;
}

static int fs_action_valid(uint32_t a)
{
    return a >= (uint32_t)LV_FAULT_ACTION_BLOCK &&
           a <= (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED;
}

static int fs_evidence_ok(const lv_evidence *e, size_t max_len)
{
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (e->reserved != 0u) {
        return 0;
    }
    if (e->len > max_len) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return 1;
}

static void fs_copy_evidence(lv_evidence *dst, const lv_evidence *src,
                             uint8_t *buf, size_t max_len, uint32_t *out_len)
{
    memset(dst, 0, sizeof(*dst));
    dst->kind = src->kind;
    dst->version = src->version;
    dst->flags = src->flags;
    dst->len = src->len;
    if (src->len > 0u) {
        memcpy(buf, src->data, src->len);
        dst->data = buf;
        dst->digest = lvmps_fnv1a64(buf, src->len);
    } else {
        dst->data = NULL;
        dst->digest = 0u;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)src->len;
    }
}

static uint32_t fs_default_action(uint32_t category, uint32_t mode,
                                  uint32_t phase)
{
    int kc = (category & (uint32_t)LV_FAULT_CAT_KERNEL_COMPONENT) != 0u;
    int mp = (category & (uint32_t)LV_FAULT_CAT_METAPROCESS) != 0u;
    uint32_t kbits = category & (uint32_t)LV_FAULT_CAT_KERNEL_MASK;

    (void)mode; /* mode never exempts or relaxes the kernel default table */
    if (kc) {
        return (uint32_t)LV_FAULT_ACTION_RECOVER;
    }
    if (mp) {
        return (uint32_t)LV_FAULT_ACTION_REBUILD;
    }
    if (phase == (uint32_t)LV_FAULT_PHASE_BLOCKED) {
        if (kbits == 0u) {
            return (uint32_t)LV_FAULT_ACTION_BLOCK;
        }
        if ((kbits & ((uint32_t)LV_FAULT_CAT_AUTH_UNAVAILABLE |
                      (uint32_t)LV_FAULT_CAT_CHECKER_UNAVAILABLE |
                      (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED)) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED;
        }
        if ((kbits & (uint32_t)LV_FAULT_CAT_LIFECYCLE) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_TERMINATE;
        }
        if ((kbits & (uint32_t)LV_FAULT_CAT_HANDOVER) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_PENDING;
        }
        return (uint32_t)LV_FAULT_ACTION_BLOCK;
    }
    if (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN) {
        return (uint32_t)LV_FAULT_ACTION_PENDING;
    }
    /* EFFECTIVE / BYPASS are incident facts: isolate and report/pending. */
    return (uint32_t)LV_FAULT_ACTION_ISOLATE;
}

/* ------------------------------------------------------------- payload */
static void fs_w32(uint8_t *p, size_t *off, uint32_t v)
{
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        p[*off + i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    *off += 4u;
}

static void fs_w64(uint8_t *p, size_t *off, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[*off + i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    *off += 8u;
}

static void fs_wcell(uint8_t *p, size_t *off, const lv_cell_id *c)
{
    fs_w64(p, off, c->realm);
    fs_w64(p, off, c->instance);
    fs_w64(p, off, c->generation);
}

static void fs_wop(uint8_t *p, size_t *off, const lv_op_id *o)
{
    fs_w64(p, off, o->issuance_domain);
    fs_w64(p, off, o->boot_generation);
    fs_w64(p, off, o->sequence);
}

static size_t fs_payload_size(const fs_fact *sf)
{
    size_t n = 4u + 4u; /* magic + format */
    n += 11u * 4u;       /* record_version, flags, mode, phase, reason, category,
                            effect_state, default_action, actual_action,
                            fallback_used, reserved */
    n += 3u * 8u;        /* fault_id, related_fault_id, boot_generation */
    n += 9u * 8u;        /* subject, domain, task */
    n += 8u;             /* execution_generation */
    n += 3u * 8u;        /* op */
    n += 7u * 8u;        /* commit_ref..checker_id_hash */
    n += 2u * 4u;        /* checker_version, checker_flags */
    n += 10u * 8u;       /* constraint_view_id..affected_pending */
    n += 8u;             /* disposition_plugin_id_hash */
    n += 3u * 4u;        /* plugin version/path/api */
    n += 4u * 4u;        /* report_state/durability/required/reserved */
    n += 8u;             /* report_op */
    n += 16u;            /* occurred_at */
    n += 8u + 4u + 4u;   /* occurred_wall */
    n += 16u;            /* response_deadline */
    n += 16u;            /* report_deadline */
    n += 8u;             /* component_id_hash */
    n += 8u;             /* component_version + reserved */
    n += 3u * 4u;        /* evidence kind/version/flags */
    n += (size_t)sf->f.evidence.len + 4u;
    n += (size_t)strlen(sf->detail) + 4u;
    return n;
}

static uint8_t *fs_encode_payload(const fs_fact *sf, size_t *out_len)
{
    size_t need = fs_payload_size(sf);
    size_t off = 0u;
    uint8_t *p = (uint8_t *)malloc(need);
    size_t dl;
    if (p == NULL) {
        return NULL;
    }
    fs_w32(p, &off, (uint32_t)FS_MAGIC);
    fs_w32(p, &off, 2u);
    fs_w32(p, &off, (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A);
    fs_w32(p, &off, sf->f.flags);
    fs_w32(p, &off, sf->f.mode);
    fs_w32(p, &off, sf->f.phase);
    fs_w32(p, &off, sf->f.reason);
    fs_w32(p, &off, sf->f.category);
    fs_w32(p, &off, sf->f.effect_state);
    fs_w32(p, &off, sf->f.default_action);
    fs_w32(p, &off, sf->f.actual_action);
    fs_w32(p, &off, sf->f.fallback_used);
    fs_w32(p, &off, sf->f.reserved_effect);
    fs_w64(p, &off, sf->f.fault_id);
    fs_w64(p, &off, sf->f.related_fault_id);
    fs_w64(p, &off, sf->f.boot_generation);
    fs_wcell(p, &off, &sf->f.subject);
    fs_wcell(p, &off, &sf->f.domain);
    fs_wcell(p, &off, &sf->f.task);
    fs_w64(p, &off, sf->f.execution_generation);
    fs_wop(p, &off, &sf->f.op);
    fs_w64(p, &off, sf->f.commit_ref);
    fs_w64(p, &off, sf->f.boundary_ref);
    fs_w64(p, &off, sf->f.rule_ref);
    fs_w64(p, &off, sf->f.type_id);
    fs_w64(p, &off, sf->f.type_version);
    fs_w64(p, &off, sf->f.type_content_hash);
    fs_w64(p, &off, sf->f.checker_id_hash);
    fs_w32(p, &off, sf->f.checker_version);
    fs_w32(p, &off, sf->f.checker_flags);
    fs_w64(p, &off, sf->f.constraint_view_id);
    fs_w64(p, &off, sf->f.constraint_version);
    fs_w64(p, &off, sf->f.auth_ref);
    fs_w64(p, &off, sf->f.effect_ref);
    fs_w64(p, &off, sf->f.disposal_ref);
    fs_w64(p, &off, sf->f.outbox_ref);
    fs_w64(p, &off, sf->f.pending_ref);
    fs_w64(p, &off, sf->f.affected_inflight);
    fs_w64(p, &off, sf->f.affected_outbox);
    fs_w64(p, &off, sf->f.affected_pending);
    fs_w64(p, &off, sf->f.disposition_plugin_id_hash);
    fs_w32(p, &off, sf->f.disposition_plugin_version);
    fs_w32(p, &off, sf->f.disposition_plugin_path);
    fs_w32(p, &off, sf->f.disposition_plugin_api);
    fs_w32(p, &off, sf->report_state);
    fs_w32(p, &off, sf->report_durability);
    fs_w32(p, &off, sf->f.report_required);
    fs_w32(p, &off, 0u);
    fs_w64(p, &off, sf->report_op);
    fs_w64(p, &off, sf->f.occurred_at.ns);
    fs_w64(p, &off, sf->f.occurred_at.boot_generation);
    fs_w64(p, &off, (uint64_t)sf->f.occurred_wall.seconds);
    fs_w32(p, &off, sf->f.occurred_wall.nanos);
    fs_w32(p, &off, 0u);
    fs_w64(p, &off, sf->f.response_deadline.ns);
    fs_w64(p, &off, sf->f.response_deadline.boot_generation);
    fs_w64(p, &off, sf->f.report_deadline.ns);
    fs_w64(p, &off, sf->f.report_deadline.boot_generation);
    fs_w64(p, &off, sf->f.component_id_hash);
    fs_w32(p, &off, sf->f.component_version);
    fs_w32(p, &off, 0u);
    fs_w32(p, &off, sf->f.evidence.kind);
    fs_w32(p, &off, sf->f.evidence.version);
    fs_w32(p, &off, sf->f.evidence.flags);
    fs_w32(p, &off, (uint32_t)sf->f.evidence.len);
    if (sf->f.evidence.len > 0u) {
        memcpy(p + off, sf->ev, sf->f.evidence.len);
        off += sf->f.evidence.len;
    }
    dl = strlen(sf->detail);
    fs_w32(p, &off, (uint32_t)dl);
    if (dl > 0u) {
        memcpy(p + off, sf->detail, dl);
        off += dl;
    }
    *out_len = off;
    return p;
}

/* -------------------------------------------------------------- helpers */
static uint64_t fs_boot(const lv_faults *s, const lv_mono_time *now)
{
    if (now != NULL && now->boot_generation != 0u) {
        return now->boot_generation;
    }
    return lvmps_boot_generation();
}

static int fs_clock(lv_faults *s, lv_mono_time *out)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    if (s->cfg.clock != NULL) {
        if (s->cfg.clock(s->cfg.clock_ctx, &now) != LV_OK) {
            return 0;
        }
    } else if (lvmps_clock_mono(&now) != LV_OK) {
        return 0;
    }
    if (now.boot_generation == 0u) {
        return 0;
    }
    *out = now;
    return 1;
}

static lv_err fs_fault_find(const lv_faults *s, uint64_t fault_id,
                            uint32_t *out_idx)
{
    uint32_t i;
    if (fault_id == 0u) {
        return LV_E_STALE_HANDLE;
    }
    for (i = 0u; i < s->fact_count; ++i) {
        if (s->facts[i].f.fault_id == fault_id) {
            if (out_idx != NULL) {
                *out_idx = i;
            }
            return LV_OK;
        }
    }
    return LV_E_STALE_HANDLE;
}

static void fs_fact_out(const fs_fact *sf, lv_fault_fact *out)
{
    memset(out, 0, sizeof(*out));
    *out = sf->f;
    out->report_state = sf->report_state;
    out->report_durability = sf->report_durability;
    out->report_op = sf->report_op;
    out->detail = sf->detail[0] != '\0' ? sf->detail : NULL;
    out->evidence.data = sf->f.evidence.len > 0u ? sf->ev : NULL;
}

static void fs_audit_out(const fs_audit *sa, lv_fault_audit_record *out)
{
    memset(out, 0, sizeof(*out));
    *out = sa->a;
    out->evidence.data = sa->a.evidence.len > 0u ? sa->ev : NULL;
    out->source = sa->source[0] != '\0' ? sa->source : NULL;
    out->detail = sa->detail[0] != '\0' ? sa->detail : NULL;
    out->diag.component = sa->diag_component[0] != '\0'
                              ? sa->diag_component
                              : NULL;
    out->diag.detail = sa->diag_detail[0] != '\0' ? sa->diag_detail : NULL;
    out->diag.location = sa->diag_location[0] != '\0' ? sa->diag_location
                                                        : NULL;
}

static uint64_t fs_next_audit_seq(const lv_faults *s, uint64_t fault_id)
{
    uint64_t seq = 0u;
    uint32_t i;
    for (i = 0u; i < s->audit_count; ++i) {
        if (s->audits[i].a.fault_id == fault_id &&
            s->audits[i].a.sequence > seq) {
            seq = s->audits[i].a.sequence;
        }
    }
    return seq + 1u;
}

typedef struct fs_audit_args {
    uint32_t kind;
    uint32_t action;
    uint32_t outcome;
    uint64_t fault_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t plugin_path;
    uint32_t attempts;
    uint32_t fallback_used;
    uint32_t report_state;
    uint32_t report_durability;
    uint32_t persisted;
    uint64_t outbox_ref;
    uint64_t report_op;
    lv_op_id op;
    lv_cell_id subject;
    const lv_evidence *evidence;
    const char *source;
    const char *detail;
    const lv_diag *diag;
    uint32_t line;
} fs_audit_args;

static lv_err fs_append_audit_locked(lv_faults *s, const fs_audit_args *a,
                                     lv_fault_audit_record *out, lv_diag *diag,
                                     int use_reserved)
{
    fs_audit *sa;
    uint64_t id;
    lv_mono_time now;
    lv_wall_time wall;
    uint32_t idx;
    uint32_t line = a->line != 0u ? a->line : __LINE__;

    if (a->kind < (uint32_t)LV_FAULT_AUDIT_DETECTED ||
        a->kind > (uint32_t)LV_FAULT_AUDIT_RESOLVED) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (fs_fault_find(s, a->fault_id, &idx) != LV_OK) {
        return fs_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_FAULT_DETAIL_UNKNOWN, line);
    }
    if (a->action > (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED ||
        a->outcome > (uint32_t)LV_DISPOSAL_FAILED ||
        a->fallback_used > 1u || a->persisted > 1u ||
        a->plugin_path > (uint32_t)LV_DISPOSAL_SLOW ||
        a->report_state > (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (a->evidence != NULL && !fs_evidence_ok(a->evidence,
                                               LVMPS_FAULT_EVIDENCE_MAX)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (a->source != NULL && strlen(a->source) > LVMPS_FAULT_SOURCE_MAX) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (a->detail != NULL && strlen(a->detail) > LVMPS_FAULT_DETAIL_MAX) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (a->diag != NULL &&
        ((a->diag->component != NULL &&
          strlen(a->diag->component) >= sizeof(sa->diag_component)) ||
         (a->diag->detail != NULL &&
          strlen(a->diag->detail) > LVMPS_FAULT_DETAIL_MAX) ||
         (a->diag->location != NULL &&
          strlen(a->diag->location) >= sizeof(sa->diag_location)))) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (s->audit_count >= fs_audit_limit(s, use_reserved)) {
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_FAULT_DETAIL_CAPACITY, line);
    }
    if (!fs_clock(s, &now)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    memset(&wall, 0, sizeof(wall));
    (void)lvmps_clock_wall(&wall);
    sa = &s->audits[s->audit_count];
    memset(sa, 0, sizeof(*sa));
    id = s->next_audit_id;
    if (id == 0u) {
        id = 1u;
    }
    s->next_audit_id = id + 1u;
    if (s->next_audit_id == 0u) {
        s->next_audit_id = 1u;
    }
    sa->a.struct_size = (uint32_t)sizeof(sa->a);
    sa->a.kind = a->kind;
    sa->a.action = a->action;
    sa->a.outcome = a->outcome;
    sa->a.audit_id = id;
    sa->a.fault_id = a->fault_id;
    sa->a.sequence = fs_next_audit_seq(s, a->fault_id);
    sa->a.boot_generation = fs_boot(s, &now);
    sa->a.plugin_id_hash = a->plugin_id_hash;
    sa->a.plugin_version = a->plugin_version;
    sa->a.plugin_path = a->plugin_path;
    sa->a.attempts = a->attempts;
    sa->a.fallback_used = a->fallback_used;
    sa->a.report_state = a->report_state;
    sa->a.report_durability = a->report_durability;
    sa->a.persisted = a->persisted;
    sa->a.outbox_ref = a->outbox_ref;
    sa->a.report_op = a->report_op;
    sa->a.op = a->op;
    sa->a.subject = a->subject;
    sa->a.occurred_at = now;
    sa->a.occurred_wall = wall;
    if (a->evidence != NULL) {
        fs_copy_evidence(&sa->a.evidence, a->evidence, sa->ev,
                         LVMPS_FAULT_EVIDENCE_MAX, NULL);
    }
    if (a->source != NULL && a->source[0] != '\0') {
        (void)snprintf(sa->source, sizeof(sa->source), "%s", a->source);
        sa->a.source = sa->source;
    }
    if (a->detail != NULL && a->detail[0] != '\0') {
        (void)snprintf(sa->detail, sizeof(sa->detail), "%s", a->detail);
        sa->a.detail = sa->detail;
    }
    if (a->diag != NULL) {
        sa->a.diag = *a->diag;
        if (a->diag->component != NULL) {
            (void)snprintf(sa->diag_component, sizeof(sa->diag_component),
                           "%s", a->diag->component);
        }
        if (a->diag->detail != NULL) {
            (void)snprintf(sa->diag_detail, sizeof(sa->diag_detail), "%s",
                           a->diag->detail);
        }
        if (a->diag->location != NULL) {
            (void)snprintf(sa->diag_location, sizeof(sa->diag_location), "%s",
                           a->diag->location);
        }
        sa->a.diag.component = sa->diag_component[0] != '\0'
                                   ? sa->diag_component
                                   : NULL;
        sa->a.diag.detail = sa->diag_detail[0] != '\0' ? sa->diag_detail
                                                        : NULL;
        sa->a.diag.location = sa->diag_location[0] != '\0'
                                  ? sa->diag_location
                                  : NULL;
    }
    s->audit_count += 1u;
    if (out != NULL) {
        fs_audit_out(sa, out);
    }
    return LV_OK;
}

static uint32_t fs_report_state_valid_for_input(uint32_t st)
{
    return st <= (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED;
}

/* ------------------------------------------------------------- report */
static uint32_t fs_map_store_report(lv_err err,
                                    const lv_store_log_append_result *out,
                                    uint32_t outcome_valid, uint32_t required,
                                    uint32_t *out_achieved)
{
    if (out_achieved != NULL) {
        *out_achieved = 0u;
    }
    if (err == LV_OK) {
        if (outcome_valid &&
            out->outcome == (uint32_t)LV_STORE_OUTCOME_COMPLETED &&
            out->persisted == 1u && out->achieved_durability >= required &&
            out->achieved_durability >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
            if (out_achieved != NULL) {
                *out_achieved = out->achieved_durability;
            }
            return (uint32_t)LV_FAULT_REPORT_PERSISTED;
        }
        return (uint32_t)LV_FAULT_REPORT_UNRECORDED;
    }
    if (err == LV_E_OUT_OF_SCOPE) {
        return (uint32_t)LV_FAULT_REPORT_UNRECORDED;
    }
    if (outcome_valid &&
        out->outcome == (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED) {
        return (uint32_t)LV_FAULT_REPORT_FAILED;
    }
    if (outcome_valid && out->outcome == (uint32_t)LV_STORE_OUTCOME_UNKNOWN) {
        return (uint32_t)LV_FAULT_REPORT_UNRECORDED;
    }
    return (uint32_t)LV_FAULT_REPORT_UNRECORDED;
}

static void fs_report_event_side_effects(fs_fact *sf, uint32_t kind,
                                         uint32_t report_state,
                                         uint32_t report_durability,
                                         uint32_t persisted, uint64_t report_op,
                                         uint64_t outbox_ref)
{
    (void)persisted;
    switch (kind) {
    case LV_FAULT_AUDIT_REPORT_QUEUED:
        sf->report_state = (uint32_t)LV_FAULT_REPORT_QUEUED;
        sf->report_attempts += 1u;
        break;
    case LV_FAULT_AUDIT_REPORT_PERSISTED:
        sf->report_state = (uint32_t)LV_FAULT_REPORT_PERSISTED;
        sf->report_durability = report_durability;
        if (report_op != 0u) {
            sf->report_op = report_op;
        }
        sf->f.flags &= ~(uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED;
        sf->report_attempts += 1u;
        break;
    case LV_FAULT_AUDIT_REPORT_UNRECORDED:
        sf->report_state = (uint32_t)LV_FAULT_REPORT_UNRECORDED;
        sf->f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED;
        sf->report_attempts += 1u;
        break;
    case LV_FAULT_AUDIT_REPORT_FAILED:
        sf->report_state = (uint32_t)LV_FAULT_REPORT_FAILED;
        sf->f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED;
        sf->report_attempts += 1u;
        break;
    case LV_FAULT_AUDIT_EXTERNAL_QUEUED:
        sf->external_queued = 1u;
        sf->report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_QUEUED;
        sf->f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_EXTERNAL_REPORT_QUEUED;
        if (outbox_ref != 0u) {
            sf->outbox_ref = outbox_ref;
            sf->f.outbox_ref = outbox_ref;
        }
        break;
    case LV_FAULT_AUDIT_EXTERNAL_RESULT:
        if (report_state == (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED) {
            sf->external_confirmed = 1u;
            sf->report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED;
        } else if (report_state == (uint32_t)LV_FAULT_REPORT_EXTERNAL_UNKNOWN) {
            sf->report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_UNKNOWN;
        } else if (report_state == (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED) {
            sf->report_state = (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED;
        }
        if (outbox_ref != 0u) {
            sf->outbox_ref = outbox_ref;
            sf->f.outbox_ref = outbox_ref;
        }
        break;
    default:
        break;
    }
}

static lv_err fs_attempt_report_locked(lv_faults *s, fs_fact *sf,
                                       lv_store_outcome *out_outcome,
                                       uint32_t *out_outcome_valid,
                                       lv_diag *diag, int use_reserved)
{
    uint32_t required = s->cfg.report_policy.required_durability;
    uint32_t state;
    uint32_t achieved = 0u;
    uint32_t persisted = 0u;
    uint32_t outcome_valid = 0u;
    lv_store_outcome sout;
    lv_store_log_append_result ares;
    lv_store_log_append spec;
    lv_diag sdiag;
    uint8_t *payload = NULL;
    size_t plen = 0u;
    lv_err err = LV_OK;
    uint32_t audit_state;
    const char *detail;
    fs_audit_args aa;

    memset(&sout, 0, sizeof(sout));
    memset(&ares, 0, sizeof(ares));
    memset(&sdiag, 0, sizeof(sdiag));
    if (out_outcome != NULL) {
        *out_outcome = (lv_store_outcome)0;
    }
    if (out_outcome_valid != NULL) {
        *out_outcome_valid = 0u;
    }
    if (s->cfg.store == NULL || s->cfg.store->append_log == NULL ||
        s->cfg.store_handle == NULL ||
        required == (uint32_t)LV_AT0_CONTEXT ||
        required > (uint32_t)LV_AT4_CROSS_REPO) {
        state = (uint32_t)LV_FAULT_REPORT_UNRECORDED;
        detail = LVMPS_FAULT_DETAIL_REPORT_UNRECORDED;
    } else {
        payload = fs_encode_payload(sf, &plen);
        if (payload == NULL) {
            state = (uint32_t)LV_FAULT_REPORT_FAILED;
            detail = LVMPS_FAULT_DETAIL_REPORT_UNRECORDED;
        } else {
            memset(&spec, 0, sizeof(spec));
            spec.struct_size = (uint32_t)sizeof(spec);
            spec.writer_id = s->cfg.writer_id;
            spec.kind = (uint32_t)LV_LOG_KIND_FAULT;
            spec.op = sf->f.op;
            spec.subject = sf->f.subject;
            spec.payload.ptr = payload;
            spec.payload.len = plen;
            spec.required_durability = required;
            ares.struct_size = (uint32_t)sizeof(ares);
            err = s->cfg.store->append_log(s->cfg.store_handle, &spec, &ares,
                                           &sdiag);
            free(payload);
            outcome_valid = 1u;
            sout = (lv_store_outcome)ares.outcome;
            state = fs_map_store_report(err, &ares, outcome_valid, required,
                                        &achieved);
            if (out_outcome != NULL) {
                *out_outcome = sout;
            }
            if (out_outcome_valid != NULL) {
                *out_outcome_valid = outcome_valid;
            }
            if (state == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
                detail = "fault.report_persisted";
                persisted = 1u;
                sf->report_durability = achieved;
                if (ares.sequence != 0u) {
                    sf->report_op = ares.sequence;
                }
            } else if (state == (uint32_t)LV_FAULT_REPORT_FAILED) {
                detail = LVMPS_FAULT_DETAIL_REPORT_UNRECORDED;
            } else {
                detail = LVMPS_FAULT_DETAIL_REPORT_UNRECORDED;
            }
        }
    }
    if (payload == NULL && state == (uint32_t)LV_FAULT_REPORT_FAILED) {
        detail = LVMPS_FAULT_DETAIL_REPORT_UNRECORDED;
    }
    /* Append the report result audit (best effort if the audit table is
     * full; the internal report state is still tracked and never claims
     * persistence without the store result). */
    if (state == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
        audit_state = (uint32_t)LV_FAULT_AUDIT_REPORT_PERSISTED;
    } else if (state == (uint32_t)LV_FAULT_REPORT_FAILED) {
        audit_state = (uint32_t)LV_FAULT_AUDIT_REPORT_FAILED;
    } else {
        audit_state = (uint32_t)LV_FAULT_AUDIT_REPORT_UNRECORDED;
    }
    memset(&aa, 0, sizeof(aa));
    aa.kind = audit_state;
    aa.action = (uint32_t)LV_FAULT_ACTION_REPORT;
    aa.fault_id = sf->f.fault_id;
    aa.report_state = state;
    aa.report_durability = persisted != 0u ? achieved : 0u;
    aa.persisted = persisted;
    aa.report_op = sf->report_op;
    aa.op = sf->f.op;
    aa.subject = sf->f.subject;
    aa.source = "faults.report";
    aa.detail = detail;
    aa.diag = &sdiag;
    (void)fs_append_audit_locked(s, &aa, NULL, NULL, use_reserved);
    fs_report_event_side_effects(sf, audit_state, state,
                                 persisted != 0u ? achieved : 0u, persisted,
                                 sf->report_op, 0u);
    if (persisted == 0u) {
        sf->f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED;
    } else {
        sf->f.flags &= ~(uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED;
    }
    if (diag != NULL) {
        if (state == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
            fs_ok(diag);
        } else {
            fs_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                    LVMPS_FAULT_DETAIL_REPORT_UNRECORDED, __LINE__);
        }
    }
    return state == (uint32_t)LV_FAULT_REPORT_PERSISTED ? LV_OK : LV_E_NOT_READY;
}

/* ---------------------------------------------------------------- emit */
static lv_err fs_validate_fact(const lv_fault_fact *f, lv_diag *diag,
                               uint32_t line)
{
    if (f->struct_size != (uint32_t)sizeof(*f) ||
        f->record_version != (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A ||
        (f->flags & (uint32_t)LV_FAULT_FACT_FLAG_RESERVED_MASK) != 0u ||
        f->reserved_effect != 0u || f->reserved0 != 0u ||
        f->reserved1 != 0u || f->reserved2 != 0u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (!fs_mode_valid(f->mode) || !fs_phase_valid(f->phase) ||
        f->reason > (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED ||
        f->category == 0u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->effect_state > (uint32_t)LV_FAULT_EFFECT_UNKNOWN) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if ((f->phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
         f->effect_state != (uint32_t)LV_FAULT_EFFECT_NO) ||
        ((f->phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
          f->phase == (uint32_t)LV_FAULT_PHASE_BYPASS) &&
         f->effect_state != (uint32_t)LV_FAULT_EFFECT_OCCURRED) ||
        (f->phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
         f->effect_state != (uint32_t)LV_FAULT_EFFECT_UNKNOWN)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (!fs_action_valid(f->default_action) ||
        f->default_action !=
            fs_default_action(f->category, f->mode, f->phase)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->actual_action != (uint32_t)LV_FAULT_ACTION_NONE &&
        !fs_action_valid(f->actual_action)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->fallback_used > 1u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->fallback_used == 1u &&
        (f->actual_action != f->default_action ||
         (f->flags & (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED) == 0u)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    /* BYPASS flag (effect happened) must agree with the phase: EFFECTIVE /
     * BYPASS always carry it (set by emit), and other phases never do. */
    if (f->phase != (uint32_t)LV_FAULT_PHASE_EFFECTIVE &&
        f->phase != (uint32_t)LV_FAULT_PHASE_BYPASS &&
        (f->flags & (uint32_t)LV_FAULT_FACT_FLAG_BYPASS) != 0u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (!lvmps_cell_id_valid(f->subject)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (!lvmps_cell_id_valid(f->domain)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->task.realm != 0u || f->task.instance != 0u ||
        f->task.generation != 0u) {
        if (!lvmps_cell_id_valid(f->task)) {
            return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS, line);
        }
    }
    if (f->op.issuance_domain != 0u || f->op.boot_generation != 0u ||
        f->op.sequence != 0u) {
        if (!lvmps_op_id_valid(f->op)) {
            return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS, line);
        }
    }
    if (!fs_evidence_ok(&f->evidence, LVMPS_FAULT_EVIDENCE_MAX)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->detail != NULL && strlen(f->detail) > LVMPS_FAULT_DETAIL_MAX) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->disposition_plugin_id_hash == 0u &&
        (f->disposition_plugin_version != 0u ||
         f->disposition_plugin_path != 0u ||
         f->disposition_plugin_api != 0u)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (f->disposition_plugin_path >
        (uint32_t)LV_DISPOSAL_SLOW) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    return LV_OK;
}

static lv_err emit_locked(lv_faults *s, const lv_fault_fact *fact,
                          lv_fault_fact *out, lv_diag *diag, uint32_t line,
                          int use_reserved)
{
    fs_fact *sf;
    lv_fault_fact in;
    lv_mono_time now;
    lv_wall_time wall;
    uint32_t idx;
    uint64_t id;
    lv_err err;
    fs_audit_args aa;

    if (s == NULL || fact == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    in = *fact;
    err = fs_validate_fact(&in, diag, line);
    if (err != LV_OK) {
        return err;
    }
    if (in.related_fault_id != 0u &&
        fs_fault_find(s, in.related_fault_id, NULL) != LV_OK) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (!fs_clock(s, &now)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, line);
    }
    if (s->fact_count >= fs_fact_limit(s, use_reserved)) {
        s->ctr.emit_rejected_full += 1u;
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_FAULT_LOG_FULL,
                       LVMPS_FAULT_DETAIL_CAPACITY, line);
    }
    if (s->audit_count >= fs_audit_limit(s, use_reserved)) {
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_FAULT_DETAIL_CAPACITY, line);
    }
    memset(&wall, 0, sizeof(wall));
    (void)lvmps_clock_wall(&wall);
    idx = s->fact_count;
    sf = &s->facts[idx];
    memset(sf, 0, sizeof(*sf));
    id = s->next_fault_id;
    if (id == 0u) {
        id = 1u;
    }
    s->next_fault_id = id + 1u;
    if (s->next_fault_id == 0u) {
        s->next_fault_id = 1u;
    }
    sf->f = in;
    sf->f.struct_size = (uint32_t)sizeof(sf->f);
    sf->f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    sf->f.fault_id = id;
    sf->f.boot_generation = fs_boot(s, &now);
    sf->f.occurred_at = now;
    sf->f.occurred_wall = wall;
    sf->f.reserved_effect = 0u;
    sf->f.reserved0 = 0u;
    sf->f.reserved1 = 0u;
    sf->f.reserved2 = 0u;
    sf->f.report_required = s->cfg.report_policy.required_durability;
    sf->f.fault_id = id;
    if (sf->f.phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        sf->f.phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        sf->f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
    }
    if (sf->f.related_fault_id != 0u) {
        sf->f.flags |= 0u;
    }
    sf->f.evidence.data = NULL;
    sf->f.evidence.len = in.evidence.len;
    fs_copy_evidence(&sf->f.evidence, &in.evidence, sf->ev,
                     LVMPS_FAULT_EVIDENCE_MAX, NULL);
    if (in.detail != NULL && in.detail[0] != '\0') {
        (void)snprintf(sf->detail, sizeof(sf->detail), "%s", in.detail);
        sf->f.detail = sf->detail;
        sf->f.detail_hash = lvmps_fnv1a64(sf->detail, strlen(sf->detail));
    } else {
        sf->detail[0] = '\0';
        sf->f.detail = NULL;
        sf->f.detail_hash = 0u;
    }
    sf->report_state = (uint32_t)LV_FAULT_REPORT_QUEUED;
    sf->report_durability = 0u;
    sf->report_op = 0u;
    sf->report_attempts = 0u;
    sf->f.report_state = sf->report_state;
    sf->f.report_durability = 0u;
    sf->f.report_op = 0u;
    s->fact_count = idx + 1u;

    /* DETECTED audit (kernel generated). Guaranteed by the pre-check above. */
    memset(&aa, 0, sizeof(aa));
    aa.kind = (uint32_t)LV_FAULT_AUDIT_DETECTED;
    aa.action = sf->f.default_action;
    aa.fault_id = sf->f.fault_id;
    aa.op = sf->f.op;
    aa.subject = sf->f.subject;
    aa.evidence = &sf->f.evidence;
    aa.source = "faults.emit";
    aa.detail = sf->f.detail;
    (void)fs_append_audit_locked(s, &aa, NULL, NULL, use_reserved);

    /* Local report attempt (bounded, never claims durability it did not get). */
    (void)fs_attempt_report_locked(s, sf, NULL, NULL, NULL, use_reserved);
    sf->f.report_state = sf->report_state;
    sf->f.report_durability = sf->report_durability;
    sf->f.report_op = sf->report_op;
    if (out != NULL) {
        fs_fact_out(sf, out);
    }
    fs_ok(diag);
    return LV_OK;
}

/* ------------------------------------------------------------------ api */
static lv_err op_open(void *ctx, const lv_faults_config *cfg,
                      lv_faults **out, lv_diag *diag)
{
    lv_faults *s;
    fs_fact *facts;
    fs_audit *audits;
    size_t fact_bytes;
    size_t audit_bytes;
    uint32_t i;
    (void)ctx;

    if (cfg == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    *out = NULL;
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u || cfg->reserved2 != 0u || cfg->arena == NULL ||
        cfg->writer_id == 0u || cfg->max_facts < 1u || cfg->max_audits < 1u ||
        cfg->max_pending_reports < 1u || cfg->clock == NULL ||
        (cfg->store != NULL && cfg->store_handle == NULL) ||
        (cfg->store != NULL &&
         (cfg->store->api_version != LVMPS_STORE_API_VERSION ||
          cfg->store->append_log == NULL))) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (cfg->report_policy.struct_size !=
            (uint32_t)sizeof(cfg->report_policy) ||
        (cfg->report_policy.flags &
         ~(uint32_t)LV_FAULT_REPORT_POLICY_FLAG_EXTERNAL_ALLOWED) != 0u ||
        cfg->report_policy.required_durability >
            (uint32_t)LV_AT4_CROSS_REPO ||
        cfg->report_policy.batch_limit < 1u ||
        cfg->report_policy.max_pending < 1u ||
        cfg->report_policy.reserved != 0u ||
        cfg->report_policy.reserved2 != 0u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    fact_bytes = (size_t)cfg->max_facts * sizeof(fs_fact);
    audit_bytes = (size_t)cfg->max_audits * sizeof(fs_audit);
    if (fact_bytes / sizeof(fs_fact) != (size_t)cfg->max_facts ||
        audit_bytes / sizeof(fs_audit) != (size_t)cfg->max_audits) {
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_FAULT_DETAIL_CAPACITY, __LINE__);
    }
    facts = (fs_fact *)calloc(cfg->max_facts, sizeof(*facts));
    audits = (fs_audit *)calloc(cfg->max_audits, sizeof(*audits));
    s = (lv_faults *)calloc(1u, sizeof(*s));
    if (facts == NULL || audits == NULL || s == NULL) {
        free(facts);
        free(audits);
        free(s);
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_FAULT_DETAIL_CAPACITY, __LINE__);
    }
    if (pthread_mutex_init(&s->lock, NULL) != 0) {
        free(facts);
        free(audits);
        free(s);
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    s->cfg = *cfg;
    s->facts = facts;
    s->audits = audits;
    s->fact_count = 0u;
    s->audit_count = 0u;
    s->gate_reserved_facts = 0u;
    s->gate_reserved_audits = 0u;
    s->next_fault_id = 1u;
    s->next_audit_id = 1u;
    s->next_audit_boot = 0u;
    for (i = 0u; i < cfg->max_facts; ++i) {
        s->facts[i].report_state = (uint32_t)LV_FAULT_REPORT_NONE;
    }
    *out = s;
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_close(lv_faults *faults, lv_diag *diag)
{
    if (faults == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    (void)pthread_mutex_destroy(&faults->lock);
    free(faults->facts);
    free(faults->audits);
    free(faults);
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_emit(lv_faults *faults, const lv_fault_fact *fact,
                      lv_fault_fact *out, lv_diag *diag)
{
    lv_err err;
    if (faults == NULL || fact == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&faults->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    err = emit_locked(faults, fact, out, diag, __LINE__, 0);
    (void)pthread_mutex_unlock(&faults->lock);
    return err;
}

/* ------------------------------------------------- M10 C1 gate reservation */

lv_err lvmps_faults_internal_reserve_gate(lv_faults *faults,
                                          uint32_t reserved_facts,
                                          uint32_t reserved_audits,
                                          lv_diag *diag)
{
    lv_err err = LV_OK;

    if (faults == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&faults->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (faults->fact_count != 0u || faults->audit_count != 0u) {
        err = fs_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_FAULT_DETAIL_NOT_READY, __LINE__);
    } else if (reserved_facts > faults->cfg.max_facts ||
               reserved_audits > faults->cfg.max_audits) {
        err = fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_FAULT_DETAIL_CAPACITY, __LINE__);
    } else if (reserved_facts > 0u && reserved_audits < reserved_facts) {
        err = fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    } else {
        faults->gate_reserved_facts = reserved_facts;
        faults->gate_reserved_audits = reserved_audits;
        fs_ok(diag);
    }
    (void)pthread_mutex_unlock(&faults->lock);
    return err;
}

lv_err lvmps_faults_internal_emit_gate(lv_faults *faults,
                                       const lv_fault_fact *fact,
                                       lv_fault_fact *out, lv_diag *diag)
{
    lv_err err;

    if (faults == NULL || fact == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&faults->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    err = emit_locked(faults, fact, out, diag, __LINE__, 1);
    (void)pthread_mutex_unlock(&faults->lock);
    return err;
}

static lv_err op_append_audit(lv_faults *faults,
                              const lv_fault_audit_record *record,
                              lv_fault_audit_record *out, lv_diag *diag)
{
    fs_audit_args aa;
    lv_err err;
    uint32_t idx;
    if (faults == NULL || record == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (record->struct_size != (uint32_t)sizeof(*record) ||
        record->reserved0 != 0u || record->reserved1 != 0u) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&faults->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    memset(&aa, 0, sizeof(aa));
    aa.kind = record->kind;
    aa.action = record->action;
    aa.outcome = record->outcome;
    aa.fault_id = record->fault_id;
    aa.plugin_id_hash = record->plugin_id_hash;
    aa.plugin_version = record->plugin_version;
    aa.plugin_path = record->plugin_path;
    aa.attempts = record->attempts;
    aa.fallback_used = record->fallback_used;
    aa.report_state = record->report_state;
    aa.report_durability = record->report_durability;
    aa.persisted = record->persisted;
    aa.outbox_ref = record->outbox_ref;
    aa.report_op = record->report_op;
    aa.op = record->op;
    aa.subject = record->subject;
    aa.evidence = &record->evidence;
    aa.source = record->source;
    aa.detail = record->detail;
    aa.diag = &record->diag;
    aa.line = __LINE__;
    if (record->persisted > 1u ||
        record->fallback_used > 1u ||
        !fs_report_state_valid_for_input(record->report_state)) {
        (void)pthread_mutex_unlock(&faults->lock);
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    err = fs_append_audit_locked(faults, &aa, out, diag, 0);
    if (err == LV_OK) {
        if (fs_fault_find(faults, record->fault_id, &idx) == LV_OK) {
            fs_report_event_side_effects(
                &faults->facts[idx], record->kind, record->report_state,
                record->report_durability, record->persisted,
                record->report_op, record->outbox_ref);
            faults->facts[idx].f.report_state =
                faults->facts[idx].report_state;
            faults->facts[idx].f.report_durability =
                faults->facts[idx].report_durability;
            faults->facts[idx].f.report_op = faults->facts[idx].report_op;
            if (record->kind == (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT) {
                faults->ctr.plugin_invocations += 1u;
            } else if (record->kind ==
                       (uint32_t)LV_FAULT_AUDIT_PLUGIN_FAILED) {
                faults->ctr.plugin_failures += 1u;
            } else if (record->kind ==
                       (uint32_t)LV_FAULT_AUDIT_EXTERNAL_QUEUED) {
                faults->ctr.external_queued += 1u;
            } else if (record->kind ==
                       (uint32_t)LV_FAULT_AUDIT_REPORT_FAILED) {
                faults->ctr.report_attempts_failed += 1u;
            }
        }
    }
    (void)pthread_mutex_unlock(&faults->lock);
    return err;
}

static lv_err op_get_fact(const lv_faults *faults, uint32_t index,
                          lv_fault_fact *out, lv_diag *diag)
{
    lv_faults *s = (lv_faults *)faults;
    if (s == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (index >= s->fact_count) {
        (void)pthread_mutex_unlock(&s->lock);
        return fs_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    fs_fact_out(&s->facts[index], out);
    (void)pthread_mutex_unlock(&s->lock);
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_find_fact(const lv_faults *faults, uint64_t fault_id,
                           lv_fault_fact *out, lv_diag *diag)
{
    lv_faults *s = (lv_faults *)faults;
    uint32_t idx;
    lv_err err;
    if (s == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    err = fs_fault_find(s, fault_id, &idx);
    if (err != LV_OK) {
        (void)pthread_mutex_unlock(&s->lock);
        return fs_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_FAULT_DETAIL_UNKNOWN, __LINE__);
    }
    fs_fact_out(&s->facts[idx], out);
    (void)pthread_mutex_unlock(&s->lock);
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_count_facts(const lv_faults *faults, uint32_t *out_count)
{
    lv_faults *s = (lv_faults *)faults;
    if (s == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    *out_count = s->fact_count;
    (void)pthread_mutex_unlock(&s->lock);
    return LV_OK;
}

static lv_err op_list_audit(const lv_faults *faults, uint64_t fault_id,
                            lv_fault_audit_record *out, uint32_t cap,
                            uint32_t *out_count, lv_diag *diag)
{
    lv_faults *s = (lv_faults *)faults;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (s == NULL || out_count == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (fault_id != 0u && fs_fault_find(s, fault_id, NULL) != LV_OK) {
        (void)pthread_mutex_unlock(&s->lock);
        return fs_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_FAULT_DETAIL_UNKNOWN, __LINE__);
    }
    for (i = 0u; i < s->audit_count; ++i) {
        if (fault_id == 0u || s->audits[i].a.fault_id == fault_id) {
            total += 1u;
        }
    }
    if (out == NULL && cap > 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < s->audit_count && n < cap; ++i) {
        if (fault_id == 0u || s->audits[i].a.fault_id == fault_id) {
            fs_audit_out(&s->audits[i], &out[n]);
            n += 1u;
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&s->lock);
    if (cap < total) {
        return fs_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_FAULT_DETAIL_CAPACITY, __LINE__);
    }
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_count_audit(const lv_faults *faults, uint64_t fault_id,
                             uint32_t *out_count)
{
    lv_faults *s = (lv_faults *)faults;
    uint32_t i;
    uint32_t total = 0u;
    if (s == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (fault_id != 0u && fs_fault_find(s, fault_id, NULL) != LV_OK) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_STALE_HANDLE;
    }
    for (i = 0u; i < s->audit_count; ++i) {
        if (fault_id == 0u || s->audits[i].a.fault_id == fault_id) {
            total += 1u;
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&s->lock);
    return LV_OK;
}

static lv_err op_default_action(const lv_faults *faults, uint32_t category,
                                uint32_t mode, uint32_t phase,
                                uint32_t *out_action, lv_diag *diag)
{
    (void)faults;
    if (out_action == NULL || category == 0u || !fs_mode_valid(mode) ||
        !fs_phase_valid(phase)) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    *out_action = fs_default_action(category, mode, phase);
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_report_status(const lv_faults *faults, uint64_t fault_id,
                               lv_fault_report_status *out, lv_diag *diag)
{
    lv_faults *s = (lv_faults *)faults;
    uint32_t idx;
    const fs_fact *sf;
    uint32_t i;
    uint32_t st;
    uint32_t achieved = 0u;
    uint32_t persisted = 0u;
    uint32_t ext_q = 0u;
    uint32_t ext_c = 0u;
    uint64_t outbox_ref = 0u;
    uint64_t report_op = 0u;
    uint32_t attempts = 0u;
    const fs_audit *last = NULL;
    lv_err err;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (s == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    err = fs_fault_find(s, fault_id, &idx);
    if (err != LV_OK) {
        (void)pthread_mutex_unlock(&s->lock);
        return fs_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_FAULT_DETAIL_UNKNOWN, __LINE__);
    }
    sf = &s->facts[idx];
    st = sf->report_state;
    achieved = sf->report_durability;
    report_op = sf->report_op;
    outbox_ref = sf->outbox_ref;
    ext_q = sf->external_queued;
    ext_c = sf->external_confirmed;
    persisted = (st == (uint32_t)LV_FAULT_REPORT_PERSISTED) ? 1u : 0u;
    attempts = sf->report_attempts;
    for (i = 0u; i < s->audit_count; ++i) {
        const fs_audit *sa = &s->audits[i];
        if (sa->a.fault_id != fault_id) {
            continue;
        }
        last = sa;
        if (sa->a.kind == (uint32_t)LV_FAULT_AUDIT_EXTERNAL_QUEUED) {
            ext_q = 1u;
            if (sa->a.outbox_ref != 0u) {
                outbox_ref = sa->a.outbox_ref;
            }
        }
        if (sa->a.kind == (uint32_t)LV_FAULT_AUDIT_EXTERNAL_RESULT) {
            if (sa->a.report_state ==
                (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED) {
                ext_c = 1u;
            }
            if (sa->a.outbox_ref != 0u) {
                outbox_ref = sa->a.outbox_ref;
            }
        }
        if (sa->a.report_op != 0u && sa->a.kind >=
            (uint32_t)LV_FAULT_AUDIT_REPORT_QUEUED &&
            sa->a.kind <= (uint32_t)LV_FAULT_AUDIT_REPORT_FAILED) {
            report_op = sa->a.report_op;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = st;
    out->required_durability = s->cfg.report_policy.required_durability;
    out->achieved_durability = achieved;
    out->persisted = persisted;
    out->external_queued = ext_q;
    out->external_confirmed = ext_c;
    out->attempts = attempts;
    out->fault_id = fault_id;
    out->outbox_ref = outbox_ref;
    out->report_op = report_op;
    if (last != NULL) {
        out->evidence.kind = last->a.evidence.kind;
        out->evidence.version = last->a.evidence.version;
        out->evidence.data = last->a.evidence.len > 0u ? last->ev : NULL;
        out->evidence.len = last->a.evidence.len;
        out->evidence.digest = last->a.evidence.digest;
        out->evidence.flags = last->a.evidence.flags;
    }
    (void)pthread_mutex_unlock(&s->lock);
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_flush_reports(lv_faults *faults,
                               lv_fault_report_result *out, lv_diag *diag)
{
    lv_faults *s = faults;
    uint32_t i;
    uint32_t attempted = 0u;
    uint32_t persisted = 0u;
    uint32_t unrecorded = 0u;
    uint32_t failed = 0u;
    uint32_t pending = 0u;
    uint32_t remaining = 0u;
    uint64_t first_id = 0u;
    uint32_t last_outcome = 0u;
    uint32_t last_achieved = 0u;
    lv_store_outcome sr;
    uint32_t sr_valid = 0u;
    lv_diag ldiag;
    lv_err err = LV_OK;
    uint32_t limit;

    if (s == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    memset(&ldiag, 0, sizeof(ldiag));
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    limit = s->cfg.report_policy.batch_limit;
    if (limit > s->cfg.max_pending_reports) {
        limit = s->cfg.max_pending_reports;
    }
    for (i = 0u; i < s->fact_count; ++i) {
        fs_fact *sf = &s->facts[i];
        uint32_t retries_used;
        if (sf->report_state == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
            continue;
        }
        if (attempted >= limit) {
            remaining += 1u;
            continue;
        }
        retries_used = sf->report_attempts > 0u ? sf->report_attempts - 1u
                                                : 0u;
        if (retries_used >= s->cfg.report_policy.max_retries) {
            remaining += 1u;
            continue;
        }
        if (first_id == 0u) {
            first_id = sf->f.fault_id;
        }
        {
            uint32_t st;
            st = (uint32_t)LV_FAULT_REPORT_UNRECORDED;
        (void)fs_attempt_report_locked(s, sf, &sr, &sr_valid, &ldiag, 0);
            st = sf->report_state;
            if (st == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
                persisted += 1u;
                last_achieved = sf->report_durability;
            } else if (st == (uint32_t)LV_FAULT_REPORT_FAILED) {
                failed += 1u;
                unrecorded += 1u;
            } else {
                unrecorded += 1u;
            }
            if (sr_valid != 0u) {
                last_outcome = (uint32_t)sr;
            }
            attempted += 1u;
        }
    }
    for (i = 0u; i < s->fact_count; ++i) {
        if (s->facts[i].report_state != (uint32_t)LV_FAULT_REPORT_PERSISTED) {
            pending += 1u;
        }
    }
    (void)pthread_mutex_unlock(&s->lock);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->attempted = attempted;
    out->persisted = persisted;
    out->unrecorded = unrecorded;
    out->failed = failed;
    out->pending = pending;
    out->outcome = (lv_store_outcome)last_outcome;
    out->achieved_durability = last_achieved;
    out->first_fault_id = first_id;
    out->diag = ldiag;
    if (pending == 0u) {
        fs_ok(diag);
        return LV_OK;
    }
    err = fs_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                  LVMPS_FAULT_DETAIL_REPORT_UNRECORDED, __LINE__);
    return err;
}

static uint32_t fs_category_from_minimal(uint32_t phase, uint32_t reason)
{
    if (phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        return (uint32_t)LV_FAULT_CAT_BYPASS;
    }
    if (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN) {
        return (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN;
    }
    switch (reason) {
    case LV_REASON_AUTH_MISSING:
    case LV_REASON_AUTH_UNAVAILABLE:
        return (uint32_t)LV_FAULT_CAT_AUTH_UNAVAILABLE;
    case LV_REASON_AUTH_DENIED:
        return (uint32_t)LV_FAULT_CAT_AUTH_DENY;
    case LV_REASON_CHECKER_UNAVAILABLE:
    case LV_REASON_CHECKER_FAILED:
        return (uint32_t)LV_FAULT_CAT_CHECKER_UNAVAILABLE;
    case LV_REASON_MODE_VIOLATION:
        return (uint32_t)LV_FAULT_CAT_MODE_VIOLATION;
    case LV_REASON_DISPOSAL_UNAVAILABLE:
    case LV_REASON_DISPOSAL_FAILED:
        return (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED;
    case LV_REASON_FAULT_LOG_FULL:
        return (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED;
    case LV_REASON_UNKNOWN_OUTCOME:
        return (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN;
    case LV_REASON_OWNER_MISMATCH:
    case LV_REASON_HANDLE_STALE:
        return (uint32_t)LV_FAULT_CAT_LIFECYCLE;
    case LV_REASON_BINDING_STALE:
    case LV_REASON_LEASE_EXPIRED:
        return (uint32_t)LV_FAULT_CAT_AUTH_DENY;
    default:
        return (uint32_t)LV_FAULT_CAT_CONSTRAINT;
    }
}

static lv_err op_ingest_minimal(lv_faults *faults, const lv_fault_log *log,
                                uint32_t *out_ingested, lv_diag *diag)
{
    lv_faults *s = faults;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t ingested = 0u;

    if (s == NULL || log == NULL || out_ingested == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    *out_ingested = 0u;
    if (lvmps_fault_count(log, &count) != LV_OK) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < count; ++i) {
        lv_fault_record r;
        lv_fault_fact f;
        uint32_t category;
        uint64_t now_id;
        memset(&r, 0, sizeof(r));
        if (lvmps_fault_get(log, i, &r) != LV_OK) {
            continue;
        }
        if (pthread_mutex_lock(&s->lock) != 0) {
            return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS, __LINE__);
        }
        if (fs_fault_find(s, r.fault_id, NULL) == LV_OK) {
            (void)pthread_mutex_unlock(&s->lock);
            continue;
        }
        if (s->fact_count >= s->cfg.max_facts ||
            s->audit_count >= s->cfg.max_audits) {
            (void)pthread_mutex_unlock(&s->lock);
            break;
        }
        (void)pthread_mutex_unlock(&s->lock);
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
        f.flags = (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION;
        if ((r.flags & (uint32_t)LV_FAULT_FLAG_CRITICAL) != 0u) {
            f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_CRITICAL;
        }
        if ((r.flags & (uint32_t)LV_FAULT_FLAG_DISPOSITION_FAILED) != 0u) {
            f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_DISPOSITION_FAILED;
        }
        if ((r.flags & (uint32_t)LV_FAULT_FLAG_FALLBACK_USED) != 0u) {
            f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED;
        }
        if (r.phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
            r.phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
            f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
        }
        f.mode = r.mode;
        f.phase = r.phase;
        f.reason = r.reason;
        category = fs_category_from_minimal(r.phase, r.reason);
        f.category = category;
        f.effect_state = r.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                             ? (uint32_t)LV_FAULT_EFFECT_NO
                             : (r.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                                    ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                                    : (uint32_t)LV_FAULT_EFFECT_OCCURRED);
        f.default_action = fs_default_action(category, r.mode, r.phase);
        f.actual_action = (uint32_t)lvmps_fault_action_from_disposition(
            r.actual_disposition);
        if (f.actual_action == 0u) {
            f.actual_action = f.default_action;
        }
        f.fallback_used = r.fallback_used != 0u ? 1u : 0u;
        if (f.fallback_used != 0u) {
            f.actual_action = f.default_action;
        }
        f.subject = r.subject;
        f.domain = r.subject;
        f.op = r.op;
        f.commit_ref = r.commit_ref;
        f.disposition_plugin_id_hash = r.disposition_plugin_ref;
        f.disposition_plugin_version = r.disposition_plugin_version;
        f.evidence = r.evidence;
        f.detail = "minimal_projection";
        f.fault_id = r.fault_id;
        f.boot_generation = r.boot_generation;
        f.occurred_at = r.occurred_at;
        f.related_fault_id = 0u;
        /* Import via the normal emit path would assign a new fault id; the
         * projection keeps the M0 fault id so repeated ingest is idempotent.
         * We therefore append it directly with the source id. */
        if (pthread_mutex_lock(&s->lock) != 0) {
            return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_FAULT_DETAIL_ARGS, __LINE__);
        }
        if (fs_fault_find(s, r.fault_id, NULL) == LV_OK) {
            (void)pthread_mutex_unlock(&s->lock);
            continue;
        }
        {
            fs_fact *sf = &s->facts[s->fact_count];
            lv_mono_time now;
            lv_wall_time wall;
            fs_audit_args aa;
            lv_err verr;
            memset(sf, 0, sizeof(*sf));
            (void)fs_clock(s, &now);
            (void)lvmps_clock_wall(&wall);
            sf->f = f;
            sf->f.struct_size = (uint32_t)sizeof(sf->f);
            sf->f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
            sf->f.fault_id = r.fault_id;
            sf->f.boot_generation = r.boot_generation;
            sf->f.occurred_at = r.occurred_at;
            sf->f.occurred_wall = wall;
            sf->f.report_required = s->cfg.report_policy.required_durability;
            sf->f.report_state = (uint32_t)LV_FAULT_REPORT_QUEUED;
            sf->f.report_durability = 0u;
            sf->f.report_op = 0u;
            fs_copy_evidence(&sf->f.evidence, &r.evidence, sf->ev,
                             LVMPS_FAULT_EVIDENCE_MAX, NULL);
            (void)snprintf(sf->detail, sizeof(sf->detail), "%s",
                           "minimal_projection");
            sf->f.detail = sf->detail;
            sf->f.detail_hash =
                lvmps_fnv1a64(sf->detail, strlen(sf->detail));
            sf->report_state = (uint32_t)LV_FAULT_REPORT_QUEUED;
            now_id = r.fault_id;
            s->fact_count += 1u;
            if (now_id >= s->next_fault_id) {
                s->next_fault_id = now_id + 1u;
            }
            verr = fs_validate_fact(&sf->f, diag, __LINE__);
            if (verr != LV_OK) {
                s->fact_count -= 1u;
                (void)pthread_mutex_unlock(&s->lock);
                continue;
            }
            memset(&aa, 0, sizeof(aa));
            aa.kind = (uint32_t)LV_FAULT_AUDIT_DETECTED;
            aa.action = sf->f.default_action;
            aa.fault_id = sf->f.fault_id;
            aa.op = sf->f.op;
            aa.subject = sf->f.subject;
            aa.evidence = &sf->f.evidence;
            aa.source = "faults.ingest_minimal";
            aa.detail = "minimal_projection";
    (void)fs_append_audit_locked(s, &aa, NULL, NULL, 0);
    (void)fs_attempt_report_locked(s, sf, NULL, NULL, NULL, 0);
            sf->f.report_state = sf->report_state;
            sf->f.report_durability = sf->report_durability;
            sf->f.report_op = sf->report_op;
            s->ctr.minimal_ingested += 1u;
            ingested += 1u;
        }
        (void)pthread_mutex_unlock(&s->lock);
    }
    *out_ingested = ingested;
    fs_ok(diag);
    return LV_OK;
}

static lv_err op_stats(const lv_faults *faults, lv_fault_fact_stats *out,
                       lv_diag *diag)
{
    lv_faults *s = (lv_faults *)faults;
    uint32_t i;
    lv_fault_fact_stats st;
    if (s == NULL || out == NULL) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return fs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_FAULT_DETAIL_ARGS, __LINE__);
    }
    memset(&st, 0, sizeof(st));
    st.emitted = s->fact_count;
    for (i = 0u; i < s->fact_count; ++i) {
        const fs_fact *sf = &s->facts[i];
        uint32_t cat = sf->f.category;
        uint32_t b;
        if (sf->f.phase <= 4u) {
            st.by_phase[sf->f.phase] += 1u;
        }
        if ((cat & (uint32_t)LV_FAULT_CAT_USER_MASK) != 0u) {
            st.user_category += 1u;
        }
        for (b = 0u; b < 16u; ++b) {
            if ((cat & (1u << b)) != 0u) {
                st.by_category[b] += 1u;
            }
        }
        if ((sf->f.flags & (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED) != 0u ||
            sf->f.fallback_used != 0u) {
            st.fallback_used += 1u;
        }
        if (sf->report_state == (uint32_t)LV_FAULT_REPORT_PERSISTED) {
            st.reports_persisted += 1u;
        } else if (sf->report_state ==
                       (uint32_t)LV_FAULT_REPORT_UNRECORDED ||
                   sf->report_state == (uint32_t)LV_FAULT_REPORT_FAILED) {
            st.reports_unrecorded += 1u;
        }
        if (sf->external_queued != 0u) {
            st.reports_external_queued += 1u;
        }
    }
    for (i = 0u; i < s->audit_count; ++i) {
        uint32_t k = s->audits[i].a.kind;
        if (k == (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT) {
            st.plugin_invocations += 1u;
        } else if (k == (uint32_t)LV_FAULT_AUDIT_PLUGIN_FAILED) {
            st.plugin_failures += 1u;
        }
    }
    st.audits = s->audit_count;
    st.emit_rejected_full = s->ctr.emit_rejected_full;
    st.minimal_ingested = s->ctr.minimal_ingested;
    *out = st;
    (void)pthread_mutex_unlock(&s->lock);
    fs_ok(diag);
    return LV_OK;
}

static const lv_faults_ops g_faults_ops = {
    .api_version = LVMPS_FAULTS_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_faults_ops),
    .ctx = NULL,
    .open = op_open,
    .close = op_close,
    .emit = op_emit,
    .append_audit = op_append_audit,
    .get_fact = op_get_fact,
    .find_fact = op_find_fact,
    .count_facts = op_count_facts,
    .list_audit = op_list_audit,
    .count_audit = op_count_audit,
    .default_action = op_default_action,
    .report_status = op_report_status,
    .flush_reports = op_flush_reports,
    .ingest_minimal = op_ingest_minimal,
    .stats = op_stats
};

const lv_faults_ops *lvmps_faults_ops_v1(void)
{
    return &g_faults_ops;
}

lv_fault_action lvmps_fault_action_from_disposition(uint32_t disposition)
{
    switch (disposition) {
    case (uint32_t)LV_FAULT_DISPOSITION_BLOCK:
        return LV_FAULT_ACTION_BLOCK;
    case (uint32_t)LV_FAULT_DISPOSITION_TERMINATE:
        return LV_FAULT_ACTION_TERMINATE;
    case (uint32_t)LV_FAULT_DISPOSITION_REPORT:
        return LV_FAULT_ACTION_REPORT;
    case (uint32_t)LV_FAULT_DISPOSITION_RECOVER:
        return LV_FAULT_ACTION_RECOVER;
    default:
        return LV_FAULT_ACTION_NONE;
    }
}
