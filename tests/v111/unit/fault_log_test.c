/* lv-MPS v1.11 unit test: minimal fault log (fault.h).
 *
 * Covers: create validation, emit/get/find/count, append-only full behaviour
 * (no overwrite, record unchanged on failure), capacity+reserved slots,
 * bounded evidence copy, invalid input rejection, out-of-range/missing-id
 * errors, independent instances, and concurrent append/get/find linearization.
 * The absence of delete/clear/suppress API is a static property of the frozen
 * public header (no such symbol exists to call).
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;

#define T_CHECK(cond, ...)                                                    \
    do {                                                                      \
        if (cond) {                                                           \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

#define T_ERR(actual, expected, ...)                                         \
    do {                                                                      \
        lv_err t_a = (actual);                                                \
        lv_err t_e = (expected);                                              \
        if (t_a == t_e) {                                                     \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf(": got %s (%u) want %s (%u)\n", lvmps_err_name(t_a),      \
                   (unsigned)t_a, lvmps_err_name(t_e), (unsigned)t_e);        \
        }                                                                     \
    } while (0)

#define POOL_BYTES (6u * 1024u * 1024u)
static _Alignas(64) uint8_t g_pool[POOL_BYTES];
static size_t g_pool_off = 0u;

static lv_arena *arena_new(size_t bytes) {
    size_t off = (g_pool_off + 63u) & ~(size_t)63u;
    lv_arena *a = NULL;
    if (off >= (size_t)POOL_BYTES || bytes > (size_t)POOL_BYTES - off) {
        return NULL;
    }
    g_pool_off = off + bytes;
    if (lvmps_arena_create(g_pool + off, bytes, &a) != LV_OK) {
        return NULL;
    }
    return a;
}

static lv_err make_log(uint32_t capacity, uint32_t reserved,
                       lv_fault_log **out) {
    lv_arena *a = arena_new(512u * 1024u);
    lv_fault_log_config cfg;
    if (a == NULL) {
        return LV_E_ARENA_FULL;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.capacity = capacity;
    cfg.reserved = reserved;
    return lvmps_fault_log_create(a, &cfg, out);
}

static lv_fault_record make_fact(uint32_t mode, uint32_t phase,
                                 uint32_t reason) {
    lv_fault_record r;
    memset(&r, 0, sizeof(r));
    r.subject = (lv_cell_id){5u, 6u, 7u};
    r.mode = mode;
    r.phase = phase;
    r.reason = reason;
    r.default_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    r.actual_disposition = (uint32_t)LV_FAULT_DISPOSITION_BLOCK;
    return r;
}

static void test_create_validation(void) {
    lv_arena *a = arena_new(64u * 1024u);
    lv_fault_log *log = NULL;
    lv_fault_log_config cfg;

    T_CHECK(a != NULL, "arena");
    if (a == NULL) {
        return;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.capacity = 2u;
    cfg.reserved = 0u;
    T_ERR(lvmps_fault_log_create(NULL, &cfg, &log), LV_E_INTERNAL, "null arena");
    T_ERR(lvmps_fault_log_create(a, NULL, &log), LV_E_INTERNAL, "null cfg");
    T_ERR(lvmps_fault_log_create(a, &cfg, NULL), LV_E_INTERNAL, "null out");
    cfg.capacity = 0u;
    T_ERR(lvmps_fault_log_create(a, &cfg, &log), LV_E_INTERNAL, "capacity 0");
    cfg.capacity = 2u;
    cfg.reserved = 2u;
    T_ERR(lvmps_fault_log_create(a, &cfg, &log), LV_E_INTERNAL,
          "reserved == capacity");
    cfg.capacity = 2u;
    cfg.reserved = 3u;
    T_ERR(lvmps_fault_log_create(a, &cfg, &log), LV_E_INTERNAL,
          "reserved > capacity");
    cfg.capacity = 1u;
    cfg.reserved = 0u;
    T_ERR(lvmps_fault_log_create(a, &cfg, &log), LV_OK, "capacity 1");
    T_CHECK(log != NULL, "log non-null");
}

static void test_emit_get_find(void) {
    lv_fault_log *log = NULL;
    lv_fault_record rec;
    lv_fault_record out;
    lv_fault_record found;
    lv_diag diag;
    const uint8_t payload[] = {0x01u, 0x02u, 0x03u, 0xABu, 0xCDu};
    uint32_t count = 0u;
    uint64_t id;

    T_ERR(make_log(4u, 0u, &log), LV_OK, "make log");
    if (log == NULL) {
        return;
    }
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.op = (lv_op_id){11u, 22u, 33u};
    rec.commit_ref = 0x5555u;
    rec.disposition_plugin_ref = 0x7777u;
    rec.disposition_plugin_version = 3u;
    rec.fallback_used = 1u;
    rec.evidence.kind = LV_EVIDENCE_VERDICT;
    rec.evidence.version = 9u;
    rec.evidence.data = payload;
    rec.evidence.len = sizeof(payload);
    rec.evidence.digest = 12345u;
    lvmps_diag_clear(&diag);
    T_ERR(lvmps_fault_emit(log, &rec, &diag), LV_OK, "emit");
    T_CHECK(rec.fault_id != 0u, "assigned fault_id");
    T_CHECK(rec.boot_generation == lvmps_boot_generation(), "boot gen assigned");
    T_CHECK(rec.occurred_at.boot_generation == lvmps_boot_generation(),
            "occurred_at boot gen");
    T_CHECK(rec.evidence.data != NULL && rec.evidence.data != payload,
            "evidence copied to log-owned storage");
    T_CHECK(rec.evidence.len == sizeof(payload), "evidence len");
    T_CHECK(memcmp(rec.evidence.data, payload, sizeof(payload)) == 0,
            "evidence bytes copied");
    T_CHECK(rec.evidence.digest == lvmps_fnv1a64(payload, sizeof(payload)),
            "evidence digest recomputed");
    id = rec.fault_id;

    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 1u, "count 1");
    memset(&out, 0, sizeof(out));
    T_ERR(lvmps_fault_get(log, 0u, &out), LV_OK, "get 0");
    T_CHECK(out.fault_id == id, "get id");
    T_CHECK(out.subject.realm == 5u && out.subject.instance == 6u &&
                out.subject.generation == 7u,
            "subject preserved");
    T_CHECK(out.op.issuance_domain == 11u && out.op.boot_generation == 22u &&
                out.op.sequence == 33u,
            "op preserved");
    T_CHECK(out.mode == LV_MODE_RESTRICTED, "mode");
    T_CHECK(out.phase == LV_FAULT_PHASE_BLOCKED, "phase");
    T_CHECK(out.reason == LV_REASON_OUT_OF_SCOPE, "reason");
    T_CHECK(out.default_disposition == LV_FAULT_DISPOSITION_BLOCK &&
                out.actual_disposition == LV_FAULT_DISPOSITION_BLOCK,
            "dispositions");
    T_CHECK(out.commit_ref == 0x5555u, "commit_ref");
    T_CHECK(out.disposition_plugin_ref == 0x7777u &&
                out.disposition_plugin_version == 3u,
            "plugin identity");
    T_CHECK(out.fallback_used == 1u, "fallback_used");
    T_CHECK(out.evidence.kind == LV_EVIDENCE_VERDICT &&
                out.evidence.version == 9u,
            "evidence meta");
    T_CHECK(out.evidence.data != NULL &&
                memcmp(out.evidence.data, payload, sizeof(payload)) == 0,
            "get evidence bytes");
    T_CHECK(out.evidence.digest == lvmps_fnv1a64(payload, sizeof(payload)),
            "get digest");
    T_CHECK(out.occurred_at.ns == rec.occurred_at.ns, "occurred_at stable");

    T_ERR(lvmps_fault_find(log, id, &found), LV_OK, "find id");
    T_CHECK(found.fault_id == id && found.reason == out.reason,
            "find matches");
    T_ERR(lvmps_fault_find(log, id + 100u, &found), LV_E_STALE_HANDLE,
          "find missing id");
    T_ERR(lvmps_fault_find(log, 0u, &found), LV_E_STALE_HANDLE,
          "find zero id");
    T_ERR(lvmps_fault_get(log, 1u, &out), LV_E_OUT_OF_SCOPE, "get out of range");
    T_ERR(lvmps_fault_get(log, 999u, &out), LV_E_OUT_OF_SCOPE,
          "get far out of range");
    T_ERR(lvmps_fault_get(log, 0u, NULL), LV_E_INTERNAL, "get null out");
    T_ERR(lvmps_fault_get(NULL, 0u, &out), LV_E_INTERNAL, "get null log");
    T_ERR(lvmps_fault_count(log, NULL), LV_E_INTERNAL, "count null out");
    T_ERR(lvmps_fault_count(NULL, &count), LV_E_INTERNAL, "count null log");
    T_ERR(lvmps_fault_find(log, id, NULL), LV_E_INTERNAL, "find null out");
    T_ERR(lvmps_fault_emit(NULL, &rec, NULL), LV_E_INTERNAL, "emit null log");
    T_ERR(lvmps_fault_emit(log, NULL, NULL), LV_E_INTERNAL, "emit null rec");
}

static void test_full_append_only(void) {
    lv_fault_log *log = NULL;
    lv_fault_record rec;
    lv_fault_record snap[3];
    lv_fault_record out[3];
    lv_fault_record before;
    lv_diag diag;
    uint32_t count = 0u;
    uint32_t i;

    T_ERR(make_log(3u, 0u, &log), LV_OK, "make log cap 3");
    if (log == NULL) {
        return;
    }
    for (i = 0u; i < 3u; ++i) {
        rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                        LV_REASON_OUT_OF_SCOPE);
        rec.commit_ref = 100u + i;
        T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "fill");
        T_ERR(lvmps_fault_get(log, i, &snap[i]), LV_OK, "snapshot");
    }
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_UNDECIDABLE);
    rec.commit_ref = 0xDEADu;
    before = rec;
    lvmps_diag_clear(&diag);
    T_ERR(lvmps_fault_emit(log, &rec, &diag), LV_E_ARENA_FULL, "full reject");
    T_CHECK(diag.status == LV_E_ARENA_FULL, "diag status full");
    T_CHECK(diag.reason == LV_REASON_FAULT_LOG_FULL, "diag reason FAULT_LOG_FULL");
    T_CHECK(memcmp(&before, &rec, sizeof(rec)) == 0,
            "record unchanged on full");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 3u, "count stays 3");
    for (i = 0u; i < 3u; ++i) {
        T_ERR(lvmps_fault_get(log, i, &out[i]), LV_OK, "read after full");
        T_CHECK(memcmp(&snap[i], &out[i], sizeof(out[i])) == 0,
                "record %u unchanged after full", (unsigned)i);
    }
    /* Repeated attempts never shrink, overwrite or truncate. */
    for (i = 0u; i < 5u; ++i) {
        lv_fault_record again = make_fact(LV_MODE_RESTRICTED,
                                          LV_FAULT_PHASE_BLOCKED,
                                          LV_REASON_OUT_OF_SCOPE);
        T_ERR(lvmps_fault_emit(log, &again, NULL), LV_E_ARENA_FULL,
              "repeat full");
    }
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count again");
    T_CHECK(count == 3u, "count still 3");
    for (i = 0u; i < 3u; ++i) {
        T_ERR(lvmps_fault_get(log, i, &out[i]), LV_OK, "read again");
        T_CHECK(memcmp(&snap[i], &out[i], sizeof(out[i])) == 0,
                "record %u still unchanged", (unsigned)i);
    }
}

static void test_reserved_slots(void) {
    lv_fault_log *log = NULL;
    lv_fault_record rec;
    uint32_t count = 0u;

    T_ERR(make_log(4u, 2u, &log), LV_OK, "make log cap4 res2");
    if (log == NULL) {
        return;
    }
    /* Non-critical may use at most C - R = 2 slots. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "noncritical 1");
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "noncritical 2");
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_UNDECIDABLE);
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_E_ARENA_FULL,
          "noncritical beyond C-R rejected");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 2u, "count 2 after noncritical fill");

    /* Critical may use all C slots including reserved ones. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.flags = LV_FAULT_FLAG_CRITICAL;
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "critical 3");
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "critical 4");
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_E_ARENA_FULL,
          "critical beyond C rejected");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 4u, "count 4 after critical fill");

    /* With R = 0 non-critical may use all slots. */
    {
        lv_fault_log *log0 = NULL;
        uint32_t i;
        T_ERR(make_log(2u, 0u, &log0), LV_OK, "make log cap2 res0");
        if (log0 != NULL) {
            for (i = 0u; i < 2u; ++i) {
                rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                                LV_REASON_OUT_OF_SCOPE);
                T_ERR(lvmps_fault_emit(log0, &rec, NULL), LV_OK,
                      "noncritical no reserve");
            }
            T_ERR(lvmps_fault_emit(log0, &rec, NULL), LV_E_ARENA_FULL,
                  "full at C with R=0");
        }
    }
    /* Reservation is about slot budget, not a per-record flag: non-critical
     * records cannot consume the reserved slots. */
    {
        lv_fault_log *log1 = NULL;
        uint32_t i;
        T_ERR(make_log(3u, 1u, &log1), LV_OK, "make log cap3 res1");
        if (log1 != NULL) {
            for (i = 0u; i < 2u; ++i) {
                rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                                LV_REASON_OUT_OF_SCOPE);
                T_ERR(lvmps_fault_emit(log1, &rec, NULL), LV_OK,
                      "cap3 res1 noncritical");
            }
            rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                            LV_REASON_OUT_OF_SCOPE);
            T_ERR(lvmps_fault_emit(log1, &rec, NULL), LV_E_ARENA_FULL,
                  "cap3 res1 reserved slot protected");
            rec.flags = LV_FAULT_FLAG_CRITICAL;
            T_ERR(lvmps_fault_emit(log1, &rec, NULL), LV_OK,
                  "cap3 res1 critical uses reserved slot");
        }
    }
}

static void test_evidence_bounds(void) {
    lv_fault_log *log = NULL;
    lv_fault_record rec;
    lv_fault_record out;
    uint8_t ev[300];
    uint32_t count = 0u;
    uint32_t i;

    T_ERR(make_log(4u, 0u, &log), LV_OK, "make log");
    if (log == NULL) {
        return;
    }
    for (i = 0u; i < sizeof(ev); ++i) {
        ev[i] = (uint8_t)(i * 7u + 1u);
    }
    /* Exactly LVMPS_FAULT_EVIDENCE_MAX bytes is accepted. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.evidence.kind = LV_EVIDENCE_NONE;
    rec.evidence.data = ev;
    rec.evidence.len = LVMPS_FAULT_EVIDENCE_MAX;
    rec.evidence.digest = 0u;
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "evidence 256");
    T_ERR(lvmps_fault_get(log, 0u, &out), LV_OK, "get 256");
    T_CHECK(out.evidence.len == LVMPS_FAULT_EVIDENCE_MAX, "len 256");
    T_CHECK(memcmp(out.evidence.data, ev, LVMPS_FAULT_EVIDENCE_MAX) == 0,
            "256 bytes copied");
    T_CHECK(out.evidence.digest ==
                lvmps_fnv1a64(ev, LVMPS_FAULT_EVIDENCE_MAX),
            "256 digest");
    /* One byte over is rejected and nothing is appended. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.evidence.kind = LV_EVIDENCE_NONE;
    rec.evidence.data = ev;
    rec.evidence.len = LVMPS_FAULT_EVIDENCE_MAX + 1u;
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_E_INTERNAL, "evidence 257");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 1u, "oversize evidence not appended");
    /* Non-null data with zero length is allowed. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.evidence.kind = LV_EVIDENCE_NONE;
    rec.evidence.data = ev;
    rec.evidence.len = 0u;
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "evidence empty");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 2u, "empty evidence appended");
    /* Non-zero length with NULL data is invalid. */
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.evidence.data = NULL;
    rec.evidence.len = 4u;
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_E_INTERNAL,
          "evidence null data");
    T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
    T_CHECK(count == 2u, "invalid evidence not appended");
}

static void test_invalid_fields(void) {
    lv_fault_log *log = NULL;
    lv_fault_record base;
    lv_fault_record rec;
    lv_fault_record before;
    uint32_t count = 0u;
    uint32_t i;

    T_ERR(make_log(8u, 0u, &log), LV_OK, "make log");
    if (log == NULL) {
        return;
    }
    base = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                     LV_REASON_OUT_OF_SCOPE);
    for (i = 0u; i < 12u; ++i) {
        rec = base;
        switch (i) {
        case 0u:
            rec.phase = 0u;
            break;
        case 1u:
            rec.phase = 9u;
            break;
        case 2u:
            rec.default_disposition = 9u;
            break;
        case 3u:
            rec.actual_disposition = 9u;
            break;
        case 4u:
            rec.mode = 2u;
            break;
        case 5u:
            rec.mode = LVMPS_MODE_ANY;
            break;
        case 6u:
            rec.subject.realm = 0u;
            break;
        case 7u:
            rec.op.issuance_domain = 3u;
            break;
        case 8u:
            rec.flags = 0x80u;
            break;
        case 9u:
            rec.evidence.kind = 99u;
            break;
        case 10u:
            rec.subject = (lv_cell_id){0u, 0u, 0u};
            break;
        default:
            rec.fallback_used = 0u;
            rec.flags = 0u;
            break;
        }
        before = rec;
        if (i == 11u) {
            T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "control valid");
            T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
            T_CHECK(count == 1u, "control appended");
        } else {
            T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_E_INTERNAL,
                  "invalid field case %u", (unsigned)i);
            T_CHECK(memcmp(&before, &rec, sizeof(rec)) == 0,
                    "invalid case %u leaves record unchanged", (unsigned)i);
            T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
            T_CHECK(count == 0u, "invalid case %u not appended",
                    (unsigned)i);
        }
    }
    /* All-zero subject and all-zero op are independent: op zero is valid. */
    rec = base;
    rec.op = (lv_op_id){0u, 0u, 0u};
    T_ERR(lvmps_fault_emit(log, &rec, NULL), LV_OK, "zero op allowed");
}

static void test_multi_instance(void) {
    lv_fault_log *a = NULL;
    lv_fault_log *b = NULL;
    lv_fault_record rec;
    lv_fault_record out;
    uint32_t count = 0u;
    uint64_t ida;

    T_ERR(make_log(4u, 0u, &a), LV_OK, "log a");
    T_ERR(make_log(4u, 0u, &b), LV_OK, "log b");
    if (a == NULL || b == NULL) {
        return;
    }
    rec = make_fact(LV_MODE_RESTRICTED, LV_FAULT_PHASE_BLOCKED,
                    LV_REASON_OUT_OF_SCOPE);
    rec.commit_ref = 1u;
    T_ERR(lvmps_fault_emit(a, &rec, NULL), LV_OK, "a1");
    rec.commit_ref = 2u;
    T_ERR(lvmps_fault_emit(a, &rec, NULL), LV_OK, "a2");
    ida = rec.fault_id; /* id 2 exists only in log a */
    T_CHECK(ida == 2u, "second fact in a has id 2");
    rec.commit_ref = 3u;
    T_ERR(lvmps_fault_emit(b, &rec, NULL), LV_OK, "b1");
    T_ERR(lvmps_fault_count(a, &count), LV_OK, "count a");
    T_CHECK(count == 2u, "a count 2");
    T_ERR(lvmps_fault_count(b, &count), LV_OK, "count b");
    T_CHECK(count == 1u, "b count 1");
    T_ERR(lvmps_fault_get(b, 0u, &out), LV_OK, "b get");
    T_CHECK(out.commit_ref == 3u, "b fact isolated");
    T_ERR(lvmps_fault_find(b, ida, &out), LV_E_STALE_HANDLE,
          "a-only id not found in b");
    T_ERR(lvmps_fault_find(a, 3u, &out), LV_E_STALE_HANDLE,
          "b-only id not found in a");
    T_ERR(lvmps_fault_find(a, 999u, &out), LV_E_STALE_HANDLE,
          "missing id in a");
}

/* ------------------------------------------------------------- concurrency */

#define EMIT_THREADS 8u
#define EMIT_PER_THREAD 20u

typedef struct emit_arg {
    lv_fault_log *log;
    uint32_t tid;
    uint32_t cap;
    uint64_t ids[EMIT_PER_THREAD];
    uint32_t ok;
    uint32_t full;
    uint32_t other;
} emit_arg;

static void *emit_thread(void *p) {
    emit_arg *a = (emit_arg *)p;
    uint32_t i;
    for (i = 0u; i < EMIT_PER_THREAD; ++i) {
        lv_fault_record rec = make_fact(LV_MODE_RESTRICTED,
                                        LV_FAULT_PHASE_BLOCKED,
                                        LV_REASON_OUT_OF_SCOPE);
        char ev[32];
        lv_err err;
        rec.subject = (lv_cell_id){9u, (uint64_t)a->tid + 1u, 1u};
        rec.commit_ref = ((uint64_t)a->tid << 32) | i;
        snprintf(ev, sizeof(ev), "t%u-%u", (unsigned)a->tid, (unsigned)i);
        rec.evidence.kind = LV_EVIDENCE_VERDICT;
        rec.evidence.data = (const uint8_t *)ev;
        rec.evidence.len = strlen(ev);
        err = lvmps_fault_emit(a->log, &rec, NULL);
        if (err == LV_OK) {
            a->ids[a->ok] = rec.fault_id;
            a->ok += 1u;
        } else if (err == LV_E_ARENA_FULL) {
            a->full += 1u;
        } else {
            a->other += 1u;
        }
    }
    return NULL;
}

typedef struct reader_arg {
    lv_fault_log *log;
    int *stop;
    uint32_t reads_ok;
    uint32_t reads_total;
    uint32_t bad;
} reader_arg;

static void *reader_thread(void *p) {
    reader_arg *a = (reader_arg *)p;
    uint32_t spin = 0u;
    while (__atomic_load_n(a->stop, __ATOMIC_ACQUIRE) == 0) {
        uint32_t count = 0u;
        lv_fault_record rec;
        lv_err err;
        memset(&rec, 0, sizeof(rec));
        spin += 1u;
        if (lvmps_fault_count(a->log, &count) != LV_OK) {
            a->bad += 1u;
            continue;
        }
        if (count == 0u) {
            continue;
        }
        err = lvmps_fault_get(a->log, spin % count, &rec);
        a->reads_total += 1u;
        if (err == LV_OK) {
            if (rec.fault_id == 0u || !lvmps_cell_id_valid(rec.subject) ||
                rec.phase != (uint32_t)LV_FAULT_PHASE_BLOCKED) {
                a->bad += 1u;
            } else {
                a->reads_ok += 1u;
            }
        } else {
            a->bad += 1u;
        }
        err = lvmps_fault_find(a->log, rec.fault_id != 0u ? rec.fault_id : 1u,
                               &rec);
        if (err == LV_OK) {
            a->reads_ok += 1u;
        } else if (err != LV_E_STALE_HANDLE) {
            a->bad += 1u;
        }
    }
    return NULL;
}

static void test_concurrency(void) {
    /* 160 appends into capacity 100: exactly 100 succeed, 60 fail closed. */
    {
        lv_fault_log *log = NULL;
        pthread_t th[EMIT_THREADS];
        emit_arg args[EMIT_THREADS];
        uint32_t i;
        uint32_t total_ok = 0u;
        uint32_t total_full = 0u;
        uint32_t total_other = 0u;
        uint32_t count = 0u;
        uint8_t seen[101];
        lv_fault_record rec;

        memset(seen, 0, sizeof(seen));
        T_ERR(make_log(100u, 0u, &log), LV_OK, "make log cap 100");
        if (log == NULL) {
            return;
        }
        for (i = 0u; i < EMIT_THREADS; ++i) {
            memset(&args[i], 0, sizeof(args[i]));
            args[i].log = log;
            args[i].tid = i;
            T_CHECK(pthread_create(&th[i], NULL, emit_thread, &args[i]) == 0,
                    "spawn emitter %u", (unsigned)i);
        }
        for (i = 0u; i < EMIT_THREADS; ++i) {
            (void)pthread_join(th[i], NULL);
            total_ok += args[i].ok;
            total_full += args[i].full;
            total_other += args[i].other;
        }
        T_CHECK(total_ok == 100u, "100 successful appends, got %u",
                (unsigned)total_ok);
        T_CHECK(total_full == 60u, "60 full rejects, got %u",
                (unsigned)total_full);
        T_CHECK(total_other == 0u, "no other errors, got %u",
                (unsigned)total_other);
        T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
        T_CHECK(count == 100u, "count 100, got %u", (unsigned)count);
        for (i = 0u; i < 100u; ++i) {
            T_ERR(lvmps_fault_get(log, i, &rec), LV_OK, "get %u", (unsigned)i);
            T_CHECK(rec.fault_id >= 1u && rec.fault_id <= 100u,
                    "id in 1..100, got %llu",
                    (unsigned long long)rec.fault_id);
            if (rec.fault_id >= 1u && rec.fault_id <= 100u &&
                seen[rec.fault_id] == 0u) {
                seen[rec.fault_id] = 1u;
            }
        }
        for (i = 0u; i < 100u; ++i) {
            T_CHECK(seen[i + 1u] == 1u, "id %u appears exactly once",
                    (unsigned)(i + 1u));
        }
        /* Every success reported by the emitters is findable by id and still
         * carries that emitter's subject and evidence. */
        {
            uint32_t found_total = 0u;
            uint32_t t;
            for (t = 0u; t < EMIT_THREADS; ++t) {
                uint32_t k;
                for (k = 0u; k < args[t].ok; ++k) {
                    lv_fault_record f;
                    char ev[32];
                    T_ERR(lvmps_fault_find(log, args[t].ids[k], &f), LV_OK,
                          "find recorded id");
                    snprintf(ev, sizeof(ev), "t%u-%u", (unsigned)t,
                             (unsigned)k);
                    T_CHECK(f.subject.instance == (uint64_t)t + 1u,
                            "subject emitter %u", (unsigned)t);
                    T_CHECK(f.evidence.len == strlen(ev) &&
                                f.evidence.data != NULL &&
                                memcmp(f.evidence.data, ev, strlen(ev)) == 0,
                            "evidence emitter %u idx %u", (unsigned)t,
                            (unsigned)k);
                    found_total += 1u;
                }
            }
            T_CHECK(found_total == 100u, "all 100 successes findable");
        }
    }

    /* Readers race with appenders: every observed record is well formed. */
    {
        lv_fault_log *log = NULL;
        pthread_t emitters[4];
        emit_arg eargs[4];
        pthread_t readers[2];
        reader_arg rargs[2];
        int stop = 0;
        uint32_t i;
        uint32_t count = 0u;
        uint32_t total_ok = 0u;

        T_ERR(make_log(200u, 0u, &log), LV_OK, "make log cap 200");
        if (log == NULL) {
            return;
        }
        for (i = 0u; i < 2u; ++i) {
            memset(&rargs[i], 0, sizeof(rargs[i]));
            rargs[i].log = log;
            rargs[i].stop = &stop;
            T_CHECK(pthread_create(&readers[i], NULL, reader_thread,
                                   &rargs[i]) == 0,
                    "spawn reader %u", (unsigned)i);
        }
        for (i = 0u; i < 4u; ++i) {
            memset(&eargs[i], 0, sizeof(eargs[i]));
            eargs[i].log = log;
            eargs[i].tid = i;
            T_CHECK(pthread_create(&emitters[i], NULL, emit_thread,
                                   &eargs[i]) == 0,
                    "spawn emitter %u", (unsigned)i);
        }
        for (i = 0u; i < 4u; ++i) {
            (void)pthread_join(emitters[i], NULL);
            total_ok += eargs[i].ok;
        }
        __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
        for (i = 0u; i < 2u; ++i) {
            (void)pthread_join(readers[i], NULL);
            T_CHECK(rargs[i].bad == 0u, "reader %u saw %u bad records",
                    (unsigned)i, (unsigned)rargs[i].bad);
            T_CHECK(rargs[i].reads_total > 0u, "reader %u made progress",
                    (unsigned)i);
        }
        T_CHECK(total_ok == 80u, "80 appends succeed, got %u",
                (unsigned)total_ok);
        T_ERR(lvmps_fault_count(log, &count), LV_OK, "count");
        T_CHECK(count == 80u, "count 80, got %u", (unsigned)count);
    }
}

int main(void) {
    test_create_validation();
    test_emit_get_find();
    test_full_append_only();
    test_reserved_slots();
    test_evidence_bounds();
    test_invalid_fields();
    test_multi_instance();
    test_concurrency();
    if (g_fails == 0) {
        printf("PASS fault_log_test: %d checks\n", g_checks);
        return 0;
    }
    printf("FAIL fault_log_test: %d checks, %d failures\n", g_checks, g_fails);
    return 1;
}
