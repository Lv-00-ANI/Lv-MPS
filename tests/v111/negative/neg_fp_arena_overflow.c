/* LVMPS-NEG: reason=E_ARENA_FULL exit=1 side_effect=0 */
/* M0.A1 negative: an arena cannot exceed its bounded capacity.
 *
 * Fills the arena exactly, then requires an allocation one byte past capacity
 * and a huge allocation to fail with LV_E_ARENA_FULL, without moving used,
 * without writing *out and without corrupting existing bytes. The rejection
 * must have zero side effect.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdint.h>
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
    _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[320];
    lv_arena *arena = NULL;
    unsigned char *fill = NULL;
    void *out = (void *)0x1;
    size_t mark;
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    rc = lvmps_arena_create(storage, sizeof(storage), &arena);
    CHECK(rc == LV_OK && arena != NULL, "arena create rc=%u", rc);
    if (rc != LV_OK || arena == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }
    CHECK(lvmps_arena_capacity(arena) == 256u, "capacity=%zu",
          lvmps_arena_capacity(arena));
    rc = lvmps_arena_alloc(arena, 256u, 64u, (void **)&fill);
    CHECK(rc == LV_OK && fill != NULL, "exact fill rc=%u", rc);
    if (fill != NULL) {
        memset(fill, 0x5a, 256u);
    }
    mark = lvmps_arena_mark(arena);
    CHECK(mark == 256u, "mark=%zu", mark);

    /* One byte past capacity: rejected, no state change, *out untouched. */
    rc = lvmps_arena_alloc(arena, 1u, 1u, &out);
    CHECK(rc == LV_E_ARENA_FULL, "overflow alloc rc=%u (want %u)", rc,
          (unsigned)LV_E_ARENA_FULL);
    CHECK(out == (void *)0x1, "overflow alloc wrote *out=%p", out);
    CHECK(lvmps_arena_used(arena) == 256u, "used moved to %zu",
          lvmps_arena_used(arena));
    CHECK(lvmps_arena_mark(arena) == mark, "mark moved");

    /* Huge requests are also rejected; existing bytes remain intact. */
    out = (void *)0x1;
    rc = lvmps_arena_alloc(arena, ((size_t)-1) / 2u, 1u, &out);
    CHECK(rc == LV_E_ARENA_FULL && out == (void *)0x1, "huge alloc rc=%u", rc);
    rc = lvmps_arena_alloc(arena, SIZE_MAX, 64u, &out);
    CHECK(rc == LV_E_ARENA_FULL && out == (void *)0x1, "SIZE_MAX alloc rc=%u",
          rc);
    CHECK(lvmps_arena_used(arena) == 256u, "used changed after huge allocs");
    CHECK(fill != NULL && fill[0] == 0x5a && fill[255] == 0x5a,
          "existing allocation corrupted");

    if (failures != 0) {
        fprintf(stderr, "neg_fp_arena_overflow: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_ARENA_FULL side_effect=0\n");
    return 1;
}
