/* LVMPS-NEG: reason=E_POOL_FULL exit=1 side_effect=0 */
/* M0.A1 negative: a full local channel rejects with a named failure and keeps
 * every queued message intact.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static lv_channel_frame make_frame(uint32_t kind, const uint8_t *payload,
                                   size_t len)
{
    lv_channel_frame frame;
    lv_mono_time now;

    memset(&frame, 0, sizeof(frame));
    CHECK(lvmps_clock_mono(&now) == LV_OK, "clock");
    frame.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
    frame.codec_version = LVMPS_CODEC_VERSION;
    frame.kind = kind;
    frame.op.issuance_domain = 1u;
    frame.op.boot_generation = now.boot_generation;
    frame.op.sequence = 1u;
    frame.target.realm = 1u;
    frame.target.instance = 2u;
    frame.target.generation = 3u;
    frame.target_generation = 3u;
    frame.deadline = now;
    frame.payload_kind = LV_VALUE_BYTES;
    frame.payload.ptr = payload;
    frame.payload.len = len;
    return frame;
}

int main(void)
{
    _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[16384];
    lv_arena *arena = NULL;
    lv_channel *channel = NULL;
    lv_channel_frame frame;
    const lv_channel_frame *out = NULL;
    lv_diag diag;
    uint64_t id1 = 0;
    uint64_t id2 = 0;
    uint64_t rejected_id = UINT64_C(0xEEEEEEEEEEEEEEEE);
    uint32_t pending = 99u;
    static const uint8_t p1[3] = {'o', 'n', 'e'};
    static const uint8_t p2[3] = {'t', 'w', 'o'};
    static const uint8_t p3[3] = {'b', 'a', 'd'};
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    rc = lvmps_arena_create(storage, sizeof(storage), &arena);
    CHECK(rc == LV_OK, "arena rc=%u", rc);
    rc = lvmps_channel_create(arena, 2u, 8u, &channel);
    CHECK(rc == LV_OK && channel != NULL, "channel create rc=%u", rc);
    if (rc != LV_OK || channel == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }

    frame = make_frame(1u, p1, sizeof(p1));
    rc = lvmps_channel_send(channel, &frame, &id1, NULL);
    CHECK(rc == LV_OK, "send 1 rc=%u", rc);
    frame = make_frame(2u, p2, sizeof(p2));
    rc = lvmps_channel_send(channel, &frame, &id2, NULL);
    CHECK(rc == LV_OK, "send 2 rc=%u", rc);
    CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 2u,
          "pending=%u", pending);

    /* Full queue: third send must fail with E_POOL_FULL, named reason, no
     * state change (id untouched, pending unchanged, queued frames intact). */
    frame = make_frame(3u, p3, sizeof(p3));
    memset(&diag, 0xEE, sizeof(diag));
    rc = lvmps_channel_send(channel, &frame, &rejected_id, &diag);
    CHECK(rc == LV_E_POOL_FULL, "full send rc=%u (want %u)", rc,
          (unsigned)LV_E_POOL_FULL);
    CHECK(diag.status == LV_E_POOL_FULL &&
              diag.reason == LV_REASON_CAPACITY && diag.component != NULL,
          "full diag status=%u reason=%u", diag.status, diag.reason);
    CHECK(rejected_id == UINT64_C(0xEEEEEEEEEEEEEEEE),
          "full send wrote out_message_id");
    CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 2u,
          "full send changed pending to %u", pending);

    /* The two queued frames are still delivered in FIFO order. */
    rc = lvmps_channel_receive(channel, &out, &diag);
    CHECK(rc == LV_OK && out != NULL && out->kind == 1u &&
              out->payload.len == sizeof(p1) &&
              memcmp(out->payload.ptr, p1, sizeof(p1)) == 0 &&
              out->message_id == id1,
          "queued frame 1 damaged by rejected full send");
    rc = lvmps_channel_receive(channel, &out, &diag);
    CHECK(rc == LV_OK && out != NULL && out->kind == 2u &&
              out->payload.len == sizeof(p2) &&
              memcmp(out->payload.ptr, p2, sizeof(p2)) == 0 &&
              out->message_id == id2,
          "queued frame 2 damaged by rejected full send");
    CHECK(lvmps_channel_receive(channel, &out, NULL) == LV_E_NOT_READY,
          "unexpected extra message after rejection");

    if (failures != 0) {
        fprintf(stderr, "neg_fp_channel_full: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_POOL_FULL side_effect=0\n");
    return 1;
}
