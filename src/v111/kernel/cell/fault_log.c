/* lv-MPS v1.11 minimal fault facts: bounded, append-only, linearizable log.
 *
 * This interface intentionally exposes no delete/clear/truncate/suppress
 * operation. Slots are allocated from the caller arena at create time; emit
 * never allocates and never overwrites an existing fact. Reserved slots are
 * usable only by records carrying LV_FAULT_FLAG_CRITICAL. Evidence is copied
 * into log-owned storage on emit (<= LVMPS_FAULT_EVIDENCE_MAX bytes) and the
 * stored copy is immutable for the log lifetime.
 *
 * M10.3: the log is lock-free. Emit reserves an index with an atomic CAS on
 * reserved_count, fills its own immutable slot, then publishes in index order
 * through published_count (release store). Readers acquire-load
 * published_count and copy immutable records; no mutex is taken on either
 * the reject or the read path.
 */
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdatomic.h>
#include <string.h>

#include "../../internal/cell/cell_internal.h"

#define LVMPS_FAULT_COMPONENT "lvmps.kernel.fault"
#define FAULT_READ_RETRIES 256u

static inline void fault_cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#else
    atomic_signal_fence(memory_order_seq_cst);
#endif
}

struct lv_fault_log {
    lv_arena *arena;
    uint32_t capacity;
    uint32_t reserved;
    _Atomic uint32_t reserved_count; /* reserved indices (incl. in progress) */
    _Atomic uint32_t published_count; /* contiguous published records */
    uint64_t boot_generation;
    lv_fault_record *records;
    uint8_t *evidence;
};

static bool mode_valid(uint32_t mode) {
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

static bool phase_valid(uint32_t phase) {
    return phase == (uint32_t)LV_FAULT_PHASE_BLOCKED ||
           phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
           phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN ||
           phase == (uint32_t)LV_FAULT_PHASE_BYPASS;
}

static bool disposition_valid(uint32_t d) {
    return d <= (uint32_t)LV_FAULT_DISPOSITION_RECOVER;
}

static bool evidence_kind_valid(uint32_t kind) {
    return kind <= (uint32_t)LV_EVIDENCE_DISPOSAL;
}

static lv_err validate_record(const lv_fault_record *rec) {
    if (!phase_valid(rec->phase)) {
        return LV_E_INTERNAL;
    }
    if (!disposition_valid(rec->default_disposition) ||
        !disposition_valid(rec->actual_disposition)) {
        return LV_E_INTERNAL;
    }
    if (!mode_valid(rec->mode)) {
        return LV_E_INTERNAL;
    }
    if (!lvmps_cell_id_valid(rec->subject)) {
        return LV_E_INTERNAL;
    }
    if ((rec->flags & LV_FAULT_FLAG_RESERVED_MASK) != 0u) {
        return LV_E_INTERNAL;
    }
    if (rec->op.issuance_domain != 0u || rec->op.boot_generation != 0u ||
        rec->op.sequence != 0u) {
        if (!lvmps_op_id_valid(rec->op)) {
            return LV_E_INTERNAL;
        }
    }
    if (!evidence_kind_valid(rec->evidence.kind)) {
        return LV_E_INTERNAL;
    }
    if (rec->evidence.len > (size_t)LVMPS_FAULT_EVIDENCE_MAX) {
        return LV_E_INTERNAL;
    }
    if (rec->evidence.len > 0u && rec->evidence.data == NULL) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

lv_err lvmps_fault_log_create(lv_arena *arena, const lv_fault_log_config *cfg,
                              lv_fault_log **out) {
    lv_fault_log *log = NULL;
    lv_fault_record *records = NULL;
    uint8_t *evidence = NULL;
    void *mem = NULL;
    size_t rec_bytes;
    size_t ev_bytes;
    lv_err err;
    uint64_t boot_gen;

    if (arena == NULL || cfg == NULL || out == NULL || cfg->capacity < 1u ||
        cfg->reserved >= cfg->capacity) {
        return LV_E_INTERNAL;
    }
    boot_gen = lvmps_boot_generation();
    if (boot_gen == 0u) {
        return LV_E_INTERNAL;
    }
    rec_bytes = (size_t)cfg->capacity * sizeof(*records);
    if (rec_bytes / sizeof(*records) != (size_t)cfg->capacity) {
        return LV_E_ARENA_FULL;
    }
    ev_bytes = (size_t)cfg->capacity * (size_t)LVMPS_FAULT_EVIDENCE_MAX;
    if (ev_bytes / (size_t)LVMPS_FAULT_EVIDENCE_MAX != (size_t)cfg->capacity) {
        return LV_E_ARENA_FULL;
    }

    err = lvmps_arena_alloc(arena, sizeof(*log), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    log = (lv_fault_log *)mem;
    memset(log, 0, sizeof(*log));

    mem = NULL;
    err = lvmps_arena_alloc(arena, rec_bytes, 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    records = (lv_fault_record *)mem;
    memset(records, 0, rec_bytes);

    mem = NULL;
    err = lvmps_arena_alloc(arena, ev_bytes, 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    evidence = (uint8_t *)mem;
    memset(evidence, 0, ev_bytes);

    atomic_init(&log->reserved_count, 0u);
    atomic_init(&log->published_count, 0u);
    log->arena = arena;
    log->capacity = cfg->capacity;
    log->reserved = cfg->reserved;
    log->boot_generation = boot_gen;
    log->records = records;
    log->evidence = evidence;
    *out = log;
    return LV_OK;
}

lv_err lvmps_fault_emit(lv_fault_log *log, lv_fault_record *record,
                        lv_diag *out_diag) {
    lv_err err;
    bool critical;
    uint32_t limit;
    uint32_t idx;
    lv_mono_time now;
    uint8_t *ev_dst;
    size_t ev_len;
    uint64_t id;
    lv_fault_record *dst;

    if (log == NULL || record == NULL) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_FAULT_COMPONENT, "lvmps_fault_emit");
        return LV_E_INTERNAL;
    }
    err = validate_record(record);
    if (err != LV_OK) {
        lvmps_mk_diag_set(out_diag, err, LV_REASON_INTERNAL, 0u,
                          LVMPS_FAULT_COMPONENT, "lvmps_fault_emit");
        return err;
    }

    critical = (record->flags & LV_FAULT_FLAG_CRITICAL) != 0u;
    limit = critical ? log->capacity : log->capacity - log->reserved;

    if (atomic_load_explicit(&log->reserved_count, memory_order_relaxed) >=
        limit) {
        lvmps_mk_diag_set(out_diag, LV_E_ARENA_FULL, LV_REASON_FAULT_LOG_FULL,
                          0u, LVMPS_FAULT_COMPONENT, "lvmps_fault_emit");
        return LV_E_ARENA_FULL;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        lvmps_mk_diag_set(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                          LVMPS_FAULT_COMPONENT, "lvmps_fault_emit");
        return LV_E_INTERNAL;
    }
    for (;;) {
        uint32_t cur = atomic_load_explicit(&log->reserved_count,
                                            memory_order_relaxed);
        if (cur >= limit) {
            lvmps_mk_diag_set(out_diag, LV_E_ARENA_FULL,
                              LV_REASON_FAULT_LOG_FULL, 0u,
                              LVMPS_FAULT_COMPONENT, "lvmps_fault_emit");
            return LV_E_ARENA_FULL;
        }
        if (atomic_compare_exchange_weak_explicit(
                &log->reserved_count, &cur, cur + 1u, memory_order_acq_rel,
                memory_order_relaxed)) {
            idx = cur;
            break;
        }
    }

    ev_dst = log->evidence + (size_t)idx * (size_t)LVMPS_FAULT_EVIDENCE_MAX;
    ev_len = record->evidence.len;
    if (ev_len > 0u) {
        memcpy(ev_dst, record->evidence.data, ev_len);
    }
    id = (uint64_t)idx + 1u;
    dst = &log->records[idx];
    memset(dst, 0, sizeof(*dst));
    *dst = *record;
    dst->fault_id = id;
    dst->boot_generation = log->boot_generation;
    dst->occurred_at = now;
    dst->reserved = 0u;
    dst->evidence.data = ev_len > 0u ? ev_dst : NULL;
    dst->evidence.len = ev_len;
    dst->evidence.digest = lvmps_fnv1a64(dst->evidence.data, ev_len);
    record->fault_id = dst->fault_id;
    record->boot_generation = dst->boot_generation;
    record->occurred_at = dst->occurred_at;
    record->reserved = 0u;
    record->evidence.data = dst->evidence.data;
    record->evidence.digest = dst->evidence.digest;

    /* Publish in index order so readers see a contiguous immutable prefix. */
    while (atomic_load_explicit(&log->published_count,
                                memory_order_acquire) != idx) {
        fault_cpu_relax();
    }
    atomic_store_explicit(&log->published_count, idx + 1u,
                          memory_order_release);
    lvmps_mk_diag_set(out_diag, LV_OK, LV_REASON_NONE, 0u, LVMPS_FAULT_COMPONENT,
                      "lvmps_fault_emit");
    return LV_OK;
}

lv_err lvmps_fault_count(const lv_fault_log *log, uint32_t *out_count) {
    if (log == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    *out_count = atomic_load_explicit((_Atomic uint32_t *)&log->published_count,
                                      memory_order_acquire);
    return LV_OK;
}

lv_err lvmps_fault_get(const lv_fault_log *log, uint32_t index,
                       lv_fault_record *out) {
    uint32_t count;
    if (log == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    count = atomic_load_explicit((_Atomic uint32_t *)&log->published_count,
                                 memory_order_acquire);
    if (index >= count) {
        return LV_E_OUT_OF_SCOPE;
    }
    *out = log->records[index];
    return LV_OK;
}

lv_err lvmps_fault_find(const lv_fault_log *log, uint64_t fault_id,
                        lv_fault_record *out) {
    uint32_t i;
    uint32_t count;
    lv_err err = LV_E_STALE_HANDLE;

    if (log == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (fault_id == 0u) {
        return LV_E_STALE_HANDLE;
    }
    count = atomic_load_explicit((_Atomic uint32_t *)&log->published_count,
                                 memory_order_acquire);
    for (i = 0u; i < count; ++i) {
        if (log->records[i].fault_id == fault_id) {
            *out = log->records[i];
            err = LV_OK;
            break;
        }
    }
    return err;
}
