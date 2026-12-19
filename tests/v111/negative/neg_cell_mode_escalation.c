/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M0 CellCore must reject unrestricted domains (root or child of a restricted
 * parent); no slot is consumed and the restricted parent stays READY.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <string.h>

static int g_fail = 0;
#define NCHECK(cond)                                                          \
    do {                                                                      \
        if (!(cond)) {                                                        \
            g_fail += 1;                                                      \
        }                                                                     \
    } while (0)

static _Alignas(64) uint8_t g_arena_mem[128u * 1024u];

int main(void) {
    lv_arena *arena = NULL;
    lv_cell_core *core = NULL;
    lv_cell_core_config ccfg;
    lv_cell_spec spec;
    lv_cell_id root;
    lv_cell_id child;
    lv_cell_id roots[4];
    lv_cell_info info;
    size_t count = 0u;
    lv_err err;

    NCHECK(lvmps_arena_create(g_arena_mem, sizeof(g_arena_mem), &arena) ==
           LV_OK);
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = arena;
    ccfg.realm = 3u;
    ccfg.max_cells = 4u;
    NCHECK(lvmps_cell_core_create(&ccfg, &core) == LV_OK);

    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_UNRESTRICTED;
    spec.max_inflight = 1u;
    spec.quota_units = 4u;
    memset(&root, 0, sizeof(root));
    err = lvmps_cell_core_add(core, &spec, &root);
    NCHECK(err == LV_E_OUT_OF_SCOPE);
    NCHECK(!lvmps_cell_id_valid(root));

    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 4u;
    NCHECK(lvmps_cell_core_add(core, &spec, &root) == LV_OK);
    NCHECK(lvmps_cell_core_transition(core, &root, LV_CELL_LOADING) == LV_OK);
    NCHECK(lvmps_cell_core_transition(core, &root, LV_CELL_READY) == LV_OK);

    memset(&spec, 0, sizeof(spec));
    spec.parent = root;
    spec.mode = LV_MODE_UNRESTRICTED;
    spec.max_inflight = 1u;
    memset(&child, 0, sizeof(child));
    err = lvmps_cell_core_add(core, &spec, &child);
    NCHECK(err == LV_E_OUT_OF_SCOPE);
    NCHECK(!lvmps_cell_id_valid(child));

    NCHECK(lvmps_cell_core_get(core, &root, &info) == LV_OK);
    NCHECK(info.state == LV_CELL_READY);
    NCHECK(info.mode == LV_MODE_RESTRICTED);
    NCHECK(info.children == 0u);
    NCHECK(lvmps_cell_core_children(core, &(lv_cell_id){0u, 0u, 0u}, roots,
                                    4u, &count) == LV_OK);
    NCHECK(count == 1u);
    if (g_fail == 0) {
        printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
        return 1;
    }
    printf("NEG_CHECK_FAILED failures=%d\n", g_fail);
    return 2;
}
