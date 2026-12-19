/* lv-MPS v1.11 public contract: user meta-protocol plugin ABI.
 *
 * Layer: user plugin ABI. Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * A user meta-protocol is a user plugin (base lvmps_user_plugin_v1 with
 * LV_PLUGIN_HOOK_META and desc.call) that acts on protocol objects: protocol
 * definitions, instances, protocol systems, module groups and implementations.
 * It is not a privileged role: the "meta" identity, user origin or language
 * confer no authority, no business resource right and no exemption. Every
 * invocation passes the gate; its operation must match the governance scope
 * it was granted and the protocol system's current controller/control_gen.
 *
 * Responsibilities and boundaries (D13 5.3.2/5.3.3; MPS-27):
 *   - The meta protocol executes governance behavior; the protocol system is
 *     the governance boundary (kernel/protocol.h). A meta plugin cannot
 *     directly mutate protocol system state without the governed op/control.
 *   - A meta protocol may be replaced by another; candidates are validated by
 *     the old/current rules and old/current kernel authorization (A0-A3, M6c)
 *     and installed through protocol system install_meta. A candidate never
 *     validates, approves or publishes itself, and its new rules never
 *     validate its own installation; the rules_control_gen field must be the
 *     current one. Before commit the old controller stays authoritative; after
 *     commit the new control_gen is the only accepted one and the old
 *     controller's commands are rejected.
 *   - Meta exit involves control transfer, not ordinary unload. Control state
 *     may be exported by the old meta protocol and restored into the candidate
 *     through the optional hooks below during the prepare/takeover step; the
 *     controller switch itself is committed atomically by install_meta.
 *   - Meta governance covers protocol objects only. It does not carry business
 *     resource ownership; protocol definition ownership and instance/system
 *     ownership remain distinct.
 *   - Governed invocation uses the existing desc.call path and the meta
 *     protocol's protocol definition; this header adds no second call entry
 *     and no fixed payload codec. The operation kind/target come from the
 *     protocol definition's methods (lv_meta_op_kind / lv_meta_target in
 *     protocol.h describe the shared vocabulary).
 *
 * Exit symbol: const lv_meta_protocol_desc *lvmps_meta_protocol_v1(void).
 */
#ifndef LVMPS_PLUGIN_META_H
#define LVMPS_PLUGIN_META_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_META_PROTOCOL_PLUGIN_API_VERSION 1u
#define LVMPS_META_PROTOCOL_PLUGIN_SYMBOL "lvmps_meta_protocol_v1"

/* Governed meta operation bits (mirror lv_meta_op_kind; bit = 1 << (op-1)).
 * A meta protocol declares which operation families it is written to execute;
 * the actual grant comes from control/governance and the gate, never from
 * this declaration. */
enum {
    LV_META_GOVERN_VERIFY = 1u << 0,
    LV_META_GOVERN_INSTANTIATE = 1u << 1,
    LV_META_GOVERN_COMPOSE = 1u << 2,
    LV_META_GOVERN_REPLACE = 1u << 3,
    LV_META_GOVERN_RETIRE = 1u << 4,
    LV_META_GOVERN_DOMAIN_TABLE = 1u << 5,
    LV_META_GOVERN_MASK = 0x3Fu
};

/* Handover hook call point for control-state transfer (meta replacement). */
typedef enum lv_meta_control_point {
    LV_META_CONTROL_EXPORT = 1, /* old controller exports control state */
    LV_META_CONTROL_RESTORE = 2 /* candidate restores control state at takeover */
} lv_meta_control_point;

typedef struct lv_meta_control_call {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t point; /* lv_meta_control_point */
    uint32_t reserved;
    uint64_t realm;
    uint64_t old_control_gen;
    uint64_t candidate_content_hash;
    lv_evidence evidence;
} lv_meta_control_call;

/* Meta-protocol declaration exported as lvmps_meta_protocol_v1.
 * meta_id/hash/version identify the meta protocol; governed_ops is the set of
 * operation families it handles; governed_protocols lists protocol ids it
 * governs (0 entries = all protocols within the granted scope, never beyond).
 * scope_realm is an informational hint; the grant is the controller's realm
 * and current control_gen. handover_class follows lv_protocol_handover_class
 * for control transfer. export_control_state/restore_control_state are
 * optional (required when control state must survive replacement; same
 * lv_bytes_out semantics as protocol state export). */
typedef struct lv_meta_protocol_desc {
    uint32_t api_version; /* LVMPS_META_PROTOCOL_PLUGIN_API_VERSION */
    uint32_t struct_size; /* >= sizeof(lv_meta_protocol_desc) */
    uint32_t flags;       /* must be 0 */
    uint32_t handover_class;
    const char *meta_id;
    uint64_t meta_id_hash;
    uint32_t meta_version;
    uint32_t governed_ops; /* LV_META_GOVERN_* */
    uint32_t governed_protocol_count;
    uint32_t reserved;
    const char *const *governed_protocols;
    uint64_t scope_realm; /* informational; 0 = unspecified */
    lv_err (*export_control_state)(void *instance_state,
                                   const lv_meta_control_call *call,
                                   lv_bytes_out *out, lv_diag *diag);
    lv_err (*restore_control_state)(void *instance_state,
                                    const lv_meta_control_call *call,
                                    lv_bytes_in state, lv_diag *diag);
    uint32_t reserved2;
    uint32_t reserved3;
} lv_meta_protocol_desc;

typedef const lv_meta_protocol_desc *(*lv_meta_protocol_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_META_H */