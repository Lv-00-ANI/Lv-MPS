/* lv-MPS v1.11 internal: ownership durable journal codec.
 *
 * Private to src/v111/kernel/ownership/. Slots keep the public record /
 * transfer / obligation copies inline with bounded evidence storage so that
 * state snapshots can be persisted and replayed without dangling pointers.
 * Internal slot evidence.data is always NULL; outputs re-point it at the slot
 * buffer (borrowed until the next call or close).
 */
#ifndef LVMPS_KERNEL_OWNERSHIP_CODEC_H
#define LVMPS_KERNEL_OWNERSHIP_CODEC_H

#include <lvmps/kernel/ownership.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_OWNERSHIP_EVIDENCE_MAX 1024u
#define LVMPS_OWNERSHIP_JOURNAL_FORMAT 1u
#define LVMPS_OWNERSHIP_JOURNAL_MAGIC "LVMPSOW1"

typedef struct own_record_slot {
    lv_ownership_record rec;
    uint8_t ev[LVMPS_OWNERSHIP_EVIDENCE_MAX];
} own_record_slot;

typedef struct own_transfer_slot {
    lv_ownership_transfer tr;
    uint8_t ev[LVMPS_OWNERSHIP_EVIDENCE_MAX];
} own_transfer_slot;

typedef struct own_obligation_slot {
    lv_ownership_obligation ob;
    uint8_t ev[LVMPS_OWNERSHIP_EVIDENCE_MAX];
} own_obligation_slot;

enum {
    OWN_JEV_NONE = 0,
    OWN_JEV_ACQUIRE = 1,
    OWN_JEV_DERIVE = 2,
    OWN_JEV_TRANSFER_BEGIN = 3,
    OWN_JEV_TRANSFER_CONFIRM = 4,
    OWN_JEV_TRANSFER_DECLINE = 5,
    OWN_JEV_END_RELEASE = 6,
    OWN_JEV_END_TRANSFER = 7,
    OWN_JEV_END_POOL = 8,
    OWN_JEV_OBLIGATION_ADD = 9,
    OWN_JEV_OBLIGATION_RESOLVE = 10,
    OWN_JEV_END_MAX = 10
};

enum {
    OWN_JENTITY_RECORD = 1,
    OWN_JENTITY_TRANSFER = 2,
    OWN_JENTITY_OBLIGATION = 3
};

typedef struct own_event {
    uint32_t kind;
    uint32_t n_records;
    uint32_t n_transfers;
    uint32_t n_obligations;
    own_record_slot *records;
    own_transfer_slot *transfers;
    own_obligation_slot *obligations;
} own_event;

/* Encode one event. rec/tr may be NULL; obs may be NULL when nobs==0. The
 * returned buffer is malloc-owned by the caller. Returns LV_E_ARENA_FULL on
 * allocation failure or LV_E_INTERNAL for bad arguments. */
lv_err own_event_encode(uint32_t kind, const own_record_slot *rec,
                        const own_transfer_slot *tr,
                        const own_obligation_slot *const *obs, uint32_t nobs,
                        uint8_t **out, size_t *out_len);

/* Decode one event into newly calloc-owned entity arrays. */
lv_err own_event_decode(const uint8_t *buf, size_t len, own_event *out);

/* Free arrays owned by an own_event (not the event itself). */
void own_event_free(own_event *ev);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_OWNERSHIP_CODEC_H */
