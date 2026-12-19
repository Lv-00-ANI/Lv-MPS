/* lv-MPS v1.11 public contract: user protocol implementation ABI.
 *
 * Layer: user plugin ABI. Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * A user protocol implementation is an ordinary user plugin loaded through
 * lvmps_user_plugin_v1 (plugin/plugin.h) with a protocol implementation
 * declaration exported as lvmps_protocol_v1. It is not a privileged role:
 * language/role/origin confer no authority, and every governed method call
 * still passes the gate, type/ownership checks and authorization under the
 * task binding. A protocol definition is a typed declaration (protocol.h);
 * declaring implements(x, d) is an untrusted claim checked by the protocol
 * system and module-group predicates. The implementation never creates a
 * definition, never selects itself as provider and never publishes itself.
 *
 * Method invocation uses the existing governed call entry desc.call:
 *   - the meta loader adapts a gate-admitted request to lv_user_call and maps
 *     the explicit lv_user_call_outcome to the gate finish report;
 *   - lv_user_call.args carries the method payload for the protocol method;
 *     M3 does not add a second fixed method wire codec. Payload encoding is
 *     declared by the protocol definition/semantics and must remain a
 *     versioned value; a same-domain C implementation may define its own
 *     layout, while cross-process/cross-language calls use a versioned codec
 *     (M7/M8). args_codec follows lv_user_call (LVMPS_CODEC_VERSION or 0).
 *   - the descriptor below only declares what the plugin implements, its
 *     optional capabilities, handover class and optional state transfer
 *     hooks used by kplug.slots_handover.
 *
 * Handover state hooks (optional; required for SERIALIZABLE protocols):
 *   export_state(instance_state, call, out, diag)
 *     Called at DRAINED to freeze the candidate/old baseline. Follows
 *     lv_bytes_out semantics: with out->buf == NULL and out->cap == 0 it
 *     reports the required size in out->len and returns LV_E_ARENA_FULL; a
 *     short buffer writes nothing, sets out->len = required and returns
 *     LV_E_ARENA_FULL; a successful call writes the canonical state bytes and
 *     sets out->len. The plugin must not claim coverage beyond what it emits
 *     and must not include unauthorized ephemeral data.
 *   restore_state(instance_state, call, state, diag)
 *     Called at FENCE (to the candidate) or ABORT (to the old provider) with
 *     the frozen baseline bytes. The plugin must verify format/digest/identity
 *     and fail closed on any mismatch; it must never invent state or widen
 *     rights. Authorization/pinning is revalidated by the handover engine, not
 *     by the plugin.
 *   The call descriptor identifies the phase, slot, binding generation,
 *   protocol ref and baseline format/digest so a plugin can bind state to the
 *   exact generation. instance_state is the pointer returned by the base
 *   plugin init; hooks run outside any handover lock.
 *
 * Exit symbol: const lv_protocol_impl_desc *lvmps_protocol_v1(void).
 * The base plugin entry lvmps_user_plugin_v1 and desc.call remain mandatory
 * for governed invocation (a protocol implementation that also serves calls
 * uses HOOK_BUSINESS; a pure declaration might not export call, but then it
 * cannot be selected as a provider for governed methods).
 */
#ifndef LVMPS_PLUGIN_PROTOCOL_H
#define LVMPS_PLUGIN_PROTOCOL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_PROTOCOL_PLUGIN_API_VERSION 1u
#define LVMPS_PROTOCOL_PLUGIN_SYMBOL "lvmps_protocol_v1"

/* Handover hook call points (independent of kernel/handover.h phase names). */
typedef enum lv_protocol_handover_point {
    LV_PROTOCOL_HOOK_EXPORT_BASELINE = 1, /* old provider exports baseline at DRAINED */
    LV_PROTOCOL_HOOK_RESTORE_CANDIDATE = 2, /* candidate restores at FENCE */
    LV_PROTOCOL_HOOK_RESTORE_OLD = 3        /* old provider restores baseline at ABORT */
} lv_protocol_handover_point;

/* Passed to export_state/restore_state. Borrowed for the call. */
typedef struct lv_protocol_handover_call {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t point; /* lv_protocol_handover_point */
    uint32_t handover_class; /* lv_protocol_handover_class */
    uint64_t slot_id;
    uint64_t slot_epoch;
    uint64_t old_binding_gen;
    uint64_t new_binding_gen;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t baseline_format;
    uint64_t baseline_digest_algo;
    uint64_t baseline_digest;
    lv_evidence evidence;
} lv_protocol_handover_call;

/* Protocol implementation declaration exported by lvmps_protocol_v1.
 * implements[] lists the protocol definitions this plugin claims to implement;
 * each entry names an exact content_hash and its declared optional
 * capabilities. handover_class must equal the definitions' handover class.
 * export_state/restore_state may be NULL for STATELESS; SERIALIZABLE requires
 * both (kplug.slots_handover checks at handover prepare). */
typedef struct lv_protocol_impl_desc {
    uint32_t api_version; /* LVMPS_PROTOCOL_PLUGIN_API_VERSION */
    uint32_t struct_size; /* >= sizeof(lv_protocol_impl_desc) */
    uint32_t flags;       /* must be 0 */
    uint32_t handover_class; /* lv_protocol_handover_class */
    const char *plugin_id;    /* non-empty static string, must match base desc */
    uint64_t plugin_id_hash;  /* FNV-1a 64 of plugin_id */
    uint32_t plugin_version;  /* non-zero, must match base desc */
    uint32_t impl_count;      /* 1.. */
    const lv_protocol_impl_ref *implements;
    lv_err (*export_state)(void *instance_state,
                           const lv_protocol_handover_call *call,
                           lv_bytes_out *out, lv_diag *diag);
    lv_err (*restore_state)(void *instance_state,
                            const lv_protocol_handover_call *call,
                            lv_bytes_in state, lv_diag *diag);
    uint32_t reserved;
    uint32_t reserved2;
} lv_protocol_impl_desc;

typedef const lv_protocol_impl_desc *(*lv_protocol_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_PROTOCOL_H */