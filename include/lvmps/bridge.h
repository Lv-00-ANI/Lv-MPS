/* lv-MPS v1.11 public contract: language bridge ABI.
 *
 * Layer: bridge ABI (user plugin / kernel bridge material). Maturity:
 * PROVISIONAL (freeze at M7).
 *
 * One bridge per language; C is the identity bridge. A bridge moves values and
 * complete handle identities across the language boundary without giving the
 * guest raw kernel pointers. Handles carry full identity (issuance domain,
 * boot generation, pool epoch, resource id, generation, type, mode) and are
 * checked again at the resource entry. Inputs are borrowed for the call only;
 * outputs are written into caller-provided buffers; insufficient writeback
 * capacity is an explicit failure (LV_E_ARENA_FULL), never a silent truncation.
 * The guest must not free or retain borrowed input addresses; detach is
 * blocked while writes are pending.
 *
 * Bridge failures, including interpreter errors or writeback failure, must
 * leave zero unrecorded effects and preserve the gate's disposition
 * responsibility. Language, role and origin never confer trust or permission.
 * Python owns a single CPython interpreter lifecycle (one bridge, one
 * interpreter); other bridges are added only as new languages.
 */
#ifndef LVMPS_BRIDGE_H
#define LVMPS_BRIDGE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BRIDGE_API_VERSION 1u
#define LVMPS_BRIDGE_SYMBOL "lvmps_bridge_v1"

typedef enum lv_bridge_language {
    LV_BRIDGE_LANGUAGE_C = 1,      /* identity bridge */
    LV_BRIDGE_LANGUAGE_PYTHON = 2  /* CPython; single interpreter lifecycle */
} lv_bridge_language;

typedef enum lv_bridge_path_class {
    LV_BRIDGE_FAST = 1, /* identity C bridge */
    LV_BRIDGE_SLOW = 2  /* interpreter / cross-process: slow path */
} lv_bridge_path_class;

/* Bridge call. entry/args are borrowed for the call. target is an optional
 * capability token; every governed effect still passes the gate. */
typedef struct lv_bridge_call {
    lv_op_id op;
    lv_cell_id caller;
    lv_handle target;
    uint32_t mode;        /* lv_mode */
    uint32_t codec_version; /* LVMPS_CODEC_VERSION */
    uint32_t args_codec;
    uint32_t flags;
    const char *entry;    /* function/module entry name, borrowed */
    lv_bytes_in args;     /* encoded arguments */
    uint32_t timeout_ms;  /* bounded call budget; 0 = no additional bound */
    uint32_t reserved;
} lv_bridge_call;

/* Bridge result. out.buf/cap are provided by the caller before the call; the
 * bridge sets out.len. On insufficient capacity no partial output is reported:
 * status = LV_E_ARENA_FULL, out.len = required. status is LV_OK only when the
 * call completed and the result was fully written. */
typedef struct lv_bridge_result {
    lv_err status;
    lv_reason reason;
    uint32_t flags;
    uint32_t reserved;
    lv_bytes_out out;
    lv_evidence evidence;
    lv_diag diag;
} lv_bridge_result;

/* Bridge operations. invoke is called without kernel locks held; it must not
 * retain borrowed input addresses after returning. fini is reachable after a
 * partial init and must release interpreter/guest resources owned by init. */
typedef struct lv_bridge_ops {
    uint32_t api_version; /* LVMPS_BRIDGE_API_VERSION */
    uint32_t language;    /* lv_bridge_language */
    uint32_t path_class;  /* lv_bridge_path_class */
    uint32_t flags;
    const char *bridge_id;    /* non-empty static string */
    uint64_t bridge_id_hash;  /* FNV-1a 64 of bridge_id */
    uint32_t version;
    uint32_t reserved;
    void *ctx;
    lv_err (*init)(void *ctx);
    lv_err (*invoke)(void *ctx, const lv_bridge_call *call,
                     lv_bridge_result *out);
    lv_err (*fini)(void *ctx);
} lv_bridge_ops;

typedef const lv_bridge_ops *(*lv_bridge_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_BRIDGE_H */
