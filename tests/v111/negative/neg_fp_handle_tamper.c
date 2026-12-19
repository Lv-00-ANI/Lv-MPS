/* LVMPS-NEG: reason=E_STALE_HANDLE exit=1 side_effect=0 */
/* M0.A1 negative: a mutated capability token is stale and changes nothing.
 *
 * Issues a handle, flips one bit of the generation field in the caller copy,
 * and requires resolve/require/retire to reject the token as LV_E_STALE_HANDLE
 * with zero side effect: the live handle remains resolvable and the output
 * buffers stay untouched.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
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
    _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char storage[8192];
    lv_arena *arena = NULL;
    lv_handle_table *table = NULL;
    lv_handle_config cfg;
    lv_handle_spec spec;
    lv_handle live;
    lv_handle tampered;
    lv_obj_info info;
    lv_diag diag;
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    memset(&cfg, 0, sizeof(cfg));
    memset(&spec, 0, sizeof(spec));
    memset(&live, 0, sizeof(live));
    memset(&info, 0xEE, sizeof(info));
    memset(&diag, 0, sizeof(diag));

    rc = lvmps_arena_create(storage, sizeof(storage), &arena);
    CHECK(rc == LV_OK, "arena rc=%u", rc);
    cfg.issuance_domain = 1u;
    cfg.boot_generation = lvmps_boot_generation();
    cfg.pool_epoch = 1u;
    cfg.capacity = 4u;
    rc = lvmps_handle_table_create(arena, &cfg, &table);
    CHECK(rc == LV_OK && table != NULL, "table rc=%u", rc);
    spec.owner.realm = 1u;
    spec.owner.instance = 2u;
    spec.owner.generation = 3u;
    spec.type = 7u;
    spec.mode = LV_MODE_RESTRICTED;
    rc = lvmps_handle_issue(table, &spec, &live);
    CHECK(rc == LV_OK, "issue rc=%u", rc);
    if (rc != LV_OK || table == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }

    tampered = live;
    tampered.generation ^= 1u;

    rc = lvmps_handle_resolve(table, &tampered, &info);
    CHECK(rc == LV_E_STALE_HANDLE, "tampered resolve rc=%u", rc);
    CHECK(info.owner.realm == UINT64_C(0xEEEEEEEEEEEEEEEE),
          "tampered resolve wrote out_info");

    memset(&info, 0xEE, sizeof(info));
    rc = lvmps_handle_require(table, &tampered, 7u, LV_MODE_RESTRICTED, NULL,
                              &info, &diag);
    CHECK(rc == LV_E_STALE_HANDLE, "tampered require rc=%u", rc);
    CHECK(diag.status == LV_E_STALE_HANDLE &&
              diag.reason == LV_REASON_HANDLE_STALE,
          "tampered require diag status=%u reason=%u", diag.status, diag.reason);
    CHECK(info.owner.realm == UINT64_C(0xEEEEEEEEEEEEEEEE),
          "tampered require wrote out_info");

    rc = lvmps_handle_retire(table, &tampered);
    CHECK(rc == LV_E_STALE_HANDLE, "tampered retire rc=%u", rc);

    /* Zero side effect: the genuine live handle is still valid. */
    memset(&info, 0, sizeof(info));
    rc = lvmps_handle_resolve(table, &live, &info);
    CHECK(rc == LV_OK, "live handle broken by rejected mutations rc=%u", rc);
    CHECK(info.generation == live.generation && info.type == 7u &&
              info.mode == LV_MODE_RESTRICTED,
          "live handle description changed");

    if (failures != 0) {
        fprintf(stderr, "neg_fp_handle_tamper: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_STALE_HANDLE side_effect=0\n");
    return 1;
}
