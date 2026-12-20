/* lv-MPS M0.1 contract check (compile-time + runtime harness).
 *
 * This is a CONTRACT harness, not mechanism evidence: it includes every public
 * header, asserts fixed ABI constants/layouts at compile time and checks the
 * pure helpers implemented in src/v111/abi/contract.c. It does not claim any
 * M0 mechanism (arena/handle/gate/loader/fault) works; those are implemented
 * and independently verified later.
 */
#include <stdio.h>
#include <string.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/control.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/type.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>
#include <lvmps/type.h>
#include <lvmps/protocol.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/assembly.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/unit.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/plugin/protocol.h>
#include <lvmps/plugin/meta.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/views.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/plugin/dependencies.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/update.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/host.h>
#include <lvmps/kernel/trust.h>
#include <lvmps/kernel/ownership.h>

/* ------------------------------------------------ compile-time ABI checks */

_Static_assert(LVMPS_ABI_MAJOR == 1u, "ABI major frozen at 1 for M0");
_Static_assert(LVMPS_ABI_CURRENT == ((1u << 16) | 0u), "packed ABI 1.0");
_Static_assert(LVMPS_IMAGE_FORMAT_VERSION == 1u, "image format v1");
_Static_assert(LVMPS_CODEC_VERSION == 1u, "codec v1");
_Static_assert(LVMPS_TYPE_SCHEMA_VERSION == 1u, "type schema v1");

_Static_assert(LV_OK == 0, "LV_OK");
_Static_assert(LV_E_STALE_HANDLE == 10, "E_STALE_HANDLE");
_Static_assert(LV_E_TYPE_MISMATCH == 11, "E_TYPE_MISMATCH");
_Static_assert(LV_E_OWNER_MISMATCH == 12, "E_OWNER_MISMATCH");
_Static_assert(LV_E_OUT_OF_SCOPE == 20, "E_OUT_OF_SCOPE");
_Static_assert(LV_E_UNJUDGED == 21, "E_UNJUDGED");
_Static_assert(LV_E_CONSTRAINT_CHANGED == 22, "E_CONSTRAINT_CHANGED");
_Static_assert(LV_E_LEASE_EXPIRED == 23, "E_LEASE_EXPIRED");
_Static_assert(LV_E_NOT_READY == 30, "E_NOT_READY");
_Static_assert(LV_E_DRAINING == 31, "E_DRAINING");
_Static_assert(LV_E_DESTROYED == 32, "E_DESTROYED");
_Static_assert(LV_E_POOL_GONE == 40, "E_POOL_GONE");
_Static_assert(LV_E_POOL_EPOCH == 41, "E_POOL_EPOCH");
_Static_assert(LV_E_POOL_FULL == 42, "E_POOL_FULL");
_Static_assert(LV_E_NOT_POOLABLE == 43, "E_NOT_POOLABLE");
_Static_assert(LV_E_DEPTH_EXCEEDED == 50, "E_DEPTH_EXCEEDED");
_Static_assert(LV_E_ARENA_FULL == 51, "E_ARENA_FULL");
_Static_assert(LV_E_INTERNAL == 255, "E_INTERNAL");

_Static_assert(LV_TRI_LEGAL == 0 && LV_TRI_PROBLEM == 1 && LV_TRI_UNDECIDABLE == 2,
               "three-state values");
_Static_assert(LV_MODE_RESTRICTED == 0 && LV_MODE_UNRESTRICTED == 1,
               "mode values (restricted is default 0)");
_Static_assert(LV_HANDLE_FLAG_DERIVED == 1u, "handle flag bit");
_Static_assert(sizeof(lv_handle) == 48u, "handle struct layout is M0-frozen");
_Static_assert(sizeof(lv_cell_id) == 24u, "cell id layout");
_Static_assert(sizeof(lv_op_id) == 24u, "op id layout");
_Static_assert(sizeof(lv_mono_time) == 16u, "mono time layout");
_Static_assert(sizeof(lv_wall_time) == 16u, "wall time layout");
_Static_assert(sizeof(lv_digest) == 40u, "sha256 digest layout");
_Static_assert(LVMPS_FAULT_EVIDENCE_MAX == 256u, "fault evidence bound");
_Static_assert(LV_FAULT_PHASE_BLOCKED == 1 && LV_FAULT_PHASE_BYPASS == 4,
               "fault phases");
_Static_assert(LV_BOOT_SELECTED == 0 && LV_BOOT_ACTIVE == 5 && LV_BOOT_ABORTED == 8,
               "boot stages");
_Static_assert(LV_GATE_REQUIRE_CHECK == 1u && LV_GATE_REQUIRE_DISPOSAL == 4u,
               "gate required-hook bits");

/* M1 contract constants (type/constraint/auth/meta/initial). These are
 * compile-time contract checks only; M1 mechanisms/services are implemented
 * and verified by the M1 lanes and independent probes. */
_Static_assert(LVMPS_TYPE_CONTRACT_VERSION == 1u, "type contract v1");
_Static_assert(LVMPS_CIC_MODEL_FORMAT_CANON_V1 == 1u &&
               LVMPS_CIC_MODEL_ENCODING_V1 == 1u &&
               LVMPS_TYPE_MODEL_VIEW_CODEC_V1 == 1u,
               "CIC model reference constants");
_Static_assert(LVMPS_TYPE_MODEL_BUDGET_DEPTH == 128u,
               "type model budget depth");
_Static_assert(LV_BASE_TYPE_MEMORY == 0x1001u &&
               LV_BASE_TYPE_CPU == 0x1002u &&
               LV_BASE_TYPE_HANDLE == 0x1005u &&
               LV_BASE_TYPE_OWNERSHIP == 0x1008u &&
               LV_BASE_TYPE_EXEC == 0x100Bu,
               "base type IDs");
_Static_assert(LVMPS_BASE_TYPE_IS_BASE(LV_BASE_TYPE_MEMORY) &&
               !LVMPS_BASE_TYPE_IS_BASE(0x1000u) &&
               !LVMPS_BASE_TYPE_IS_BASE(0x100Cu),
               "base type reserved range");
_Static_assert(LVMPS_BASE_TYPE_COUNT == 11u, "base type catalogue count");
_Static_assert(LV_TYPE_ORIGIN_BASE_ROOT == 1 && LV_TYPE_ORIGIN_USER == 2,
               "type origins");
_Static_assert(LV_TYPE_FLAG_BASE_ROOT == 1u &&
               LV_CHECKER_REF_FLAG_BASE_ROOT == 1u,
               "base-root flags");
_Static_assert(LV_OWNERSHIP_DIM_RESOURCE == 1u &&
               LV_OWNERSHIP_DIM_DOMAIN == 16u &&
               LV_OWNERSHIP_DIM_MASK == 0x1Fu,
               "ownership dimensions");
_Static_assert(LV_CHECKER_FAST == 1 && LV_CHECKER_SLOW == 2,
               "checker path classes");
_Static_assert(LVMPS_ALLOW_VIEW_FORMAT_M1 == 1u &&
               LVMPS_ALLOW_ENTRY_FORMAT_M1 == 1u &&
               LVMPS_ALLOW_VIEW_MAX_ENTRIES == 64u &&
               LVMPS_ALLOW_ANY == 0xFFFFFFFFu,
               "constraint allow view constants");
_Static_assert(LV_ALLOW_ENTRY_ALLOW == 0 && LV_ALLOW_ENTRY_DENY == 1u,
               "allow entry flags");
_Static_assert(LV_AUTH_BINDING_KERNEL_DEFAULT == 1 &&
               LV_AUTH_BINDING_USER_PLUGIN == 2,
               "auth binding kinds");
_Static_assert(LV_INIT_META_LOADER == 1 && LV_INIT_KERNEL_AUTH == 2 &&
               LV_INIT_TYPE_SYSTEM == 3 && LV_INIT_DECIDER_CIC == 4 &&
               LV_INIT_BASE_CHECKERS == 5 && LV_INIT_BASE_TYPES == 6 &&
               LV_INIT_CONSTRAINT == 7 && LV_INIT_BOOT_UPDATE == 8,
               "initial material IDs");
_Static_assert(LVMPS_INITIAL_M1_REQUIRED_COUNT == 7u,
               "M1 required initial materials");
_Static_assert(LV_USER_OUTCOME_NONE == 0 && LV_USER_OUTCOME_NOT_PERFORMED == 1 &&
               LV_USER_OUTCOME_PERFORMED == 2 && LV_USER_OUTCOME_PARTIAL == 3 &&
               LV_USER_OUTCOME_UNKNOWN == 4,
               "user call outcomes");
_Static_assert(LV_PLUGIN_HOOK_BUSINESS == 1u && LV_PLUGIN_HOOK_CHECKER == 8u &&
               LV_PLUGIN_HOOK_AUTH == 16u && LV_PLUGIN_HOOK_DISPOSAL == 32u &&
               LV_PLUGIN_HOOK_MASK == 0x7Fu,
               "user plugin hook family bits");
_Static_assert(LVMPS_USER_PLUGIN_API_VERSION == 1u &&
               LVMPS_CHECKER_API_VERSION == 1u &&
               LVMPS_AUTH_API_VERSION == 1u &&
               LVMPS_DISPOSAL_API_VERSION == 1u,
               "user plugin hook ABI versions");
_Static_assert(LVMPS_TYPE_SYSTEM_API_VERSION == 3u &&
               LVMPS_TYPE_SYSTEM_API_VERSION_M2 == 2u &&
               LVMPS_CONSTRAINT_API_VERSION == 1u &&
               LVMPS_KERNEL_AUTH_API_VERSION == 1u &&
               LVMPS_META_API_VERSION == 1u &&
               LVMPS_INITIAL_API_VERSION == 1u,
               "service API versions (type system M10 = 3, M2 = 2 retained)");

/* M2 contract constants (additive; M1 constants above stay frozen). */
_Static_assert(LVMPS_TYPE_SNAPSHOT_FORMAT_V1 == 1u &&
               LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 == 1u &&
               LVMPS_TYPE_SNAPSHOT_MAGIC_LEN == 8u &&
               LVMPS_TYPE_SNAPSHOT_HEADER_BYTES == 64u &&
               LVMPS_TYPE_SNAPSHOT_MAX_BYTES == (4u * 1024u * 1024u),
               "type snapshot container constants");
_Static_assert(LVMPS_TYPE_ID_MAX == 96u && LVMPS_TYPE_NAME_MAX == 128u &&
               LVMPS_TYPE_TEXT_MAX == 256u && LVMPS_TYPE_ITEM_MAX == 96u &&
               LVMPS_TYPE_LIST_MAX == 16u && LVMPS_TYPE_MEMBER_MAX == 16u &&
               LVMPS_TYPE_ACTION_MAX == 16u,
               "M2 type field caps");
_Static_assert(LVMPS_TYPE_OWNERSHIP_HASH_MARKER == 0x4d324f57u,
               "M2 ownership hash marker");
_Static_assert(LV_OWNERSHIP_DIM_FLAG_SEPARABLE == 1u &&
               LV_OWNERSHIP_DIM_FLAG_COATTACHED == 2u &&
               LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE == 4u &&
               LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE == 8u,
               "M2 ownership dimension flags");
_Static_assert(LV_TYPE_SNAPSHOT_IMPORT_FLAG_NONE == 0u &&
               LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY == 1u,
               "snapshot import flags");
_Static_assert(LVMPS_TYPE_PIN_FORMAT_V1 == 1u, "type pin format");
_Static_assert(LVMPS_CHECK_VIEW_FORMAT_V1 == 1u &&
               LVMPS_CHECK_VIEW_REPR_V1 == 1u &&
               LV_CHECK_VIEW_VALID == 1 && LV_CHECK_VIEW_STALE == 2 &&
               LV_CHECK_VIEW_INVALID == 3,
               "compiled check view constants");
_Static_assert(LVMPS_CIC_API_VERSION == 1u &&
               LVMPS_CIC_ADAPTER_VERSION == 1u &&
               LVMPS_CIC_MODEL_CODEC_VERSION == 1u &&
               LVMPS_CIC_MODEL_ENCODING_VERSION == 1u &&
               LVMPS_CIC_MODEL_SCHEMA_VERSION == 1u &&
               LVMPS_CIC_CACHE_FORMAT_V1 == 1u &&
               LVMPS_CIC_CACHE_KEY_V1 == 1u &&
               LVMPS_CIC_EVIDENCE_VERSION == 2u,
               "CIC M2 version constants");
_Static_assert(LVMPS_CIC_MAX_INSTANCES == 8u &&
               LVMPS_CIC_DEFAULT_INSTANCES == 1u &&
               LVMPS_CIC_DEFAULT_QUEUE == 8u &&
               LVMPS_CIC_MAX_QUEUE == 64u &&
               LVMPS_CIC_MAX_CACHE_ENTRIES == 64u,
               "CIC pool/cache bounds");
_Static_assert(LVMPS_CIC_TERM_CAP_DEFAULT == 1536u &&
               LVMPS_CIC_POOL_CAP_DEFAULT == 16u &&
               LVMPS_CIC_THETA_CAP_DEFAULT == 64u &&
               LVMPS_CIC_TERM_CAP_MIN == 64u &&
               LVMPS_CIC_TERM_CAP_MAX == 16384u,
               "CIC workspace defaults/bounds");
_Static_assert(LV_CIC_CAP_IND == 1u && LV_CIC_CAP_CONSTRUCT == 2u &&
               LV_CIC_CAP_CASE == 4u && LV_CIC_CAP_LETIN == 8u &&
               LV_CIC_CAP_FIX_TRANSLATE == 16u &&
               LV_CIC_BOUNDARY_FIX_WELLFOUNDED == 1u &&
               LV_CIC_BOUNDARY_INDEXED_POSITIVITY == 2u &&
               LV_CIC_BOUNDARY_NESTED_POSITIVITY == 4u,
               "CIC capability/boundary flags");
_Static_assert(LV_CIC_CACHE_INVALIDATE_ALL == 0u &&
               LV_CIC_CACHE_INVALIDATE_BY_MODEL_HASH == 1u &&
               LV_CIC_CACHE_INVALIDATE_BY_KEY_DIGEST == 2u &&
               LV_CIC_CACHE_INVALIDATE_BY_CONFIG == 3u,
               "CIC cache invalidation scopes");

/* M3 contract constants (protocol/assembly/slots/handover/lifecycle/retire/
 * unit; API=1; additive to frozen M1/M2 headers). */
_Static_assert(LVMPS_PROTOCOL_SYSTEM_API_VERSION == 1u &&
               LVMPS_ASSEMBLY_API_VERSION == 1u &&
               LVMPS_SLOTS_API_VERSION == 1u &&
               LVMPS_HANDOVER_API_VERSION == 1u &&
               LVMPS_LIFECYCLE_API_VERSION == 1u &&
               LVMPS_RETIRE_API_VERSION == 1u &&
               LVMPS_UNIT_API_VERSION == 1u,
               "M3 service API versions");
_Static_assert(LVMPS_PROTOCOL_DEFINITION_FORMAT_V1 == 1u &&
               LVMPS_PROTOCOL_GROUP_FORMAT_V1 == 1u &&
               LVMPS_PROTOCOL_PLUGIN_API_VERSION == 1u &&
               LVMPS_META_PROTOCOL_PLUGIN_API_VERSION == 1u,
               "M3 protocol formats/plugin ABIs");
_Static_assert(LVMPS_ASSEMBLY_STAGE_COUNT == 9u &&
               LVMPS_UNIT_CONTRACT_VERSION == 1u &&
               LVMPS_UNIT_MAX_LAYER == 64u &&
               LVMPS_UNIT_MAX_UNITS == 256u,
               "M3 assembly/unit bounds");
_Static_assert(LV_PROTOCOL_COMPAT_SAME == 1 &&
               LV_PROTOCOL_COMPAT_CAPABILITY_ADDED == 2 &&
               LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE == 4 &&
               LV_PROTOCOL_COMPAT_SEMANTICS_CHANGED == 7 &&
               LV_PROTOCOL_COMPAT_UNDECIDABLE == 8,
               "M3 protocol compatibility states");
_Static_assert(LV_SLOT_STATE_EMPTY == 1 && LV_SLOT_STATE_BOUND == 2 &&
               LV_SLOT_STATE_DRAINING == 3 && LV_SLOT_STATE_DRAINED == 4 &&
               LV_SLOT_STATE_UNBOUND == 5,
               "M3 slot states");
_Static_assert(LV_HANDOVER_PHASE_INIT == 1 &&
               LV_HANDOVER_PHASE_DRAINING == 2 &&
               LV_HANDOVER_PHASE_DRAINED == 3 &&
               LV_HANDOVER_PHASE_FENCED == 4 &&
               LV_HANDOVER_PHASE_COMMITTED == 5 &&
               LV_HANDOVER_PHASE_RETIRED == 6 &&
               LV_HANDOVER_PHASE_ABORTED == 7 &&
               LV_HANDOVER_PHASE_ISOLATED == 8,
               "M3 handover phases");
_Static_assert(LV_UNIT_FACE_PUBLIC == 1 && LV_UNIT_FACE_PRIVATE == 2 &&
               LV_UNIT_FACE_DOMAIN == 1 && LV_UNIT_FACE_ORCHESTRATION == 2 &&
               LV_UNIT_FACE_CONTROL == 3 &&
               LV_UNIT_ENTRY_ATOMIC == 1 && LV_UNIT_ENTRY_ROOT == 2 &&
               LV_UNIT_ENTRY_AUX == 3 &&
               LV_UNIT_EDGE_ORCHESTRATES == 1 &&
               LV_UNIT_EDGE_REFERENCES == 2,
               "M3.2 unit faces/entries/edges");
_Static_assert(LV_UNIT_ANALYSIS_FLAG_LAYER_STRUCTURAL_ONLY == 2u &&
               LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED == 1u &&
               LV_UNIT_ANALYSIS_FLAG_FACE_BEHAVIOR_NOT_PROVEN == 4u,
               "M3.2 unit analysis flags");

/* M4 contract constants (auth/mode/binding; API=1; additive to M1/M2). */
_Static_assert(LVMPS_BINDING_API_VERSION == 1u &&
               LVMPS_BINDING_FORMAT_V1 == 1u &&
               LVMPS_BINDING_CODEC_VERSION == 1u &&
               LVMPS_BINDING_RECORD_VERSION_V1 == 1u &&
               LVMPS_BINDING_MAX_BYTES == 8192u &&
               LVMPS_TYPE_BINDING_FORMAT_V1 == 1u,
               "M4 binding format/bounds");
_Static_assert(LVMPS_KERNEL_AUTH_API_VERSION == 1u &&
               LVMPS_KERNEL_AUTH_MODEL_API_VERSION == 1u &&
               LVMPS_AUTH_API_VERSION == 1u &&
               LVMPS_AUTH_M4_API_VERSION == 1u &&
               LVMPS_MODE_API_VERSION == 1u,
               "M4 auth/mode API versions");
_Static_assert(LV_BINDING_KIND_AUTH_BINDING == 1 &&
               LV_BINDING_KIND_DISPOSAL_BINDING == 2 &&
               LV_BINDING_KIND_MODE_GRANT == 3 &&
               LV_BINDING_KIND_TYPE_BINDING == 4,
               "M4 binding kinds");
_Static_assert(LV_AUTH_M4_CAP_CROSS_OBJECT == 1u &&
               LV_AUTH_M4_CAP_MODE_GRANT == 2u &&
               LV_MODE_CROSS_RESTRICTED_TO_UNRESTRICTED == 2 &&
               LV_MODE_CROSS_UNRESTRICTED_TO_RESTRICTED == 3 &&
               LV_MODE_CROSS_CAPABILITY_TRANSFER == 4,
               "M4 auth caps/mode cross-check kinds");
_Static_assert(LV_MODE_SCOPE_FLAG_CELL_ONLY == 1u &&
               LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE == 2u &&
               LV_MODE_SCOPE_FLAG_NO_DELEGATION == 4u &&
               LV_MODE_SUBJECT_REL_SELF == 1u &&
               LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR == 2u &&
               LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR == 4u,
               "M4 mode grant scope/subject relation flags");

/* M6b contract constants (store/recovery/artifact + git/image append; API=1). */
_Static_assert(LVMPS_STORE_API_VERSION == 1u &&
               LVMPS_RECOVERY_API_VERSION == 1u &&
               LVMPS_ARTIFACT_API_VERSION == 1u,
               "M6b service API versions");
_Static_assert(LVMPS_BINDING_STORE_FORMAT_V1 == 1u &&
               LVMPS_BINDING_STORE_MAGIC_LEN == 8u &&
               LVMPS_BINDING_STORE_HEADER_BYTES == 64u &&
               LVMPS_BINDING_STORE_MAX_BYTES == (1024u * 1024u),
               "M6b binding store envelope");
_Static_assert(LVMPS_RELEASE_MANIFEST_FORMAT_V1 == 1u &&
               LVMPS_RELEASE_MANIFEST_SCHEMA_V1 == 1u &&
               LVMPS_RELEASE_MANIFEST_MAGIC_LEN == 8u &&
               LVMPS_RELEASE_MANIFEST_HEADER_BYTES == 64u &&
               LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS == 256u &&
               LVMPS_SIGNATURE_REF_FORMAT_V1 == 1u,
               "M6b release manifest/signature-ref formats");
_Static_assert(LV_ARTIFACT_ZONE_DEV_LOCAL == 1 &&
               LV_ARTIFACT_ZONE_RELEASE == 2 &&
               LV_RECOVERY_MODE_CRASH_REBUILD == 1 &&
               LV_RECOVERY_MODE_NORMAL_MIGRATION == 2,
               "M6b artifact zones/recovery modes");

/* M5 contract constants (dependency views/deps/revocation + plugin
 * dependencies; API=1; additive to frozen M1-M4/M6b headers). */
_Static_assert(LVMPS_DEPS_API_VERSION == 1u &&
               LVMPS_REVOCATION_API_VERSION == 1u &&
               LVMPS_DEPENDENCY_PLUGIN_API_VERSION == 1u,
               "M5 dependency/revocation API versions");
_Static_assert(LVMPS_VIEW_MAX_CYCLE == 16u &&
               LVMPS_DEPS_DEFAULT_MAX_EDGES == 512u &&
               LVMPS_DEPS_DEFAULT_MAX_PROVIDERS == 256u &&
               LVMPS_DEPS_DEFAULT_MAX_CELLS == 256u,
               "M5 dependency view/deps bounds");
_Static_assert(LVMPS_REVOCATION_MAX_ITEMS == 1024u &&
               LVMPS_REVOCATION_MAX_CYCLE == 16u &&
               LVMPS_REVOCATION_MAX_REVOCATIONS == 32u &&
               LVMPS_REVOCATION_MAX_RETRIES == 8u &&
               LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS == 256u &&
               LVMPS_REVOCATION_STATE_FORMAT_V1 == 1u &&
               LVMPS_REVOCATION_STATE_CODEC_V1 == 1u,
               "M5 revocation bounds/state formats");
_Static_assert(LV_REVOCATION_CAT_UNDONE == 1 &&
               LV_REVOCATION_CAT_SKIPPED == 2 &&
               LV_REVOCATION_CAT_REFUSED == 3 &&
               LV_REVOCATION_CAT_RESIDUAL == 4 &&
               LV_REVOCATION_CAT_COMPENSATED == 5 &&
               LV_REVOCATION_CAT_PENDING == 6,
               "M5 revocation four-column report categories");
_Static_assert(LV_REVOCATION_PHASE_REQUESTED == 1 &&
               LV_REVOCATION_PHASE_FREEZING == 2 &&
               LV_REVOCATION_PHASE_FROZEN == 3 &&
               LV_REVOCATION_PHASE_DISPOSING == 4 &&
               LV_REVOCATION_PHASE_PENDING == 5 &&
               LV_REVOCATION_PHASE_COMPLETED == 6 &&
               LV_REVOCATION_PHASE_FAILED == 7 &&
               LV_REVOCATION_PHASE_REFUSED == 8 &&
               LV_REVOCATION_PHASE_ISOLATED == 9,
               "M5 revocation phases");
_Static_assert(LV_COMPENSATION_STATE_UNKNOWN == 0 &&
               LV_COMPENSATION_STATE_NOT_APPLIED == 1 &&
               LV_COMPENSATION_STATE_APPLIED == 2 &&
               LV_COMPENSATION_STATE_COMPENSATED == 3 &&
               LV_COMPENSATION_STATE_PARTIAL == 4 &&
               LV_COMPENSATION_STATE_PENDING == 5 &&
               LV_COMPENSATION_OUTCOME_PENDING == 3 &&
               LV_COMPENSATION_OUTCOME_UNKNOWN == 5 &&
               LV_COMPENSATION_CAP_CROSS_DOMAIN == 8u &&
               LV_COMPENSATION_CAP_EXTERNAL == 16u,
               "M5 compensation states/outcomes/caps");

/* M6a contract constants (effect/outbox/disposal + fault/plugin disposal
 * append; API=1; M0 fault minimal API/layout stays frozen). */
_Static_assert(LVMPS_EFFECT_API_VERSION == 1u &&
               LVMPS_OUTBOX_API_VERSION == 1u &&
               LVMPS_DISPOSAL_HOST_API_VERSION == 1u &&
               LVMPS_FAULTS_API_VERSION == 1u &&
               LVMPS_DISPOSAL_API_VERSION == 1u &&
               LVMPS_DISPOSAL_EXT_API_VERSION == 1u &&
               LVMPS_OUTBOX_ADAPTER_API_VERSION == 1u,
               "M6a effect/outbox/disposal/fault API versions");
_Static_assert(LVMPS_EFFECT_MAX_DEPS == 64u &&
               LVMPS_OUTBOX_MAX_RECORDS == 4096u &&
               LVMPS_OUTBOX_MAX_ADAPTERS == 64u &&
               LVMPS_FAULT_RECORD_VERSION_M6A == 2u &&
               LVMPS_FAULT_EVIDENCE_MAX == 256u &&
               LVMPS_FAULT_SOURCE_MAX == 128u,
               "M6a bounds/fault record version");
_Static_assert(LV_EFFECT_IN_BOUND == 1 && LV_EFFECT_OUT_OF_BOUND == 2 &&
               LV_EFFECT_DISPOSAL_INVERSE == 1 &&
               LV_EFFECT_DISPOSAL_COMPENSATION == 2 &&
               LV_EFFECT_DOMAIN_OPEN == 1 && LV_EFFECT_DOMAIN_CLOSING == 2 &&
               LV_EFFECT_DOMAIN_CLOSED == 3 && LV_EFFECT_DOMAIN_ISOLATED == 4,
               "M6a effect boundary/disposal/domain states");
_Static_assert(LV_OUTBOX_INTENT == 1 && LV_OUTBOX_ARMED == 2 &&
               LV_OUTBOX_SENT == 3 && LV_OUTBOX_CONFIRMED == 4 &&
               LV_OUTBOX_UNKNOWN == 5 && LV_OUTBOX_PENDING == 6 &&
               LV_OUTBOX_RESOLVED == 7 && LV_OUTBOX_NOT_SENT == 8 &&
               LV_OUTBOX_WITHDRAWN == 9,
               "M6a outbox nine states");
_Static_assert(LV_FAULT_PHASE_BLOCKED == 1 && LV_FAULT_PHASE_EFFECTIVE == 2 &&
               LV_FAULT_PHASE_UNKNOWN == 3 && LV_FAULT_PHASE_BYPASS == 4 &&
               LV_FAULT_ACTION_BLOCK == 1 && LV_FAULT_ACTION_TERMINATE == 2 &&
               LV_FAULT_ACTION_ISOLATE == 3 && LV_FAULT_ACTION_REPORT == 4 &&
               LV_FAULT_ACTION_RECOVER == 5 && LV_FAULT_ACTION_REBUILD == 6 &&
               LV_FAULT_ACTION_PENDING == 7 && LV_FAULT_ACTION_HANDOVER == 8 &&
               LV_FAULT_ACTION_FAIL_CLOSED == 9,
               "M6a fault phases/default actions");
_Static_assert(LV_OUTBOX_ADAPTER_CAP_SEND == 1u &&
               LV_OUTBOX_ADAPTER_CAP_QUERY == 2u &&
               LV_OUTBOX_ADAPTER_CAP_COMPENSATE == 4u &&
               LV_OUTBOX_SEND_NOT_CONNECTED == 1 &&
               LV_OUTBOX_SEND_UNKNOWN == 5 &&
               LV_OUTBOX_QUERY_INDETERMINATE == 4 &&
               LV_OUTBOX_COMPENSATE_UNKNOWN == 3,
               "M6a outbox adapter/send/query/compensate outcomes");

/* M6c contract constants (M6c: update/process/host/trust; API=1; additive
 * new kernel-only headers; no new fixed point). */
_Static_assert(LVMPS_UPDATE_API_VERSION == 2u &&
               LVMPS_UPDATE_API_VERSION_V1 == 1u &&
               LVMPS_CONTROL_API_VERSION == 1u &&
               LVMPS_HOST_API_VERSION == 1u &&
               LVMPS_TRUST_API_VERSION == 1u,
               "M6c/M10 update=2 (V1=1), control/host/trust API versions");
_Static_assert(LVMPS_UPDATE_RECORD_FORMAT_V1 == 1u &&
               LVMPS_UPDATE_MAX_A2_ITEMS == 64u &&
               LVMPS_UPDATE_MAX_A3_SURFACES == 64u &&
               LVMPS_UPDATE_MAX_COMPAT_MODES == 64u &&
               LVMPS_UPDATE_MAX_CAPABILITIES == 64u &&
               LVMPS_UPDATE_MAX_RETAINED == 8u &&
               LVMPS_UPDATE_MAX_EVIDENCE_ITEMS == 64u &&
               LVMPS_UPDATE_REF_MAX == 256u &&
               LVMPS_UPDATE_TEXT_MAX == 1024u,
               "M6c update record/bounds");
_Static_assert(LVMPS_CONTROL_MAX_INSTANCES == 256u &&
               LVMPS_CONTROL_MAX_TXNS == 32u &&
               LVMPS_CONTROL_MAX_FACES == 256u &&
               LVMPS_CONTROL_MAX_PROOFS == 1024u &&
               LVMPS_CONTROL_MAX_SHM == 256u &&
               LVMPS_CONTROL_MAX_OP_KINDS == 64u &&
               LVMPS_CONTROL_REF_MAX == 256u &&
               LVMPS_CONTROL_TEXT_MAX == 512u,
               "M6c control bounds");
_Static_assert(LVMPS_XPROC_WIRE_VERSION == 1u &&
               LVMPS_XPROC_WIRE_MAGIC_LEN == 8u &&
               LVMPS_XPROC_MAX_PAYLOAD == (1024u * 1024u) &&
               LVMPS_XPROC_MAX_FDS == 4u &&
               LVMPS_XPROC_PATH_MAX == 107u &&
               LVMPS_XPROC_MAX_FRAME_BYTES == (1024u * 1024u + 4096u),
               "M6c xproc wire bounds");
_Static_assert(LVMPS_HOST_MAX_CHILDREN == 128u &&
               LVMPS_HOST_MAX_RESTARTS == 8u &&
               LVMPS_HOST_MAX_ARGS == 64u &&
               LVMPS_HOST_MAX_ENV == 64u &&
               LVMPS_HOST_TOKEN_MAX == 64u &&
               LVMPS_TRUST_ANCHOR_ID_MAX == 128u &&
               LVMPS_TRUST_REF_MAX == 512u &&
               LVMPS_TRUST_TEXT_MAX == 1024u &&
               LVMPS_TRUST_EVIDENCE_MAX == 512u,
               "M6c host/trust bounds");
_Static_assert(LV_UPDATE_IDLE == 0 && LV_UPDATE_STAGED == 1 &&
               LV_UPDATE_CHECKING == 2 && LV_UPDATE_CHECKED == 3 &&
               LV_UPDATE_COMMITTING == 4 && LV_UPDATE_COMMITTED == 5 &&
               LV_UPDATE_REJECTED == 6 && LV_UPDATE_FAILED == 7 &&
               LV_UPDATE_ABORTED == 8 && LV_UPDATE_ROLLED_BACK == 9,
               "M6c update states");
_Static_assert(LV_UPDATE_A2_NONE == 0 && LV_UPDATE_A2_MANIFEST == 1 &&
               LV_UPDATE_A2_TYPE_PROTOCOL == 2 && LV_UPDATE_A2_BUDGET == 3 &&
               LV_UPDATE_A2_BEHAVIOR == 4 && LV_UPDATE_A2_INSTALL == 5 &&
               LV_UPDATE_A2_CUSTOM == 6 &&
               LV_UPDATE_A2_OUTCOME_PASS == 1 &&
               LV_UPDATE_A2_OUTCOME_FAIL == 2 &&
               LV_UPDATE_A2_OUTCOME_UNDECIDABLE == 3 &&
               LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES == 1 &&
               LV_UPDATE_A3_SURFACE_KERNEL_AUTH_RULES == 5,
               "M6c A2 contract classes/outcomes and A3 surfaces");
_Static_assert(LV_PROCESS_ROLE_STAGE0 == 1 && LV_PROCESS_ROLE_CONTROL == 2 &&
               LV_PROCESS_ROLE_WORKER == 3 &&
               LV_PROCESS_ROLE_ISOLATED_WORKER == 4 &&
               LV_PROCESS_STARTING == 1 && LV_PROCESS_RUNNING == 2 &&
               LV_PROCESS_STOPPING == 3 && LV_PROCESS_EXITED == 4 &&
               LV_PROCESS_FAILED == 5 && LV_PROCESS_REFUSED == 6 &&
               LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE == 1u &&
               LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL == 2u &&
               LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART == 4u,
               "M6c process roles/states/spawn flags");
_Static_assert(LV_HOST_INIT == 0 && LV_HOST_BOOTSTRAPPING == 1 &&
               LV_HOST_RUNNING == 2 && LV_HOST_RESTARTING == 3 &&
               LV_HOST_STOPPING == 4 && LV_HOST_STOPPED == 5 &&
               LV_HOST_FAILED == 6 &&
               LV_CONTROL_PHASE_HANDOVER_PREPARED == 1 &&
               LV_CONTROL_PHASE_HANDOVER_RELEASED == 5 &&
               LV_CONTROL_PHASE_REBUILD_FENCED == 7 &&
               LV_CONTROL_PHASE_REBUILD_FINISHED == 11 &&
               LV_CONTROL_TXN_HANDOVER == 1 && LV_CONTROL_TXN_REBUILD == 2,
               "M6c host/control states");
_Static_assert(LV_TRUST_ANCHOR_OPERATOR_POLICY == 1 &&
               LV_TRUST_ANCHOR_KEY == 2 &&
               LV_TRUST_ANCHOR_IMAGE_SOURCE == 3 &&
               LV_TRUST_CLASS_TRUSTED_HOST == 1 &&
               LV_TRUST_CLASS_UNTRUSTED == 2 &&
               LV_ISOLATION_SAME_PROCESS == 1 &&
               LV_ISOLATION_MANAGED_PROCESS == 2 &&
               LV_ISOLATION_INDEPENDENT_PROCESS == 3 &&
               LV_ISOLATION_ISOLATED_PROCESS == 4 &&
               LV_ISOLATION_APPLIED_FLAG_VERIFIED == 1u &&
               LV_ISOLATION_APPLIED_FLAG_OS_ATTESTED == 2u,
               "M6c trust anchors/classes/isolation forms");

/* M10 C1-C6 + WP-13 gap constants (53rd header ownership.h; update API=2,
 * type API=3; additive fault/gate/assembly/update/type/initial/auth/unit). */
_Static_assert(LVMPS_OWNERSHIP_API_VERSION == 1u &&
               LVMPS_FAULT_OBSERVER_API_VERSION == 1u &&
               LVMPS_ASSEMBLY_VERIFIER_API_VERSION == 1u &&
               LVMPS_ASSEMBLY_VERIFY_DIM_COUNT == 5u &&
               LVMPS_UPDATE_A1_EXEC_API_VERSION == 1u &&
               LVMPS_KPLUG_MANIFEST_API_VERSION == 1u,
               "M10 ownership/observer/verifier/A1/manifest API versions");
_Static_assert(LV_FAULT_FLAG_MINIMAL_PROJECTION == 8u &&
               LV_OWNERSHIP_OWNER_NONE == 0 && LV_OWNERSHIP_OWNER_CELL == 1 &&
               LV_OWNERSHIP_OWNER_LOGICAL == 2 && LV_OWNERSHIP_OWNER_POOL == 3 &&
               LV_OWNERSHIP_STATE_NONE == 0 && LV_OWNERSHIP_STATE_HELD == 1 &&
               LV_OWNERSHIP_STATE_TRANSFER_PENDING == 2 &&
               LV_OWNERSHIP_STATE_ENDING == 3 && LV_OWNERSHIP_STATE_ENDED == 4 &&
               LV_OWNERSHIP_STATE_ISOLATED == 5,
               "M10 minimal-projection flag and ownership owner/state enums");
_Static_assert(LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT == 1 &&
               LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT == 2 &&
               LV_OWNERSHIP_OBLIGATION_OUTBOX == 3 &&
               LV_OWNERSHIP_OBLIGATION_INFLIGHT_OP == 4 &&
               LV_OWNERSHIP_OBLIGATION_CHILD_TASK == 5 &&
               LV_OWNERSHIP_OBLIGATION_OTHER == 6 &&
               LV_OWNERSHIP_OBLIGATION_OPEN == 1 &&
               LV_OWNERSHIP_OBLIGATION_SETTLED == 2 &&
               LV_OWNERSHIP_OBLIGATION_HANDED_OVER == 3 &&
               LV_OWNERSHIP_OBLIGATION_ISOLATED == 4,
               "M10 ownership obligation kinds/states");
_Static_assert(LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER == 1 &&
               LV_OWNERSHIP_TRANSFER_CONFIRMED == 2 &&
               LV_OWNERSHIP_TRANSFER_CANCELED == 3 &&
               LV_OWNERSHIP_TRANSFER_EXPIRED == 4 &&
               LV_OWNERSHIP_TRANSFER_ISOLATED == 5 &&
               LV_OWNERSHIP_END_RELEASE == 1 &&
               LV_OWNERSHIP_END_TRANSFER == 2 &&
               LV_OWNERSHIP_END_POOL == 3 &&
               LV_OWNERSHIP_RESOLUTION_SETTLE == 1 &&
               LV_OWNERSHIP_RESOLUTION_HANDOVER == 2,
               "M10 ownership transfer/END/resolution enums");
_Static_assert(LV_UPDATE_A1_EXEC_NOT_STARTED == 1 && LV_UPDATE_A1_EXEC_RUNNING == 2 &&
               LV_UPDATE_A1_EXEC_PASSED == 3 && LV_UPDATE_A1_EXEC_FAILED == 4 &&
               LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED == 5 &&
               LV_UPDATE_A1_EXEC_REFUSED == 6 && LV_UPDATE_A1_EXEC_UNKNOWN == 7 &&
               LV_UPDATE_A1_EXEC_STOPPED == 8,
               "M10 A1 execution states");
_Static_assert(LV_ASSEMBLY_VERIFY_TYPE == 1 && LV_ASSEMBLY_VERIFY_AUTH == 2 &&
               LV_ASSEMBLY_VERIFY_DISPOSAL == 3 && LV_ASSEMBLY_VERIFY_MODE == 4 &&
               LV_ASSEMBLY_VERIFY_CONSTRAINT == 5 &&
               LV_ASSEMBLY_VERIFY_READY == 1 && LV_ASSEMBLY_VERIFY_ABSENT == 2 &&
               LV_ASSEMBLY_VERIFY_MISMATCH == 3 && LV_ASSEMBLY_VERIFY_CORRUPT == 4 &&
               LV_ASSEMBLY_VERIFY_UNAVAILABLE == 5 &&
               LV_ASSEMBLY_VERIFY_UNDECIDABLE == 6 &&
               LV_ASSEMBLY_VERIFY_NOT_APPLICABLE == 7,
               "M10 assembly verify dimensions/statuses");
_Static_assert(LV_KPLUG_CLASS_INITIAL_ROOT == 1 && LV_KPLUG_CLASS_BOOT_UPDATE == 2 &&
               LV_KPLUG_CLASS_KERNEL_PLUGIN == 3 && LV_KPLUG_CLASS_OPTIONAL_VERIFY == 4 &&
               LV_KPLUG_MANIFEST_FLAG_REQUIRED == 1u &&
               LV_KPLUG_MANIFEST_FLAG_AVAILABLE == 2u &&
               LV_KPLUG_MANIFEST_FLAG_OPTIONAL == 4u &&
               LV_KPLUG_MANIFEST_FLAG_MERGED_SO == 8u &&
               LV_KPLUG_LOADED_FLAG_UNLISTED == 1u &&
               LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH == 2u &&
               LV_KPLUG_LOADED_FLAG_ID_MISMATCH == 4u &&
               LV_KPLUG_LOADED_FLAG_DUPLICATE == 8u,
               "M10 kplug manifest classes/flags/loaded flags");
_Static_assert(LV_TYPE_SNAPSHOT_DIFF_EQUAL == 0 &&
               LV_TYPE_SNAPSHOT_DIFF_CONTENT == 1 &&
               LV_TYPE_SNAPSHOT_DIFF_LENGTH == 2,
               "M10 type snapshot diff kinds");
_Static_assert(LVMPS_AUTH_MAX_PARENT_DEPTH == 16u &&
               LVMPS_UNIT_CYCLE_CHAIN_MAX == 64u,
               "M10 WP-13 auth parent-depth / unit cycle-chain bounds");

/* ------------------------------------------------------------- harness state */

static unsigned checks_run = 0;
static unsigned checks_failed = 0;

#define CHECK(cond, what)                                                    \
    do {                                                                     \
        checks_run++;                                                        \
        if (!(cond)) {                                                       \
            checks_failed++;                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));         \
        }                                                                    \
    } while (0)

#define CHECK_STR(actual, expected, what)                                    \
    do {                                                                     \
        const char *a_ = (actual);                                           \
        const char *e_ = (expected);                                         \
        checks_run++;                                                        \
        if (a_ == NULL || strcmp(a_, e_) != 0) {                             \
            checks_failed++;                                                 \
            printf("FAIL %s:%d: %s (got '%s', want '%s')\n",                \
                   __FILE__, __LINE__, (what), a_ ? a_ : "(null)", e_);      \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------- tests */

static void test_names(void)
{
    CHECK_STR(lvmps_err_name(LV_OK), "LV_OK", "err name OK");
    CHECK_STR(lvmps_err_name(LV_E_STALE_HANDLE), "E_STALE_HANDLE", "err name stale");
    CHECK_STR(lvmps_err_name(LV_E_OWNER_MISMATCH), "E_OWNER_MISMATCH", "err name owner");
    CHECK_STR(lvmps_err_name(LV_E_CONSTRAINT_CHANGED), "E_CONSTRAINT_CHANGED", "err name 22");
    CHECK_STR(lvmps_err_name(LV_E_DEPTH_EXCEEDED), "E_DEPTH_EXCEEDED", "err name 50");
    CHECK_STR(lvmps_err_name(LV_E_ARENA_FULL), "E_ARENA_FULL", "err name 51");
    CHECK_STR(lvmps_err_name(LV_E_INTERNAL), "E_INTERNAL", "err name 255");
    CHECK_STR(lvmps_err_name((lv_err)999u), "E_UNKNOWN", "unknown err name");

    CHECK_STR(lvmps_tri_name(LV_TRI_LEGAL), "LEGAL", "tri name legal");
    CHECK_STR(lvmps_tri_name(LV_TRI_PROBLEM), "PROBLEM", "tri name problem");
    CHECK_STR(lvmps_tri_name(LV_TRI_UNDECIDABLE), "UNDECIDABLE", "tri name undecidable");
    CHECK_STR(lvmps_tri_name((lv_tri)99), "TRI_UNKNOWN", "unknown tri name");

    CHECK_STR(lvmps_reason_name(LV_REASON_NONE), "NONE", "reason none");
    CHECK_STR(lvmps_reason_name(LV_REASON_VERSION_MISMATCH), "VERSION_MISMATCH", "reason version");
    CHECK_STR(lvmps_reason_name(LV_REASON_BUDGET_EXHAUSTED), "BUDGET_EXHAUSTED", "reason budget");
    CHECK_STR(lvmps_reason_name(LV_REASON_DISPOSAL_UNAVAILABLE), "DISPOSAL_UNAVAILABLE", "reason disposal");
    CHECK_STR(lvmps_reason_name((lv_reason)999), "REASON_UNKNOWN", "unknown reason");
}

static void test_tri_and(void)
{
    static const lv_tri expected[3][3] = {
        { LV_TRI_LEGAL, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE },
        { LV_TRI_PROBLEM, LV_TRI_PROBLEM, LV_TRI_PROBLEM },
        { LV_TRI_UNDECIDABLE, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE }
    };
    unsigned a;
    unsigned b;
    for (a = 0; a < 3u; ++a) {
        for (b = 0; b < 3u; ++b) {
            CHECK(lvmps_tri_and((lv_tri)a, (lv_tri)b) == expected[a][b],
                  "tri_and lattice cell");
        }
    }
    CHECK(lvmps_tri_and((lv_tri)99, LV_TRI_LEGAL) == LV_TRI_UNDECIDABLE,
          "invalid left operand fails closed");
    CHECK(lvmps_tri_and(LV_TRI_LEGAL, (lv_tri)-1) == LV_TRI_UNDECIDABLE,
          "invalid right operand fails closed");
    CHECK(lvmps_tri_and((lv_tri)99, (lv_tri)99) == LV_TRI_UNDECIDABLE,
          "both invalid fail closed");
}

static void test_ids(void)
{
    lv_cell_id c = { 1u, 2u, 3u };
    lv_cell_id zero = { 0u, 0u, 0u };
    lv_cell_id bad = { 1u, 0u, 3u };
    lv_op_id o = { 7u, 8u, 9u };
    lv_op_id o_zero = { 0u, 0u, 0u };
    lv_op_id o_bad = { 7u, 0u, 9u };

    CHECK(lvmps_cell_id_valid(c), "valid cell id");
    CHECK(!lvmps_cell_id_valid(zero), "zero cell id invalid");
    CHECK(!lvmps_cell_id_valid(bad), "partial zero cell id invalid");
    CHECK(lvmps_op_id_valid(o), "valid op id");
    CHECK(!lvmps_op_id_valid(o_zero), "zero op id invalid");
    CHECK(!lvmps_op_id_valid(o_bad), "partial zero op id invalid");
}

static void test_hash(void)
{
    CHECK(lvmps_fnv1a64("", 0u) == UINT64_C(0xcbf29ce484222325), "fnv1a empty");
    CHECK(lvmps_fnv1a64("a", 1u) == UINT64_C(0xaf63dc4c8601ec8c), "fnv1a a");
    CHECK(lvmps_fnv1a64("foobar", 6u) == UINT64_C(0x85944171f73967e8), "fnv1a foobar");
    CHECK(lvmps_fnv1a64(NULL, 0u) == UINT64_C(0xcbf29ce484222325), "fnv1a null empty");
    CHECK(lvmps_fnv1a64(NULL, 4u) == 0u, "fnv1a null non-empty");
}

static void test_time(void)
{
    lv_mono_time a = { 100u, 7u };
    lv_mono_time b = { 200u, 7u };
    lv_mono_time c = { 100u, 8u };
    int order = 99;
    bool expired = true;

    CHECK(lvmps_time_compare(a, b, &order) == LV_OK && order == -1, "compare less");
    CHECK(lvmps_time_compare(b, a, &order) == LV_OK && order == 1, "compare greater");
    CHECK(lvmps_time_compare(a, a, &order) == LV_OK && order == 0, "compare equal");
    order = 99;
    CHECK(lvmps_time_compare(a, c, &order) == LV_E_LEASE_EXPIRED && order == 0,
          "compare boot generation mismatch");
    CHECK(lvmps_time_compare(a, b, NULL) == LV_E_INTERNAL, "compare null out");

    CHECK(lvmps_deadline_expired(a, b, &expired) == LV_OK && !expired, "not expired");
    CHECK(lvmps_deadline_expired(a, a, &expired) == LV_OK && expired, "expired at boundary");
    CHECK(lvmps_deadline_expired(b, a, &expired) == LV_OK && expired, "expired after");
    expired = true;
    CHECK(lvmps_deadline_expired(a, c, &expired) == LV_E_LEASE_EXPIRED && !expired,
          "deadline boot generation mismatch");
    CHECK(lvmps_deadline_expired(a, b, NULL) == LV_E_INTERNAL, "deadline null out");
}

static void test_abi_version(void)
{
    lv_versions v;
    lv_runtime_info info;

    CHECK(lvmps_abi_pack(1u, 0u) == LVMPS_ABI_CURRENT, "abi pack");
    CHECK(lvmps_abi_pack(1u, 2u) == ((1u << 16) | 2u), "abi pack minor");
    CHECK(lvmps_abi_compatible(lvmps_abi_pack(1u, 0u), lvmps_abi_pack(1u, 0u)),
          "same abi compatible");
    CHECK(lvmps_abi_compatible(lvmps_abi_pack(1u, 2u), lvmps_abi_pack(1u, 0u)),
          "higher minor provider compatible");
    CHECK(!lvmps_abi_compatible(lvmps_abi_pack(1u, 0u), lvmps_abi_pack(1u, 2u)),
          "lower minor provider incompatible");
    CHECK(!lvmps_abi_compatible(lvmps_abi_pack(2u, 0u), lvmps_abi_pack(1u, 0u)),
          "major mismatch incompatible");
    CHECK(!lvmps_abi_compatible(0u, 0u), "zero major incompatible");
    CHECK(!lvmps_abi_compatible(lvmps_abi_pack(1u, 0u), 0u),
          "zero required incompatible");

    memset(&v, 0x5A, sizeof(v));
    lvmps_versions(&v);
    CHECK(v.abi_major == LVMPS_ABI_MAJOR && v.abi_minor == LVMPS_ABI_MINOR &&
          v.abi_patch == LVMPS_ABI_PATCH, "versions abi");
    CHECK(v.image_format == LVMPS_IMAGE_FORMAT_VERSION, "versions image format");
    CHECK(v.codec_version == LVMPS_CODEC_VERSION, "versions codec");
    CHECK(v.type_schema_version == LVMPS_TYPE_SCHEMA_VERSION, "versions schema");

    memset(&info, 0x5A, sizeof(info));
    lvmps_runtime_info(&info);
    CHECK(info.versions.abi_major == LVMPS_ABI_MAJOR, "runtime info abi");
    CHECK(info.control_api_version == LVMPS_CONTROL_API_VERSION, "runtime info control api");
    CHECK(info.interface_hash != 0u && info.interface_hash == lvmps_interface_hash(),
          "runtime info interface hash");
#if defined(LVMPS_BUILD_RELEASE)
    CHECK(info.build_flags == LV_BUILD_FLAG_NONE, "release build flags");
#else
    CHECK(info.build_flags == (LV_BUILD_FLAG_DEV | LV_BUILD_FLAG_UNSIGNED),
          "dev build is explicitly unsigned");
#endif
}

static void test_diag(void)
{
    lv_diag d;
    d.status = LV_E_OUT_OF_SCOPE;
    d.reason = LV_REASON_MODE_VIOLATION;
    d.budget_kind = LV_BUDGET_STEPS;
    d.flags = LV_DIAG_FLAG_FAULT_UNRECORDED;
    d.component_version = 3u;
    d.line = 42u;
    d.component = "test";
    d.detail = "detail";
    d.location = "file.c";
    lvmps_diag_clear(&d);
    CHECK(d.status == LV_OK, "diag clear status");
    CHECK(d.reason == LV_REASON_NONE, "diag clear reason");
    CHECK(d.budget_kind == LV_BUDGET_NONE, "diag clear budget");
    CHECK(d.flags == 0u, "diag clear flags");
    CHECK(d.component_version == 0u && d.line == 0u, "diag clear numbers");
    CHECK(d.component == NULL && d.detail == NULL && d.location == NULL,
          "diag clear pointers");
    lvmps_diag_clear(NULL); /* must be a safe no-op */
}

/* Test-only capability stub: used solely to exercise mechanism-table bit
 * checking, never as a mechanism implementation. */
static lv_err probe_arena_alloc(lv_arena *arena, size_t size, size_t align,
                                void **out)
{
    (void)arena;
    (void)size;
    (void)align;
    (void)out;
    return LV_E_INTERNAL;
}

static void test_mechanism_has(void)
{
    lv_mechanism_table table;
    memset(&table, 0, sizeof(table));

    CHECK(!lvmps_mechanism_has(NULL, 0u), "mechanism null table");
    table.api_version = LVMPS_MECHANISM_API_VERSION;
    table.struct_size = (uint32_t)sizeof(table);
    CHECK(lvmps_mechanism_has(&table, 0u), "mechanism empty capabilities");
    CHECK(!lvmps_mechanism_has(&table, LV_MECH_ARENA_ALLOC),
          "mechanism capability not advertised");
    table.capability_mask = LV_MECH_ARENA_ALLOC;
    CHECK(!lvmps_mechanism_has(&table, LV_MECH_ARENA_ALLOC),
          "mechanism advertised but pointer null");
    table.arena_alloc = probe_arena_alloc;
    CHECK(lvmps_mechanism_has(&table, LV_MECH_ARENA_ALLOC),
          "mechanism capability available");
    table.api_version = 2u;
    CHECK(!lvmps_mechanism_has(&table, LV_MECH_ARENA_ALLOC),
          "mechanism api mismatch rejected");
    table.api_version = LVMPS_MECHANISM_API_VERSION;
    table.struct_size = 4u;
    CHECK(!lvmps_mechanism_has(&table, LV_MECH_ARENA_ALLOC),
          "mechanism short struct rejected");
    table.struct_size = (uint32_t)sizeof(table);
    CHECK(!lvmps_mechanism_has(&table, LV_MECH_CLOCK_MONO),
          "mechanism missing required capability");
}

static void test_m1_symbol_names(void)
{
    CHECK_STR(LVMPS_TYPE_SYSTEM_OPS_SYMBOL, "lvmps_type_system_ops_v1",
              "type system ops symbol");
    CHECK_STR(LVMPS_CONSTRAINT_OPS_SYMBOL, "lvmps_constraint_ops_v1",
              "constraint ops symbol");
    CHECK_STR(LVMPS_KERNEL_AUTH_OPS_SYMBOL, "lvmps_kernel_auth_ops_v1",
              "kernel auth ops symbol");
    CHECK_STR(LVMPS_META_LOADER_OPS_SYMBOL, "lvmps_meta_loader_ops_v1",
              "meta loader ops symbol");
    CHECK_STR(LVMPS_DECIDER_CIC_SYMBOL, "lvmps_decider_cic_v1",
              "decider cic symbol");
    CHECK_STR(LVMPS_BASE_CHECKERS_OPS_SYMBOL, "lvmps_base_checkers_ops_v1",
              "base checkers ops symbol");
    CHECK_STR(LVMPS_BASE_TYPES_OPS_SYMBOL, "lvmps_base_types_ops_v1",
              "base types ops symbol");
    CHECK_STR(LVMPS_BASE_TYPE_MEMORY_NAME, "base.memory", "base.memory name");
    CHECK_STR(LVMPS_BASE_TYPE_OWNERSHIP_NAME, "base.ownership",
              "base.ownership name");
}

static void test_m2_contract_strings(void)
{
    CHECK_STR(LVMPS_TYPE_SNAPSHOT_MAGIC, "LVMPS-TS", "snapshot magic");
    CHECK_STR(LVMPS_DECIDER_CIC_OPS_SYMBOL, "lvmps_decider_cic_ops_v1",
              "decider cic ops symbol");
    CHECK_STR(LVMPS_DETAIL_SNAPSHOT_MAGIC, "snapshot.magic", "snapshot magic token");
    CHECK_STR(LVMPS_DETAIL_SNAPSHOT_HASH, "snapshot.hash", "snapshot hash token");
    CHECK_STR(LVMPS_DETAIL_SNAPSHOT_CONFLICT, "snapshot.conflict",
              "snapshot conflict token");
    CHECK_STR(LVMPS_DETAIL_SNAPSHOT_BASE, "snapshot.base", "snapshot base token");
    CHECK_STR(LVMPS_DETAIL_SNAPSHOT_ROOT, "snapshot.root", "snapshot root token");
    CHECK_STR(LVMPS_DETAIL_VIEW_STALE, "view.stale", "view stale token");
    CHECK_STR(LVMPS_DETAIL_VIEW_INVALID, "view.invalid", "view invalid token");
    CHECK_STR(LVMPS_DETAIL_PIN_MISMATCH, "pin.mismatch", "pin mismatch token");
    CHECK_STR(LVMPS_CIC_DETAIL_FIX_WELLFOUNDED, "cic.fix_wellfounded",
              "cic fix boundary token");
    CHECK_STR(LVMPS_CIC_DETAIL_INDEXED_POSITIVITY, "cic.indexed_positivity",
              "cic indexed boundary token");
    CHECK_STR(LVMPS_CIC_DETAIL_NESTED_POSITIVITY, "cic.nested_positivity",
              "cic nested boundary token");
    CHECK(sizeof(lv_type_pin) == 40u, "type pin layout");
    CHECK(sizeof(lv_check_view_filter) == 40u, "check view filter layout");
}

static void test_m3m4m6b_contract_strings(void)
{
    /* M3 protocol/assembly/slots/handover/lifecycle/retire/unit symbols. */
    CHECK_STR(LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL, "lvmps_protocol_system_ops_v1",
              "protocol system ops symbol");
    CHECK_STR(LVMPS_ASSEMBLY_OPS_SYMBOL, "lvmps_assembly_ops_v1",
              "assembly ops symbol");
    CHECK_STR(LVMPS_SLOTS_OPS_SYMBOL, "lvmps_slots_ops_v1", "slots ops symbol");
    CHECK_STR(LVMPS_HANDOVER_OPS_SYMBOL, "lvmps_handover_ops_v1",
              "handover ops symbol");
    CHECK_STR(LVMPS_LIFECYCLE_OPS_SYMBOL, "lvmps_lifecycle_ops_v1",
              "lifecycle ops symbol");
    CHECK_STR(LVMPS_RETIRE_GUARD_OPS_SYMBOL, "lvmps_retire_guard_ops_v1",
              "retire guard ops symbol");
    CHECK_STR(LVMPS_TYPE_SYSTEM_RETIRE_OPS_SYMBOL,
              "lvmps_type_system_retire_ops_v1",
              "type system retire optional symbol");
    CHECK_STR(LVMPS_META_LOADER_EXT_OPS_SYMBOL,
              "lvmps_meta_loader_ext_ops_v1",
              "meta loader ext optional symbol");
    CHECK_STR(LVMPS_UNIT_OPS_SYMBOL, "lvmps_unit_ops_v1", "unit ops symbol");
    CHECK_STR(LVMPS_PROTOCOL_PLUGIN_SYMBOL, "lvmps_protocol_v1",
              "protocol plugin symbol");
    CHECK_STR(LVMPS_META_PROTOCOL_PLUGIN_SYMBOL, "lvmps_meta_protocol_v1",
              "meta protocol plugin symbol");
    CHECK_STR(LVMPS_PROTOCOL_CONTENT_MAGIC, "LVMPS-PD", "protocol content magic");
    CHECK_STR(LVMPS_PROTOCOL_GROUP_MAGIC, "LVMPS-MG", "protocol group magic");
    CHECK_STR(LVMPS_UNIT_CONTENT_MAGIC, "LVMPS-UN", "unit content magic");
    CHECK_STR(LVMPS_DETAIL_PROTOCOL_ARGS, "protocol.args", "protocol args token");
    CHECK_STR(LVMPS_DETAIL_ASSEMBLY_ARGS, "assembly.args", "assembly args token");
    CHECK_STR(LVMPS_DETAIL_SLOT_ARGS, "slot.args", "slot args token");
    CHECK_STR(LVMPS_DETAIL_HANDOVER_ARGS, "handover.args", "handover args token");
    CHECK_STR(LVMPS_DETAIL_LIFECYCLE_ARGS, "lifecycle.args",
              "lifecycle args token");
    CHECK_STR(LVMPS_DETAIL_RETIRE_ARGS, "retire.args", "retire args token");
    CHECK_STR(LVMPS_DETAIL_UNIT_ARGS, "unit.args", "unit args token");

    /* M4 auth/mode/binding symbols and tokens. */
    CHECK_STR(LVMPS_KERNEL_AUTH_MODEL_OPS_SYMBOL,
              "lvmps_kernel_auth_model_ops_v1", "kernel auth model ops symbol");
    CHECK_STR(LVMPS_AUTH_M4_SYMBOL, "lvmps_auth_m4_v1", "auth M4 optional symbol");
    CHECK_STR(LVMPS_MODE_OPS_SYMBOL, "lvmps_mode_ops_v1", "mode ops symbol");
    CHECK_STR(LVMPS_BINDING_DETAIL_ABSENT, "binding.absent",
              "binding absent token");
    CHECK_STR(LVMPS_BINDING_DETAIL_DEFAULT, "binding.default",
              "binding default token");
    CHECK_STR(LVMPS_MODE_DETAIL_RESTRICTED_NOT_GRANTED,
              "mode.restricted_not_granted", "mode restricted token");
    CHECK_STR(LVMPS_MODE_DETAIL_PLUGIN_DECLARES, "mode.plugin_declares",
              "mode plugin-declares token");
    CHECK(LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH == UINT64_C(0xf04b5d7ad3765230),
          "kernel auth provider id hash");

    /* M6b store/recovery/artifact/git/image symbols, magics and tokens. */
    CHECK_STR(LVMPS_STORE_OPS_SYMBOL, "lvmps_store_ops_v1", "store ops symbol");
    CHECK_STR(LVMPS_RECOVERY_OPS_SYMBOL, "lvmps_recovery_ops_v1",
              "recovery ops symbol");
    CHECK_STR(LVMPS_ARTIFACT_OPS_SYMBOL, "lvmps_artifact_ops_v1",
              "artifact ops symbol");
    CHECK_STR(LVMPS_BINDING_STORE_MAGIC, "LVMPS-BR", "binding store magic");
    CHECK_STR(LVMPS_RELEASE_MANIFEST_MAGIC, "LVMPS-RM", "release manifest magic");
    CHECK_STR(LVMPS_GIT_CONTINUES_FROM_KEY, "Continues-From",
              "git continues-from key");
    CHECK_STR(LVMPS_STORE_DETAIL_DURABILITY, "store.durability_insufficient",
              "store durability token");
    CHECK_STR(LVMPS_RECOVERY_DETAIL_AUTH_BINDING, "recovery.auth_binding",
              "recovery auth binding token");
    CHECK_STR(LVMPS_ARTIFACT_DETAIL_RELEASE_MANIFEST_REF, "release.manifest_ref",
              "release manifest ref token");
    CHECK_STR(LVMPS_GIT_DETAIL_NOT_FAST_FORWARD, "git.not_fast_forward",
              "git not-fast-forward token");
}

static void test_m5m6a_contract_strings(void)
{
    /* M5 dependency views/deps/revocation + plugin dependencies. */
    CHECK_STR(LVMPS_DEPS_OPS_SYMBOL, "lvmps_deps_ops_v1", "deps ops symbol");
    CHECK_STR(LVMPS_REVOCATION_OPS_SYMBOL, "lvmps_revocation_ops_v1",
              "revocation ops symbol");
    CHECK_STR(LVMPS_DEPENDENCY_PLUGIN_SYMBOL, "lvmps_dependencies_v1",
              "dependency plugin symbol");
    CHECK_STR(LVMPS_REVOCATION_STATE_MAGIC, "LVMPS-RV",
              "revocation state magic");
    CHECK_STR(LVMPS_REVOCATION_DETAIL_ARGS, "revocation.args",
              "revocation args token");
    CHECK_STR(LVMPS_REVOCATION_DETAIL_CONFIG, "revocation.config",
              "revocation config token");
    CHECK_STR(LVMPS_REVOCATION_DETAIL_FREEZE, "revocation.freeze",
              "revocation freeze token");
    CHECK_STR(LVMPS_REVOCATION_DETAIL_ISOLATE, "revocation.isolate",
              "revocation isolate token");

    /* M6a effect/outbox/disposal/fault symbols, tokens and outbox adapters. */
    CHECK_STR(LVMPS_EFFECT_OPS_SYMBOL, "lvmps_effect_ops_v1",
              "effect ops symbol");
    CHECK_STR(LVMPS_OUTBOX_OPS_SYMBOL, "lvmps_outbox_ops_v1",
              "outbox ops symbol");
    CHECK_STR(LVMPS_DISPOSAL_HOST_OPS_SYMBOL, "lvmps_disposal_host_ops_v1",
              "disposal host ops symbol");
    CHECK_STR(LVMPS_FAULTS_OPS_SYMBOL, "lvmps_faults_ops_v1",
              "faults ops symbol");
    CHECK_STR(LVMPS_DISPOSAL_EXT_SYMBOL, "lvmps_disposal_ext_v1",
              "disposal ext symbol");
    CHECK_STR(LVMPS_OUTBOX_ADAPTER_SYMBOL, "lvmps_outbox_adapter_v1",
              "outbox adapter symbol");
    CHECK_STR(LVMPS_EFFECT_DETAIL_ARGS, "effect.args", "effect args token");
    CHECK_STR(LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, "effect.boundary_mismatch",
              "effect boundary mismatch token");
    CHECK_STR(LVMPS_OUTBOX_DETAIL_ARGS, "outbox.args", "outbox args token");
    CHECK_STR(LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.not_persisted",
              "outbox not-persisted token");
    CHECK_STR(LVMPS_FAULT_DETAIL_REPORT_UNRECORDED, "fault.report_unrecorded",
              "fault report-unrecorded token");
    CHECK_STR(LVMPS_DISPOSAL_HOST_DETAIL_FAULT_UNKNOWN, "disposal.fault_unknown",
              "disposal fault-unknown token");
}

static void test_m6c_contract_strings(void)
{
    CHECK_STR(LVMPS_UPDATE_OPS_SYMBOL, "lvmps_boot_update_ops_v1",
              "boot_update ops symbol");
    CHECK_STR(LVMPS_CONTROL_OPS_SYMBOL, "lvmps_control_ops_v1",
              "control ops symbol");
    CHECK_STR(LVMPS_XPROC_WIRE_MAGIC, "LVMPS-XF", "xproc wire magic");
    CHECK_STR(LVMPS_UPDATE_DETAIL_ARGS, "update.args", "update args token");
    CHECK_STR(LVMPS_UPDATE_DETAIL_OLD_RULES_MISSING, "update.old_rules_missing",
              "update old-rules token");
    CHECK_STR(LVMPS_PROCESS_DETAIL_ARGS, "process.args", "process args token");
    CHECK_STR(LVMPS_XPROC_DETAIL_WIRE, "xproc.wire", "xproc wire token");
    CHECK_STR(LVMPS_HOST_DETAIL_NOT_READY, "host.not_ready",
              "host not-ready token");
    CHECK_STR(LVMPS_HOST_DETAIL_ISOLATION_REQUIRED, "host.isolation_required",
              "host isolation-required token");
}

static void test_m10_contract_strings(void)
{
    CHECK_STR(LVMPS_OWNERSHIP_OPS_SYMBOL, "lvmps_ownership_ops_v1",
              "ownership ops symbol");
    CHECK_STR(LVMPS_OWNERSHIP_DETAIL_ARGS, "ownership.args",
              "ownership args token");
    CHECK_STR(LVMPS_OWNERSHIP_DETAIL_NOT_OWNER, "ownership.not_owner",
              "ownership not-owner token");
    CHECK_STR(LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER, "ownership.dual_owner",
              "ownership dual-owner token");
    CHECK_STR(LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT, "ownership.unknown_effect",
              "ownership unknown-effect token");
    CHECK_STR(LVMPS_AUTH_DETAIL_PARENT_DEPTH, "auth.parent_depth",
              "auth parent-depth token");
    CHECK_STR(LVMPS_UPDATE_DETAIL_A3_VERSION_ONLY, "update.a3_version_only",
              "update A3 version-only token");
}

int main(void)
{
    test_names();
    test_m1_symbol_names();
    test_m2_contract_strings();
    test_m3m4m6b_contract_strings();
    test_m5m6a_contract_strings();
    test_m6c_contract_strings();
    test_m10_contract_strings();
    test_tri_and();
    test_ids();
    test_hash();
    test_time();
    test_abi_version();
    test_diag();
    test_mechanism_has();

    if (checks_failed != 0u) {
        printf("[contract-check] FAIL: %u of %u checks failed\n",
               checks_failed, checks_run);
        return 1;
    }
    printf("[contract-check] PASS: %u checks (contract helpers only; no mechanism claimed)\n",
           checks_run);
    return 0;
}
