/* lv-MPS v1.11 fixed point: bounded local channel (M0.A1).
 *
 * Implements the M0 local profile of kernel/channel.h:
 *   - bounded in-process FIFO (capacity >= 1 messages), payloads copied into
 *     channel-owned arena storage, each frame payload bounded by max_payload;
 *   - LV_OK from send means "accepted into the local queue", never "executed";
 *     the M0 local channel produces no remote outcome and the four-state
 *     remote vocabulary (NOT_DELIVERED/ACCEPTED/EXECUTED/UNKNOWN) is declared
 *     by the public header for M6c/M8 only;
 *   - the returned frame and payload stay valid until the next receive call on
 *     the same channel: receive copies the dequeued frame into a dedicated
 *     hold area, so later send/receive traffic cannot overwrite it early;
 *   - all operations are linearizable through one internal mutex; no callback
 *     is invoked while the lock is held.
 *
 * Error mapping (channel.h):
 *   invalid arguments / non-zero reserved / bad target identity / non-zero
 *   reserved / invalid payload kind / NULL payload pointer with len > 0
 *       -> LV_E_INTERNAL
 *   frame_version or codec_version mismatch -> LV_E_TYPE_MISMATCH
 *       (reason VERSION_MISMATCH)
 *   deadline boot generation does not match this process boot -> LV_E_LEASE_EXPIRED
 *       (reason LEASE_EXPIRED; a foreign monotonic clock basis is stale)
 *   payload larger than max_payload -> LV_E_ARENA_FULL (reason CAPACITY)
 *   queue full -> LV_E_POOL_FULL (reason CAPACITY)
 *   receive from empty queue -> LV_E_NOT_READY (reason NOT_READY)
 *   arena exhausted at create -> LV_E_ARENA_FULL
 *
 * The frame carries no kernel pointer: payload is copied, and message_id is
 * assigned by send (the input message_id is ignored).
 */
#include "internal/fp/fp_internal.h"

#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>

#define FP_CHANNEL_MAGIC UINT64_C(0x4c564348414e4e31) /* "LVCHANN1" */

typedef struct fp_channel_slot {
    lv_channel_frame frame;
    uint8_t *payload; /* slot-owned payload area, NULL when max_payload == 0 */
} fp_channel_slot;

struct lv_channel {
    uint64_t magic;
    pthread_mutex_t lock;
    uint32_t capacity;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint64_t next_message_id;
    size_t max_payload;
    fp_channel_slot *slots;
    uint8_t *payload_area;
    lv_channel_frame hold_frame;
    uint8_t *hold_payload;
};

static bool fp_channel_valid(const lv_channel *channel)
{
    return channel != NULL && channel->magic == FP_CHANNEL_MAGIC &&
           channel->slots != NULL && channel->capacity >= 1;
}

static bool fp_frame_target_valid(const lv_channel_frame *frame)
{
    return lvmps_cell_id_valid(frame->target) && frame->target_generation != 0;
}

lv_err lvmps_channel_create(lv_arena *arena, uint32_t capacity,
                            size_t max_payload, lv_channel **out)
{
    lv_channel *channel = NULL;
    fp_channel_slot *slots = NULL;
    uint8_t *payload_area = NULL;
    size_t mark;
    size_t slots_bytes;
    size_t payload_bytes;
    uint64_t payload_regions;
    uint32_t i;
    lv_err rc;

    if (arena == NULL || out == NULL || capacity < 1) {
        return LV_E_INTERNAL;
    }
    slots_bytes = (size_t)capacity * sizeof(fp_channel_slot);
    payload_regions = (uint64_t)capacity + 1u;
    if (max_payload > 0 &&
        (uint64_t)max_payload > (uint64_t)SIZE_MAX / payload_regions) {
        return LV_E_ARENA_FULL;
    }
    payload_bytes = (size_t)payload_regions * max_payload;

    mark = lvmps_arena_mark(arena);
    if (mark == SIZE_MAX) {
        return LV_E_INTERNAL;
    }
    rc = lvmps_arena_alloc(arena, sizeof(*channel), _Alignof(lv_channel),
                           (void **)&channel);
    if (rc != LV_OK) {
        goto fail;
    }
    rc = lvmps_arena_alloc(arena, slots_bytes, _Alignof(fp_channel_slot),
                           (void **)&slots);
    if (rc != LV_OK) {
        goto fail;
    }
    if (payload_bytes > 0) {
        rc = lvmps_arena_alloc(arena, payload_bytes, 8u, (void **)&payload_area);
        if (rc != LV_OK) {
            goto fail;
        }
    }

    memset(channel, 0, sizeof(*channel));
    memset(slots, 0, slots_bytes);
    if (pthread_mutex_init(&channel->lock, NULL) != 0) {
        rc = LV_E_INTERNAL;
        goto fail;
    }
    channel->capacity = capacity;
    channel->max_payload = max_payload;
    channel->slots = slots;
    channel->payload_area = payload_area;
    channel->hold_payload = (payload_area != NULL)
                                ? payload_area + (size_t)capacity * max_payload
                                : NULL;
    for (i = 0; i < capacity; ++i) {
        slots[i].payload = (payload_area != NULL)
                               ? payload_area + (size_t)i * max_payload
                               : NULL;
    }
    channel->magic = FP_CHANNEL_MAGIC;

    *out = channel;
    return LV_OK;

fail:
    (void)lvmps_arena_rewind(arena, mark);
    return rc;
}

lv_err lvmps_channel_send(lv_channel *channel, const lv_channel_frame *frame,
                          uint64_t *out_message_id, lv_diag *out_diag)
{
    fp_channel_slot *slot;
    uint64_t message_id;
    size_t payload_len;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (channel == NULL || frame == NULL || out_message_id == NULL ||
        !fp_channel_valid(channel)) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "invalid argument");
        return LV_E_INTERNAL;
    }
    if (frame->frame_version != LVMPS_CHANNEL_FRAME_VERSION) {
        fp_diag_fail(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                     FP_COMPONENT_CHANNEL, "unsupported channel frame version");
        return LV_E_TYPE_MISMATCH;
    }
    if (frame->codec_version != LVMPS_CODEC_VERSION) {
        fp_diag_fail(out_diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                     FP_COMPONENT_CHANNEL, "unsupported value codec version");
        return LV_E_TYPE_MISMATCH;
    }
    if (frame->reserved != 0) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "non-zero reserved field");
        return LV_E_INTERNAL;
    }
    if (!fp_frame_target_valid(frame)) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "invalid target identity");
        return LV_E_INTERNAL;
    }
    if (frame->deadline.boot_generation != lvmps_boot_generation()) {
        fp_diag_fail(out_diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                     FP_COMPONENT_CHANNEL,
                     "deadline boot generation does not match this boot");
        return LV_E_LEASE_EXPIRED;
    }
    if (frame->payload_kind > (uint32_t)LV_VALUE_MAP) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "invalid payload kind");
        return LV_E_INTERNAL;
    }
    if (!fp_slice_valid(frame->payload)) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "payload pointer is NULL with len > 0");
        return LV_E_INTERNAL;
    }
    payload_len = frame->payload.len;
    if (payload_len > channel->max_payload) {
        fp_diag_fail(out_diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                     FP_COMPONENT_CHANNEL, "payload exceeds channel max_payload");
        return LV_E_ARENA_FULL;
    }

    (void)pthread_mutex_lock(&channel->lock);
    if (!fp_channel_valid(channel)) {
        (void)pthread_mutex_unlock(&channel->lock);
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "corrupt channel");
        return LV_E_INTERNAL;
    }
    if (channel->count >= channel->capacity) {
        (void)pthread_mutex_unlock(&channel->lock);
        fp_diag_fail(out_diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                     FP_COMPONENT_CHANNEL, "channel queue is full");
        return LV_E_POOL_FULL;
    }

    message_id = channel->next_message_id + 1u;
    if (message_id == 0) {
        message_id = 1;
    }
    slot = &channel->slots[channel->tail];
    slot->frame = *frame;
    slot->frame.message_id = message_id;
    slot->frame.payload.len = payload_len;
    if (payload_len > 0) {
        memcpy(slot->payload, frame->payload.ptr, payload_len);
        slot->frame.payload.ptr = slot->payload;
    } else {
        slot->frame.payload.ptr = NULL;
    }
    channel->next_message_id = message_id;
    channel->tail = (channel->tail + 1u) % channel->capacity;
    channel->count++;
    (void)pthread_mutex_unlock(&channel->lock);

    *out_message_id = message_id;
    return LV_OK;
}

lv_err lvmps_channel_receive(lv_channel *channel,
                             const lv_channel_frame **out_frame,
                             lv_diag *out_diag)
{
    fp_channel_slot *slot;
    size_t payload_len;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (channel == NULL || out_frame == NULL || !fp_channel_valid(channel)) {
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "invalid argument");
        return LV_E_INTERNAL;
    }

    (void)pthread_mutex_lock(&channel->lock);
    if (!fp_channel_valid(channel)) {
        (void)pthread_mutex_unlock(&channel->lock);
        fp_diag_fail(out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                     FP_COMPONENT_CHANNEL, "corrupt channel");
        return LV_E_INTERNAL;
    }
    if (channel->count == 0) {
        (void)pthread_mutex_unlock(&channel->lock);
        fp_diag_fail(out_diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                     FP_COMPONENT_CHANNEL, "channel queue is empty");
        return LV_E_NOT_READY;
    }

    slot = &channel->slots[channel->head];
    payload_len = slot->frame.payload.len;
    channel->hold_frame = slot->frame;
    if (payload_len > 0) {
        memcpy(channel->hold_payload, slot->payload, payload_len);
        channel->hold_frame.payload.ptr = channel->hold_payload;
    } else {
        channel->hold_frame.payload.ptr = NULL;
    }
    channel->hold_frame.payload.len = payload_len;
    channel->head = (channel->head + 1u) % channel->capacity;
    channel->count--;
    (void)pthread_mutex_unlock(&channel->lock);

    *out_frame = &channel->hold_frame;
    return LV_OK;
}

lv_err lvmps_channel_pending(const lv_channel *channel, uint32_t *out_count)
{
    lv_channel *mutable_channel;

    if (channel == NULL || out_count == NULL || !fp_channel_valid(channel)) {
        return LV_E_INTERNAL;
    }
    mutable_channel = (lv_channel *)channel;
    (void)pthread_mutex_lock(&mutable_channel->lock);
    if (!fp_channel_valid(channel)) {
        (void)pthread_mutex_unlock(&mutable_channel->lock);
        return LV_E_INTERNAL;
    }
    *out_count = channel->count;
    (void)pthread_mutex_unlock(&mutable_channel->lock);
    return LV_OK;
}
