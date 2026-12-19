/* M0.A1 adversarial: bounded arena model fuzz with guard canaries.
 *
 * Drives a randomized (fixed-seed LCG) sequence of allocations, marks and
 * rewinds against an independent model of used/capacity. Every accepted
 * allocation must be aligned, in-region, non-overlapping with live data and
 * must not touch guard bytes before/after caller storage; every rejection must
 * leave used and *out unchanged. Any counterexample fails the test (exit 1).
 */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define STORAGE_SIZE 1024u
#define GUARD 64u
#define CAPACITY (STORAGE_SIZE - LVMPS_ARENA_ALIGNMENT)

static uint64_t rng_state = UINT64_C(0x9e3779b97f4a7c15);
static unsigned failures = 0;

static uint32_t rnd(void)
{
    rng_state = rng_state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(rng_state >> 33);
}

static void fail(const char *what, unsigned step)
{
    failures++;
    fprintf(stderr, "COUNTEREXAMPLE step=%u: %s\n", step, what);
}

static int guard_intact(const unsigned char *buf, size_t size)
{
    size_t i;
    for (i = 0; i < GUARD; ++i) {
        if (buf[i] != 0xa5 || buf[GUARD + size + i] != 0x5a) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char guarded[GUARD + STORAGE_SIZE + GUARD];
    unsigned char *region = guarded + GUARD;
    unsigned char *base;
    lv_arena *arena = NULL;
    size_t used = 0;
    size_t marks[16];
    unsigned mark_count = 0;
    unsigned step;

    memset(guarded, 0xa5, sizeof(guarded));
    memset(guarded + GUARD + STORAGE_SIZE, 0x5a, GUARD);
    memset(region, 0, STORAGE_SIZE);

    if (lvmps_arena_create(region, STORAGE_SIZE, &arena) != LV_OK || arena == NULL) {
        fail("arena create failed", 0);
        return 1;
    }
    base = region + LVMPS_ARENA_ALIGNMENT;
    if (lvmps_arena_capacity(arena) != CAPACITY || lvmps_arena_used(arena) != 0) {
        fail("capacity/used mismatch", 0);
    }

    for (step = 1; step <= 12000u && failures == 0; ++step) {
        uint32_t choice = rnd() % 100u;
        if (choice < 8u) {
            /* mark */
            if (mark_count < 16u) {
                marks[mark_count++] = used;
            }
            if (lvmps_arena_mark(arena) != used) {
                fail("mark mismatch", step);
            }
        } else if (choice < 16u) {
            /* rewind to a stored mark, or an invalid mark */
            size_t target;
            if (mark_count > 0u && (rnd() % 4u) != 0u) {
                unsigned pick = rnd() % mark_count;
                target = marks[pick];
                {
                    lv_err rrc = lvmps_arena_rewind(arena, target);
                    if (rrc != LV_OK || lvmps_arena_used(arena) != target ||
                        target > used) {
                        fail("rewind to valid mark failed", step);
                    }
                }
                used = target;
                while (mark_count > 0u && marks[mark_count - 1u] > used) {
                    mark_count--;
                }
            } else {
                target = used + 1u + (rnd() % 8u);
                if (lvmps_arena_rewind(arena, target) != LV_E_INTERNAL ||
                    lvmps_arena_used(arena) != used) {
                    fail("rewind past used accepted or changed state", step);
                }
            }
        } else {
            static const size_t aligns[] = {1u, 2u, 4u, 8u, 16u, 32u, 64u};
            size_t align = aligns[rnd() % 7u];
            size_t size;
            uint32_t szpick = rnd() % 100u;
            void *out = (void *)0x1;
            size_t aligned;
            lv_err rc;

            if (szpick < 4u) {
                size = 0;
            } else if (szpick < 6u) {
                size = ((size_t)-1) / 2u + (rnd() % 3u);
            } else if (szpick < 8u) {
                size = SIZE_MAX - (rnd() % 8u);
            } else {
                size = 1u + (rnd() % 96u);
            }
            aligned = (used + align - 1u) & ~(align - 1u);

            if (((uintptr_t)region % LVMPS_ARENA_ALIGNMENT) != 0) {
                fail("test region misaligned", step);
                break;
            }
            rc = lvmps_arena_alloc(arena, size, align, &out);
            if (size == 0) {
                if (rc != LV_OK || out == NULL ||
                    ((uintptr_t)out % align) != 0 ||
                    (unsigned char *)out < base ||
                    (unsigned char *)out >= base + CAPACITY ||
                    lvmps_arena_used(arena) != used) {
                    fail("zero-size allocation contract violated", step);
                }
            } else if (aligned > CAPACITY || size > CAPACITY - aligned) {
                if (rc != LV_E_ARENA_FULL || out != (void *)0x1 ||
                    lvmps_arena_used(arena) != used) {
                    fail("over-capacity allocation not rejected cleanly", step);
                }
            } else {
                if (rc != LV_OK || out != (void *)(base + aligned) ||
                    ((uintptr_t)out % align) != 0 ||
                    lvmps_arena_used(arena) != aligned + size) {
                    fail("accepted allocation deviates from model", step);
                } else {
                    /* Publish unique marker bytes and verify containment. */
                    memset(out, (int)((step & 0x3fu) + 1u), size);
                    if ((unsigned char *)out + size > base + CAPACITY) {
                        fail("allocation exceeds capacity", step);
                    }
                    used = aligned + size;
                }
            }
        }
        if (lvmps_arena_used(arena) != used) {
            fail("used diverged from model", step);
            break;
        }
        if (!guard_intact(guarded, STORAGE_SIZE)) {
            fail("guard canary overwritten", step);
            break;
        }
        if (failures == 0 && (step % 500u) == 0u) {
            /* Exact fill probe: capacity - used bytes must succeed, one more
             * byte must fail without changing state. */
            size_t free_bytes = CAPACITY - used;
            void *p = NULL;
            void *q = (void *)0x1;
            if (free_bytes > 0u) {
                if (lvmps_arena_alloc(arena, free_bytes, 1u, &p) != LV_OK ||
                    p == NULL || lvmps_arena_used(arena) != CAPACITY) {
                    fail("exact fill failed", step);
                } else {
                    memset(p, 0x77, free_bytes);
                    if (lvmps_arena_alloc(arena, 1u, 1u, &q) != LV_E_ARENA_FULL ||
                        q != (void *)0x1 || lvmps_arena_used(arena) != CAPACITY) {
                        fail("one byte past exact fill not rejected", step);
                    }
                }
            }
            if (lvmps_arena_rewind(arena, used) != LV_OK ||
                lvmps_arena_used(arena) != used) {
                fail("probe rewind failed", step);
            }
            if (!guard_intact(guarded, STORAGE_SIZE)) {
                fail("guard canary overwritten by exact-fill probe", step);
            }
        }
    }

    /* Minimal storage boundary: 256 bytes -> 192 usable, never more. */
    {
        lv_arena *ta = NULL;
        void *p = NULL;
        void *q = (void *)0x1;

        memset(guarded, 0xa5, sizeof(guarded));
        memset(guarded + GUARD + STORAGE_SIZE, 0x5a, GUARD);
        memset(region, 0, STORAGE_SIZE);
        if (lvmps_arena_create(region, 256u, &ta) != LV_OK || ta == NULL) {
            fail("tiny arena create", 0);
        } else if (lvmps_arena_capacity(ta) != 192u) {
            fail("tiny arena capacity != 192", 0);
        } else if (lvmps_arena_alloc(ta, 192u, 64u, &p) != LV_OK || p == NULL ||
                   lvmps_arena_used(ta) != 192u) {
            fail("tiny arena exact fill", 0);
        } else if (lvmps_arena_alloc(ta, 1u, 1u, &q) != LV_E_ARENA_FULL ||
                   q != (void *)0x1) {
            fail("tiny arena overflow accepted", 0);
        }
    }

    if (failures != 0) {
        return 1;
    }
    printf("adv_fp_arena_guard: PASS (12000 randomized steps, guards intact)\n");
    return 0;
}
