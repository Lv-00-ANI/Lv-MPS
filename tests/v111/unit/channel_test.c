/* M0.A1 local channel unit tests (m0-fp).
 *
 * Covers kernel/channel.h M0 local profile: bounded FIFO, frame validation,
 * payload copy and bounds, message_id assignment, hold-buffer lifetime,
 * capacity/full/empty named failures, delivery-state vocabulary and
 * concurrent producer/consumer FIFO ordering.
 */
#include "fp_test_util.h"

#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

_Static_assert(LV_DELIVERY_NOT_DELIVERED == 0, "delivery state 0");
_Static_assert(LV_DELIVERY_ACCEPTED == 1, "delivery state 1");
_Static_assert(LV_DELIVERY_EXECUTED == 2, "delivery state 2");
_Static_assert(LV_DELIVERY_UNKNOWN == 3, "delivery state 3");

static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char g_storage[65536];
static lv_arena *g_arena = NULL;

static int reset_arena(size_t size)
{
    if (size > sizeof(g_storage) || size < LVMPS_ARENA_MIN_SIZE) {
        return 0;
    }
    memset(g_storage, 0, sizeof(g_storage));
    return lvmps_arena_create(g_storage, size, &g_arena) == LV_OK;
}

static lv_channel *new_channel(uint32_t capacity, size_t max_payload)
{
    lv_channel *channel = NULL;
    if (!reset_arena(sizeof(g_storage))) {
        return NULL;
    }
    if (lvmps_channel_create(g_arena, capacity, max_payload, &channel) != LV_OK) {
        return NULL;
    }
    return channel;
}

static lv_channel_frame base_frame(void)
{
    lv_channel_frame frame;
    lv_mono_time now;

    memset(&frame, 0, sizeof(frame));
    (void)lvmps_clock_mono(&now);
    frame.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
    frame.codec_version = LVMPS_CODEC_VERSION;
    frame.kind = 1u;
    frame.flags = 0u;
    frame.message_id = 0u;
    frame.reply_to = 0u;
    frame.op.issuance_domain = 1u;
    frame.op.boot_generation = now.boot_generation;
    frame.op.sequence = 1u;
    frame.target.realm = 1u;
    frame.target.instance = 2u;
    frame.target.generation = 3u;
    frame.target_generation = 3u;
    frame.auth_ref = 0u;
    frame.deadline = now;
    frame.sender_issuance_domain = 1u;
    frame.sender_boot_generation = now.boot_generation;
    frame.payload_kind = LV_VALUE_BYTES;
    frame.reserved = 0u;
    frame.payload.ptr = NULL;
    frame.payload.len = 0u;
    return frame;
}

static void test_create_and_validation(void)
{
    lv_channel *channel = NULL;
    lv_arena *small = NULL;
    lv_err rc;
    uint32_t pending = 99u;

    rc = lvmps_channel_create(NULL, 2, 8, &channel);
    FP_CHECK(rc == LV_E_INTERNAL && channel == NULL, "create NULL arena rc=%u", rc);
    if (!reset_arena(sizeof(g_storage))) {
        FP_CHECK(0, "arena create failed");
        return;
    }
    rc = lvmps_channel_create(g_arena, 2, 8, NULL);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL out rc=%u", rc);
    rc = lvmps_channel_create(g_arena, 0, 8, &channel);
    FP_CHECK(rc == LV_E_INTERNAL && channel == NULL, "capacity 0 rc=%u", rc);
    rc = lvmps_channel_create(g_arena, 2, SIZE_MAX, &channel);
    FP_CHECK(rc == LV_E_ARENA_FULL && channel == NULL, "huge payload rc=%u", rc);
    rc = lvmps_channel_create(g_arena, UINT32_MAX, SIZE_MAX, &channel);
    FP_CHECK(rc == LV_E_ARENA_FULL && channel == NULL,
             "huge capacity/payload rc=%u", rc);
    FP_CHECK(lvmps_arena_used(g_arena) == 0,
             "failed channel creates leave arena unchanged");

    memset(g_storage, 0, 256);
    rc = lvmps_arena_create(g_storage, 256, &small);
    FP_CHECK(rc == LV_OK, "small arena rc=%u", rc);
    rc = lvmps_channel_create(small, 16, 64, &channel);
    FP_CHECK(rc == LV_E_ARENA_FULL && channel == NULL,
             "arena too small rc=%u", rc);
    FP_CHECK(lvmps_arena_used(small) == 0, "arena too small rewind");

    channel = new_channel(3, 16);
    FP_CHECK(channel != NULL, "create channel");
    if (channel == NULL) {
        return;
    }
    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 0u,
             "new channel pending=0, got %u", pending);
    FP_CHECK(lvmps_channel_pending(NULL, &pending) == LV_E_INTERNAL,
             "pending NULL channel");
    FP_CHECK(lvmps_channel_pending(channel, NULL) == LV_E_INTERNAL,
             "pending NULL out");
}

static void test_fifo_and_fields(void)
{
    lv_channel *channel = new_channel(4, 16);
    lv_channel_frame frame;
    const lv_channel_frame *out = NULL;
    lv_diag diag;
    uint64_t id1 = 0;
    uint64_t id2 = 0;
    uint64_t id3 = 0;
    uint32_t pending = 0;
    static const uint8_t payload1[5] = {'h', 'e', 'l', 'l', 'o'};
    static const uint8_t payload2[3] = {1, 2, 3};
    static const uint8_t payload3[8] = {9, 8, 7, 6, 5, 4, 3, 2};
    lv_mono_time now;

    if (channel == NULL) {
        FP_CHECK(0, "channel create failed");
        return;
    }
    (void)lvmps_clock_mono(&now);

    frame = base_frame();
    frame.kind = 42u;
    frame.flags = 7u;
    frame.message_id = 999u; /* must be ignored */
    frame.reply_to = 77u;
    frame.op.issuance_domain = 101u;
    frame.op.boot_generation = now.boot_generation;
    frame.op.sequence = 202u;
    frame.target.realm = 5u;
    frame.target.instance = 6u;
    frame.target.generation = 7u;
    frame.target_generation = 7u;
    frame.auth_ref = 88u;
    frame.deadline.ns = now.ns;
    frame.deadline.boot_generation = now.boot_generation;
    frame.sender_issuance_domain = 303u;
    frame.sender_boot_generation = 404u;
    frame.payload_kind = LV_VALUE_BYTES;
    frame.payload.ptr = payload1;
    frame.payload.len = sizeof(payload1);
    memset(&diag, 0xEE, sizeof(diag));
    FP_CHECK(lvmps_channel_send(channel, &frame, &id1, &diag) == LV_OK,
             "send frame1");
    FP_CHECK(id1 != 0u && id1 != 999u, "message_id assigned by send: %llu",
             (unsigned long long)id1);
    FP_CHECK(diag.status == LV_OK && diag.reason == LV_REASON_NONE,
             "send success clears diag");

    frame.kind = 43u;
    frame.message_id = 0u;
    frame.reply_to = 0u;
    frame.payload.ptr = payload2;
    frame.payload.len = sizeof(payload2);
    FP_CHECK(lvmps_channel_send(channel, &frame, &id2, NULL) == LV_OK,
             "send frame2");
    frame.kind = 44u;
    frame.payload.ptr = payload3;
    frame.payload.len = sizeof(payload3);
    FP_CHECK(lvmps_channel_send(channel, &frame, &id3, &diag) == LV_OK,
             "send frame3");
    FP_CHECK(id1 != id2 && id2 != id3 && id1 != id3,
             "message ids are unique: %llu %llu %llu",
             (unsigned long long)id1, (unsigned long long)id2,
             (unsigned long long)id3);
    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 3u,
             "pending=3, got %u", pending);

    /* FIFO order and full field preservation. */
    {
        static const uint8_t *const payloads[3] = {payload1, payload2, payload3};
        static const size_t lens[3] = {sizeof(payload1), sizeof(payload2),
                                       sizeof(payload3)};
        static const uint32_t kinds[3] = {42u, 43u, 44u};
        static const uint64_t ids[3] = {0, 0, 0};
        (void)ids;
        unsigned i;

        for (i = 0; i < 3u; ++i) {
            out = NULL;
            FP_CHECK(lvmps_channel_receive(channel, &out, &diag) == LV_OK,
                     "receive %u", i);
            if (out == NULL) {
                continue;
            }
            FP_CHECK(out->frame_version == LVMPS_CHANNEL_FRAME_VERSION &&
                         out->codec_version == LVMPS_CODEC_VERSION &&
                         out->kind == kinds[i] && out->payload_kind == LV_VALUE_BYTES,
                     "frame %u header preserved", i);
            FP_CHECK(out->message_id == (i == 0 ? id1 : (i == 1 ? id2 : id3)),
                     "frame %u message_id assignment", i);
            FP_CHECK(out->payload.len == lens[i], "frame %u payload len", i);
            FP_CHECK(out->payload.len == 0 ||
                         memcmp(out->payload.ptr, payloads[i], lens[i]) == 0,
                     "frame %u payload bytes", i);
        }
    }
    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 0u,
             "pending=0 after drain, got %u", pending);

    /* Field preservation on the first frame (re-sent). */
    frame = base_frame();
    frame.kind = 0xCAFEu;
    frame.flags = 0x5u;
    frame.message_id = 0xFFFFFFFFFFFFFFFFULL;
    frame.reply_to = 0x1234u;
    frame.op.issuance_domain = 101u;
    frame.op.boot_generation = now.boot_generation;
    frame.op.sequence = 202u;
    frame.target.realm = 5u;
    frame.target.instance = 6u;
    frame.target.generation = 7u;
    frame.target_generation = 7u;
    frame.auth_ref = 88u;
    frame.deadline.ns = now.ns + 1000u;
    frame.deadline.boot_generation = now.boot_generation;
    frame.sender_issuance_domain = 303u;
    frame.sender_boot_generation = 404u;
    frame.payload.ptr = payload1;
    frame.payload.len = sizeof(payload1);
    {
        uint64_t id = 0;
        FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK,
                 "send full-field frame");
        out = NULL;
        FP_CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_OK,
                 "receive full-field frame");
        if (out != NULL) {
            FP_CHECK(out->kind == 0xCAFEu && out->flags == 0x5u &&
                         out->message_id == id && out->message_id != UINT64_MAX &&
                         out->reply_to == 0x1234u &&
                         out->op.issuance_domain == 101u &&
                         out->op.boot_generation == now.boot_generation &&
                         out->op.sequence == 202u &&
                         out->target.realm == 5u && out->target.instance == 6u &&
                         out->target.generation == 7u &&
                         out->target_generation == 7u &&
                         out->auth_ref == 88u &&
                         out->deadline.ns == now.ns + 1000u &&
                         out->deadline.boot_generation == now.boot_generation &&
                         out->sender_issuance_domain == 303u &&
                         out->sender_boot_generation == 404u &&
                         out->payload_kind == LV_VALUE_BYTES &&
                         out->reserved == 0u,
                     "all frame fields preserved and input message_id ignored");
        }
    }
}

static void test_payload_copy_and_hold_lifetime(void)
{
    lv_channel *channel = new_channel(3, 8);
    lv_channel_frame frame;
    const lv_channel_frame *first = NULL;
    const lv_channel_frame *second = NULL;
    const lv_channel_frame *third = NULL;
    uint8_t buffer[8];
    uint64_t id = 0;

    if (channel == NULL) {
        FP_CHECK(0, "channel create failed");
        return;
    }

    /* Source buffer mutation after send must not affect the queued payload. */
    memcpy(buffer, "AAAA", 4);
    frame = base_frame();
    frame.kind = 1u;
    frame.payload.ptr = buffer;
    frame.payload.len = 4u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK, "send A");
    memcpy(buffer, "BBBB", 4);
    frame.kind = 2u;
    frame.payload.ptr = buffer;
    frame.payload.len = 4u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK, "send B");
    memcpy(buffer, "ZZZZ", 4);

    FP_CHECK(lvmps_channel_receive(channel, &first, NULL) == LV_OK, "recv A");
    FP_CHECK(first != NULL && first->payload.len == 4u &&
                 memcmp(first->payload.ptr, "AAAA", 4) == 0,
             "queued payload is a private copy (source mutated)");
    FP_CHECK(first != NULL && first->payload.ptr != buffer,
             "received payload pointer is channel-owned");

    /* Refill while the previous frame is still borrowed: the hold buffer must
     * keep the borrowed frame valid and unchanged until the next receive. */
    memcpy(buffer, "CCCC", 4);
    frame.kind = 3u;
    frame.payload.ptr = buffer;
    frame.payload.len = 4u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK, "send C");
    memcpy(buffer, "DDDD", 4);
    frame.kind = 4u;
    frame.payload.ptr = buffer;
    frame.payload.len = 4u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK, "send D");
    {
        const lv_channel_frame *probe = first;
        FP_CHECK(probe->kind == 1u && probe->payload.len == 4u &&
                     memcmp(probe->payload.ptr, "AAAA", 4) == 0,
                 "borrowed frame stays valid while queue wraps (before next recv)");
    }

    FP_CHECK(lvmps_channel_receive(channel, &second, NULL) == LV_OK, "recv B");
    FP_CHECK(second == first, "same hold pointer returned on next receive");
    FP_CHECK(second != NULL && second->kind == 2u &&
                 second->payload.len == 4u &&
                 memcmp(second->payload.ptr, "BBBB", 4) == 0,
             "hold buffer now carries frame B");
    FP_CHECK(lvmps_channel_receive(channel, &third, NULL) == LV_OK, "recv C");
    FP_CHECK(third != NULL && third->kind == 3u &&
                 memcmp(third->payload.ptr, "CCCC", 4) == 0,
             "FIFO order C after B");
    FP_CHECK(lvmps_channel_receive(channel, &third, NULL) == LV_OK, "recv D");
    FP_CHECK(third != NULL && third->kind == 4u &&
                 memcmp(third->payload.ptr, "DDDD", 4) == 0,
             "FIFO order D after C");
}

static void test_bounds_full_empty(void)
{
    lv_channel *channel = new_channel(2, 4);
    lv_channel_frame frame;
    const lv_channel_frame *out = (const lv_channel_frame *)0x1;
    lv_diag diag;
    uint8_t payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint64_t id = 0xEEEEEEEEEEEEEEEEULL;
    uint32_t pending = 99u;

    if (channel == NULL) {
        FP_CHECK(0, "channel create failed");
        return;
    }
    frame = base_frame();

    /* Empty receive: E_NOT_READY, output untouched. */
    memset(&diag, 0xEE, sizeof(diag));
    FP_CHECK(lvmps_channel_receive(channel, &out, &diag) == LV_E_NOT_READY,
             "empty receive rc");
    FP_CHECK(out == (const lv_channel_frame *)0x1,
             "empty receive leaves *out_frame unchanged");
    FP_CHECK(diag.status == LV_E_NOT_READY &&
                 diag.reason == LV_REASON_NOT_READY && diag.component != NULL,
             "empty receive diag status=%u reason=%u", diag.status, diag.reason);

    /* Payload bounds: exact max accepted, one over rejected as E_ARENA_FULL. */
    frame.payload.ptr = payload;
    frame.payload.len = 4u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, &diag) == LV_OK,
             "exact max payload accepted");
    id = 0xEEEEEEEEEEEEEEEEULL;
    frame.payload.len = 5u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, &diag) == LV_E_ARENA_FULL,
             "payload too large rc");
    FP_CHECK(id == 0xEEEEEEEEEEEEEEEEULL, "oversize send leaves out id");
    FP_CHECK(diag.status == LV_E_ARENA_FULL &&
                 diag.reason == LV_REASON_CAPACITY,
             "oversize diag status=%u reason=%u", diag.status, diag.reason);
    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 1u,
             "oversize send did not enqueue: pending=%u", pending);
    frame.payload.len = 4u;

    /* Fill to capacity (one already queued). */
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK,
             "second send fills queue");
    id = 0xEEEEEEEEEEEEEEEEULL;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, &diag) == LV_E_POOL_FULL,
             "full queue rc");
    FP_CHECK(id == 0xEEEEEEEEEEEEEEEEULL, "full send leaves out id");
    FP_CHECK(diag.status == LV_E_POOL_FULL && diag.reason == LV_REASON_CAPACITY &&
                 diag.component != NULL,
             "full diag status=%u reason=%u", diag.status, diag.reason);
    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 2u,
             "full queue keeps pending=2, got %u", pending);

    /* Drain one and enqueue again; FIFO order preserved. */
    FP_CHECK(lvmps_channel_receive(channel, &out, &diag) == LV_OK, "drain one");
    FP_CHECK(diag.status == LV_OK && diag.reason == LV_REASON_NONE,
             "receive success clears diag");
    frame.kind = 9u;
    FP_CHECK(lvmps_channel_send(channel, &frame, &id, NULL) == LV_OK,
             "send after drain");
    FP_CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_OK &&
                 out != NULL && out->kind == 1u,
             "FIFO: second original frame before new kind 9");
    FP_CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_OK &&
                 out != NULL && out->kind == 9u,
             "FIFO: kind 9 last");
    FP_CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_E_NOT_READY,
             "empty again");

    /* max_payload == 0: only empty payloads are legal. */
    {
        lv_channel *empty = new_channel(1, 0);
        lv_channel_frame f;
        const lv_channel_frame *received = NULL;
        uint64_t eid = 0;

        if (empty == NULL) {
            FP_CHECK(0, "empty payload channel create failed");
            return;
        }
        f = base_frame();
        f.payload.ptr = NULL;
        f.payload.len = 0u;
        FP_CHECK(lvmps_channel_send(empty, &f, &eid, &diag) == LV_OK,
                 "empty payload accepted with max_payload=0");
        FP_CHECK(lvmps_channel_send(empty, &f, &eid, &diag) == LV_E_POOL_FULL,
                 "capacity 1 full with empty payload");
        FP_CHECK(lvmps_channel_receive(empty, &received, NULL) == LV_OK &&
                     received != NULL && received->payload.len == 0u,
                 "empty payload received len=0");
        eid = 0xEEEEEEEEEEEEEEEEULL;
        f.payload.ptr = payload;
        f.payload.len = 1u;
        FP_CHECK(lvmps_channel_send(empty, &f, &eid, &diag) == LV_E_ARENA_FULL,
                 "non-empty payload rejected when max_payload=0");
        FP_CHECK(eid == 0xEEEEEEEEEEEEEEEEULL,
                 "max_payload=0 rejection leaves out id");
    }
}

static void test_frame_validation(void)
{
    lv_channel *channel = new_channel(4, 8);
    lv_channel_frame frame;
    lv_channel_frame bad;
    lv_diag diag;
    uint64_t id;
    uint64_t sentinel = 0xEEEEEEEEEEEEEEEEULL;
    uint32_t pending = 0;
    uint8_t payload[4] = {1, 2, 3, 4};

    if (channel == NULL) {
        FP_CHECK(0, "channel create failed");
        return;
    }
    frame = base_frame();
    frame.payload.ptr = payload;
    frame.payload.len = 4u;

    /* NULL arguments. */
    FP_CHECK(lvmps_channel_send(NULL, &frame, &id, &diag) == LV_E_INTERNAL,
             "send NULL channel");
    FP_CHECK(lvmps_channel_send(channel, NULL, &id, &diag) == LV_E_INTERNAL,
             "send NULL frame");
    FP_CHECK(lvmps_channel_send(channel, &frame, NULL, &diag) == LV_E_INTERNAL,
             "send NULL out_message_id");
    FP_CHECK(lvmps_channel_receive(NULL, (const lv_channel_frame **)&id, &diag) ==
                 LV_E_INTERNAL,
             "receive NULL channel");

    /* Version mismatches. */
    {
        uint32_t versions[3] = {0u, 2u, 99u};
        unsigned i;
        for (i = 0; i < 3u; ++i) {
            bad = frame;
            bad.frame_version = versions[i];
            id = sentinel;
            FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) ==
                         LV_E_TYPE_MISMATCH,
                     "frame version %u rejected", versions[i]);
            FP_CHECK(id == sentinel, "bad version leaves out id");
            FP_CHECK(diag.status == LV_E_TYPE_MISMATCH &&
                         diag.reason == LV_REASON_VERSION_MISMATCH,
                     "frame version diag status=%u reason=%u", diag.status,
                     diag.reason);
            bad = frame;
            bad.codec_version = versions[i];
            id = sentinel;
            FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) ==
                         LV_E_TYPE_MISMATCH,
                     "codec version %u rejected", versions[i]);
            FP_CHECK(diag.status == LV_E_TYPE_MISMATCH &&
                         diag.reason == LV_REASON_VERSION_MISMATCH,
                     "codec version diag");
        }
    }
    {
        bad = frame;
        bad.reserved = 1u;
        id = sentinel;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "non-zero reserved rejected");
        FP_CHECK(id == sentinel && diag.reason == LV_REASON_INTERNAL,
                 "reserved diag");
    }

    /* Target identity. */
    {
        bad = frame;
        bad.target.realm = 0u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "zero target realm rejected");
        FP_CHECK(diag.reason == LV_REASON_INTERNAL, "target realm diag");
        bad = frame;
        bad.target.instance = 0u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "zero target instance rejected");
        bad = frame;
        bad.target.generation = 0u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "zero target generation rejected");
        bad = frame;
        bad.target_generation = 0u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "zero target_generation rejected");
        FP_CHECK(diag.reason == LV_REASON_INTERNAL, "target_generation diag");
    }

    /* Deadline boot generation must be the current boot; a deadline in the
     * past (same boot) is forwarded for the receiver/gate to reject. */
    {
        bad = frame;
        bad.deadline.boot_generation = 0u;
        id = sentinel;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) ==
                     LV_E_LEASE_EXPIRED,
                 "deadline boot 0 rejected");
        FP_CHECK(id == sentinel, "deadline failure leaves out id");
        FP_CHECK(diag.status == LV_E_LEASE_EXPIRED &&
                     diag.reason == LV_REASON_LEASE_EXPIRED,
                 "deadline diag status=%u reason=%u", diag.status, diag.reason);
        bad.deadline.boot_generation = lvmps_boot_generation() ^ 1u;
        if (bad.deadline.boot_generation == 0u) {
            bad.deadline.boot_generation = 2u;
        }
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) ==
                     LV_E_LEASE_EXPIRED,
                 "foreign deadline boot rejected");
        FP_CHECK(diag.reason == LV_REASON_LEASE_EXPIRED, "foreign deadline diag");
    }

    /* Payload kind / pointer / bounds. */
    {
        bad = frame;
        bad.payload_kind = 7u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "payload_kind 7 rejected");
        FP_CHECK(diag.reason == LV_REASON_INTERNAL, "payload kind diag");
        bad = frame;
        bad.payload_kind = 99u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "payload_kind 99 rejected");
        bad = frame;
        bad.payload.ptr = NULL;
        bad.payload.len = 1u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &id, &diag) == LV_E_INTERNAL,
                 "NULL payload ptr with len>0 rejected");
        FP_CHECK(diag.reason == LV_REASON_INTERNAL, "payload ptr diag");
    }

    FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 0u,
             "all rejected frames left queue empty: pending=%u", pending);

    /* Positive controls for the interpretations above: a past deadline in the
     * current boot and a target_generation different from target.generation
     * but non-zero are accepted and forwarded unchanged. */
    {
        const lv_channel_frame *out = NULL;
        uint64_t okid = 0;

        bad = frame;
        bad.deadline.ns = 1u;
        bad.deadline.boot_generation = lvmps_boot_generation();
        bad.target_generation = 77u;
        bad.payload_kind = LV_VALUE_NONE;
        bad.payload.ptr = NULL;
        bad.payload.len = 0u;
        FP_CHECK(lvmps_channel_send(channel, &bad, &okid, &diag) == LV_OK,
                 "past-deadline/non-equal target_generation frame accepted: rc=%u",
                 diag.status);
        FP_CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_OK &&
                     out != NULL && out->deadline.ns == 1u &&
                     out->target_generation == 77u &&
                     out->payload.len == 0u,
                 "forwarded values unchanged");
    }
}

/* ---- concurrency worker plumbing ---- */

typedef struct conc_shared_s {
    lv_channel *channel;
    atomic_int done_count;
    atomic_uint received_count;
    atomic_uint errors;
} conc_shared;

typedef struct producer_arg_s {
    conc_shared *shared;
    unsigned index;
} producer_arg;

typedef struct consumer_arg_s {
    conc_shared *shared;
} consumer_arg;

static void *channel_producer_main(void *opaque)
{
    producer_arg *arg = (producer_arg *)opaque;
    conc_shared *shared = arg->shared;
    unsigned seq;

    for (seq = 0; seq < 300u; ++seq) {
        uint32_t payload[3];
        lv_channel_frame frame = base_frame();
        uint64_t id = 0;
        lv_diag diag;
        lv_err rc;
        int spins = 0;

        payload[0] = arg->index;
        payload[1] = seq;
        payload[2] = (arg->index * 2654435761u) ^ (seq * 40503u);
        frame.kind = 100u + arg->index;
        frame.payload_kind = LV_VALUE_BYTES;
        frame.payload.ptr = (const uint8_t *)payload;
        frame.payload.len = sizeof(payload);
        for (;;) {
            rc = lvmps_channel_send(shared->channel, &frame, &id, &diag);
            if (rc == LV_OK) {
                break;
            }
            if (rc == LV_E_POOL_FULL) {
                spins++;
                if (spins > 2000000) {
                    atomic_fetch_add(&shared->errors, 1);
                    break;
                }
                sched_yield();
                continue;
            }
            atomic_fetch_add(&shared->errors, 1);
            break;
        }
    }
    atomic_fetch_add(&shared->done_count, 1);
    return NULL;
}

static void *channel_consumer_main(void *opaque)
{
    consumer_arg *arg = (consumer_arg *)opaque;
    conc_shared *shared = arg->shared;
    unsigned next_seq[4] = {0u, 0u, 0u, 0u};
    unsigned received = 0;
    const unsigned total = 4u * 300u;
    uint64_t previous_id = 0;

    while (received < total) {
        const lv_channel_frame *frame = NULL;
        lv_err rc = lvmps_channel_receive(shared->channel, &frame, NULL);

        if (rc == LV_E_NOT_READY) {
            sched_yield();
            continue;
        }
        if (rc != LV_OK || frame == NULL) {
            atomic_fetch_add(&shared->errors, 1);
            break;
        }
        if (frame->payload.len != 12u || frame->payload.ptr == NULL) {
            atomic_fetch_add(&shared->errors, 1);
            break;
        }
        {
            uint32_t payload[3];
            unsigned producer;
            unsigned seq;
            uint32_t checksum;

            memcpy(payload, frame->payload.ptr, 12u);
            producer = payload[0];
            seq = payload[1];
            checksum = payload[2];
            if (producer >= 4u || frame->kind != 100u + producer ||
                seq != next_seq[producer] ||
                checksum != ((producer * 2654435761u) ^ (seq * 40503u))) {
                atomic_fetch_add(&shared->errors, 1);
                break;
            }
            next_seq[producer] = seq + 1u;
        }
        if (frame->message_id == 0u || frame->message_id <= previous_id) {
            atomic_fetch_add(&shared->errors, 1);
            break;
        }
        previous_id = frame->message_id;
        if (frame->target.realm != 1u || frame->target_generation != 3u ||
            frame->frame_version != LVMPS_CHANNEL_FRAME_VERSION) {
            atomic_fetch_add(&shared->errors, 1);
            break;
        }
        received++;
        atomic_store_explicit(&shared->received_count, received,
                              memory_order_relaxed);
    }
    return NULL;
}

static void test_concurrency(void)
{
    enum { PRODUCERS = 4, PER_PRODUCER = 300, CAPACITY = 8 };
    lv_channel *channel = new_channel(CAPACITY, 16);
    pthread_t producers[PRODUCERS];
    pthread_t consumer;
    conc_shared shared;
    producer_arg pargs[PRODUCERS];
    consumer_arg carg;
    unsigned i;

    if (channel == NULL) {
        FP_CHECK(0, "channel create failed");
        return;
    }
    memset(&shared, 0, sizeof(shared));
    shared.channel = channel;
    atomic_init(&shared.done_count, 0);
    atomic_init(&shared.received_count, 0);
    atomic_init(&shared.errors, 0);
    for (i = 0; i < PRODUCERS; ++i) {
        pargs[i].shared = &shared;
        pargs[i].index = i;
    }
    carg.shared = &shared;

    fp_test_watchdog(30);
    for (i = 0; i < PRODUCERS; ++i) {
        FP_CHECK(pthread_create(&producers[i], NULL, channel_producer_main,
                                &pargs[i]) == 0,
                 "producer %u create", i);
    }
    FP_CHECK(pthread_create(&consumer, NULL, channel_consumer_main, &carg) == 0,
             "consumer create");
    for (i = 0; i < PRODUCERS; ++i) {
        (void)pthread_join(producers[i], NULL);
    }
    (void)pthread_join(consumer, NULL);
    fp_test_watchdog_cancel();

    FP_CHECK(atomic_load(&shared.errors) == 0u, "concurrent channel errors=%u",
             atomic_load(&shared.errors));
    FP_CHECK(atomic_load(&shared.done_count) == PRODUCERS,
             "all producers finished");
    FP_CHECK(atomic_load(&shared.received_count) == PRODUCERS * PER_PRODUCER,
             "all %u messages received, got %u", PRODUCERS * PER_PRODUCER,
             atomic_load(&shared.received_count));
    {
        uint32_t pending = 99u;
        FP_CHECK(lvmps_channel_pending(channel, &pending) == LV_OK &&
                     pending == 0u,
                 "queue drained after concurrency: pending=%u", pending);
    }
}

int main(void)
{
    test_create_and_validation();
    test_fifo_and_fields();
    test_payload_copy_and_hold_lifetime();
    test_bounds_full_empty();
    test_frame_validation();
    test_concurrency();
    return fp_test_done("channel");
}
