/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M0.A1 negative: a restricted capability cannot be used or derived as
 * unrestricted.
 *
 * Requires mode escalation to fail with LV_E_OUT_OF_SCOPE / MODE_VIOLATION,
 * zero side effect and no child capability.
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
    lv_handle_spec escalated;
    lv_handle restricted;
    lv_handle child;
    lv_obj_info info;
    lv_diag diag;
    lv_err rc;

    memset(storage, 0, sizeof(storage));
    memset(&cfg, 0, sizeof(cfg));
    memset(&spec, 0, sizeof(spec));
    memset(&restricted, 0, sizeof(restricted));
    memset(&child, 0xEE, sizeof(child));
    memset(&info, 0xEE, sizeof(info));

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
    rc = lvmps_handle_issue(table, &spec, &restricted);
    CHECK(rc == LV_OK, "issue restricted rc=%u", rc);
    if (rc != LV_OK || table == NULL) {
        fprintf(stderr, "setup failed\n");
        return 3;
    }

    /* Using a restricted capability where unrestricted is required. */
    rc = lvmps_handle_require(table, &restricted, 7u, LV_MODE_UNRESTRICTED,
                              NULL, &info, &diag);
    CHECK(rc == LV_E_OUT_OF_SCOPE, "mode escalation require rc=%u", rc);
    CHECK(diag.status == LV_E_OUT_OF_SCOPE &&
              diag.reason == LV_REASON_MODE_VIOLATION,
          "escalation diag status=%u reason=%u", diag.status, diag.reason);
    CHECK(info.owner.realm == UINT64_C(0xEEEEEEEEEEEEEEEE),
          "rejected require wrote out_info");

    /* Deriving an unrestricted child from a restricted parent. */
    escalated = spec;
    escalated.mode = LV_MODE_UNRESTRICTED;
    rc = lvmps_handle_derive(table, &restricted, &escalated, &child);
    CHECK(rc == LV_E_OUT_OF_SCOPE, "mode escalation derive rc=%u", rc);
    CHECK(child.issuance_domain == UINT64_C(0xEEEEEEEEEEEEEEEE),
          "rejected derive wrote *out");

    /* Zero side effect: parent still resolves with restricted mode and there
     * is no escalated child. */
    memset(&info, 0, sizeof(info));
    rc = lvmps_handle_resolve(table, &restricted, &info);
    CHECK(rc == LV_OK && info.mode == LV_MODE_RESTRICTED,
          "parent changed after rejected escalation rc=%u mode=%u", rc,
          info.mode);

    if (failures != 0) {
        fprintf(stderr, "neg_fp_handle_mode: %d assertion failure(s)\n",
                failures);
        return 3;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}
