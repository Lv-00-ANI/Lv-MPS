/* M6a unit test: full fault facts service (kplug.faults). */
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/cell.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);

static int g_pass = 0;
static int g_fail = 0;
static void check(const char *name, int cond, const char *msg)
{
    if (cond) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s: %s\n", name, msg);
    }
}

static int g_clock_ns = 1000;
static lv_err fake_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    out->ns = (uint64_t)g_clock_ns;
    g_clock_ns += 10;
    out->boot_generation = 1u;
    return LV_OK;
}

typedef struct tstore {
    int fail;
    int dur_fail;
    int calls;
    uint64_t seq;
} tstore;

static lv_err ts_append_log(lv_store *store, const lv_store_log_append *spec,
                            lv_store_log_append_result *out, lv_diag *diag)
{
    tstore *ts = (tstore *)store;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->writer_id = spec->writer_id;
    if (ts->fail != 0) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        out->persisted = 0u;
        return LV_E_NOT_READY;
    }
    if (ts->dur_fail != 0) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        out->persisted = 0u;
        return LV_E_OUT_OF_SCOPE;
    }
    ts->calls++;
    ts->seq++;
    out->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = spec->required_durability;
    out->persisted = 1u;
    out->sequence = ts->seq;
    out->checksum = 0x1234u;
    out->segment_id = 1u;
    return LV_OK;
}

static const lv_store_ops g_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = ts_append_log
};

static lv_faults_config mk_cfg(lv_arena *arena, lv_store_ops *sops,
                               lv_store *sh, tstore *ts, uint32_t max_facts)
{
    lv_faults_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = arena;
    cfg.store = sops;
    cfg.store_handle = sh;
    cfg.writer_id = 7u;
    cfg.max_facts = max_facts;
    cfg.max_audits = 64u;
    cfg.max_pending_reports = 8u;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    cfg.report_policy.batch_limit = 8u;
    cfg.report_policy.max_pending = 8u;
    cfg.report_policy.max_retries = 2u;
    cfg.clock = fake_clock;
    (void)ts;
    return cfg;
}

static lv_cell_id cell(uint64_t i)
{
    lv_cell_id c;
    c.realm = 0xA1u;
    c.instance = i;
    c.generation = 1u;
    return c;
}

static lv_op_id op(uint64_t seq)
{
    lv_op_id o;
    o.issuance_domain = 9u;
    o.boot_generation = 1u;
    o.sequence = seq;
    return o;
}

static lv_fault_fact mk_fact(uint32_t phase, uint32_t cat, uint32_t reason,
                             uint32_t defact)
{
    static const uint8_t ev[4] = {1, 2, 3, 4};
    lv_fault_fact f;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f.mode = (uint32_t)LV_MODE_RESTRICTED;
    f.phase = phase;
    f.reason = reason;
    f.category = cat;
    f.effect_state = phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                         ? (uint32_t)LV_FAULT_EFFECT_NO
                         : (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                                ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                                : (uint32_t)LV_FAULT_EFFECT_OCCURRED);
    f.flags = (phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
               phase == (uint32_t)LV_FAULT_PHASE_BYPASS)
                  ? (uint32_t)LV_FAULT_FACT_FLAG_BYPASS
                  : 0u;
    f.default_action = defact;
    f.actual_action = defact;
    f.fallback_used = 0u;
    f.subject = cell(5u);
    f.domain = cell(5u);
    f.task = cell(6u);
    f.execution_generation = 3u;
    f.op = op(11u);
    f.commit_ref = 77u;
    f.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    f.evidence.version = 2u;
    f.evidence.data = ev;
    f.evidence.len = sizeof(ev);
    f.detail = "phase.test.detail";
    return f;
}

int main(void)
{
    static _Alignas(64) uint8_t arena_mem[1u << 20];
    lv_arena *arena = NULL;
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_faults *fs = NULL;
    lv_faults_config cfg;
    tstore ts;
    lv_diag diag;
    uint32_t act = 0u;
    lv_fault_fact f;
    lv_fault_fact out;
    lv_fault_report_status rs;
    lv_fault_report_result fr;
    lv_fault_audit_record ar;
    lv_fault_audit_record audits[16];
    uint32_t n = 0u;
    lv_err err;

    memset(&ts, 0, sizeof(ts));
    memset(&diag, 0, sizeof(diag));
    if (lvmps_arena_create(arena_mem, sizeof(arena_mem), &arena) != LV_OK) {
        printf("arena create failed\n");
        return 1;
    }
    check("ops symbol table", ops != NULL && ops->api_version == 1u &&
                                 ops->emit != NULL && ops->append_audit != NULL &&
                                 ops->flush_reports != NULL &&
                                 ops->ingest_minimal != NULL,
          "ops table missing");
    /* from_disposition mapping */
    check("from_disposition map",
          lvmps_fault_action_from_disposition(LV_FAULT_DISPOSITION_BLOCK) ==
                  LV_FAULT_ACTION_BLOCK &&
              lvmps_fault_action_from_disposition(
                  LV_FAULT_DISPOSITION_TERMINATE) ==
                  LV_FAULT_ACTION_TERMINATE &&
              lvmps_fault_action_from_disposition(
                  LV_FAULT_DISPOSITION_REPORT) == LV_FAULT_ACTION_REPORT &&
              lvmps_fault_action_from_disposition(
                  LV_FAULT_DISPOSITION_RECOVER) == LV_FAULT_ACTION_RECOVER &&
              lvmps_fault_action_from_disposition(0) ==
                  LV_FAULT_ACTION_NONE &&
              lvmps_fault_action_from_disposition(99) ==
                  LV_FAULT_ACTION_NONE,
          "mapping mismatch");
    cfg = mk_cfg(arena, (lv_store_ops *)&g_store_ops, (lv_store *)&ts, &ts, 8u);
    check("open rejects null clock",
          ops->open(NULL, &(lv_faults_config){0}, &fs, &diag) ==
              LV_E_INTERNAL && fs == NULL,
          "zero cfg accepted");
    err = ops->open(NULL, &cfg, &fs, &diag);
    check("open ok", err == LV_OK && fs != NULL, "open failed");
    /* default action table */
    err = ops->default_action(fs, LV_FAULT_CAT_CHECK_REJECT,
                              LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                              &act, &diag);
    check("table blocked check_reject -> BLOCK",
          err == LV_OK && act == LV_FAULT_ACTION_BLOCK, "wrong");
    err = ops->default_action(fs, LV_FAULT_CAT_AUTH_UNAVAILABLE,
                              LV_MODE_UNRESTRICTED, LV_FAULT_PHASE_BLOCKED,
                              &act, &diag);
    check("table blocked auth_unavailable -> FAIL_CLOSED (mode exempt)",
          err == LV_OK && act == LV_FAULT_ACTION_FAIL_CLOSED, "wrong");
    err = ops->default_action(fs, LV_FAULT_CAT_KERNEL_COMPONENT,
                              LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                              &act, &diag);
    check("table blocked kernel_component -> RECOVER",
          err == LV_OK && act == LV_FAULT_ACTION_RECOVER, "wrong");
    err = ops->default_action(fs, LV_FAULT_CAT_STORAGE_DEGRADED,
                              LV_MODE_RESTRICTED, LV_FAULT_PHASE_UNKNOWN,
                              &act, &diag);
    check("table unknown storage -> PENDING",
          err == LV_OK && act == LV_FAULT_ACTION_PENDING, "wrong");
    err = ops->default_action(fs, LV_FAULT_CAT_BYPASS, LV_MODE_RESTRICTED,
                              LV_FAULT_PHASE_EFFECTIVE, &act, &diag);
    check("table effective bypass -> ISOLATE",
          err == LV_OK && act == LV_FAULT_ACTION_ISOLATE, "wrong");
    err = ops->default_action(fs, LV_FAULT_CAT_USER_BASE | 0x3u,
                              LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                              &act, &diag);
    check("table user category blocked -> BLOCK",
          err == LV_OK && act == LV_FAULT_ACTION_BLOCK, "wrong");
    check("table rejects zero category",
          ops->default_action(fs, 0u, LV_MODE_RESTRICTED,
                              LV_FAULT_PHASE_BLOCKED, &act, &diag) ==
              LV_E_INTERNAL,
          "zero category accepted");

    /* emit valid full fact */
    f = mk_fact((uint32_t)LV_FAULT_PHASE_BLOCKED,
                (uint32_t)LV_FAULT_CAT_CHECK_REJECT, LV_REASON_CHECKER_FAILED,
                (uint32_t)LV_FAULT_ACTION_BLOCK);
    memset(&out, 0, sizeof(out));
    err = ops->emit(fs, &f, &out, &diag);
    check("emit full fact ok",
          err == LV_OK && out.fault_id == 1u && out.boot_generation == 1u &&
              out.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
              out.record_version == 2u &&
              out.report_state == (uint32_t)LV_FAULT_REPORT_PERSISTED &&
              (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) ==
                  0u &&
              out.detail != NULL &&
              strcmp(out.detail, "phase.test.detail") == 0 &&
              out.evidence.len == 4u &&
              out.detail_hash == lvmps_fnv1a64("phase.test.detail", 17u),
          "emit fields wrong");
    check("store got local report", ts.calls == 1 && ts.seq == 1u,
          "journal report not appended");
    memset(&rs, 0, sizeof(rs));
    err = ops->report_status(fs, 1u, &rs, &diag);
    check("report_status persisted",
          err == LV_OK && rs.persisted == 1u && rs.attempts >= 1u &&
              rs.required_durability == (uint32_t)LV_AT1_ATOMIC_REPLACE &&
              rs.achieved_durability >= (uint32_t)LV_AT1_ATOMIC_REPLACE &&
              rs.fault_id == 1u,
          "status wrong");
    n = 0u;
    err = ops->list_audit(fs, 1u, audits, 16u, &n, &diag);
    check("audit trail DETECTED + REPORT_PERSISTED",
          err == LV_OK && n >= 2u &&
              audits[0].kind == (uint32_t)LV_FAULT_AUDIT_DETECTED &&
              audits[0].sequence == 1u &&
              audits[n - 1u].kind ==
                  (uint32_t)LV_FAULT_AUDIT_REPORT_PERSISTED &&
              audits[n - 1u].persisted == 1u,
          "audit trail wrong");
    /* append audit */
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar);
    ar.kind = (uint32_t)LV_FAULT_AUDIT_EVIDENCE_ADDED;
    ar.fault_id = 1u;
    ar.action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    ar.detail = "more.evidence";
    ar.source = "verifier";
    memset(&out, 0, sizeof(out));
    err = ops->append_audit(fs, &ar, (lv_fault_audit_record *)&out, &diag);
    check("append_audit ok", err == LV_OK, "append failed");
    ar.fault_id = 99u;
    check("append_audit unknown fault -> stale",
          ops->append_audit(fs, &ar, NULL, &diag) == LV_E_STALE_HANDLE &&
              diag.reason == LV_REASON_HANDLE_STALE &&
              diag.detail != NULL &&
              strcmp(diag.detail, "fault.unknown") == 0,
          "unknown audit accepted");
    {
        lv_fault_report_status unk_rs;
        memset(&unk_rs, 0, sizeof(unk_rs));
        err = ops->report_status(fs, 999u, &unk_rs, &diag);
        check("report_status unknown fault -> E_STALE_HANDLE/HANDLE_STALE/fault.unknown",
              err == LV_E_STALE_HANDLE &&
                  diag.reason == LV_REASON_HANDLE_STALE &&
                  diag.detail != NULL &&
                  strcmp(diag.detail, "fault.unknown") == 0 &&
                  unk_rs.fault_id == 0u,
              "unknown fault report_status not rejected as fault.unknown");
    }
    /* invalid emits */
    f = mk_fact((uint32_t)LV_FAULT_PHASE_EFFECTIVE,
                (uint32_t)LV_FAULT_CAT_BYPASS, LV_REASON_UNKNOWN_OUTCOME,
                (uint32_t)LV_FAULT_ACTION_ISOLATE);
    f.effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    check("emit rejects phase/effect inconsistency",
          ops->emit(fs, &f, &out, &diag) == LV_E_INTERNAL &&
              diag.detail != NULL &&
              strcmp(diag.detail, "fault.args") == 0,
          "inconsistent phase accepted");
    f.effect_state = (uint32_t)LV_FAULT_EFFECT_OCCURRED;
    f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    check("emit rejects default action off table",
          ops->emit(fs, &f, &out, &diag) == LV_E_INTERNAL,
          "off-table default accepted");
    f.default_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
    f.actual_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
    f.reserved2 = 1u;
    check("emit rejects reserved",
          ops->emit(fs, &f, &out, &diag) == LV_E_INTERNAL,
          "reserved accepted");
    f.reserved2 = 0u;
    f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED;
    f.fallback_used = 1u;
    f.actual_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
    err = ops->emit(fs, &f, &out, &diag);
    check("emit effective/bypass fact records ISOLATE fallback",
          err == LV_OK && out.fault_id == 2u && out.phase ==
              (uint32_t)LV_FAULT_PHASE_EFFECTIVE &&
              out.effect_state == (uint32_t)LV_FAULT_EFFECT_OCCURRED &&
              out.actual_action == (uint32_t)LV_FAULT_ACTION_ISOLATE &&
              (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_BYPASS) != 0u,
          "effective fact wrong");
    /* report failure + flush */
    ts.fail = 1;
    f = mk_fact((uint32_t)LV_FAULT_PHASE_UNKNOWN,
                (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN,
                LV_REASON_UNKNOWN_OUTCOME,
                (uint32_t)LV_FAULT_ACTION_PENDING);
    err = ops->emit(fs, &f, &out, &diag);
    check("emit with failed store still records, UNRECORDED/FAILED flag",
          err == LV_OK && out.fault_id == 3u &&
              out.report_state == (uint32_t)LV_FAULT_REPORT_FAILED &&
              (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) !=
                  0u,
          "failed report misreported");
    memset(&rs, 0, sizeof(rs));
    err = ops->report_status(fs, 3u, &rs, &diag);
    check("report_status of failed report not persisted",
          err == LV_OK && rs.persisted == 0u && rs.state ==
              (uint32_t)LV_FAULT_REPORT_FAILED,
          "failed report claimed persisted");
    memset(&fr, 0, sizeof(fr));
    err = ops->flush_reports(fs, &fr, &diag);
    check("flush with store down -> E_NOT_READY, persisted=0",
          err == LV_E_NOT_READY && fr.persisted == 0u && fr.pending >= 1u &&
              (diag.detail != NULL &&
               strcmp(diag.detail, "fault.report_unrecorded") == 0),
          "flush lied");
    ts.fail = 0;
    memset(&fr, 0, sizeof(fr));
    err = ops->flush_reports(fs, &fr, &diag);
    check("flush retries queued report and persists",
          err == LV_OK && fr.persisted == 1u && fr.attempted == 1u,
          "flush retry failed");
    memset(&rs, 0, sizeof(rs));
    err = ops->report_status(fs, 3u, &rs, &diag);
    check("report_status now persisted",
          err == LV_OK && rs.persisted == 1u &&
              rs.state == (uint32_t)LV_FAULT_REPORT_PERSISTED,
          "status not updated");
    memset(&fr, 0, sizeof(fr));
    check("flush with nothing pending -> LV_OK",
          ops->flush_reports(fs, &fr, &diag) == LV_OK && fr.attempted == 0u,
          "idle flush failed");
    /* stats */
    {
        lv_fault_fact_stats st;
        memset(&st, 0, sizeof(st));
        err = ops->stats(fs, &st, &diag);
        check("stats",
              err == LV_OK && st.emitted == 3u &&
                  st.by_phase[LV_FAULT_PHASE_BLOCKED] == 1u &&
                  st.by_phase[LV_FAULT_PHASE_EFFECTIVE] == 1u &&
                  st.by_phase[LV_FAULT_PHASE_UNKNOWN] == 1u &&
                  st.by_category[LV_FAULT_PHASE_UNKNOWN] == 0u &&
                  st.audits >= 6u,
              "stats wrong");
    }
    /* capacity: fill facts to max_facts=8 */
    {
        uint32_t i;
        int ok = 1;
        for (i = 4u; i <= 8u; ++i) {
            f = mk_fact((uint32_t)LV_FAULT_PHASE_BLOCKED,
                        (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                        LV_REASON_OUT_OF_SCOPE,
                        (uint32_t)LV_FAULT_ACTION_BLOCK);
            if (ops->emit(fs, &f, &out, &diag) != LV_OK) {
                ok = 0;
            }
        }
        f = mk_fact((uint32_t)LV_FAULT_PHASE_BLOCKED,
                    (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                    LV_REASON_OUT_OF_SCOPE,
                    (uint32_t)LV_FAULT_ACTION_BLOCK);
        err = ops->emit(fs, &f, &out, &diag);
        check("full fact table -> E_ARENA_FULL/FAULT_LOG_FULL, no report",
              ok == 1 && err == LV_E_ARENA_FULL &&
                  diag.reason == LV_REASON_FAULT_LOG_FULL &&
                  ts.calls == 8u,
              "capacity not enforced");
    }
    ops->close(fs, &diag);
    fs = NULL;

    /* no store configured: UNRECORDED, flush E_NOT_READY */
    cfg = mk_cfg(arena, NULL, NULL, &ts, 4u);
    cfg.store = NULL;
    cfg.store_handle = NULL;
    err = ops->open(NULL, &cfg, &fs, &diag);
    check("open without store ok", err == LV_OK, "open failed");
    f = mk_fact((uint32_t)LV_FAULT_PHASE_BLOCKED,
                (uint32_t)LV_FAULT_CAT_CHECK_REJECT, LV_REASON_CHECKER_FAILED,
                (uint32_t)LV_FAULT_ACTION_BLOCK);
    err = ops->emit(fs, &f, &out, &diag);
    check("emit without store -> UNRECORDED + flag",
          err == LV_OK &&
              out.report_state == (uint32_t)LV_FAULT_REPORT_UNRECORDED &&
              (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_REPORT_UNRECORDED) !=
                  0u,
          "unrecorded report misreported");
    memset(&fr, 0, sizeof(fr));
    err = ops->flush_reports(fs, &fr, &diag);
    check("flush without store -> E_NOT_READY persisted=0",
          err == LV_E_NOT_READY && fr.persisted == 0u,
          "flush claimed persistence without store");
    ops->close(fs, &diag);
    fs = NULL;

    /* ingest_minimal projection */
    {
        lv_fault_log *log = NULL;
        lv_fault_log_config lc;
        lv_fault_record mr;
        uint32_t got = 0u;
        memset(&lc, 0, sizeof(lc));
        lc.capacity = 4u;
        lc.reserved = 0u;
        check("M0 log create",
              lvmps_fault_log_create(arena, &lc, &log) == LV_OK,
              "m0 log failed");
        memset(&mr, 0, sizeof(mr));
        mr.subject = cell(5u);
        mr.op = op(21u);
        mr.mode = (uint32_t)LV_MODE_RESTRICTED;
        mr.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
        mr.reason = LV_REASON_OUT_OF_SCOPE;
        mr.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
        mr.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
        check("M0 emit",
              lvmps_fault_emit(log, &mr, &diag) == LV_OK && mr.fault_id == 1u,
              "m0 emit failed");
        memset(&mr, 0, sizeof(mr));
        mr.subject = cell(5u);
        mr.op = op(22u);
        mr.mode = (uint32_t)LV_MODE_RESTRICTED;
        mr.phase = (uint32_t)LV_FAULT_PHASE_EFFECTIVE;
        mr.reason = LV_REASON_OUT_OF_SCOPE;
        mr.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
        mr.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
        check("M0 emit bypass",
              lvmps_fault_emit(log, &mr, &diag) == LV_OK && mr.fault_id == 2u,
              "m0 emit 2 failed");
        cfg = mk_cfg(arena, (lv_store_ops *)&g_store_ops, (lv_store *)&ts, &ts,
                     8u);
        cfg.minimal_log = log;
        err = ops->open(NULL, &cfg, &fs, &diag);
        check("open with minimal log", err == LV_OK, "open failed");
        err = ops->ingest_minimal(fs, log, &got, &diag);
        check("ingest_minimal imports 2",
              err == LV_OK && got == 2u, "ingest count wrong");
        memset(&out, 0, sizeof(out));
        err = ops->find_fact(fs, 1u, &out, &diag);
        check("minimal projection flagged and lossy",
              err == LV_OK &&
                  (out.flags &
                   (uint32_t)LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION) != 0u &&
                  out.type_id == 0u && out.boundary_ref == 0u &&
                  out.detail != NULL &&
                  strcmp(out.detail, "minimal_projection") == 0 &&
                  out.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
              "projection fields wrong");
        err = ops->find_fact(fs, 2u, &out, &diag);
        check("minimal effective projection stays bypass/incident",
              err == LV_OK &&
                  out.phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE &&
                  out.effect_state == (uint32_t)LV_FAULT_EFFECT_OCCURRED &&
                  out.default_action ==
                      (uint32_t)LV_FAULT_ACTION_ISOLATE &&
                  (out.flags & (uint32_t)LV_FAULT_FACT_FLAG_BYPASS) != 0u,
              "bypass projection wrong");
        err = ops->ingest_minimal(fs, log, &got, &diag);
        check("ingest idempotent by fault_id", err == LV_OK && got == 0u,
              "ingest not idempotent");
        {
            lv_fault_fact_stats st;
            memset(&st, 0, sizeof(st));
            err = ops->stats(fs, &st, &diag);
            check("minimal_ingested stat", err == LV_OK &&
                  st.minimal_ingested == 2u, "stat wrong");
        }
        check("ingest null log rejected",
              ops->ingest_minimal(fs, NULL, &got, &diag) == LV_E_INTERNAL,
              "null log accepted");
        ops->close(fs, &diag);
    }
    printf("[m6a_fault_service] passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
