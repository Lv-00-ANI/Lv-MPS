/* lv-MPS v1.11 public contract: mechanism table exposed to kernel plugins.
 *
 * Layer: kernel ABI (kernel plugin / trusted initial material). Maturity:
 * M0 target (freeze pending lead review). NOT part of the user plugin ABI: user plugins never receive raw
 * mechanism pointers, internal mutable objects or kernel addresses. Kernel
 * plugin material is fixed by the kernel image and only replaced through the
 * kernel update/bootstrap path.
 *
 * The table exposes governed mechanisms only (governed entry points, no
 * internal mutable object pointers). Capabilities are queried by bit; a
 * missing capability must fail closed, never fall back to an unguarded path.
 * The table is a read-only snapshot; its function pointers mirror the public
 * mechanism operations.
 */
#ifndef LVMPS_KERNEL_MECHANISM_H
#define LVMPS_KERNEL_MECHANISM_H

#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/judge.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_MECHANISM_API_VERSION 1u

enum {
    LV_MECH_ARENA_ALLOC = 1ull << 0,
    LV_MECH_HANDLE_REQUIRE = 1ull << 1,
    LV_MECH_GATE_ADMIT = 1ull << 2,
    LV_MECH_GATE_FINISH = 1ull << 3,
    LV_MECH_FAULT_EMIT = 1ull << 4,
    LV_MECH_CLOCK_MONO = 1ull << 5,
    LV_MECH_CLOCK_WALL = 1ull << 6,
    LV_MECH_JUDGE_DECIDE = 1ull << 7
};

typedef struct lv_mechanism_table {
    uint32_t api_version;  /* LVMPS_MECHANISM_API_VERSION */
    uint32_t struct_size;  /* sizeof(lv_mechanism_table) */
    uint64_t capability_mask;
    uint64_t reserved;
    lv_err (*arena_alloc)(lv_arena *arena, size_t size, size_t align,
                          void **out);
    lv_err (*handle_require)(lv_handle_table *table, const lv_handle *handle,
                             uint32_t expected_type, uint32_t expected_mode,
                             const lv_cell_id *actor, lv_obj_info *out_info,
                             lv_diag *out_diag);
    lv_err (*gate_admit)(lv_gate *gate, const lv_gate_request *request,
                         lv_ticket *out_ticket, lv_diag *out_diag);
    lv_err (*gate_finish)(lv_gate *gate, const lv_ticket *ticket,
                          const lv_finish_report *report, lv_diag *out_diag);
    lv_err (*fault_emit)(lv_fault_log *log, lv_fault_record *record,
                         lv_diag *out_diag);
    lv_err (*clock_mono)(lv_mono_time *out);
    lv_err (*clock_wall)(lv_wall_time *out);
    lv_err (*judge_decide)(lv_judge *judge, const lv_judge_request *request,
                           lv_verdict *out, lv_diag *out_diag);
} lv_mechanism_table;

/* True iff the table is version-compatible and every capability bit in
 * 'required' is present and non-NULL. Invalid/NULL table -> false. */
bool lvmps_mechanism_has(const lv_mechanism_table *table, uint64_t required);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_MECHANISM_H */
