/* LVMPS-NEG: reason=E_LEASE_EXPIRED exit=1 side_effect=0 */
/* M0.A1 negative: a frame deadline from a foreign boot generation is rejected
 * on send (stale monotonic clock basis), with no message enqueued.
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

int main(void)
{
    _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[16384];
    lv_arena *arena = NULL;
    lv_channel *channel = NULL;
    lv_channel_frame frame;
    lv_diag diag;
    lv_mono_time now;
    uint64_t rejected_id = UINT64_C(0xEEEEEEEEEEEEEEEE);
    uint32_t pending = 99u;
    static const uint8_t payload[2] = {7, 8};
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    memset(&frame, 0, sizeof(frame));
    rc = lvmps_arena_create(storage, sizeof(storage), &arena);
    CHECK(rc == LV_OK, "arena rc=%u", rc);
    rc = lvmps_channel_create(arena, 2u, 8u, &channel);
    CHECK(rc == LV_OK && channel != NULL, "channel create rc=%u", rc);
    if (rc != LV_OK || channel == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }
    CHECK(lvmps_clock_mono(&now) == LV_OK, "clock rc");

    frame.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
    frame.codec_version = LVMPS_CODEC_VERSION;
    frame.kind = 5u;
    frame.op.issuance_domain = 1u;
    frame.op.boot_generation = now.boot_generation;
    frame.op.sequence = 1u;
    frame.target.realm = 1u;
    frame.target.instance = 2u;
    frame.target.generation = 3u;
    frame.target_generation = 3u;
    frame.payload_kind = LV_VALUE_BYTES;
    frame.payload.ptr = payload;
    frame.payload.len = sizeof(payload);

    /* Deadline boot generation 0 (invalid) and a foreign generation. */
    {
        uint64_t foreign = (now.boot_generation == 1u) ? 2u
                                                       : (now.boot_generation ^ 1u);
        unsigned round;

        for (round = 0; round < 2u; ++round) {
            frame.deadline.ns = now.ns;
            frame.deadline.boot_generation = (round == 0u) ? 0u : foreign;
            rejected_id = UINT64_C(0xEEEEEEEEEEEEEEEE);
            memset(&diag, 0xEE, sizeof(diag));
            rc = lvmps_channel_send(channel, &frame, &rejected_id, &diag);
            CHECK(rc == LV_E_LEASE_EXPIRED, "round %u rc=%u (want %u)", round,
                  rc, (unsigned)LV_E_LEASE_EXPIRED);
            CHECK(diag.status == LV_E_LEASE_EXPIRED &&
                      diag.reason == LV_REASON_LEASE_EXPIRED &&
                      diag.component != NULL,
                  "round %u diag status=%u reason=%u", round, diag.status,
                  diag.reason);
            CHECK(rejected_id == UINT64_C(0xEEEEEEEEEEEEEEEE),
                  "round %u wrote out_message_id", round);
        }
    }
    CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 0u,
          "rejected deadline enqueued a message: pending=%u", pending);

    /* Positive control: after restoring the current boot generation, the very
     * same frame is accepted, proving the rejection above was deadline-only. */
    frame.deadline.boot_generation = now.boot_generation;
    frame.deadline.ns = now.ns;
    rc = lvmps_channel_send(channel, &frame, &rejected_id, &diag);
    CHECK(rc == LV_OK && rejected_id != UINT64_C(0xEEEEEEEEEEEEEEEE),
          "valid deadline frame rejected rc=%u", rc);

    if (failures != 0) {
        fprintf(stderr, "neg_fp_channel_deadline: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_LEASE_EXPIRED side_effect=0\n");
    return 1;
}
