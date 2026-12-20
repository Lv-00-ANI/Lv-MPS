/* lv-MPS v1.11 public contract: unit composition, atomicity, root
 * orchestration, public faces, direct reference edges and reference depth.
 *
 * Layer: kernel (structural analysis service; optional export
 * lvmps_unit_ops_v1 from kplug.meta_loader, the assembly/manifest kernel
 * plugin). Maturity: M3.2 MPS-21 patch (pending lead freeze).
 *
 * MPS-21 (D13 3.2, 3.2.1-3.2.4, Appendix A.4) distinguishes two independent
 * structural questions:
 *
 *  1. Atomicity (what a unit is made of): a unit is an ATOMIC when, within the
 *     chosen combination boundary, it has NO root orchestration and NO direct
 *     orchestrated steps. It may contain loops, vector math, complex
 *     algorithms, or read-only references to other units' public faces and
 *     still remain atomic. A unit that orders steps, branches between steps,
 *     returns cross-step resources or manages child lifecycles is a FLOW: it
 *     has a unique root orchestration and direct orchestrated objects.
 *     Atomicity is ROLE, derived only from root/orchestration structure. It
 *     is NOT derived from reference depth, layer number, version, priority,
 *     realm or process placement.
 *
 *  2. Reference depth (how long the reference chain is): every direct edge
 *     (ORCHESTRATES or REFERENCES) counts as one direct reference. For a
 *     unit u:
 *         layer(u) = 0                                  if u has no direct edges
 *         layer(u) = 1 + max(layer(v) for v in direct targets of u)  otherwise
 *     All reference edges are cross-unit. Leaves have layer 0. A cycle in the
 *     cross-unit reference graph is rejected BEFORE any layer is assigned.
 *     Reference depth/layer is structural only: it is NEVER priority,
 *     scheduling order, version, domain/realm id, security level or a
 *     compatibility verdict. Step order is the separate orchestration
 *     order field on ORCHESTRATES edges (work order), not a reference graph
 *     edge and not a layer. Two units with different layers may behave
 *     identically; changing only a read-only reference changes layer but must
 *     not change atomic role, behavior or priority.
 *
 * D13 A.4 worked example (non-normative; recompute from the rules above):
 *   H     atomic hash unit, no edges            -> layer 0, atomic
 *   Check atomic compare unit, no edges         -> layer 0, atomic
 *   W     atomic write-back unit, no edges      -> layer 0, atomic
 *   L     read-only log unit, no edges          -> layer 0, atomic
 *   P     read-only algorithm parameter unit    -> layer 0, atomic
 *   F     flow: root orchestrates H, Check, W; references L
 *         -> layer 1, non-atomic, unique root
 *   After adding a read-only reference H -> P:
 *   H     layer 1, STILL atomic (no root, no orchestrated steps)
 *   F     layer 2, STILL non-atomic (max reference layer 1 + 1)
 *   The hash atom adding a read-only parameter dependency does not become a
 *   flow, and F remains a flow with the same step order and behavior.
 *   Removing H -> P returns H to layer 0 and F to layer 1 (recomputed from the
 *   new immutable unit version; old versions are retained).
 *
 * Boundaries and invariants enforced here:
 *   - Faces are the only public surface. A face carries a typed operation
 *     name/signature, visibility (PUBLIC/PRIVATE), kind (DOMAIN/ORCHESTRATION/
 *     CONTROL) and a domain behavior-rule id. Direct edges may target only
 *     PUBLIC faces; referencing a PRIVATE face is rejected (unit.private_face),
 *     and CONTROL faces are never reference targets (unit.face_kind).
 *   - Root orchestration is unique: a non-leaf unit has exactly ONE entry
 *     binding of role ROOT, bound to a PUBLIC face of kind ORCHESTRATION, and
 *     at least one ORCHESTRATES step. The ROOT is the only entry that may
 *     decide the unit's lifecycle/generations; AUX entries (CONTROL faces such
 *     as query/cancel) never decide lifecycle and cannot be bound to
 *     orchestration faces; ATOMIC entries exist only for atomic units.
 *   - Leaf/no-root: an atomic unit has no ROOT entry and no ORCHESTRATES
 *     edges; it has exactly one ATOMIC entry bound to a PUBLIC DOMAIN face and
 *     may have additional public faces and AUX entries.
 *   - Root orchestration does not execute domain computation: the ROOT face
 *     must be ORCHESTRATION and its rule_id must be 0; binding a DOMAIN face
 *     as ROOT is rejected (unit.root_domain), and an ORCHESTRATION face must
 *     be the ROOT entry (no hidden second orchestration). A flow unit with
 *     zero orchestrated steps is rejected (unit.root_empty).
 *   - One behavior rule is defined at one point: a DOMAIN face has a non-zero
 *     rule_id; duplicate rule_id within a unit is rejected (unit.rule), and a
 *     root may not orchestrate two direct steps carrying the same non-zero
 *     rule_id (unit.rule). ORCHESTRATION/CONTROL faces have rule_id == 0.
 *   - Faces do not replicate business selection: a face record has no
 *     branch/candidate/selector table; selection and step ordering live only
 *     in the root orchestration and its ORCHESTRATES edges. A public face is a
 *     typed operation; an AUX CONTROL face is not a reference target. The
 *     structural analyzer rejects private/control-face reference and
 *     domain-face-as-root; behavioral probes must additionally verify that a
 *     flow does not require callers to choose internal branches.
 *   - Root reachable set: the reachable set of a unit is the transitive
 *     closure of all direct reference edges (ORCHESTRATES + REFERENCES),
 *     excluding the unit itself. reachable_hash is FNV-1a 64 over reachable
 *     units sorted by (unit_id, unit_version): str(unit_id) || u64(version) ||
 *     u64(content_hash); an empty set hashes to the FNV-1a 64 offset basis
 *     (0xcbf29ce484222325). If expected_reachable_hash != 0 it must equal the
 *     computed reachable_hash; mismatch is rejected (unit.reachable).
 *   - Internal recursion is NOT a cross-unit edge and is NOT checked here.
 *     Self/cross-unit reference cycles are rejected (unit.cycle); recursion
 *     inside a face implementation is allowed only when its termination is
 *     verified separately (type/checker budget, measured recursion bound or
 *     proof). Analysis reports always set
 *     LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED. A face that declares
 *     LV_UNIT_FACE_FLAG_INTERNAL_RECURSION is informational only.
 *   - Layer is not priority: no API consumes layer for scheduling, selection,
 *     version comparison, domain equality or authorization. Priority/schedule
 *     belong to their own declarations elsewhere. Layer is recomputed only
 *     from structure; changing it never changes atomic role.
 *   - Realm/domain is a separate field; references are within the same realm.
 *     A layer number is never compared to realm/unit_version.
 *
 * Canonical hashes (FNV-1a 64; str = u32 LE len || bytes; all integers LE):
 *   content_hash = FNV1a64( canonical_declaration ):
 *     "LVMPS-UN" (8)
 *     || u32 LVMPS_UNIT_CONTRACT_VERSION
 *     || u64 realm
 *     || str unit_id || u64 unit_version
 *     || u32 face_count || faces sorted by face_id:
 *          [u32 face_id, u32 flags, u32 visibility, u32 kind, u64 rule_id,
 *           str name, str signature]
 *     || u32 entry_count || entries sorted by (role, face_id):
 *          [u32 face_id, u32 role, u32 flags]
 *     || u32 edge_count || edges sorted by
 *          (kind, target_unit_id, target_unit_version, target_face_id, order):
 *          [u32 kind, u32 flags, u32 target_face_id, u32 order,
 *           str target_unit_id, u64 target_unit_version,
 *           u64 target_content_hash]
 *     || u64 expected_reachable_hash
 *   A declaration whose recorded hash cannot be recomputed is rejected.
 *
 * Immutability: unit definitions are keyed by (unit_id, unit_version) and are
 * immutable. Same key with the same canonical content is idempotent; different
 * content is E_TYPE_MISMATCH/VERSION_MISMATCH (unit.duplicate) and requires a
 * new unit_version. Old versions are retained for historical references.
 * Recompute layer/atomicity after a structural change by registering a new
 * version and analyzing again; do not mutate an existing record.
 *
 * Error mapping (closed lv_err set unchanged; diag.detail token):
 *   bad args / struct_size / flags / reserved / zero required ids,
 *     empty/oversize names or signatures, malformed shapes -> E_INTERNAL
 *                                                          (unit.args)
 *   malformed declaration (duplicate face id/name/signature, bad face kind,
 *     bad rule id, invalid entry, invalid edge shape)     -> E_TYPE_MISMATCH
 *                                                          (unit.face /
 *                                                           unit.entry /
 *                                                           unit.edge /
 *                                                           unit.rule)
 *   duplicate unit key with different content             -> E_TYPE_MISMATCH /
 *                                                          VERSION_MISMATCH
 *                                                          (unit.duplicate)
 *   unknown unit key                                      -> E_OUT_OF_SCOPE /
 *                                                          MISSING_COVERAGE
 *                                                          (unit.unknown)
 *   atomic/root/entry role violations:
 *     non-leaf without ROOT, empty root, multiple ROOT,
 *     ROOT on DOMAIN/CONTROL face, ATOMIC entry on a
 *     flow, atomic without ATOMIC entry, AUX on
 *     non-CONTROL face, orchestration face not ROOT    -> E_OUT_OF_SCOPE
 *                                                          (unit.root_missing /
 *                                                           unit.root_duplicate /
 *                                                           unit.root_empty /
 *                                                           unit.root_domain /
 *                                                           unit.atomic_entry /
 *                                                           unit.entry)
 *   self reference or cross-unit cycle                    -> E_OUT_OF_SCOPE
 *                                                          (unit.cycle)
 *   edge target unit not registered                       -> E_NOT_READY
 *                                                          (unit.unknown_target)
 *   edge target realm differs / content hash mismatch    -> E_OUT_OF_SCOPE or
 *                                                          E_TYPE_MISMATCH
 *                                                          (unit.edge)
 *   edge target face missing                              -> E_OUT_OF_SCOPE
 *                                                          (unit.face)
 *   edge target face is PRIVATE                           -> E_OUT_OF_SCOPE
 *                                                          (unit.private_face)
 *   edge target face is CONTROL                           -> E_OUT_OF_SCOPE
 *                                                          (unit.face_kind)
 *   duplicate rule across direct orchestrated steps       -> E_TYPE_MISMATCH
 *                                                          (unit.rule)
 *   expected_reachable_hash mismatch                      -> E_TYPE_MISMATCH
 *                                                          (unit.reachable)
 *   reference layer exceeds LVMPS_UNIT_MAX_LAYER          -> E_DEPTH_EXCEEDED /
 *                                                          DEPTH_EXCEEDED
 *                                                          (unit.depth)
 *   registry/capacity/rows buffer exhausted               -> E_POOL_FULL or
 *                                                          E_ARENA_FULL
 *                                                          (unit.capacity)
 *   analyze/get failures fill report.result/reason and failed_* where
 *   available; the returned status is the first violation.
 *
 * ABI: LVMPS_UNIT_API_VERSION=1; struct_size must equal the current structure
 * size; reserved fields must be 0. configure() must succeed first. The service
 * is an optional kernel extension (lvmps_unit_ops_v1) exported by
 * kplug.meta_loader; it adds no fixed point and does not change M1/M2 headers.
 */
#ifndef LVMPS_KERNEL_UNIT_H
#define LVMPS_KERNEL_UNIT_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_UNIT_API_VERSION 1u
#define LVMPS_UNIT_OPS_SYMBOL "lvmps_unit_ops_v1"
#define LVMPS_UNIT_CONTRACT_VERSION 1u
#define LVMPS_UNIT_CONTENT_MAGIC "LVMPS-UN"

#define LVMPS_UNIT_ID_MAX 96u
#define LVMPS_UNIT_NAME_MAX 64u
#define LVMPS_UNIT_SIGNATURE_MAX 192u
#define LVMPS_UNIT_FACE_MAX 16u
#define LVMPS_UNIT_ENTRY_MAX 8u
#define LVMPS_UNIT_EDGE_MAX 32u
#define LVMPS_UNIT_MAX_LAYER 64u
#define LVMPS_UNIT_MAX_UNITS 256u
/* M10 WP-13: capacity of lv_unit_analysis_report.cycle_chain, including the
 * repeated closing vertex (A -> B -> A stores 3 ids). */
#define LVMPS_UNIT_CYCLE_CHAIN_MAX 64u
#define LVMPS_UNIT_REACHABLE_HASH_EMPTY 0xcbf29ce484222325ull

/* Stable diagnostic detail tokens (lv_diag.detail). */
#define LVMPS_DETAIL_UNIT_ARGS "unit.args"
#define LVMPS_DETAIL_UNIT_DEFINITION "unit.definition"
#define LVMPS_DETAIL_UNIT_DUPLICATE "unit.duplicate"
#define LVMPS_DETAIL_UNIT_UNKNOWN "unit.unknown"
#define LVMPS_DETAIL_UNIT_FACE "unit.face"
#define LVMPS_DETAIL_UNIT_PRIVATE_FACE "unit.private_face"
#define LVMPS_DETAIL_UNIT_FACE_KIND "unit.face_kind"
#define LVMPS_DETAIL_UNIT_ENTRY "unit.entry"
#define LVMPS_DETAIL_UNIT_ROOT_MISSING "unit.root_missing"
#define LVMPS_DETAIL_UNIT_ROOT_DUPLICATE "unit.root_duplicate"
#define LVMPS_DETAIL_UNIT_ROOT_EMPTY "unit.root_empty"
#define LVMPS_DETAIL_UNIT_ROOT_DOMAIN "unit.root_domain"
#define LVMPS_DETAIL_UNIT_ATOMIC_ENTRY "unit.atomic_entry"
#define LVMPS_DETAIL_UNIT_RULE "unit.rule"
#define LVMPS_DETAIL_UNIT_EDGE "unit.edge"
#define LVMPS_DETAIL_UNIT_EDGE_ORDER "unit.edge_order"
#define LVMPS_DETAIL_UNIT_UNKNOWN_TARGET "unit.unknown_target"
#define LVMPS_DETAIL_UNIT_CYCLE "unit.cycle"
#define LVMPS_DETAIL_UNIT_DEPTH "unit.depth"
#define LVMPS_DETAIL_UNIT_REACHABLE "unit.reachable"
#define LVMPS_DETAIL_UNIT_CAPACITY "unit.capacity"

/* Face visibility: only PUBLIC faces may be referenced or bound as entries. */
typedef enum lv_unit_face_visibility {
    LV_UNIT_FACE_PUBLIC = 1,
    LV_UNIT_FACE_PRIVATE = 2
} lv_unit_face_visibility;

/* Face kind.
 *   DOMAIN        : an atomic domain operation (carries a non-zero rule_id);
 *                   the only kind allowed for an ATOMIC entry; may be a
 *                   read-only reference target when PUBLIC.
 *   ORCHESTRATION : the root/flow entry face; rule_id must be 0; it must be
 *                   the unique ROOT entry of a non-leaf unit and orchestrates
 *                   >= 1 step. Never used by an atomic unit's entry.
 *   CONTROL       : query/cancel/lifecycle-observation face; rule_id must be
 *                   0; may be AUX entry or PRIVATE; never an ATOMIC/ROOT entry
 *                   and never a cross-unit reference target.
 */
typedef enum lv_unit_face_kind {
    LV_UNIT_FACE_DOMAIN = 1,
    LV_UNIT_FACE_ORCHESTRATION = 2,
    LV_UNIT_FACE_CONTROL = 3
} lv_unit_face_kind;

/* Face flags. INTERNAL_RECURSION is informational: the face implementation may
 * recurse internally; unit analysis does not verify its termination (it must
 * be verified separately). It never changes atomicity or layer. */
enum {
    LV_UNIT_FACE_FLAG_NONE = 0,
    LV_UNIT_FACE_FLAG_INTERNAL_RECURSION = 1u << 0,
    LV_UNIT_FACE_FLAG_RESERVED_MASK = ~1u
};

/* Entry binding role. ROOT is the unique lifecycle-deciding root orchestration
 * entry of a non-leaf unit; ATOMIC is the callable entry of an atomic unit;
 * AUX is a public CONTROL face (query/cancel) that never decides lifecycle. */
typedef enum lv_unit_entry_role {
    LV_UNIT_ENTRY_ATOMIC = 1,
    LV_UNIT_ENTRY_ROOT = 2,
    LV_UNIT_ENTRY_AUX = 3
} lv_unit_entry_role;

/* Direct reference edge kind. ORCHESTRATES edges are the root's direct
 * orchestrated steps (they make the source non-atomic and require a root);
 * REFERENCES edges are read-only public-face dependencies (parameter/capability
 * references) that do not make the source a flow. Both kinds count as direct
 * references for layer and reachable-set computation. */
typedef enum lv_unit_edge_kind {
    LV_UNIT_EDGE_ORCHESTRATES = 1,
    LV_UNIT_EDGE_REFERENCES = 2
} lv_unit_edge_kind;

/* Public/private face. face_id and name are unique within the unit; name and
 * signature are non-empty, bounded, ASCII. rule_id identifies the domain
 * behavior rule for DOMAIN faces (non-zero, unique within the unit); it must
 * be 0 for ORCHESTRATION and CONTROL faces. A face carries only its typed
 * operation; it has no branch/candidate/selector table (selection stays inside
 * the root orchestration). */
typedef struct lv_unit_face {
    uint32_t struct_size;
    uint32_t flags;      /* LV_UNIT_FACE_FLAG_* */
    uint32_t face_id;    /* non-zero, unique within unit */
    uint32_t visibility; /* lv_unit_face_visibility */
    uint32_t kind;       /* lv_unit_face_kind */
    uint32_t reserved;
    uint64_t rule_id;    /* DOMAIN: non-zero; ORCHESTRATION/CONTROL: 0 */
    const char *name;
    const char *signature;
} lv_unit_face;

/* Entry binding: binds a PUBLIC face to an entry role. One ROOT for a flow,
 * one ATOMIC for an atomic unit, 0..N AUX (CONTROL faces only). AUX entries
 * never decide the unit's lifecycle or publish generations. */
typedef struct lv_unit_entry_binding {
    uint32_t struct_size;
    uint32_t flags;   /* must be 0 */
    uint32_t face_id; /* must reference a PUBLIC face of this unit */
    uint32_t role;    /* lv_unit_entry_role */
} lv_unit_entry_binding;

/* Direct reference edge. target_unit_id/target_unit_version identify the
 * target; target_face_id must name a PUBLIC face of the target (a PRIVATE or
 * CONTROL face is rejected). target_content_hash may be 0 (resolve by key) or
 * pin the exact target content hash (mismatch rejected). order is required
 * non-zero and unique among ORCHESTRATES edges of a unit (work order only,
 * never layer/priority); it must be 0 for REFERENCES edges. Edges are
 * cross-unit: targeting the same (unit_id, unit_version) is a self-cycle. */
typedef struct lv_unit_edge {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t kind;  /* lv_unit_edge_kind */
    uint32_t target_face_id;
    uint32_t order;
    uint32_t reserved;
    const char *target_unit_id;
    uint64_t target_unit_version;
    uint64_t target_content_hash;
} lv_unit_edge;

/* Unit declaration (immutable once registered). face_count 1..FACE_MAX,
 * entry_count 1..ENTRY_MAX, edge_count 0..EDGE_MAX. Arrays are borrowed for
 * the call and copied into registry storage. expected_reachable_hash may be 0
 * (not declared) or an independently computed reachable-set hash (mismatch is
 * rejected at analysis). */
typedef struct lv_unit_declaration {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    const char *unit_id;
    uint64_t unit_version;
    uint32_t face_count;
    uint32_t entry_count;
    const lv_unit_face *faces;
    const lv_unit_entry_binding *entries;
    uint32_t edge_count;
    uint32_t reserved;
    const lv_unit_edge *edges;
    uint64_t expected_reachable_hash;
    uint64_t reserved2;
} lv_unit_declaration;

/* Unit record. Local derived fields (edge counts, atomic, root_face_id) are
 * always filled. In a record returned by get_unit, layer/layer_valid/
 * reachable_count/reachable_hash are computed for the unit's reachable
 * subgraph; register_unit and list_units leave layer_valid=0 and the layer/
 * reachable fields zero (use analyze_units or get_unit to compute them). */
typedef struct lv_unit_record {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t realm;
    const char *unit_id;
    uint64_t unit_version;
    uint64_t content_hash;
    uint32_t face_count;
    uint32_t entry_count;
    uint32_t edge_count;
    uint32_t orchestrates_count;
    uint32_t reference_count;
    uint32_t atomic;       /* 1 = atomic (no root, no orchestrated steps) */
    uint32_t root_face_id; /* 0 for atomic; unique ROOT face otherwise */
    uint32_t layer;        /* valid only when layer_valid==1 */
    uint32_t layer_valid;
    uint32_t reserved;
    const lv_unit_face *faces;
    const lv_unit_entry_binding *entries;
    const lv_unit_edge *edges;
    uint64_t expected_reachable_hash;
    uint64_t reachable_count;
    uint64_t reachable_hash;
} lv_unit_record;

/* Key for get/analysis filters. */
typedef struct lv_unit_key {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *unit_id;
    uint64_t unit_version;
} lv_unit_key;

/* Analysis limitation flags. These are ALWAYS set by the analyzer to make the
 * scope explicit: unit structure analysis proves neither internal recursion
 * termination nor behavior/selection correctness, and layer is structural
 * only (not priority/version/domain/scheduling). */
enum {
    LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED = 1u << 0,
    LV_UNIT_ANALYSIS_FLAG_LAYER_STRUCTURAL_ONLY = 1u << 1,
    LV_UNIT_ANALYSIS_FLAG_FACE_BEHAVIOR_NOT_PROVEN = 1u << 2,
    LV_UNIT_ANALYSIS_FLAG_MASK = 0x07u
};

/* Per-unit analysis row. layer is the computed reference depth; atomic is the
 * structural atomic role; root_face_id is 0 for atomic units; reachable_* is
 * the transitive closure of all direct reference edges (excluding self). */
typedef struct lv_unit_analysis_row {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *unit_id;
    uint64_t unit_version;
    uint64_t content_hash;
    uint32_t face_count;
    uint32_t entry_count;
    uint32_t orchestrates_count;
    uint32_t reference_count;
    uint32_t atomic;
    uint32_t root_face_id;
    uint32_t layer;
    uint32_t layer_valid;
    uint64_t reachable_count;
    uint64_t reachable_hash;
    uint64_t reserved;
} lv_unit_analysis_row;

/* Analysis request. realm selects the registry realm. filter_count == 0
 * analyzes every registered unit in the realm; otherwise the analysis graph is
 * the selected units plus every unit reachable from them (so layers can be
 * computed), and rows are reported for every unit in that graph, sorted by
 * (unit_id, unit_version). */
typedef struct lv_unit_analysis_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    uint32_t filter_count;
    uint32_t reserved;
    const lv_unit_key *filter;
} lv_unit_analysis_request;

/* Analysis report. result mirrors the returned status; on failure,
 * failed_unit_id/version/content_hash, failed_face_id and failed_edge_index
 * identify the first violation when available; cycle_count counts detected
 * cross-unit cycles (0 on success). max_layer/max_reachable summarize the
 * analyzed graph. limitations are always LV_UNIT_ANALYSIS_FLAG_* (see above).
 * Rows are filled up to rows_cap; *out_row_count receives the total row count
 * (on success) or the number written (on failure). If rows==NULL and
 * rows_cap==0 the analysis still runs and report is filled. On a successful
 * analysis with insufficient rows_cap, E_ARENA_FULL is returned with
 * *out_row_count set to the required total (caller retries with a larger
 * buffer).
 *
 * M10 WP-13 append-only cycle observation (old fields and semantics above are
 * unchanged): on a unit.cycle rejection, cycle_chain[0..cycle_chain_len) is
 * the first detected simple cross-unit cycle as unit_id strings in DFS order,
 * with the closing vertex repeated at the end (A -> B -> A gives len 3,
 * A -> B -> C -> A gives len 4; when not truncated chain[len-1] == chain[0]).
 * A self edge is rejected at register_unit and is not reported here.
 * Deterministic order: DFS roots are visited in sorted (unit_id,
 * unit_version) order and edges in declaration order. If the cycle needs more
 * than LVMPS_UNIT_CYCLE_CHAIN_MAX ids (including the closing id), only the
 * first LVMPS_UNIT_CYCLE_CHAIN_MAX ids are stored and
 * cycle_chain_truncated == 1; the analysis still fails closed with
 * E_OUT_OF_SCOPE/OUT_OF_SCOPE and detail unit.cycle. On success or any
 * non-cycle failure cycle_chain_len == 0, cycle_chain_truncated == 0 and the
 * array is zeroed (for current-size output).
 * Owned/borrowed storage: the char strings are service-owned unit ids valid
 * until the unit service is destroyed (they remain valid across later
 * analyze_units/get_unit/list_units calls); the caller must copy them before
 * destroy and must not free them.
 * struct_size: writers accept 0 or the current size and fill every field; the
 * legacy prefix size LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE is also accepted: the
 * current layout is zero-filled (appended fields stay empty, no chain is
 * published), only the old prefix carries data, and report.struct_size echoes
 * the legacy size. The caller must provide current-struct storage. Any other
 * non-zero size is rejected with E_INTERNAL/unit.args. */
typedef struct lv_unit_analysis_report {
    uint32_t struct_size;
    uint32_t flags; /* LV_UNIT_ANALYSIS_FLAG_* */
    uint32_t result; /* lv_err */
    uint32_t reason; /* lv_reason */
    uint64_t realm;
    uint64_t unit_count;
    uint64_t edge_count;
    uint64_t cycle_count;
    uint64_t max_layer;
    uint64_t max_reachable;
    const char *failed_unit_id;
    uint64_t failed_unit_version;
    uint64_t failed_content_hash;
    uint32_t failed_face_id;
    uint32_t failed_edge_index;
    lv_diag diag;
    /* M10 WP-13 append-only cycle observation; see above. */
    const char *cycle_chain[LVMPS_UNIT_CYCLE_CHAIN_MAX];
    uint32_t cycle_chain_len;
    uint32_t cycle_chain_truncated;
} lv_unit_analysis_report;

/* Size of the pre-M10 report prefix; accepted as legacy struct_size. */
#define LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE \
    offsetof(lv_unit_analysis_report, cycle_chain)

typedef struct lv_unit_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_fault_log *faults; /* optional */
    uint32_t max_units;
    uint32_t reserved;
} lv_unit_config;

typedef struct lv_unit_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t units;
    uint32_t realms;
    uint32_t atomic_units;
    uint32_t flow_units;
    uint64_t registrations;
    uint64_t analyses;
    uint64_t analysis_units;
    uint64_t cycle_rejects;
    uint64_t depth_rejects;
    uint64_t root_rejects;
    uint64_t atomic_entry_rejects;
    uint64_t face_rejects;
    uint64_t rule_rejects;
    uint64_t reachable_rejects;
    uint64_t target_rejects;
    uint64_t duplicate_rejects;
    uint64_t capacity_rejects;
} lv_unit_stats;

/* Unit structure analysis ops (optional export lvmps_unit_ops_v1 from
 * kplug.meta_loader). configure() first. register_unit validates only local
 * structure (faces, entry bindings, edges, local root/atomic rules, self-edge
 * and duplicate edges); target resolution, cross-unit cycles, direct-step
 * duplicate rules, reachable hash and layer are checked by get_unit /
 * analyze_units (targets may be registered later). get_unit checks the
 * reachable subgraph of one unit and fills layer/reachable on success;
 * analyze_units checks the whole selected graph. */
typedef struct lv_unit_ops {
    uint32_t api_version; /* LVMPS_UNIT_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_unit_config *cfg, lv_diag *diag);
    lv_err (*register_unit)(void *ctx, const lv_unit_declaration *decl,
                            lv_unit_record *out, lv_diag *diag);
    lv_err (*get_unit)(void *ctx, const lv_unit_key *key,
                       lv_unit_record *out, lv_diag *diag);
    lv_err (*list_units)(void *ctx, uint64_t realm, lv_unit_record *out,
                         size_t cap, size_t *out_count, lv_diag *diag);
    lv_err (*analyze_units)(void *ctx, const lv_unit_analysis_request *request,
                            lv_unit_analysis_row *rows, size_t rows_cap,
                            size_t *out_row_count,
                            lv_unit_analysis_report *report, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_unit_stats *out, lv_diag *diag);
} lv_unit_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_UNIT_H */