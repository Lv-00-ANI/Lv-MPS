/* lv-MPS v1.11 public contract: user plugin base ABI.
 *
 * Layer: user plugin ABI. Maturity: M1 frozen (base descriptor/entry,
 * init/fini, governed call entry and call outcome); hook-specific ABIs live in
 * checker.h, auth.h and disposal.h. Auth/disposal hook wiring is M4/M6a;
 * user meta-protocol/protocol call surfaces are M3.
 *
 * User plugins are ordinary plugins: their permissions come from mechanism,
 * authorization, delegation and governed flow, never from being "meta",
 * "built-in" or a user plugin, never from language or origin. They receive no
 * kernel mechanism pointers, no internal mutable objects and no kernel
 * addresses. All governed effects go through the invocation gate.
 *
 * C direct plugins ("C direct" = no translation bridge) use this same ABI and
 * are subject to the same type, ownership, constraint, gate and lifecycle
 * checks as any other plugin. M1 user plugins are trusted same-process C code;
 * no untrusted isolation is claimed (M8).
 *
 * Hook symbols: a user plugin .so exports lvmps_user_plugin_v1 (base
 * descriptor) and, according to desc.hooks, the hook symbols below. The meta
 * loader validates that the mask and exported symbols match exactly:
 *   LV_PLUGIN_HOOK_CHECKER  -> lvmps_checker_v1  (plugin/checker.h)
 *   LV_PLUGIN_HOOK_AUTH     -> lvmps_auth_v1     (plugin/auth.h)
 *   LV_PLUGIN_HOOK_DISPOSAL -> lvmps_disposal_v1 (plugin/disposal.h)
 *   LV_PLUGIN_HOOK_BUSINESS / LV_PLUGIN_HOOK_META -> desc.call must be non-NULL
 * The hook-family bits are ABI surfaces, NOT capability categories and confer
 * no authority. A user plugin cannot declare or obtain kernel-material roles.
 *
 * Governed call entry: desc.call is the user-facing governed call invoked as
 * the target of a gate-admitted operation (the meta loader adapts it to
 * lv_gate_target_fn). It runs only after admission; its explicit outcome is
 * mapped to the gate finish report (NONE/invalid -> UNKNOWN, never implicit
 * success). It must not admit or settle operations itself; nested governed
 * calls and protocol payloads are M3. On error the outcome must still be set
 * explicitly; a non-OK status never implies "not performed".
 */
#ifndef LVMPS_PLUGIN_PLUGIN_H
#define LVMPS_PLUGIN_PLUGIN_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_USER_PLUGIN_API_VERSION 1u
#define LVMPS_USER_PLUGIN_SYMBOL "lvmps_user_plugin_v1"

/* Hook families (ABI surfaces; not permission categories). */
enum {
    LV_PLUGIN_HOOK_BUSINESS = 1u << 0,
    LV_PLUGIN_HOOK_META = 1u << 1,
    LV_PLUGIN_HOOK_TYPE = 1u << 2,
    LV_PLUGIN_HOOK_CHECKER = 1u << 3,
    LV_PLUGIN_HOOK_AUTH = 1u << 4,
    LV_PLUGIN_HOOK_DISPOSAL = 1u << 5,
    LV_PLUGIN_HOOK_OUTBOUND = 1u << 6,
    LV_PLUGIN_HOOK_MASK = 0x7Fu
};

/* User plugin environment. Carries identity and lifetime-scoped borrows only;
 * no kernel-internal pointers and no mechanism table. arena is a bounded
 * instance arena borrowed for the plugin lifetime. */
typedef struct lv_user_plugin_env {
    uint32_t api_version; /* LVMPS_USER_PLUGIN_API_VERSION */
    uint32_t struct_size;
    lv_cell_id cell;
    lv_arena *arena; /* plugin instance arena (borrowed) */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t flags;
} lv_user_plugin_env;

/* Explicit call outcome. NONE is unset/invalid and maps fail closed to
 * UNKNOWN; a non-OK status does not imply NOT_PERFORMED. UNKNOWN retains
 * responsibility (the gate records an UNKNOWN fault fact, never completion). */
typedef enum lv_user_call_outcome {
    LV_USER_OUTCOME_NONE = 0,
    LV_USER_OUTCOME_NOT_PERFORMED = 1,
    LV_USER_OUTCOME_PERFORMED = 2,
    LV_USER_OUTCOME_PARTIAL = 3,
    LV_USER_OUTCOME_UNKNOWN = 4
} lv_user_call_outcome;

/* Governed call delivered to desc.call. All slices are borrowed for the call;
 * out is an invoker-provided output buffer (may be empty in M1). args may be
 * empty in M1 (protocol payloads are M3); args_codec is LVMPS_CODEC_VERSION
 * when args.len > 0, else 0. The call is not permission to bypass type,
 * ownership, constraint or authorization checks. */
typedef struct lv_user_call {
    uint32_t struct_size;
    uint32_t flags;        /* must be 0 */
    uint32_t mode;         /* lv_mode */
    uint32_t effect_kind;  /* 0 none, 1 state, 2 external (mirror gate) */
    lv_op_id op;
    lv_cell_id subject;    /* task/Cell on whose behalf the call is made */
    lv_handle target;      /* target capability token */
    lv_bytes_in args;      /* borrowed; may be empty */
    lv_bytes_out out;      /* invoker-provided; may be empty */
    uint32_t args_codec;   /* LVMPS_CODEC_VERSION or 0 */
    uint32_t timeout_ms;   /* 0 = no additional bound in M1 */
    uint32_t reserved;
    uint32_t reserved2;
} lv_user_call;

/* Call result. outcome is explicit; status is the call's own return code and
 * reason preserves the named cause. On output-capacity failure: status =
 * LV_E_ARENA_FULL, out.len = required, outcome = NOT_PERFORMED (never partial
 * success). evidence is borrowed for the call. */
typedef struct lv_user_call_result {
    uint32_t struct_size;
    uint32_t outcome; /* lv_user_call_outcome */
    lv_err status;
    lv_reason reason;
    uint32_t flags;
    uint32_t reserved;
    lv_evidence evidence;
    lv_diag diag;
} lv_user_call_result;

typedef struct lv_user_plugin_desc {
    uint32_t api_version; /* LVMPS_USER_PLUGIN_API_VERSION */
    uint32_t struct_size; /* >= sizeof(lv_user_plugin_desc) */
    uint32_t hooks;       /* LV_PLUGIN_HOOK_* bitmask */
    uint32_t version;     /* plugin version, non-zero */
    uint32_t flags;       /* must be 0 */
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t reserved;
    const char *plugin_id;    /* non-empty static string */
    uint64_t plugin_id_hash;  /* FNV-1a 64 of plugin_id */
    const char *const *dependencies; /* plugin ids, optional */
    uint32_t dependency_count;
    uint32_t reserved2;
    const char *language; /* "c", "python", ...; informational; NOT trust */
    const char *build_id; /* optional artifact digest/commit */
    lv_err (*init)(const lv_user_plugin_env *env, void **instance_state);
    lv_err (*fini)(void *instance_state); /* optional; reachable after partial init */
    lv_err (*call)(void *instance_state, const lv_user_call *call,
                   lv_user_call_result *out); /* required for BUSINESS/META */
} lv_user_plugin_desc;

/* Entry point exported by a user plugin .so:
 *   const lv_user_plugin_desc *lvmps_user_plugin_v1(void);
 * Hook modules export the symbols named in checker.h/auth.h/disposal.h. */
typedef const lv_user_plugin_desc *(*lv_user_plugin_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_PLUGIN_H */
