/* lv-MPS v1.11 public contract: channel message framing (MK supply primitive).
 *
 * Layer: kernel ABI / fixed point. Maturity: M0 local channel frozen; remote
 * frames/outcomes are M6c/M8 extensions.
 *
 * M0 provides a bounded in-process channel used by same-process multi-instance
 * and Stage-0 role boundaries. Cross-process Unix-socket/SCM_RIGHTS transport
 * and the four remote outcomes (not delivered / accepted / executed / unknown)
 * are implemented in M6c/M8 behind the same frame contract; the local channel
 * never claims remote execution and never treats "sent" as "executed".
 *
 * Frames carry versioned values, operation identity, target Cell generation,
 * authorization proof reference, deadline and sender scope; they never carry
 * kernel pointers. A message that cannot be delivered is not executed; a
 * remote result of UNKNOWN is never zero effect.
 */
#ifndef LVMPS_KERNEL_CHANNEL_H
#define LVMPS_KERNEL_CHANNEL_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CHANNEL_FRAME_VERSION 1u

/* Remote outcome vocabulary (M6c/M8). The M0 local channel only enqueues
 * locally; it does not return a remote outcome. */
typedef enum lv_delivery_state {
    LV_DELIVERY_NOT_DELIVERED = 0,
    LV_DELIVERY_ACCEPTED = 1,
    LV_DELIVERY_EXECUTED = 2,
    LV_DELIVERY_UNKNOWN = 3
} lv_delivery_state;

/* Message frame. payload is borrowed for send and copied into channel-owned
 * storage. On receive the returned frame and payload remain valid until the
 * next receive call on the same channel. */
typedef struct lv_channel_frame {
    uint32_t frame_version; /* LVMPS_CHANNEL_FRAME_VERSION */
    uint32_t codec_version; /* LVMPS_CODEC_VERSION */
    uint32_t kind;          /* message kind (defined by protocol/system) */
    uint32_t flags;
    uint64_t message_id;    /* assigned by send; ignored on input */
    uint64_t reply_to;      /* 0 = no reply correlation */
    lv_op_id op;
    lv_cell_id target;
    uint64_t target_generation;
    uint64_t auth_ref;      /* authorization proof reference (0 if none) */
    lv_mono_time deadline;
    uint64_t sender_issuance_domain;
    uint64_t sender_boot_generation;
    uint32_t payload_kind;  /* lv_value_kind */
    uint32_t reserved;
    lv_bytes_in payload;
} lv_channel_frame;

typedef struct lv_channel lv_channel;

/* Create a bounded local channel. capacity >= 1 messages; max_payload bounds
 * each message (0 means only empty payloads). */
lv_err lvmps_channel_create(lv_arena *arena, uint32_t capacity,
                            size_t max_payload, lv_channel **out);

/* Enqueue a frame. Copies the payload; assigns message_id. Validates frame
 * version, codec version, target identity, deadline boot generation and
 * payload bounds. Channel full -> LV_E_POOL_FULL; payload too large ->
 * LV_E_ARENA_FULL; malformed frame -> LV_E_TYPE_MISMATCH / LV_E_INTERNAL.
 * LV_OK means accepted into the local queue, not executed. */
lv_err lvmps_channel_send(lv_channel *channel, const lv_channel_frame *frame,
                          uint64_t *out_message_id, lv_diag *out_diag);

/* Dequeue the oldest frame (FIFO). Empty -> LV_E_NOT_READY. The returned
 * pointer is borrowed until the next receive on the channel. */
lv_err lvmps_channel_receive(lv_channel *channel,
                             const lv_channel_frame **out_frame,
                             lv_diag *out_diag);

/* Number of queued messages. */
lv_err lvmps_channel_pending(const lv_channel *channel, uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_CHANNEL_H */
