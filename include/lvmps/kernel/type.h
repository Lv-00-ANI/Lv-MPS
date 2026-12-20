/* lv-MPS v1.11 public contract: type system service (kernel material).
 *
 * Layer: kernel (kernel plugin kplug.type_system; consumes the shared type
 * data contract in lvmps/type.h and the checker hook ABI in
 * lvmps/plugin/checker.h). Maturity: M1 frozen registration/root/CIC/check
 * hook plus additive M2 service operations (snapshot export/import, current
 * version, TypePin verification, compiled check views, revalidation and cache
 * invalidation). LVMPS_TYPE_SYSTEM_API_VERSION is 2 in M2; every M1 operation
 * keeps its exact M1 semantics and struct fields, and M2 operations are
 * appended to lv_type_system_ops with struct_size gating (L0-05).
 *
 * The type system is a kernel plugin, not part of the mechanism kernel. It is
 * loaded as initial material from the trusted image, exports
 * LVMPS_TYPE_SYSTEM_OPS_SYMBOL and registers a fast CHECK gate hook during its
 * init. The host supplies the fixed-point judge (loader env) and the gate;
 * the type system validates each CIC model through the judge (LV_JUDGE_TYPE)
 * before accepting a registration. A missing decider, a non-LEGAL CIC verdict
 * or a checker error/unavailability never registers a type and never passes a
 * check.
 *
 * Phases and roots (M1 semantics, unchanged):
 *   - Bootstrap phase (before seal): only BASE_ROOT checker/type registration
 *     is accepted. kplug.base_checkers installs the base-root checkers and
 *     kplug.base_types installs the base types; both are kernel material.
 *   - seal: requires at least one base checker and all required M1 base types
 *     (see lvmps_base_type_catalog) to be registered; after seal base
 *     registration and base IDs are rejected, and only USER registration is
 *     accepted. Startup wires and seals in one step; users cannot register
 *     base types or claim base roots.
 *   - User checker: must depend (transitively) on a base-root checker; all
 *     dependencies must already be registered with version >= min_version;
 *     self-dependency and cycles are rejected by construction (topological
 *     registration).
 *   - User type: must bind a registered rooted checker, have at least one
 *     registered member type and a composition chain reaching a base type;
 *     all checker dependencies must correspond to registered checkers.
 *     Concretely (M1, unchanged): every direct checker dependency's bound type
 *     must be reachable from the new type's member chain, and the checker
 *     chain's root base type must be reachable from the member chain.
 *   - Candidate self-certification: base registration after seal, BASE_ROOT
 *     claims by user registrations, base ID reuse and base name spoofing are
 *     rejected; a user checker cannot be a root.
 *
 * M1 error mapping for registration/lookup (precise reason in out_diag;
 * closed set from common.h), unchanged:
 *   invalid arguments / bad struct_size / non-zero reserved -> LV_E_INTERNAL
 *   wrong phase (base after seal, user before seal)        -> LV_E_NOT_READY
 *   base ID/tag/name misuse, base-root claim by user,
 *     unrooted/missing-root chain, missing dependency/member -> LV_E_OUT_OF_SCOPE
 *     (reason OUT_OF_SCOPE or MISSING_COVERAGE)
 *   missing/unregistered checker, missing model/scope/
 *     composition/ownership (incomplete registration)       -> LV_E_TYPE_MISMATCH
 *     (reason MISSING_COVERAGE or TYPE_MISMATCH)
 *   checker/type version, hash, tag or content mismatch;
 *     duplicate (type_id, version) with different content  -> LV_E_TYPE_MISMATCH
 *     (reason VERSION_MISMATCH or TYPE_MISMATCH)
 *   CIC model PROBLEM                                       -> LV_E_TYPE_MISMATCH
 *   CIC model UNDECIDABLE / decider missing                 -> LV_E_UNJUDGED
 *     (reason preserved: CHECKER_UNAVAILABLE, UNDECIDABLE,
 *      BUDGET_EXHAUSTED, ...)
 *   unknown type/checker lookup                             -> LV_E_OUT_OF_SCOPE
 *     (reason MISSING_COVERAGE)
 *   seal without the required base root                     -> LV_E_NOT_READY
 *     (reason MISSING_COVERAGE)
 *   duplicate (type_id, version) with identical content     -> LV_OK (idempotent)
 *
 * Ownership (M2): lv_type_ownership may carry the M2 extension (per-dimension
 * declarations, action -> dimension rules, effect attribution). An all-zero
 * extension is the exact M1 profile. "Present" means any of dim_decl_count,
 * action_rule_count or effect_attribution_rules is non-zero/non-NULL; when
 * present it must be complete and valid: dim_decl_count == popcount(dimensions)
 * and the declarations cover every declared dimension exactly once; each
 * dimension is a single declared bit; flags are known and SEPARABLE/COATTACHED
 * are mutually exclusive; holder/rule strings are non-empty and bounded;
 * action names are unique; action dimension_mask is a non-zero subset of
 * declared dimensions; effect_attribution_rules is non-empty; action_rules
 * may be empty. A partial extension is rejected (E_TYPE_MISMATCH /
 * MISSING_COVERAGE). The type layer
 * only judges these declarations; transfers, END actions and authorization
 * are executed by kernel mechanisms, not by this service. Extending the
 * ownership declaration changes the type content hash and therefore requires
 * a new type version.
 *
 * Type content hash (M2 rule): for a type whose M2 ownership extension is
 * absent, the content hash is exactly the M1 hash over the M1 registration
 * content. When the extension is present, the M2 marker
 * LVMPS_TYPE_OWNERSHIP_HASH_MARKER is appended to the M1 hash input followed
 * by the extension fields in this order: dim_decl_count, each dim_decl
 * (dimension u32, flags u32, default_holder str, derivation_rule str),
 * action_rule_count, each action_rule (action str, dimension_mask u32,
 * flags u32), effect_attribution_rules str. "str" hashing follows the M1
 * string hashing (length u32 then bytes). The marker prevents an M1 and an
 * M2 type from colliding by construction.
 *
 * --------------------------- M2: snapshots (export / import / recovery) -----
 *
 * export_snapshot: encode the complete current registry (all checkers and all
 * type versions including SUPERSEDED, with current-version markers and the
 * registry generation) into the canonical snapshot container specified in
 * type.h. Deterministic: exporting an unchanged registry twice yields
 * byte-identical output. Export never mutates registry or views. out follows
 * the lv_bytes_out convention: if out->cap is too small (buf may be NULL only
 * with cap 0), nothing is written, out->len is set to the required size and
 * LV_E_ARENA_FULL (reason CAPACITY, detail LVMPS_DETAIL_SNAPSHOT_SIZE) is
 * returned; info (if non-NULL) is still filled. Snapshots contain no checker
 * function pointers, pins, Cells/tasks, leases, grants, faults, caches or
 * views.
 *
 * import_snapshot: validate the container and payload, validate every record
 * and every root/CIC obligation, then apply atomically. It is the structural
 * half of recovery; orchestration (storage, kernel materials, checker plugin
 * loading, leases/outbox/task recovery) is M6b/M3 and is NOT performed here.
 *
 *   Input validation (no state change on any failure):
 *     args / struct_size / flags                     -> E_INTERNAL  (snapshot.args)
 *     bad magic                                      -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.magic)
 *     unsupported format/schema/type_contract        -> E_TYPE_MISMATCH / VERSION_MISMATCH (snapshot.version)
 *     length outside bounds, truncated/trailing bytes,
 *       non-canonical order, duplicate records,
 *       reserved fields non-zero, bad counts/strs    -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.malformed)
 *     payload_hash or snapshot_hash mismatch         -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.hash)
 *     expected_generation/expected_snapshot_hash
 *       precondition mismatch                        -> E_TYPE_MISMATCH / VERSION_MISMATCH (snapshot.conflict)
 *     per-record field/hash/binding mismatch: type content_hash
 *       != canonical hash, checker binding != checker record,
 *       model hash != FNV(model bytes), budget zero, etc.
 *                                                    -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.record)
 *     snapshot closure broken: a dependency, member,
 *       bound checker or base root referenced by a
 *       record is absent from the snapshot       -> E_TYPE_MISMATCH / MISSING_COVERAGE (snapshot.closure)
 *     root/self-cert violation in the snapshot or
 *       merged registry (unrooted checker, cycle,
 *       self-member, user claims BASE_ROOT, base
 *       ID/tag/name spoof, multiple roots)          -> E_OUT_OF_SCOPE / OUT_OF_SCOPE or MISSING_COVERAGE (snapshot.root)
 *     snapshot checker not registered in the
 *       registry (checker ops not re-provided)   -> E_TYPE_MISMATCH / MISSING_COVERAGE (snapshot.checker)
 *     snapshot checker registered with different
 *       metadata (id_hash/version/binding/content
 *       hash/budget/deps/path_class/flags)      -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.checker)
 *     base checker/type record in snapshot but
 *       base root has not been installed by kernel
 *       materials (pre-bootstrap) or is missing   -> E_NOT_READY / NOT_READY (snapshot.base)
 *     base checker/type differs from the kernel
 *       base root, unknown base ID/tag/name, or
 *       base record tries to claim BASE_ROOT      -> E_OUT_OF_SCOPE / OUT_OF_SCOPE (snapshot.base)
 *     user records present before seal, or a base
 *       record is supplied where phase forbids it  -> E_NOT_READY / NOT_READY (snapshot.phase)
 *     CIC model revalidation of a newly appended
 *       type fails: PROBLEM                        -> E_TYPE_MISMATCH / TYPE_MISMATCH (snapshot.cic)
 *       UNDECIDABLE/missing decider/budget         -> E_UNJUDGED / reason preserved + budget_kind (snapshot.cic)
 *     existing (type_id, type_version) with
 *       different content, type current would move
 *       backwards/divergent, or reactivation of a
 *       non-current version                        -> E_TYPE_MISMATCH / VERSION_MISMATCH (snapshot.conflict)
 *     appending would exceed registry capacity     -> E_POOL_FULL / CAPACITY (snapshot.capacity)
 *     service inactive                             -> E_NOT_READY / NOT_READY
 *
 *   Recovery / binding rules:
 *     - Checkers are executable kernel/user materials and are NEVER created
 *       from snapshot bytes. Every checker record in the snapshot must match
 *       an already registered checker exactly (base checkers are re-installed
 *       by kplug.base_checkers; user checkers are re-registered by their
 *       plugin path before import). Missing/mismatched -> reject, no pass.
 *     - Base types/checkers (LV_TYPE_ORIGIN_BASE_ROOT) come only from kernel
 *       initial materials. Snapshot base records must match the registered
 *       base root exactly; a snapshot never adds, changes or replaces a base
 *       root. Base records present in the snapshot are idempotent matches
 *       after seal; before seal user records are rejected.
 *     - Type records are validated against existing registry records plus the
 *       snapshot set: self references, cycles, unrooted checkers, missing
 *       members, checker/composition correspondence, ownership/M2 extension,
 *       content hashes and CIC models (re-judged through the fixed-point
 *       judge for every newly appended record). A snapshot cannot certify
 *       itself or its own new rules; CIC validation uses the current decider
 *       and budget. If the current decider no longer returns LEGAL, import is
 *       rejected (the affected type is blocked, not silently accepted).
 *     - Merge is append-only: existing (checker_id, version) and (type_id,
 *       type_version) records are immutable; identical content is idempotent,
 *       different content is a conflict (reject, no partial state). Registry
 *       records absent from the snapshot are never deleted or altered.
 *     - Current version rule (anti-regression/anti-reactivation): let S be
 *       the snapshot's current version for a type_id and R the registry's
 *       current version (R may be absent). If R is absent, S becomes current.
 *       If S == R, current is unchanged. If S != R, the snapshot is treated
 *       as newer ONLY if it contains R marked SUPERSEDED and S is NOT already
 *       present in the registry as a non-current version; then S is appended
 *       as current, R becomes SUPERSEDED and status_updates increments. In
 *       every other case (snapshot does not contain R; or S already exists
 *       non-current) the registry current R is kept, snapshot versions are
 *       appended/kept as SUPERSEDED, and a snapshot that would re-activate a
 *       non-current version or contradict the registry current is rejected
 *       with snapshot.conflict. Imported superseded versions never become
 *       current, and no old snapshot can roll a type backwards.
 *     - Generation: importing into a registry with no USER type records (only
 *       the kernel base roots installed) restores the snapshot generation so
 *       that re-export reproduces identical bytes (same binding -> same
 *       canonical bytes). Merging into a registry that already has USER type
 *       records leaves the generation unchanged when nothing changed and sets
 *       it to max(current, snapshot)+1 when records/currents changed. Exporting the
 *       same state twice is byte-identical; callers comparing a recovery
 *       rebuild against an authoritative snapshot bytes compare the canonical
 *       bytes directly and report the offset of the first differing byte
 *       (FNV hashes are traceability only; structural/CIC validation is the
 *       authority, and a mismatch is isolated, never silently chosen).
 *     - "No resurrection": snapshots carry type/checker definitions only.
 *       Import never creates/revives tasks, leases, grants, short-lived
 *       authorizations, Cells, faults, outbox entries or caches; never
 *       removes records; never changes a stored type_version; never makes a
 *       SUPERSEDED version current. Non-executable deletion/tombstones are
 *       not part of M2 (records are retained; retirement/lifecycle is M3/M6b).
 *     - After a successful non-verify import, valid check views are compiled
 *       for every newly appended type version (using the re-judged CIC
 *       evidence). Existing views of pre-existing records are not cleared by
 *       import. On failure, registry, generation and views are unchanged.
 *     - VERIFY_ONLY validates and plans with zero mutation (all result counts
 *       are the planned counts; registry_generation is the current one). It
 *       is the dry-run observation for recovery and tamper tests.
 *
 * --------------------------- M2: version pin / current / supersede ----------
 *
 * get_current_type returns the single REGISTERED (current) version of a
 * type_id; unknown -> E_OUT_OF_SCOPE / MISSING_COVERAGE.
 *
 * verify_type_pin checks the pin format and exact (type_id, type_version,
 * content_hash) against the immutable record. Pins never resolve "latest".
 *   invalid pin/args -> E_INTERNAL (pin.args)
 *   unknown version  -> E_OUT_OF_SCOPE / MISSING_COVERAGE (pin.missing)
 *   hash mismatch    -> E_TYPE_MISMATCH / TYPE_MISMATCH (pin.mismatch)
 *   success: fills out record and returns LV_OK.
 *
 * Supersede: registering a new version of a type_id marks the prior current
 * version SUPERSEDED and makes the new one current. Superseding never deletes,
 * rewrites, unloads or invalidates the old version, its checker binding, its
 * cache/view or old pins/instances. Checker replacement is by new checker
 * version/new type version; M2 provides no checker unregister/retire and no
 * type delete. Checker plugin unload reference protection and shared
 * lifecycle are M3 (MPS-45); M2 guarantees version pinning and that old
 * versions remain usable and unmodified.
 *
 * --------------------------- M2: compiled check views ----------------------
 *
 * Every successful type registration compiles a valid check view for that
 * type version from the authoritative record and the CIC evidence returned by
 * the registration judge. The gate's fast CHECK hook uses only a VALID view.
 * Views are derived, versioned, content-hashed cache entries; the type record
 * and checker registry remain authoritative and a cache hit never replaces
 * binding validation.
 *
 * compile_check_view(spec): ensures a valid view for (type_id, type_version).
 *   - If the latest view for the type version is VALID and its canonical
 *     content hash matches the current binding/evidence, it is returned
 *     unchanged (compile_hits++). Idempotent.
 *   - Otherwise a new view is compiled: view_id and view_version increment
 *     monotonically (never reused), view_epoch increments, the previous
 *     latest view (if VALID) becomes STALE, and the new view binds the
 *     revalidated checker binding, dependency closure, model hash, root
 *     identity and CIC evidence triple. compile count increments.
 *   - Errors: bad args/format -> E_INTERNAL (view.args); unknown format or
 *     representation -> E_TYPE_MISMATCH/VERSION_MISMATCH (view.args);
 *     unknown type -> E_OUT_OF_SCOPE/MISSING_COVERAGE (view.unknown);
 *     missing checker/dependency -> E_UNJUDGED/CHECKER_UNAVAILABLE
 *     (view.checker_missing) or E_OUT_OF_SCOPE/MISSING_COVERAGE (view.binding);
 *     CIC re-judge PROBLEM -> E_TYPE_MISMATCH/TYPE_MISMATCH (view.cic_problem);
 *     CIC UNDECIDABLE/missing decider/budget -> E_UNJUDGED, reason and
 *     budget_kind preserved (view.cic_undecidable); view capacity ->
 *     E_POOL_FULL/CAPACITY (view.capacity).
 *
 * get_check_view(filter, out): selector view_id, else (type_id, type_version)
 * (type_version 0 = every version, returns the latest view of that type? no:
 * a single descriptor is returned, so type_version 0 selects the latest view
 * of the current/only version; callers needing a specific version pass it).
 * Returns the latest view (highest view_version) matching the selector;
 * unknown selector target -> E_OUT_OF_SCOPE/MISSING_COVERAGE (view.unknown);
 * bad selector -> E_INTERNAL (view.args).
 *
 * invalidate_check_views(filter, reason, result): marks matching views in
 * VALID (or target_state) state as STALE with the supplied lv_reason (must be
 * a known non-NONE reason; invalid -> E_INTERNAL view.args), increments the
 * view epoch when anything changed, and records stats. It never mutates type
 * records or other views. A filter with no match returns LV_OK with
 * matched=0. Old records/pins are not deleted; the old view becomes STALE and
 * the gate rejects with LV_E_CONSTRAINT_CHANGED until recompiled/revalidated.
 *
 * revalidate_check_views(filter, result): for the latest view of each selected
 * (type_id, type_version), re-verify binding/closure/root and re-run the CIC
 * model judgement through the current fixed-point judge. If the binding is
 * intact and the CIC evidence triple (kind/version/digest) is unchanged, the
 * view stays VALID (still_valid++). If the view was explicitly invalidated/
 * superseded, or the CIC evidence triple changed but the new judgement is
 * LEGAL, a new view is compiled (new id/version, view_epoch++, old -> STALE;
 * recompiled++). If the binding is missing/broken or the new CIC judgement is
 * not LEGAL, the view becomes INVALID with the mapped error/reason
 * (failed++/invalidated++), the new judgement's error/budget is preserved,
 * and revalidate continues with the remaining views. Older (non-latest)
 * views are never reactivated. The operation returns LV_OK when it processed
 * the filter; per-view failures are in result.last_error/last_reason/failed.
 * Selection bad -> E_INTERNAL (view.args).
 *
 * check_view_stats returns counts and the current view_epoch.
 *
 * Gate CHECK hook (M2):
 *   - Target tag resolution and label rules follow M1 (request.target_type
 *     when non-zero, else target.type; request.versions.type_version; unknown
 *     tag/version -> E_UNJUDGED/MISSING_COVERAGE, never LEGAL).
 *   - The hook resolves the latest view for the type version and requires
 *     state VALID. STALE or missing/invalid state rejects with status
 *     LV_E_CONSTRAINT_CHANGED: reason is the view's stale_reason (default
 *     VERSION_MISMATCH), detail is LVMPS_DETAIL_VIEW_STALE (stale/missing) or
 *     LVMPS_DETAIL_VIEW_INVALID (invalid, with the stored failure reason and
 *     error status when it is a precise binding failure: missing checker ->
 *     E_UNJUDGED/CHECKER_UNAVAILABLE; missing binding -> E_OUT_OF_SCOPE/
 *     MISSING_COVERAGE; CIC PROBLEM -> E_TYPE_MISMATCH/TYPE_MISMATCH; CIC
 *     UNDECIDABLE/budget -> E_UNJUDGED with reason/budget preserved). The
 *     gate therefore rejects with E_CONSTRAINT_CHANGED on version/view
 *     change, before any callback or reservation, and writes a BLOCKED fault
 *     fact (M0 gate semantics).
 *   - Valid views are evaluated exactly as in M1: the bound checker is called
 *     with the type content hash, empty M1 operation facts (facts_codec 0),
 *     the binding budget, and request.versions.view_epoch passed unchanged as
 *     query.view_epoch. The hook never interprets CIC models, never executes
 *     constraints or dispositions, never mutates state, never writes effects.
 *     The gate commit still revalidates the Cell's installed version tuple;
 *     a changed gate view_epoch/type_version/constraint_version is rejected
 *     with E_CONSTRAINT_CHANGED by the gate/M1 constraint hook. Type view
 *     invalidation and gate version changes both surface as the same
 *     version-change rejection (E_CONSTRAINT_CHANGED), zero callback.
 *
 * --------------------------- M2: user type/checker plugin path --------------
 *
 * Canonical M2 path (same user ABI, no exemption): load the user plugin and
 * register it through kplug.meta_loader (HOOK_CHECKER); obtain its
 * lv_checker_ops with meta_loader.get_checker_ops (the ops must stay valid
 * while registered); register the checker with register_checker(USER) with
 * its declared dependencies/budget/fast path class and its type_id/
 * type_version binding; register the user type with register_type(USER)
 * binding that checker, with members rooted in base types and checker
 * dependency/composition correspondence. Checkers are fast-path only in the
 * M1/M2 type hook (SLOW checkers are rejected at registration with
 * E_OUT_OF_SCOPE/SLOW_PATH_DISALLOWED); slow/interpreter checkers cannot be
 * hosted by the type hook and must not be claimed as hot-path. Depending on
 * the user checker plugin's lifetime, its registered ops must remain valid;
 * M2 does not unload checkers, and referenced-checker unload protection is
 * M3. Loading/binding is never authority: all governed calls still pass the
 * gate, type checks and constraints.
 *
 * --------------------- M10 C3: second legal registry state -----------------
 * MPS-14/42 need a legal second registry state to exercise the snapshot
 * import->re-export "first difference" positive. The public ABI could not
 * construct one without an internal CIC model encoder, so M10 adds a governed
 * construction entry and a first-difference observation entry (API version 3;
 * M1/M2 operations and layouts unchanged, new operations appended):
 *
 *   register_derived_type: register a new USER type version that REUSES the
 *     canonical CIC model bytes of an existing registered parent type (no
 *     model encoder is exposed and no model bytes are trusted from the
 *     caller). The new type has its own type_id/version/name/tag; by default
 *     it also inherits the parent's checker binding, or it may name an
 *     already registered rooted USER checker. It then goes through the SAME
 *     governed registration path as register_type: new identity checks (user
 *     id/tag not in the base range, no base spoof, no ID/tag collision),
 *     exact parent lookup, model scope completeness, checker closure/root and
 *     version match, member/composition correspondence (the new type's
 *     member chain reaches a base type and covers the checker dependency
 *     bound types), ownership declaration validity, fixed-point CIC judging
 *     through the current decider with the same model budget, deterministic
 *     content hash, immutable record and compiled check view. It never
 *     modifies the parent, never claims BASE_ROOT and never bypasses CIC.
 *     Unknown parent -> E_OUT_OF_SCOPE / MISSING_COVERAGE (the existing
 *     register_type lookup mapping); base range misuse / non-USER -> the
 *     existing register_type mapping (E_OUT_OF_SCOPE / OUT_OF_SCOPE); bad args
 *     -> E_INTERNAL (type.args); duplicate (type_id,version) identical ->
 *     idempotent LV_OK, different content -> E_TYPE_MISMATCH /
 *     VERSION_MISMATCH; capacity -> E_POOL_FULL / CAPACITY; CIC non-LEGAL ->
 *     the existing register_type mapping (E_TYPE_MISMATCH or E_UNJUDGED with
 *     preserved reason). A successful call registers a new record and
 *     increments the registry generation, so a subsequent export_snapshot is a
 *     distinct, canonical second legal state (B) for comparison with an anchor
 *     snapshot (A).
 *
 *   compare_snapshot: read-only first-difference observation. The service
 *     canonically re-exports its CURRENT registry and compares it with the
 *     supplied anchor snapshot bytes. The anchor is validated as an LVMPS-TS
 *     container (magic/format/schema/length/hashes); malformed/unsupported ->
 *     E_TYPE_MISMATCH with snapshot.malformed or snapshot.version (existing
 *     tokens). On success returns LV_OK and fills lv_type_snapshot_diff:
 *     equal, kind (EQUAL/CONTENT/LENGTH), first_diff_offset (0-based, first
 *     differing byte; min(len) when one is a prefix), anchor/current lengths
 *     and FNV-1a hashes, and container snapshot_hash values when available.
 *     It never mutates the registry or views. Export of the current state uses
 *     the same canonical bytes as export_snapshot (byte-identical for an
 *     unchanged registry), so an import that reproduces the anchor yields
 *     equal=1, and a legitimately changed registry yields the exact first
 *     differing offset. The pure helper lvmps_type_snapshot_first_diff()
 *     exposes the same byte comparison for callers that already hold both
 *     canonical byte strings; it has no state and returns LV_E_INTERNAL only
 *     for NULL arguments/out.
 */
#ifndef LVMPS_KERNEL_TYPE_H
#define LVMPS_KERNEL_TYPE_H

#include <lvmps/plugin/checker.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_TYPE_SYSTEM_API_VERSION_M2 2u
#define LVMPS_TYPE_SYSTEM_API_VERSION 3u /* M10 C3: appended derived-type + snapshot diff ops */
#define LVMPS_TYPE_SYSTEM_OPS_SYMBOL "lvmps_type_system_ops_v1"

/* Checker registration (M1). ops must remain valid for at least the lifetime
 * of the type system (static checker ops or plugin-lifetime storage). origin
 * selects the phase: BASE_ROOT during bootstrap, USER after seal. The ops
 * structure itself carries checker_id/hash/version/type binding/content hash,
 * path_class, budget and dependencies; the type system validates and copies
 * the metadata into registry-owned storage. M2: the ops.check function pointer
 * is copied and invoked by the fast CHECK hook; user checker plugins must stay
 * loaded while their registered ops are referenced (unload protection M3). */
typedef struct lv_checker_registration {
    uint32_t struct_size;
    uint32_t origin; /* lv_type_origin */
    uint32_t flags;  /* must be 0 */
    uint32_t reserved;
    const lv_checker_ops *ops;
} lv_checker_registration;

/* Checker record returned by the registry. deps is borrowed from registry
 * storage and valid while the type system is loaded. */
typedef struct lv_checker_record {
    uint32_t struct_size;
    uint32_t origin;
    uint32_t flags;
    uint32_t path_class; /* lv_checker_path_class */
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t reserved;
    uint64_t content_hash;
    uint64_t type_id;
    uint64_t type_version;
    lv_checker_budget budget;
    const lv_checker_dep *deps;
    uint32_t dependency_count;
    uint32_t reserved2;
} lv_checker_record;

/* Root resolution result. For a base type, depth is 0 and root_* describe the
 * base type and its base-root checker. For a user type, root_* describe the
 * base type/checker reached through the composition/checker chain. */
typedef struct lv_type_root_info {
    uint32_t struct_size;
    uint32_t depth;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t root_type_id;
    uint64_t root_type_version;
    const char *root_checker_id;
    uint64_t root_checker_id_hash;
    uint32_t root_checker_version;
    uint32_t flags;
} lv_type_root_info;

typedef struct lv_type_system_stats {
    uint32_t struct_size;
    uint32_t sealed;
    uint32_t checker_count;
    uint32_t type_count;
    uint32_t base_checker_count;
    uint32_t base_type_count;
    uint64_t rejected_checkers;
    uint64_t rejected_types;
    uint64_t cic_problem;
    uint64_t cic_undecidable;
} lv_type_system_stats;

/* ----------------------- M10 C3: snapshot diff/derived type ---------------- */

typedef enum lv_type_snapshot_diff_kind {
    LV_TYPE_SNAPSHOT_DIFF_EQUAL = 0,
    LV_TYPE_SNAPSHOT_DIFF_CONTENT = 1, /* first differing byte at offset */
    LV_TYPE_SNAPSHOT_DIFF_LENGTH = 2   /* one byte string is a strict prefix of the other */
} lv_type_snapshot_diff_kind;

/* First-difference observation between an anchor snapshot (a) and the current
 * canonical snapshot (b). first_diff_offset is 0-based; when equal it is 0.
 * anchor_hash/current_hash are FNV-1a 64 over the full byte strings;
 * anchor_snapshot_hash/current_snapshot_hash are the LVMPS-TS header
 * snapshot_hash values when the respective bytes are a valid container (else
 * 0). struct_size/flags are inputs; the rest are outputs. */
typedef struct lv_type_snapshot_diff {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t equal; /* 1 iff byte-identical */
    uint32_t kind;  /* lv_type_snapshot_diff_kind */
    uint64_t first_diff_offset;
    uint64_t anchor_len;
    uint64_t current_len;
    uint64_t anchor_hash;
    uint64_t current_hash;
    uint64_t anchor_snapshot_hash;
    uint64_t current_snapshot_hash;
    uint64_t common_prefix;
    uint64_t reserved;
} lv_type_snapshot_diff;

/* Pure byte comparison helper (no registry state, no allocation). NULL a/b
 * with non-zero length or NULL out -> LV_E_INTERNAL; otherwise LV_OK with out
 * filled (kind EQUAL/CONTENT/LENGTH, first_diff_offset, lengths, FNV hashes;
 * snapshot_hash fields are 0 because no container validation is performed). */
lv_err lvmps_type_snapshot_first_diff(const uint8_t *a, size_t alen,
                                      const uint8_t *b, size_t blen,
                                      lv_type_snapshot_diff *out);

/* Governed second legal registry construction: a new USER type version that
 * reuses the registered parent type's canonical CIC model bytes. parent_* must
 * name an existing registered type version (base or user). type_id/type_version
 * are the new identity (type_id must be outside the base range and not already
 * mapped to a different handle_type_tag); handle_type_tag is non-zero and
 * >= 0x2000 (user range). inherit_checker=1 reuses the parent's checker
 * binding (checker ignored); inherit_checker=0 requires a registered rooted
 * USER checker in checker. scope/composition/ownership are the new declaration
 * and are validated exactly as register_type. flags must be 0. evidence is
 * copied/bounded on success. */
typedef struct lv_type_derived_registration {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t parent_type_id;
    uint64_t parent_type_version;
    uint64_t type_id;
    uint64_t type_version;
    uint32_t handle_type_tag;
    uint32_t inherit_checker; /* 1 = reuse parent checker binding; 0 = use checker */
    const char *type_id_name;
    lv_model_scope scope;
    lv_checker_ref checker;
    lv_type_composition composition;
    lv_type_ownership ownership;
    lv_evidence evidence;
    uint64_t reserved;
    uint64_t reserved2;
} lv_type_derived_registration;

/* Type system operations. ctx is plugin-private and opaque to callers.
 * register_type/get_type records are copies; pointer fields reference
 * registry-owned immutable storage. M1 operations (through stats) are frozen;
 * M2 operations are appended below and are available when api_version is 2
 * and struct_size covers them. */
typedef struct lv_type_system_ops {
    uint32_t api_version; /* LVMPS_TYPE_SYSTEM_API_VERSION (2 = M2) */
    uint32_t struct_size;
    void *ctx;
    lv_err (*register_checker)(void *ctx,
                               const lv_checker_registration *reg,
                               lv_checker_record *out, lv_diag *diag);
    lv_err (*get_checker)(void *ctx, const char *checker_id,
                          uint32_t checker_version, lv_checker_record *out,
                          lv_diag *diag);
    lv_err (*register_type)(void *ctx, const lv_type_registration *reg,
                            lv_type_record *out, lv_diag *diag);
    lv_err (*get_type)(void *ctx, uint64_t type_id, uint64_t type_version,
                       lv_type_record *out, lv_diag *diag);
    lv_err (*get_type_by_tag)(void *ctx, uint32_t handle_type_tag,
                              uint64_t type_version, lv_type_record *out,
                              lv_diag *diag);
    lv_err (*resolve_root)(void *ctx, uint64_t type_id, uint64_t type_version,
                           lv_type_root_info *out, lv_diag *diag);
    lv_err (*seal)(void *ctx, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_type_system_stats *out, lv_diag *diag);

    /* ---- M2 extension (L0-05) ---- */

    /* Export the canonical snapshot (type.h container format). out follows
     * lv_bytes_out; info may be NULL. See the header comment for size-query
     * and error semantics. */
    lv_err (*export_snapshot)(void *ctx, lv_bytes_out *out,
                              lv_type_snapshot_info *info, lv_diag *diag);

    /* Import/recover a canonical snapshot. opts may be NULL (defaults:
     * flags 0, no expectations). result must be non-NULL. See the header
     * comment for merge, anti-regression, base/checker/CIC rules and error
     * mapping. */
    lv_err (*import_snapshot)(void *ctx, lv_bytes_in bytes,
                              const lv_type_snapshot_import *opts,
                              lv_type_snapshot_import_result *result,
                              lv_diag *diag);

    /* Current (REGISTERED) version of a type_id. */
    lv_err (*get_current_type)(void *ctx, uint64_t type_id,
                               lv_type_record *out, lv_diag *diag);

    /* Verify a fixed TypePin; never resolves latest. */
    lv_err (*verify_type_pin)(void *ctx, const lv_type_pin *pin,
                              lv_type_record *out, lv_diag *diag);

    /* Compile or return the valid check view for a type version. */
    lv_err (*compile_check_view)(void *ctx, const lv_check_view_spec *spec,
                                 lv_check_view_info *out, lv_diag *diag);

    /* Read one view by view_id or by type selector (latest view). */
    lv_err (*get_check_view)(void *ctx, const lv_check_view_filter *filter,
                             lv_check_view_info *out, lv_diag *diag);

    /* Explicitly invalidate matching views with the given lv_reason. */
    lv_err (*invalidate_check_views)(void *ctx,
                                     const lv_check_view_filter *filter,
                                     lv_reason reason,
                                     lv_check_view_result *result,
                                     lv_diag *diag);

    /* Revalidate/recompile the latest views matched by filter. */
    lv_err (*revalidate_check_views)(void *ctx,
                                     const lv_check_view_filter *filter,
                                     lv_check_view_result *result,
                                     lv_diag *diag);

    /* Compiled check view counters and current view_epoch. */
    lv_err (*check_view_stats)(void *ctx, lv_check_view_stats *out,
                               lv_diag *diag);

    /* ---- M10 C3 extension (API version 3) ---- */

    /* Register a new USER type version derived from an existing registered
     * type's canonical CIC model (see header comment). Full governed
     * validation; appends one immutable record/version and compiles a view.
     * Never modifies the parent or any base root. */
    lv_err (*register_derived_type)(void *ctx,
                                    const lv_type_derived_registration *reg,
                                    lv_type_record *out, lv_diag *diag);

    /* Compare the canonically re-exported current registry with an anchor
     * snapshot; fills first-difference observation. Read-only; anchor must be
     * a valid LVMPS-TS container. Returns LV_OK when comparison completed
     * (equal may be 0). */
    lv_err (*compare_snapshot)(void *ctx, lv_bytes_in anchor,
                               lv_type_snapshot_diff *out, lv_diag *diag);
} lv_type_system_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_TYPE_H */
