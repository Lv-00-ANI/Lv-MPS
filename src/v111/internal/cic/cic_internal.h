/* lv-MPS v1.11: CIC adapter internal declarations (not a public ABI).
 *
 * This is the ONLY header that includes CIC (lz2_*) headers. Every other
 * lv-MPS module and every public header stays free of lz2_* types, constants
 * and handles. The implementation units in src/v111/cic (other than the pure
 * model codec) include this header.
 */
#ifndef LVMPS_INTERNAL_CIC_H
#define LVMPS_INTERNAL_CIC_H

#include "cic/cic.h"

#include <lvmps/common.h>

/* Read-only CIC kernel material (external/level-cic-kernel/src). */
#include "term.h"
#include "kernel_flow.h"
#include "obj.h"
#include "obj_flow.h"
#include "env_adapter.h"
#include "theta.h"
#include "whnf.h"
#include "infer.h"
#include "conv.h"
#include "posjudge.h"
#include "sig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Workspace implementation magic. */
#define LVCIC_WS_MAGIC UINT64_C(0x4c56434943574d50) /* "LVCICWMP" */

/* Alignment helper (LVCIC_WS_ALIGN is defined in cic.h). */
#define LVCIC_WS_ALIGN_UP(n) (((size_t)(n) + (LVCIC_WS_ALIGN - 1u)) & ~(size_t)(LVCIC_WS_ALIGN - 1u))

/* Effective CIC recursion ceiling: CIC compiles LZ2_MAX_STRUCT_DEPTH into
 * infer/conv; the adapter never asks for more than this. */
#define LVCIC_EFFECTIVE_MAX_DEPTH ((uint32_t)LZ2_MAX_STRUCT_DEPTH)

/* Internal workspace layout. The struct itself is carved at the start of the
 * caller-provided storage; all buffers follow, 16-byte aligned. */
struct lv_cic_ws_impl {
    uint64_t magic;
    uint32_t initialized;
    uint32_t generation;
    uint32_t arena_gen;
    uint32_t translated_terms;
    uint32_t declared_consts;
    uint32_t term_count;
    uint32_t decl_count;
    uint32_t effective_depth;
    lv_cic_limits limits;

    unsigned char *arena_buf;
    size_t arena_bytes;
    unsigned char *pool_ctrl;
    size_t pool_ctrl_bytes;
    unsigned char *pool_slots;
    size_t pool_slots_bytes;
    unsigned char *theta_buf;
    size_t theta_buf_bytes;
    lz2_term *theta_types;
    uint32_t *theta_names;
    unsigned char *kernel_buf;
    size_t kernel_bytes;
    uint32_t *delta_buf;
    size_t delta_bytes;

    lz2_arena arena;
    lz2_obj_pool *pool;
    lz2_kernel *kernel;
    lz2_obj_kernel obj_kernel;
    lz2_delta delta;

    /* Translation table: model term index -> arena-local CIC term handle.
     * Rebuilt from scratch on every decision; never persisted or exposed. */
    lz2_term term_map[LVCIC_MODEL_MAX_TERMS];
    uint32_t decl_cid[LVCIC_MODEL_MAX_DECLS];
    lz2_handle decl_handle[LVCIC_MODEL_MAX_DECLS];
};

/* Return the implementation of an initialized workspace, or NULL. */
struct lv_cic_ws_impl *lvcic_ws_impl(lv_cic_workspace *ws);

/* Reset the CIC instance inside a workspace (arena re-init bumps its
 * generation; pool identity is recreated; kernel/theta/delta reset). */
lv_err lvcic_ws_reset(lv_cic_workspace *ws, lv_diag *out_diag);

/* Translate the canonical model into the current arena. The model must be in
 * canonical post-order (as produced by lvcic_model_decode): every child term
 * index is strictly smaller than its parent. Unsupported constructors
 * (IND/CONSTRUCT/CASE/FIX in translate v1) return LV_E_OUT_OF_SCOPE. */
lv_err lvcic_ws_translate(lv_cic_workspace *ws, const lv_cic_model *model,
                          lv_diag *out_diag);

/* Declare the model's constants into the object pool (cid = BASE + index). */
lv_err lvcic_ws_declare(lv_cic_workspace *ws, const lv_cic_model *model,
                        lv_diag *out_diag);

/* Initialize kernel + env adapter from pool/arena (must follow declare). */
lv_err lvcic_ws_kernel_init(lv_cic_workspace *ws, lv_diag *out_diag);

/* Full install: reset, translate, declare, kernel init. Sets effective depth
 * from maximum_cic_depth (already validated against the request budget). This
 * is the frozen M1 (translate v1) entry: IND/CONSTRUCT/CASE/FIX return
 * LV_E_OUT_OF_SCOPE. M2 uses lvcic_ws_install_ext. */
lv_err lvcic_ws_install(lv_cic_workspace *ws, const lv_cic_model *model,
                        uint32_t max_cic_depth, lv_diag *out_diag);

/* M2 translation: adds IND (self-variable convention, backfilled), CONSTRUCT
 * (constructor application spine), CASE, and FIX. IND positivity is checked
 * with lz2_check_positivity_backfilled: negative/non-positive -> type error;
 * UNKNOWN (indexed or nested) -> LV_E_OUT_OF_SCOPE with the registered
 * boundary detail token. The M1 entry points above keep their v1 behaviour. */
lv_err lvcic_ws_translate_ext(lv_cic_workspace *ws, const lv_cic_model *model,
                              lv_diag *out_diag);

/* M2 full install: reset, translate_ext, declare, kernel init. */
lv_err lvcic_ws_install_ext(lv_cic_workspace *ws, const lv_cic_model *model,
                            uint32_t max_cic_depth, lv_diag *out_diag);

/* Run one CIC check (proof : type) with a bounded fuel derived from
 * *remaining_steps. On return *out_spent is the reported CIC spent steps and
 * *remaining_steps is decremented (never below 0). */
lv_err lvcic_ws_check(lv_cic_workspace *ws, lz2_term proof, lz2_term type,
                      uint64_t *remaining_steps, lz2_verdict *out_verdict,
                      uint32_t *out_spent);

/* Run one CIC infer (type well-formedness check). */
lv_err lvcic_ws_infer(lv_cic_workspace *ws, lz2_term term,
                      uint64_t *remaining_steps, lz2_verdict *out_verdict,
                      uint32_t *out_spent);

#include "cic_model_internal.h"

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CIC_H */
