/* lv-MPS v1.11 contract helpers (M0.1).
 *
 * This translation unit implements only pure, policy-free helpers declared by
 * the public contract headers: names, lattice conjunction, identity helpers,
 * FNV-1a, time/deadline predicates, ABI version compatibility, runtime info
 * and mechanism-table capability checks. It implements no mechanism, no
 * policy and no business logic; mechanisms are implemented by their lanes.
 *
 * Maturity: M0-frozen. Any change must follow the contract-change procedure.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/control.h>
#include <lvmps/kernel/mechanism.h>

/* ------------------------------------------------------------- names */

const char *lvmps_err_name(lv_err err)
{
    switch (err) {
    case LV_OK: return "LV_OK";
    case LV_E_STALE_HANDLE: return "E_STALE_HANDLE";
    case LV_E_TYPE_MISMATCH: return "E_TYPE_MISMATCH";
    case LV_E_OWNER_MISMATCH: return "E_OWNER_MISMATCH";
    case LV_E_OUT_OF_SCOPE: return "E_OUT_OF_SCOPE";
    case LV_E_UNJUDGED: return "E_UNJUDGED";
    case LV_E_CONSTRAINT_CHANGED: return "E_CONSTRAINT_CHANGED";
    case LV_E_LEASE_EXPIRED: return "E_LEASE_EXPIRED";
    case LV_E_NOT_READY: return "E_NOT_READY";
    case LV_E_DRAINING: return "E_DRAINING";
    case LV_E_DESTROYED: return "E_DESTROYED";
    case LV_E_POOL_GONE: return "E_POOL_GONE";
    case LV_E_POOL_EPOCH: return "E_POOL_EPOCH";
    case LV_E_POOL_FULL: return "E_POOL_FULL";
    case LV_E_NOT_POOLABLE: return "E_NOT_POOLABLE";
    case LV_E_DEPTH_EXCEEDED: return "E_DEPTH_EXCEEDED";
    case LV_E_ARENA_FULL: return "E_ARENA_FULL";
    case LV_E_INTERNAL: return "E_INTERNAL";
    default: return "E_UNKNOWN";
    }
}

const char *lvmps_tri_name(lv_tri tri)
{
    switch (tri) {
    case LV_TRI_LEGAL: return "LEGAL";
    case LV_TRI_PROBLEM: return "PROBLEM";
    case LV_TRI_UNDECIDABLE: return "UNDECIDABLE";
    default: return "TRI_UNKNOWN";
    }
}

const char *lvmps_reason_name(lv_reason reason)
{
    switch (reason) {
    case LV_REASON_NONE: return "NONE";
    case LV_REASON_OUT_OF_SCOPE: return "OUT_OF_SCOPE";
    case LV_REASON_MISSING_COVERAGE: return "MISSING_COVERAGE";
    case LV_REASON_UNDECIDABLE: return "UNDECIDABLE";
    case LV_REASON_BUDGET_EXHAUSTED: return "BUDGET_EXHAUSTED";
    case LV_REASON_VERSION_MISMATCH: return "VERSION_MISMATCH";
    case LV_REASON_ABI_INCOMPATIBLE: return "ABI_INCOMPATIBLE";
    case LV_REASON_CHECKER_UNAVAILABLE: return "CHECKER_UNAVAILABLE";
    case LV_REASON_CHECKER_FAILED: return "CHECKER_FAILED";
    case LV_REASON_AUTH_MISSING: return "AUTH_MISSING";
    case LV_REASON_AUTH_DENIED: return "AUTH_DENIED";
    case LV_REASON_AUTH_UNAVAILABLE: return "AUTH_UNAVAILABLE";
    case LV_REASON_DISPOSAL_UNAVAILABLE: return "DISPOSAL_UNAVAILABLE";
    case LV_REASON_DISPOSAL_FAILED: return "DISPOSAL_FAILED";
    case LV_REASON_CONSTRAINT_CHANGED: return "CONSTRAINT_CHANGED";
    case LV_REASON_DEPTH_EXCEEDED: return "DEPTH_EXCEEDED";
    case LV_REASON_MODE_VIOLATION: return "MODE_VIOLATION";
    case LV_REASON_HANDLE_STALE: return "HANDLE_STALE";
    case LV_REASON_BINDING_STALE: return "BINDING_STALE";
    case LV_REASON_LEASE_EXPIRED: return "LEASE_EXPIRED";
    case LV_REASON_FAULT_LOG_FULL: return "FAULT_LOG_FULL";
    case LV_REASON_FINISH_CONFLICT: return "FINISH_CONFLICT";
    case LV_REASON_UNKNOWN_OUTCOME: return "UNKNOWN_OUTCOME";
    case LV_REASON_NOT_READY: return "NOT_READY";
    case LV_REASON_INTERNAL: return "INTERNAL";
    case LV_REASON_OWNER_MISMATCH: return "OWNER_MISMATCH";
    case LV_REASON_TYPE_MISMATCH: return "TYPE_MISMATCH";
    case LV_REASON_CAPACITY: return "CAPACITY";
    case LV_REASON_SLOW_PATH_DISALLOWED: return "SLOW_PATH_DISALLOWED";
    default: return "REASON_UNKNOWN";
    }
}

/* ------------------------------------------------------------- tri-state */

static bool tri_is_valid(lv_tri tri)
{
    return tri == LV_TRI_LEGAL || tri == LV_TRI_PROBLEM || tri == LV_TRI_UNDECIDABLE;
}

lv_tri lvmps_tri_and(lv_tri a, lv_tri b)
{
    if (!tri_is_valid(a) || !tri_is_valid(b)) {
        return LV_TRI_UNDECIDABLE;
    }
    if (a == LV_TRI_PROBLEM || b == LV_TRI_PROBLEM) {
        return LV_TRI_PROBLEM;
    }
    if (a == LV_TRI_UNDECIDABLE || b == LV_TRI_UNDECIDABLE) {
        return LV_TRI_UNDECIDABLE;
    }
    return LV_TRI_LEGAL;
}

/* ------------------------------------------------------------- identities */

bool lvmps_cell_id_valid(lv_cell_id id)
{
    return id.realm != 0 && id.instance != 0 && id.generation != 0;
}

bool lvmps_op_id_valid(lv_op_id id)
{
    return id.issuance_domain != 0 && id.boot_generation != 0 && id.sequence != 0;
}

/* ------------------------------------------------------------- time */

lv_err lvmps_time_compare(lv_mono_time a, lv_mono_time b, int *out_order)
{
    if (out_order == NULL) {
        return LV_E_INTERNAL;
    }
    *out_order = 0;
    if (a.boot_generation != b.boot_generation) {
        return LV_E_LEASE_EXPIRED;
    }
    if (a.ns < b.ns) {
        *out_order = -1;
    } else if (a.ns > b.ns) {
        *out_order = 1;
    }
    return LV_OK;
}

lv_err lvmps_deadline_expired(lv_mono_time now, lv_mono_time deadline,
                              bool *out_expired)
{
    if (out_expired == NULL) {
        return LV_E_INTERNAL;
    }
    *out_expired = false;
    if (now.boot_generation != deadline.boot_generation) {
        return LV_E_LEASE_EXPIRED;
    }
    *out_expired = now.ns >= deadline.ns;
    return LV_OK;
}

/* ------------------------------------------------------------- hashing */

uint64_t lvmps_fnv1a64(const void *data, size_t len)
{
    static const uint64_t offset_basis = UINT64_C(0xcbf29ce484222325);
    static const uint64_t prime = UINT64_C(0x100000001b3);
    const uint8_t *p = (const uint8_t *)data;
    uint64_t hash = offset_basis;
    size_t i;

    if (p == NULL && len != 0) {
        return 0;
    }
    for (i = 0; i < len; ++i) {
        hash ^= (uint64_t)p[i];
        hash *= prime;
    }
    return hash;
}

/* ------------------------------------------------------------- diagnostics */

void lvmps_diag_clear(lv_diag *diag)
{
    if (diag == NULL) {
        return;
    }
    diag->status = LV_OK;
    diag->reason = LV_REASON_NONE;
    diag->budget_kind = LV_BUDGET_NONE;
    diag->flags = 0;
    diag->component_version = 0;
    diag->line = 0;
    diag->component = NULL;
    diag->detail = NULL;
    diag->location = NULL;
}

/* ------------------------------------------------------------- versions */

void lvmps_versions(lv_versions *out)
{
    if (out == NULL) {
        return;
    }
    out->abi_major = LVMPS_ABI_MAJOR;
    out->abi_minor = LVMPS_ABI_MINOR;
    out->abi_patch = LVMPS_ABI_PATCH;
    out->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    out->codec_version = LVMPS_CODEC_VERSION;
    out->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
}

uint32_t lvmps_abi_pack(uint32_t major, uint32_t minor)
{
    return LVMPS_ABI_MAKE(major, minor);
}

bool lvmps_abi_compatible(uint32_t provider, uint32_t required)
{
    uint32_t pmaj = provider >> 16;
    uint32_t pmin = provider & 0xFFFFu;
    uint32_t rmaj = required >> 16;
    uint32_t rmin = required & 0xFFFFu;

    if (pmaj == 0 || pmaj != rmaj) {
        return false;
    }
    return pmin >= rmin;
}

/* ------------------------------------------------------------- runtime info */

uint64_t lvmps_interface_hash(void)
{
    static const char descriptor[] =
        "lvmps.abi=1.0;image=1;codec=1;type_schema=1;control=1;"
        "mechanisms=1;gate_hooks=1;deciders=1;bridges=1";
    return lvmps_fnv1a64(descriptor, sizeof(descriptor) - 1u);
}

void lvmps_runtime_info(lv_runtime_info *out)
{
    if (out == NULL) {
        return;
    }
    lvmps_versions(&out->versions);
    out->interface_hash = lvmps_interface_hash();
#if defined(LVMPS_BUILD_RELEASE)
    out->build_flags = LV_BUILD_FLAG_NONE;
#else
    out->build_flags = LV_BUILD_FLAG_DEV | LV_BUILD_FLAG_UNSIGNED;
#endif
    out->control_api_version = LVMPS_CONTROL_API_VERSION;
}

/* ------------------------------------------------------------- mechanism table */

bool lvmps_mechanism_has(const lv_mechanism_table *table, uint64_t required)
{
    uint64_t bits;

    if (table == NULL) {
        return false;
    }
    if (table->api_version != LVMPS_MECHANISM_API_VERSION) {
        return false;
    }
    if (table->struct_size < sizeof(lv_mechanism_table)) {
        return false;
    }
    if ((required & ~table->capability_mask) != 0) {
        return false;
    }
    for (bits = required; bits != 0; bits &= bits - 1u) {
        uint64_t bit = bits & (~bits + 1u);
        switch (bit) {
        case LV_MECH_ARENA_ALLOC:
            if (table->arena_alloc == NULL) return false;
            break;
        case LV_MECH_HANDLE_REQUIRE:
            if (table->handle_require == NULL) return false;
            break;
        case LV_MECH_GATE_ADMIT:
            if (table->gate_admit == NULL) return false;
            break;
        case LV_MECH_GATE_FINISH:
            if (table->gate_finish == NULL) return false;
            break;
        case LV_MECH_FAULT_EMIT:
            if (table->fault_emit == NULL) return false;
            break;
        case LV_MECH_CLOCK_MONO:
            if (table->clock_mono == NULL) return false;
            break;
        case LV_MECH_CLOCK_WALL:
            if (table->clock_wall == NULL) return false;
            break;
        case LV_MECH_JUDGE_DECIDE:
            if (table->judge_decide == NULL) return false;
            break;
        default:
            return false;
        }
    }
    return true;
}
