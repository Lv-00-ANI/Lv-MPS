/* M0.A1 arena unit tests (m0-fp).
 *
 * Covers fixed_point.h arena contract: bounded storage, strong failure
 * guarantee, alignment, zero-length allocations, mark/rewind, capacity
 * boundary, no heap fallback (guard canaries + exact fill), multi-instance
 * isolation and invalid-argument rejection.
 */
#include "fp_test_util.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
#include <string.h>

#define ALIGN64 _Alignas(LVMPS_ARENA_ALIGNMENT)

int main(void)
{
    ALIGN64 unsigned char storage[256];
    ALIGN64 unsigned char storage2[320];
    lv_arena *arena = NULL;
    lv_arena *arena2 = NULL;
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    memset(storage2, 0, sizeof(storage2));

    /* ---- create validation and output guarantees ---- */
    rc = lvmps_arena_create(storage, sizeof(storage), NULL);
    FP_CHECK(rc == LV_E_INTERNAL, "create NULL out: rc=%u", rc);

    rc = lvmps_arena_create(NULL, sizeof(storage), &arena);
    FP_CHECK(rc == LV_E_INTERNAL && arena == NULL, "create NULL memory: rc=%u", rc);

    rc = lvmps_arena_create(storage + 1, sizeof(storage) - 1u, &arena);
    FP_CHECK(rc == LV_E_INTERNAL && arena == NULL,
             "create misaligned memory: rc=%u", rc);

    rc = lvmps_arena_create(storage, LVMPS_ARENA_MIN_SIZE - 1u, &arena);
    FP_CHECK(rc == LV_E_ARENA_FULL && arena == NULL,
             "create size below min: rc=%u", rc);
    FP_CHECK(lvmps_arena_used(NULL) == 0 && lvmps_arena_capacity(NULL) == 0,
             "NULL used/capacity must be 0");

    arena = (lv_arena *)0x1;
    rc = lvmps_arena_create(storage, LVMPS_ARENA_MIN_SIZE, &arena);
    FP_CHECK(rc == LV_OK && arena != NULL, "create minimum storage: rc=%u", rc);
    /* Control block lives in caller storage (64-byte aligned region). */
    FP_CHECK(lvmps_arena_used(arena) == 0, "initial used");
    FP_CHECK(lvmps_arena_capacity(arena) ==
                 LVMPS_ARENA_MIN_SIZE - LVMPS_ARENA_ALIGNMENT,
             "capacity excludes control block: got %zu",
             lvmps_arena_capacity(arena));
    FP_CHECK(lvmps_arena_mark(arena) == 0, "initial mark is 0");

    /* ---- alignment and non-overlap ---- */
    {
        static const size_t aligns[] = {1u, 2u, 4u, 8u, 16u, 32u, 64u};
        size_t i;

        for (i = 0; i < sizeof(aligns) / sizeof(aligns[0]); ++i) {
            ALIGN64 unsigned char buf[1024];
            lv_arena *a = NULL;
            void *p = NULL;
            uintptr_t lo;
            uintptr_t hi;

            rc = lvmps_arena_create(buf, sizeof(buf), &a);
            FP_CHECK(rc == LV_OK, "align create rc=%u", rc);
            rc = lvmps_arena_alloc(a, 33, aligns[i], &p);
            lo = (uintptr_t)buf;
            hi = (uintptr_t)buf + sizeof(buf);
            FP_CHECK(rc == LV_OK && p != NULL, "align=%zu rc=%u", aligns[i], rc);
            FP_CHECK(p != NULL && ((uintptr_t)p % aligns[i]) == 0,
                     "align=%zu pointer=%p", aligns[i], p);
            FP_CHECK((uintptr_t)p >= lo && (uintptr_t)p + 33u <= hi,
                     "align=%zu pointer inside storage", aligns[i]);
            FP_CHECK(lvmps_arena_used(a) >= 33u, "align=%zu used=%zu", aligns[i],
                     lvmps_arena_used(a));
        }
    }

    /* ---- exact fill, capacity boundary, strong failure guarantee ---- */
    rc = lvmps_arena_create(storage2, sizeof(storage2), &arena2);
    FP_CHECK(rc == LV_OK, "create 320: rc=%u", rc);
    FP_CHECK(lvmps_arena_capacity(arena2) == 256u,
             "320 storage -> 256 usable, got %zu", lvmps_arena_capacity(arena2));
    {
        unsigned char *big = NULL;
        void *extra = (void *)0x1;
        size_t used_before = lvmps_arena_used(arena2);

        rc = lvmps_arena_alloc(arena2, 256, 64, (void **)&big);
        FP_CHECK(rc == LV_OK && big != NULL && ((uintptr_t)big % 64u) == 0,
                 "exact fill rc=%u", rc);
        FP_CHECK(lvmps_arena_used(arena2) == 256u, "exact fill used=%zu",
                 lvmps_arena_used(arena2));
        if (big != NULL) {
            memset(big, 0x5a, 256);
        }

        rc = lvmps_arena_alloc(arena2, 1, 1, &extra);
        FP_CHECK(rc == LV_E_ARENA_FULL, "alloc after exact fill: rc=%u", rc);
        FP_CHECK(extra == (void *)0x1, "failed alloc must not write *out");
        FP_CHECK(lvmps_arena_used(arena2) == 256u, "failed alloc must not move used");
        FP_CHECK(big != NULL && big[0] == 0x5a && big[255] == 0x5a,
                 "existing bytes intact after failed alloc");

        /* Zero-length allocation at a full arena: valid aligned pointer, no
         * space consumed, no out-of-region pointer. */
        extra = (void *)0x1;
        rc = lvmps_arena_alloc(arena2, 0, 64, &extra);
        FP_CHECK(rc == LV_OK && extra != NULL &&
                     ((uintptr_t)extra % 64u) == 0 &&
                     (uintptr_t)extra >= (uintptr_t)storage2 &&
                     (uintptr_t)extra < (uintptr_t)storage2 + sizeof(storage2),
                 "zero-size at full: rc=%u ptr=%p", rc, extra);
        FP_CHECK(lvmps_arena_used(arena2) == 256u,
                 "zero-size must not consume space");

        /* Huge requests fail cleanly without overflow or heap fallback. */
        extra = (void *)0x1;
        rc = lvmps_arena_alloc(arena2, ((size_t)-1) / 2u, 1, &extra);
        FP_CHECK(rc == LV_E_ARENA_FULL && extra == (void *)0x1,
                 "huge alloc rc=%u", rc);
        rc = lvmps_arena_alloc(arena2, SIZE_MAX, 64, &extra);
        FP_CHECK(rc == LV_E_ARENA_FULL && extra == (void *)0x1,
                 "SIZE_MAX alloc rc=%u", rc);
        FP_CHECK(lvmps_arena_used(arena2) == used_before + 256u,
                 "used unchanged after failed huge allocs");
        FP_CHECK(big != NULL && big[0] == 0x5a && big[255] == 0x5a,
                 "existing bytes intact after huge alloc attempts");

        /* Rewind to zero and refill. */
        rc = lvmps_arena_rewind(arena2, 0);
        FP_CHECK(rc == LV_OK && lvmps_arena_used(arena2) == 0,
                 "rewind(0) rc=%u used=%zu", rc, lvmps_arena_used(arena2));
        rc = lvmps_arena_alloc(arena2, 256, 8, &extra);
        FP_CHECK(rc == LV_OK && extra != NULL && lvmps_arena_used(arena2) == 256u,
                 "refill after rewind rc=%u", rc);
        rc = lvmps_arena_rewind(arena2, 0);
        FP_CHECK(rc == LV_OK, "final rewind rc=%u", rc);
    }

    /* ---- invalid allocation arguments leave state unchanged ---- */
    {
        void *p = (void *)0x1;
        size_t used_before = lvmps_arena_used(arena);

        rc = lvmps_arena_alloc(NULL, 8, 8, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1, "NULL arena rc=%u", rc);
        rc = lvmps_arena_alloc(arena, 8, 8, NULL);
        FP_CHECK(rc == LV_E_INTERNAL, "NULL out rc=%u", rc);
        rc = lvmps_arena_alloc(arena, 8, 0, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1, "align 0 rc=%u", rc);
        rc = lvmps_arena_alloc(arena, 8, 3, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1, "align 3 rc=%u", rc);
        rc = lvmps_arena_alloc(arena, 8, 65, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1, "align 65 rc=%u", rc);
        rc = lvmps_arena_alloc(arena, 8, 128, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1, "align 128 rc=%u", rc);
        rc = lvmps_arena_alloc(arena, SIZE_MAX, 64, &p);
        FP_CHECK(rc == LV_E_ARENA_FULL && p == (void *)0x1, "SIZE_MAX rc=%u", rc);
        FP_CHECK(lvmps_arena_used(arena) == used_before,
                 "invalid allocs must not consume space");
    }

    /* ---- zero-length allocation consumes nothing ---- */
    {
        void *z = (void *)0x1;
        void *q = NULL;
        size_t used_before = lvmps_arena_used(arena);

        rc = lvmps_arena_alloc(arena, 0, 8, &z);
        FP_CHECK(rc == LV_OK && z != NULL && ((uintptr_t)z % 8u) == 0,
                 "zero alloc rc=%u ptr=%p", rc, z);
        FP_CHECK(lvmps_arena_used(arena) == used_before,
                 "zero alloc moved used from %zu to %zu", used_before,
                 lvmps_arena_used(arena));
        rc = lvmps_arena_alloc(arena, 16, 8, &q);
        FP_CHECK(rc == LV_OK && q != NULL, "alloc after zero rc=%u", rc);
        rc = lvmps_arena_rewind(arena, used_before);
        FP_CHECK(rc == LV_OK, "rewind after zero test rc=%u", rc);
    }

    /* ---- mark/rewind validity ---- */
    {
        unsigned char *p1 = NULL;
        unsigned char *p2 = NULL;
        size_t m0 = lvmps_arena_mark(arena);
        size_t m1;

        rc = lvmps_arena_alloc(arena, 32, 8, (void **)&p1);
        FP_CHECK(rc == LV_OK && p1 != NULL, "mark alloc1 rc=%u", rc);
        m1 = lvmps_arena_mark(arena);
        FP_CHECK(m1 >= m0 + 32u, "mark advanced m0=%zu m1=%zu", m0, m1);
        rc = lvmps_arena_alloc(arena, 32, 8, (void **)&p2);
        FP_CHECK(rc == LV_OK && p2 != NULL, "mark alloc2 rc=%u", rc);
        if (p1 != NULL) {
            memset(p1, 0x11, 32);
        }
        if (p2 != NULL) {
            memset(p2, 0x22, 32);
        }

        {
            size_t used_now = lvmps_arena_mark(arena);
            rc = lvmps_arena_rewind(arena, used_now + 1u);
            FP_CHECK(rc == LV_E_INTERNAL, "rewind past used: rc=%u", rc);
        }
        FP_CHECK(lvmps_arena_used(arena) == lvmps_arena_mark(arena),
                 "bad rewind must not change used");

        rc = lvmps_arena_rewind(arena, m1);
        FP_CHECK(rc == LV_OK && lvmps_arena_used(arena) == m1,
                 "rewind to m1 rc=%u", rc);
        rc = lvmps_arena_rewind(arena, m1);
        FP_CHECK(rc == LV_OK, "rewind to current used (idempotent) rc=%u", rc);
        rc = lvmps_arena_rewind(arena, SIZE_MAX);
        FP_CHECK(rc == LV_E_INTERNAL, "rewind SIZE_MAX rc=%u", rc);
        rc = lvmps_arena_rewind(NULL, 0);
        FP_CHECK(rc == LV_E_INTERNAL, "rewind NULL arena rc=%u", rc);
        FP_CHECK(lvmps_arena_mark(NULL) == SIZE_MAX,
                 "mark(NULL) must fail closed with SIZE_MAX");

        /* Reuse the rewound space for a different size. */
        {
            unsigned char *p3 = NULL;
            rc = lvmps_arena_alloc(arena, 64, 64, (void **)&p3);
            FP_CHECK(rc == LV_OK && p3 != NULL && ((uintptr_t)p3 % 64u) == 0,
                     "alloc after rewind rc=%u", rc);
            rc = lvmps_arena_rewind(arena, m0);
            FP_CHECK(rc == LV_OK && lvmps_arena_used(arena) == m0,
                     "rewind to initial mark rc=%u", rc);
        }
    }

    /* ---- guard canaries and boundedness: no write outside caller storage ---- */
    {
        ALIGN64 unsigned char guarded[64 + 512 + 64];
        unsigned char *region = guarded + 64;
        lv_arena *a = NULL;
        size_t off;
        size_t cap;

        memset(guarded, 0xa5, sizeof(guarded));
        rc = lvmps_arena_create(region, 512, &a);
        FP_CHECK(rc == LV_OK, "guarded create rc=%u", rc);
        cap = lvmps_arena_capacity(a);
        FP_CHECK(cap == 512u - LVMPS_ARENA_ALIGNMENT,
                 "guarded capacity=%zu", cap);

        off = 0;
        while (off < cap) {
            size_t want = cap - off;
            void *p = NULL;
            if (want > 7u) {
                want = 7u;
            }
            rc = lvmps_arena_alloc(a, want, 1, &p);
            FP_CHECK(rc == LV_OK && p != NULL, "guarded alloc off=%zu rc=%u", off, rc);
            if (rc != LV_OK || p == NULL) {
                break;
            }
            memset(p, 0x3c, want);
            FP_CHECK((uint8_t *)p >= region && (uint8_t *)p + want <= region + 512,
                     "allocation inside caller region");
            off += want;
        }
        FP_CHECK(lvmps_arena_used(a) == cap, "guarded arena filled: used=%zu cap=%zu",
                 lvmps_arena_used(a), cap);

        {
            void *p = (void *)0x1;
            rc = lvmps_arena_alloc(a, 1, 1, &p);
            FP_CHECK(rc == LV_E_ARENA_FULL && p == (void *)0x1,
                     "guarded overflow rc=%u", rc);
        }
        {
            size_t i;
            int pre_ok = 1;
            int post_ok = 1;
            for (i = 0; i < 64; ++i) {
                if (guarded[i] != 0xa5) {
                    pre_ok = 0;
                }
                if (guarded[64 + 512 + i] != 0xa5) {
                    post_ok = 0;
                }
            }
            FP_CHECK(pre_ok, "bytes before caller storage untouched");
            FP_CHECK(post_ok, "bytes after caller storage untouched");
        }
    }

    /* ---- two arenas are independent ---- */
    {
        ALIGN64 unsigned char buf_a[512];
        ALIGN64 unsigned char buf_b[512];
        lv_arena *a = NULL;
        lv_arena *b = NULL;
        void *pa = NULL;
        void *pb = NULL;

        rc = lvmps_arena_create(buf_a, sizeof(buf_a), &a);
        FP_CHECK(rc == LV_OK, "arena a rc=%u", rc);
        rc = lvmps_arena_create(buf_b, sizeof(buf_b), &b);
        FP_CHECK(rc == LV_OK, "arena b rc=%u", rc);
        rc = lvmps_arena_alloc(a, 100, 8, &pa);
        FP_CHECK(rc == LV_OK, "arena a alloc rc=%u", rc);
        rc = lvmps_arena_alloc(b, 40, 8, &pb);
        FP_CHECK(rc == LV_OK, "arena b alloc rc=%u", rc);
        FP_CHECK(lvmps_arena_used(a) == 100u && lvmps_arena_used(b) == 40u,
                 "independent used: a=%zu b=%zu", lvmps_arena_used(a),
                 lvmps_arena_used(b));
        FP_CHECK(lvmps_arena_capacity(a) == lvmps_arena_capacity(b),
                 "independent capacity");
        rc = lvmps_arena_rewind(b, 0);
        FP_CHECK(rc == LV_OK && lvmps_arena_used(a) == 100u,
                 "rewinding b must not affect a");
    }

    /* ---- corrupted control block fails closed ---- */
    {
        ALIGN64 unsigned char buf[256];
        lv_arena *a = NULL;
        void *p = (void *)0x1;

        memset(buf, 0, sizeof(buf));
        rc = lvmps_arena_create(buf, sizeof(buf), &a);
        FP_CHECK(rc == LV_OK, "corrupt-test create rc=%u", rc);
        memset(buf, 0, 64);
        rc = lvmps_arena_alloc(a, 8, 8, &p);
        FP_CHECK(rc == LV_E_INTERNAL && p == (void *)0x1,
                 "corrupted arena alloc must fail closed: rc=%u", rc);
        FP_CHECK(lvmps_arena_used(a) == 0 && lvmps_arena_capacity(a) == 0,
                 "corrupted arena reads return 0");
        FP_CHECK(lvmps_arena_mark(a) == SIZE_MAX, "corrupted arena mark fails closed");
        rc = lvmps_arena_rewind(a, 0);
        FP_CHECK(rc == LV_E_INTERNAL, "corrupted arena rewind fails closed");
    }

    return fp_test_done("fp_arena");
}
