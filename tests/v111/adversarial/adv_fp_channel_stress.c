/* M0.A1 adversarial: channel FIFO/hold-lifetime model fuzz and concurrent
 * producer/consumer stress.
 *
 * Part 1 compares a long randomized send/receive sequence (wrapping a small
 * ring) against an independent reference FIFO model, including payload copy,
 * source-buffer mutation, message-id assignment, full/empty rejection and the
 * guarantee that a borrowed received frame survives later sends until the next
 * receive.
 * Part 2 runs multiple producers and consumers concurrently and verifies no
 * loss, no duplication, per-message payload integrity and source-vs-queued
 * payload separation. Exit 0 = no counterexample.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned failures = 0;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__, __LINE__);   \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static uint64_t rng_state = UINT64_C(0x123456789abcdef);
static uint32_t rnd(void)
{
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (uint32_t)(rng_state >> 33);
}

typedef struct frame_params {
    uint64_t boot_generation;
    uint64_t deadline_ns;
} frame_params;

static lv_channel_frame build_frame(const frame_params *p, uint32_t kind,
                                    const uint8_t *payload, size_t len)
{
    lv_channel_frame f;
    memset(&f, 0, sizeof(f));
    f.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
    f.codec_version = LVMPS_CODEC_VERSION;
    f.kind = kind;
    f.flags = kind & 0x3u;
    f.reply_to = (uint64_t)kind * 7u;
    f.op.issuance_domain = 9u;
    f.op.boot_generation = p->boot_generation;
    f.op.sequence = kind + 1u;
    f.target.realm = 2u;
    f.target.instance = 3u;
    f.target.generation = 4u;
    f.target_generation = 4u;
    f.auth_ref = (uint64_t)kind * 11u;
    f.deadline.ns = p->deadline_ns;
    f.deadline.boot_generation = p->boot_generation;
    f.sender_issuance_domain = 5u;
    f.sender_boot_generation = p->boot_generation;
    f.payload_kind = LV_VALUE_BYTES;
    f.payload.ptr = payload;
    f.payload.len = len;
    return f;
}

static void model_fuzz(void)
{
    enum { CAP = 3, MAXP = 7, OPS = 6000 };
    static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[32768];
    lv_arena *arena = NULL;
    lv_channel *channel = NULL;
    frame_params params;
    uint32_t m_kind[CAP];
    uint64_t m_id[CAP];
    uint8_t m_payload[CAP][MAXP];
    size_t m_len[CAP];
    unsigned m_head = 0;
    unsigned m_count = 0;
    uint64_t next_id = 1;
    const lv_channel_frame *prev_out = NULL;
    uint8_t prev_expected[MAXP];
    size_t prev_len = 0;
    uint64_t prev_id = 0;
    uint32_t prev_kind = 0;
    int have_prev = 0;
    unsigned step;
    lv_mono_time now;

    memset(storage, 0, sizeof(storage));
    if (lvmps_arena_create(storage, sizeof(storage), &arena) != LV_OK ||
        lvmps_channel_create(arena, CAP, MAXP, &channel) != LV_OK) {
        CHECK(0, "channel setup failed");
        return;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        CHECK(0, "clock failed");
        return;
    }
    params.boot_generation = now.boot_generation;
    params.deadline_ns = now.ns;

    for (step = 0; step < OPS && failures == 0; ++step) {
        uint32_t op = rnd() % 100u;
        uint32_t pending = 0;

        if (op < 46u) {
            /* send */
            uint8_t src[MAXP];
            size_t len = rnd() % (MAXP + 1u);
            uint32_t kind = step + 10u;
            lv_channel_frame frame;
            uint64_t got_id = UINT64_C(0xEEEEEEEEEEEEEEEE);
            lv_diag diag;
            lv_err rc;
            size_t i;

            for (i = 0; i < len; ++i) {
                src[i] = (uint8_t)((step * 31u + i * 7u + kind) & 0xffu);
            }
            frame = build_frame(&params, kind, (len == 0u) ? NULL : src, len);
            memset(&diag, 0, sizeof(diag));
            rc = lvmps_channel_send(channel, &frame, &got_id, &diag);
            if (m_count == CAP) {
                CHECK(rc == LV_E_POOL_FULL && diag.reason == LV_REASON_CAPACITY &&
                          got_id == UINT64_C(0xEEEEEEEEEEEEEEEE),
                      "step %u full send rc=%u reason=%u", step, rc, diag.reason);
            } else {
                CHECK(rc == LV_OK,
                      "step %u send failed rc=%u expect OK (model count=%u)", step,
                      rc, m_count);
                if (rc == LV_OK) {
                    unsigned slot = (m_head + m_count) % CAP;
                    CHECK(got_id == next_id, "step %u id=%llu expect=%llu", step,
                          (unsigned long long)got_id,
                          (unsigned long long)next_id);
                    m_kind[slot] = kind;
                    m_id[slot] = got_id;
                    m_len[slot] = len;
                    memcpy(m_payload[slot], src, len);
                    m_count++;
                    next_id++;
                }
            }
            /* Mutate the caller source after send: the queued copy must not
             * change. */
            for (i = 0; i < MAXP; ++i) {
                src[i] = 0xEEu;
            }
            /* The previously received frame stays valid across sends. */
            if (have_prev && prev_out != NULL) {
                CHECK(prev_out->kind == prev_kind &&
                          prev_out->message_id == prev_id &&
                          prev_out->payload.len == prev_len &&
                          (prev_len == 0u ||
                           memcmp(prev_out->payload.ptr, prev_expected,
                                  prev_len) == 0),
                      "step %u borrowed frame corrupted by send", step);
            }
        } else if (op < 90u) {
            /* receive */
            const lv_channel_frame *out = NULL;
            lv_diag diag;
            lv_err rc;

            memset(&diag, 0, sizeof(diag));
            rc = lvmps_channel_receive(channel, &out, &diag);
            if (m_count == 0) {
                CHECK(rc == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                          out == NULL,
                      "step %u empty receive rc=%u", step, rc);
            } else {
                unsigned slot = m_head;
                CHECK(rc == LV_OK && out != NULL,
                      "step %u receive failed rc=%u expect OK", step, rc);
                if (rc == LV_OK && out != NULL) {
                    CHECK(prev_out == NULL || out == prev_out,
                          "step %u hold pointer changed", step);
                    CHECK(out->kind == m_kind[slot] &&
                              out->message_id == m_id[slot] &&
                              out->payload.len == m_len[slot] &&
                              (m_len[slot] == 0u ||
                               memcmp(out->payload.ptr, m_payload[slot],
                                      m_len[slot]) == 0),
                          "step %u received frame mismatch", step);
                    CHECK(out->payload.len == 0u || out->payload.ptr != NULL,
                          "step %u empty payload pointer", step);
                    prev_out = out;
                    prev_kind = out->kind;
                    prev_id = out->message_id;
                    prev_len = out->payload.len;
                    if (prev_len > 0u) {
                        memcpy(prev_expected, out->payload.ptr, prev_len);
                    }
                    have_prev = 1;
                    m_head = (m_head + 1u) % CAP;
                    m_count--;
                }
            }
        } else {
            /* pending query and occasional oversize rejection */
            CHECK(lvmps_channel_pending(channel, &pending) == LV_OK &&
                      pending == m_count,
                  "step %u pending=%u model=%u", step, pending, m_count);
            {
                uint8_t big[MAXP + 2];
                lv_channel_frame frame;
                uint64_t got_id = UINT64_C(0xEEEEEEEEEEEEEEEE);
                lv_err rc;

                memset(big, 0x5a, sizeof(big));
                frame = build_frame(&params, 999u, big, MAXP + 1u);
                rc = lvmps_channel_send(channel, &frame, &got_id, NULL);
                if (rc != LV_E_ARENA_FULL ||
                    got_id != UINT64_C(0xEEEEEEEEEEEEEEEE)) {
                    CHECK(0, "step %u oversize payload accepted rc=%u", step, rc);
                }
                if (m_count == CAP) {
                    CHECK(lvmps_channel_pending(channel, &pending) == LV_OK &&
                              pending == CAP,
                          "step %u oversize rejection changed pending", step);
                }
            }
        }
        CHECK(lvmps_channel_pending(channel, &pending) == LV_OK &&
                  pending == m_count,
              "step %u pending=%u model=%u", step, pending, m_count);
    }

    /* Drain: model and channel must agree exactly. */
    while (m_count > 0u && failures == 0) {
        const lv_channel_frame *out = NULL;
        unsigned slot = m_head;
        if (lvmps_channel_receive(channel, &out, NULL) != LV_OK || out == NULL ||
            out->kind != m_kind[slot] || out->message_id != m_id[slot] ||
            out->payload.len != m_len[slot] ||
            (m_len[slot] > 0u &&
             memcmp(out->payload.ptr, m_payload[slot], m_len[slot]) != 0)) {
            CHECK(0, "drain mismatch at model count=%u", m_count);
            break;
        }
        m_head = (m_head + 1u) % CAP;
        m_count--;
    }
    CHECK(lvmps_channel_receive(channel, (const lv_channel_frame **)&prev_out,
                                NULL) == LV_E_NOT_READY,
          "channel not empty after model drain");
}

/* ---- concurrent stress ---- */

enum { PRODUCERS = 6, PER_PRODUCER = 150, CONSUMERS = 1, CCAP = 5, CMAXP = 16 };
static atomic_int g_done_producers;
static atomic_uint g_received;
static atomic_uint g_bad;
static atomic_int g_seen[PRODUCERS][PER_PRODUCER];

typedef struct prod_arg {
    lv_channel *channel;
    unsigned index;
    uint64_t boot_generation;
    uint64_t deadline_ns;
} prod_arg;

static void *stress_producer(void *opaque)
{
    prod_arg *arg = (prod_arg *)opaque;
    frame_params params;
    unsigned seq;

    params.boot_generation = arg->boot_generation;
    params.deadline_ns = arg->deadline_ns;
    for (seq = 0; seq < PER_PRODUCER; ++seq) {
        uint32_t payload[4];
        lv_channel_frame frame;
        uint64_t id = 0;
        lv_err rc;
        unsigned spins = 0;
        unsigned i;

        payload[0] = arg->index;
        payload[1] = seq;
        payload[2] = 0x5a5a0000u | arg->index;
        payload[3] = seq ^ 0xa5a5a5a5u;
        frame = build_frame(&params, 500u + arg->index,
                            (const uint8_t *)payload, sizeof(payload));
        for (;;) {
            rc = lvmps_channel_send(arg->channel, &frame, &id, NULL);
            if (rc == LV_OK) {
                break;
            }
            if (rc != LV_E_POOL_FULL) {
                atomic_fetch_add(&g_bad, 1);
                break;
            }
            spins++;
            if (spins > 5000000u) {
                atomic_fetch_add(&g_bad, 1);
                break;
            }
            sched_yield();
        }
        /* Mutate the source payload after the call: queued bytes must be a
         * private copy. */
        for (i = 0; i < 4u; ++i) {
            payload[i] = 0xEEEEEEEEu;
        }
    }
    atomic_fetch_add(&g_done_producers, 1);
    return NULL;
}

static void *stress_consumer(void *opaque)
{
    lv_channel *channel = (lv_channel *)opaque;
    const unsigned total = PRODUCERS * PER_PRODUCER;
    unsigned spins = 0;

    while (atomic_load_explicit(&g_received, memory_order_acquire) < total) {
        const lv_channel_frame *out = NULL;
        lv_err rc = lvmps_channel_receive(channel, &out, NULL);

        if (rc == LV_E_NOT_READY) {
            spins++;
            if (spins > 20000000u) {
                atomic_fetch_add(&g_bad, 1);
                break;
            }
            sched_yield();
            continue;
        }
        if (rc != LV_OK || out == NULL) {
            atomic_fetch_add(&g_bad, 1);
            break;
        }
        {
            uint32_t payload[4];
            unsigned p;
            unsigned seq;
            int previous;

            if (out->payload.len != sizeof(payload) || out->payload.ptr == NULL ||
                out->message_id == 0u || out->kind < 500u) {
                atomic_fetch_add(&g_bad, 1);
                continue;
            }
            memcpy(payload, out->payload.ptr, sizeof(payload));
            p = payload[0];
            seq = payload[1];
            if (p >= PRODUCERS || seq >= PER_PRODUCER ||
                out->kind != 500u + p ||
                payload[2] != (0x5a5a0000u | p) ||
                payload[3] != (seq ^ 0xa5a5a5a5u)) {
                atomic_fetch_add(&g_bad, 1);
                continue;
            }
            previous = atomic_exchange(&g_seen[p][seq], 1);
            if (previous != 0) {
                atomic_fetch_add(&g_bad, 1);
                continue;
            }
            atomic_fetch_add(&g_received, 1);
        }
    }
    return NULL;
}

static void concurrent_stress(void)
{
    static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[32768];
    lv_arena *arena = NULL;
    lv_channel *channel = NULL;
    lv_mono_time now;
    pthread_t producers[PRODUCERS];
    pthread_t consumers[CONSUMERS];
    prod_arg pargs[PRODUCERS];
    unsigned i;
    unsigned j;
    unsigned total = PRODUCERS * PER_PRODUCER;

    memset(storage, 0, sizeof(storage));
    if (lvmps_arena_create(storage, sizeof(storage), &arena) != LV_OK ||
        lvmps_channel_create(arena, CCAP, CMAXP, &channel) != LV_OK ||
        lvmps_clock_mono(&now) != LV_OK) {
        CHECK(0, "concurrent setup failed");
        return;
    }
    atomic_init(&g_done_producers, 0);
    atomic_init(&g_received, 0);
    atomic_init(&g_bad, 0);
    for (i = 0; i < PRODUCERS; ++i) {
        for (j = 0; j < PER_PRODUCER; ++j) {
            atomic_init(&g_seen[i][j], 0);
        }
        pargs[i].channel = channel;
        pargs[i].index = i;
        pargs[i].boot_generation = now.boot_generation;
        pargs[i].deadline_ns = now.ns;
    }
    for (i = 0; i < PRODUCERS; ++i) {
        CHECK(pthread_create(&producers[i], NULL, stress_producer, &pargs[i]) == 0,
              "producer create %u", i);
    }
    for (i = 0; i < CONSUMERS; ++i) {
        CHECK(pthread_create(&consumers[i], NULL, stress_consumer, channel) == 0,
              "consumer create %u", i);
    }
    for (i = 0; i < PRODUCERS; ++i) {
        (void)pthread_join(producers[i], NULL);
    }
    for (i = 0; i < CONSUMERS; ++i) {
        (void)pthread_join(consumers[i], NULL);
    }
    CHECK(atomic_load(&g_bad) == 0u, "concurrent bad events=%u",
          atomic_load(&g_bad));
    CHECK(atomic_load(&g_received) == total, "received=%u expect=%u",
          atomic_load(&g_received), total);
    CHECK(atomic_load(&g_done_producers) == PRODUCERS, "producers done=%d",
          atomic_load(&g_done_producers));
    {
        unsigned missing = 0;
        uint32_t pending = 99u;
        for (i = 0; i < PRODUCERS; ++i) {
            for (j = 0; j < PER_PRODUCER; ++j) {
                if (atomic_load(&g_seen[i][j]) == 0) {
                    missing++;
                }
            }
        }
        CHECK(missing == 0, "%u messages lost in concurrent stress", missing);
        CHECK(lvmps_channel_pending(channel, &pending) == LV_OK && pending == 0u,
              "pending=%u after concurrent stress", pending);
    }
}

int main(void)
{
    model_fuzz();
    concurrent_stress();
    if (failures != 0) {
        fprintf(stderr, "adv_fp_channel_stress: %u counterexample(s)\n",
                failures);
        return 1;
    }
    printf("adv_fp_channel_stress: PASS (6000 model steps, %u concurrent "
           "messages)\n",
           (unsigned)(PRODUCERS * PER_PRODUCER));
    return 0;
}
