/* lv-MPS v1.11 dependency user-plugin extension host (plugin/dependencies.h).
 *
 * Implements the internal host declared in internal/deps/deps_plugin_host.h.
 * The host receives an ACTIVE plugin through an integration resolver, validates
 * the optional lvmps_dependencies_v1 extension fail-closed, deep-copies its
 * declarations/exposures/compensation ops, maps declarations onto kplug.deps
 * edges for the plugin Cell, and routes cross-domain compensation on the slow
 * path (no host lock held across callbacks, bounded retries, unknown/pending
 * never reported as compensated).
 *
 * ASCII-only by contract.
 */
#include "internal/deps/deps_plugin_host.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define HOST_COMPONENT "kplug.deps.host"
#define HOST_COMPONENT_VERSION 1u
#define HOST_PLUGIN_ID_MAX 95u
#define HOST_EXTRA_TAIL_MAX 256u
#define HOST_MAX_SLICE 4096u

typedef struct host_decl {
    lv_dep_plugin_decl rec;
    char role[LVMPS_DEP_ROLE_MAX + 1];
    char service_key[LVMPS_DEP_SERVICE_KEY_MAX + 1];
    char protocol_id[LVMPS_DEP_PROTOCOL_ID_MAX + 1];
    char req_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    char opt_caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    const char *req_ptrs[LVMPS_DEP_CAPABILITY_MAX];
    const char *opt_ptrs[LVMPS_DEP_CAPABILITY_MAX];
} host_decl;

typedef struct host_exposure {
    lv_service_exposure rec;
    char service_key[LVMPS_DEP_SERVICE_KEY_MAX + 1];
    char protocol_id[LVMPS_DEP_PROTOCOL_ID_MAX + 1];
    char caps[LVMPS_DEP_CAPABILITY_MAX][LVMPS_DEP_CAPABILITY_NAME_MAX + 1];
    const char *cap_ptrs[LVMPS_DEP_CAPABILITY_MAX];
} host_exposure;

typedef struct host_reg {
    int used;
    uint64_t load_id;
    lv_cell_id cell;
    char plugin_id[HOST_PLUGIN_ID_MAX + 1];
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t hooks;
    host_decl *decls;
    uint32_t decl_count;
    host_exposure *exposures;
    uint32_t exposure_count;
    int has_comp;
    lv_compensation_ops comp;
    void *instance_state;
    uint64_t *mapped_edge_ids;
    uint64_t *mapped_edge_gens;
    uint32_t mapped_count;
    int busy;
} host_reg;

struct lv_deps_host {
    pthread_mutex_t lock;
    lv_deps_host_resolve_fn resolve;
    void *resolve_ctx;
    const lv_deps_ops *deps;
    void *deps_ctx;
    uint32_t max_extensions;
    uint32_t used;
    host_reg *regs;
    lv_deps_host_stats stats;
};

/* ------------------------------------------------------------ diagnostics */

static lv_err host_fail(lv_diag *diag, lv_err err, lv_reason reason,
                        const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = HOST_COMPONENT;
        diag->component_version = HOST_COMPONENT_VERSION;
        diag->detail = detail;
    }
    return err;
}

static void host_ok(lv_diag *diag)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
}

static int host_out_size_ok(uint32_t size, size_t want)
{
    return size == 0u || size == (uint32_t)want;
}

/* ------------------------------------------------------------- validation */

static int host_str_ok(const char *s, size_t maxlen)
{
    size_t n;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    return n >= 1u && n <= maxlen;
}

static int host_copy_str(char *dst, size_t cap, const char *src, size_t maxlen)
{
    size_t n;
    if (dst == NULL || cap == 0u || !host_str_ok(src, maxlen)) {
        return 0;
    }
    n = strlen(src);
    if (n + 1u > cap) {
        return 0;
    }
    memcpy(dst, src, n + 1u);
    return 1;
}

static int host_caps_ok(const char *const *caps, uint32_t count)
{
    uint32_t i;
    uint32_t j;
    if (count > LVMPS_DEP_CAPABILITY_MAX) {
        return 0;
    }
    if (count > 0u && caps == NULL) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (!host_str_ok(caps[i], LVMPS_DEP_CAPABILITY_NAME_MAX)) {
            return 0;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(caps[i], caps[j]) == 0) {
                return 0;
            }
        }
    }
    return 1;
}

static int host_caps_overlap(const char *const *a, uint32_t na,
                             const char *const *b, uint32_t nb)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < na; ++i) {
        for (j = 0u; j < nb; ++j) {
            if (strcmp(a[i], b[j]) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/* All bytes beyond the known struct size (up to a bounded extension) must be
 * zero: unknown extension fields are rejected fail-closed. */
static int host_tail_zero(const void *ptr, size_t known, uint32_t size)
{
    const uint8_t *p = (const uint8_t *)ptr;
    uint32_t i;
    if (size < known) {
        return 0;
    }
    if ((size_t)size > known + HOST_EXTRA_TAIL_MAX) {
        return 0;
    }
    for (i = (uint32_t)known; i < size; ++i) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

static int host_evidence_ok(const lv_evidence *ev)
{
    if (ev == NULL) {
        return 0;
    }
    if (ev->len > 0u && ev->data == NULL) {
        return 0;
    }
    return ev->kind <= (uint32_t)LV_EVIDENCE_DISPOSAL;
}

static int host_evidence_present(const lv_evidence *ev)
{
    return ev != NULL && ev->kind != (uint32_t)LV_EVIDENCE_NONE &&
           (ev->len > 0u || ev->digest != 0u);
}

static host_reg *host_find(lv_deps_host *h, uint64_t load_id)
{
    uint32_t i;
    for (i = 0u; i < h->max_extensions; ++i) {
        if (h->regs[i].used != 0 && h->regs[i].load_id == load_id) {
            return &h->regs[i];
        }
    }
    return NULL;
}

/* Deep-copy/validate one declaration; returns LV_E_* and sets detail. */
static lv_err host_copy_decl(host_decl *dst, const lv_dep_plugin_decl *in,
                             lv_diag *diag)
{
    uint32_t i;
    int pin_provider;
    int pin_backend;
    if (in->struct_size < (uint32_t)sizeof(*in) ||
        !host_tail_zero(in, sizeof(*in), in->struct_size) ||
        (in->flags & (uint32_t)LV_DEP_PLUGIN_DECL_RESERVED_MASK) != 0u ||
        in->reserved != 0u || in->reserved2 != 0u) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    pin_provider = (in->flags & (uint32_t)LV_DEP_PLUGIN_DECL_PIN_PROVIDER) != 0u;
    pin_backend = (in->flags & (uint32_t)LV_DEP_PLUGIN_DECL_PIN_BACKEND) != 0u;
    if (in->realm == 0u || !host_str_ok(in->role, LVMPS_DEP_ROLE_MAX) ||
        !host_str_ok(in->service_key, LVMPS_DEP_SERVICE_KEY_MAX) ||
        !host_str_ok(in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX) ||
        in->protocol.content_hash == 0u ||
        !host_caps_ok(in->required_capabilities,
                      in->required_capability_count) ||
        !host_caps_ok(in->optional_capabilities,
                      in->optional_capability_count) ||
        host_caps_overlap(in->required_capabilities,
                          in->required_capability_count,
                          in->optional_capabilities,
                          in->optional_capability_count) ||
        (pin_provider != 0 && !lvmps_cell_id_valid(in->required_provider)) ||
        (pin_backend != 0 && !lvmps_cell_id_valid(in->required_backend)) ||
        (in->required_provider_gen != 0u &&
         !lvmps_cell_id_valid(in->required_provider)) ||
        (in->required_backend_gen != 0u &&
         !lvmps_cell_id_valid(in->required_backend))) {
        return host_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DEPS_HOST_DETAIL_BOUNDS);
    }
    memset(dst, 0, sizeof(*dst));
    (void)host_copy_str(dst->role, sizeof(dst->role), in->role,
                        LVMPS_DEP_ROLE_MAX);
    (void)host_copy_str(dst->service_key, sizeof(dst->service_key),
                        in->service_key, LVMPS_DEP_SERVICE_KEY_MAX);
    (void)host_copy_str(dst->protocol_id, sizeof(dst->protocol_id),
                        in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX);
    for (i = 0u; i < in->required_capability_count; ++i) {
        (void)host_copy_str(dst->req_caps[i], sizeof(dst->req_caps[i]),
                            in->required_capabilities[i],
                            LVMPS_DEP_CAPABILITY_NAME_MAX);
        dst->req_ptrs[i] = dst->req_caps[i];
    }
    for (i = 0u; i < in->optional_capability_count; ++i) {
        (void)host_copy_str(dst->opt_caps[i], sizeof(dst->opt_caps[i]),
                            in->optional_capabilities[i],
                            LVMPS_DEP_CAPABILITY_NAME_MAX);
        dst->opt_ptrs[i] = dst->opt_caps[i];
    }
    dst->rec.struct_size = (uint32_t)sizeof(lv_dep_plugin_decl);
    dst->rec.flags = in->flags;
    dst->rec.role = dst->role;
    dst->rec.realm = in->realm;
    dst->rec.service_key = dst->service_key;
    dst->rec.protocol.protocol_id = dst->protocol_id;
    dst->rec.protocol.protocol_version = in->protocol.protocol_version;
    dst->rec.protocol.content_hash = in->protocol.content_hash;
    dst->rec.protocol.interface_hash = in->protocol.interface_hash;
    dst->rec.required_capabilities =
        in->required_capability_count > 0u ? dst->req_ptrs : NULL;
    dst->rec.required_capability_count = in->required_capability_count;
    dst->rec.optional_capabilities =
        in->optional_capability_count > 0u ? dst->opt_ptrs : NULL;
    dst->rec.optional_capability_count = in->optional_capability_count;
    dst->rec.required_provider = in->required_provider;
    dst->rec.required_provider_gen = in->required_provider_gen;
    dst->rec.required_backend = in->required_backend;
    dst->rec.required_backend_gen = in->required_backend_gen;
    dst->rec.constraint_ref = in->constraint_ref;
    return LV_OK;
}

static lv_err host_copy_exposure(host_exposure *dst,
                                 const lv_service_exposure *in,
                                 lv_diag *diag)
{
    uint32_t i;
    if (in->struct_size < (uint32_t)sizeof(*in) ||
        !host_tail_zero(in, sizeof(*in), in->struct_size) ||
        in->flags != 0u || in->reserved != 0u || in->reserved2 != 0u) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (in->realm == 0u ||
        !host_str_ok(in->service_key, LVMPS_DEP_SERVICE_KEY_MAX) ||
        !host_str_ok(in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX) ||
        in->protocol.content_hash == 0u ||
        !host_caps_ok(in->capabilities, in->capability_count) ||
        (in->provider_kind != (uint32_t)LV_DEP_PLUGIN_PROVIDER_DIRECT &&
         in->provider_kind != (uint32_t)LV_DEP_PLUGIN_PROVIDER_BROKER)) {
        return host_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         LVMPS_DEPS_HOST_DETAIL_BOUNDS);
    }
    memset(dst, 0, sizeof(*dst));
    (void)host_copy_str(dst->service_key, sizeof(dst->service_key),
                        in->service_key, LVMPS_DEP_SERVICE_KEY_MAX);
    (void)host_copy_str(dst->protocol_id, sizeof(dst->protocol_id),
                        in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX);
    for (i = 0u; i < in->capability_count; ++i) {
        (void)host_copy_str(dst->caps[i], sizeof(dst->caps[i]),
                            in->capabilities[i],
                            LVMPS_DEP_CAPABILITY_NAME_MAX);
        dst->cap_ptrs[i] = dst->caps[i];
    }
    dst->rec.struct_size = (uint32_t)sizeof(lv_service_exposure);
    dst->rec.flags = 0u;
    dst->rec.realm = in->realm;
    dst->rec.service_key = dst->service_key;
    dst->rec.protocol.protocol_id = dst->protocol_id;
    dst->rec.protocol.protocol_version = in->protocol.protocol_version;
    dst->rec.protocol.content_hash = in->protocol.content_hash;
    dst->rec.protocol.interface_hash = in->protocol.interface_hash;
    dst->rec.provider_kind = in->provider_kind;
    dst->rec.capability_count = in->capability_count;
    dst->rec.capabilities =
        in->capability_count > 0u ? dst->cap_ptrs : NULL;
    return LV_OK;
}

static lv_err host_validate_comp(lv_compensation_ops *dst,
                                 const lv_compensation_ops *in,
                                 uint32_t hooks, lv_diag *diag)
{
    if ((hooks & (uint32_t)LV_PLUGIN_HOOK_OUTBOUND) == 0u) {
        return host_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         LVMPS_DEPS_HOST_DETAIL_OUTBOUND_MISSING);
    }
    if (in->api_version != LVMPS_DEPENDENCY_PLUGIN_API_VERSION ||
        in->struct_size < (uint32_t)sizeof(*in) ||
        !host_tail_zero(in, sizeof(*in), in->struct_size) ||
        in->flags != 0u || in->reserved != 0u ||
        (in->caps & (uint32_t)LV_COMPENSATION_CAP_RESERVED_MASK) != 0u ||
        in->max_retries > LVMPS_DEPS_HOST_MAX_RETRIES ||
        in->query == NULL || in->compensate == NULL ||
        ((in->caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) !=
            (in->verify != NULL)) {
        return host_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE,
                         LVMPS_DEPS_HOST_DETAIL_COMP_ABI);
    }
    *dst = *in;
    return LV_OK;
}

/* ----------------------------------------------- resolver + meta resolver */

lv_err lvmps_deps_host_meta_resolver(
    void *ctx, uint64_t load_id, lv_user_plugin_record *out_record,
    const lv_user_plugin_desc **out_base,
    const lv_dependencies_desc **out_ext, void **out_instance_state,
    lv_diag *diag)
{
    lv_deps_meta_resolver *mr = (lv_deps_meta_resolver *)ctx;
    lv_err err;
    void *sym = NULL;
    const lv_dependencies_desc *ext = NULL;
    lv_user_plugin_entry_fn entry = NULL;
    lv_dependencies_entry_fn deps_entry = NULL;
    const lv_user_plugin_desc *base = NULL;

    if (mr == NULL || mr->ops == NULL || mr->ext == NULL ||
        out_record == NULL || out_base == NULL || out_ext == NULL ||
        out_instance_state == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    *out_base = NULL;
    *out_ext = NULL;
    *out_instance_state = NULL;
    err = mr->ops->get_user(mr->ops->ctx, load_id, out_record, diag);
    if (err != LV_OK) {
        return err;
    }
    err = mr->ext->resolve_symbol(mr->ext->ctx, load_id,
                                  LVMPS_USER_PLUGIN_SYMBOL, &sym, diag);
    if (err != LV_OK) {
        return err;
    }
    if (sym == NULL) {
        return host_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_ABI_INCOMPATIBLE,
                         LVMPS_DEPS_HOST_DETAIL_EXT_ABI);
    }
    _Static_assert(sizeof(entry) == sizeof(sym), "pointer size mismatch");
    memcpy(&entry, &sym, sizeof(entry));
    base = entry();
    if (base == NULL) {
        return host_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_ABI_INCOMPATIBLE,
                         LVMPS_DEPS_HOST_DETAIL_EXT_ABI);
    }
    *out_base = base;
    sym = NULL;
    err = mr->ext->resolve_symbol(mr->ext->ctx, load_id,
                                  LVMPS_DEPENDENCY_PLUGIN_SYMBOL, &sym, diag);
    if (err == LV_E_OUT_OF_SCOPE) {
        /* Symbol absent: absence means no declarations/exposures/compensation.
         * Only MISSING_COVERAGE means absence; any other out-of-scope error
         * is not silently treated as absent. */
        if (diag != NULL && diag->reason != LV_REASON_MISSING_COVERAGE) {
            return err;
        }
        *out_ext = NULL;
    } else if (err != LV_OK) {
        return err;
    } else if (sym != NULL) {
        memcpy(&deps_entry, &sym, sizeof(deps_entry));
        ext = deps_entry();
        if (ext == NULL) {
            return host_fail(diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_ABI_INCOMPATIBLE,
                             LVMPS_DEPS_HOST_DETAIL_EXT_ABI);
        }
        *out_ext = ext;
    }
    if (mr->get_instance_state != NULL) {
        err = mr->get_instance_state(mr->state_ctx, load_id,
                                     out_instance_state);
        if (err != LV_OK) {
            return err;
        }
    }
    host_ok(diag);
    return LV_OK;
}

/* --------------------------------------------------------------- register */

static lv_err host_validate_identity(const lv_user_plugin_record *rec,
                                     const lv_user_plugin_desc *base,
                                     const lv_dependencies_desc *ext,
                                     lv_diag *diag)
{
    uint32_t i;
    if (rec == NULL || rec->state != (uint32_t)LV_PLUGIN_ACTIVE ||
        rec->load_id == 0u || !lvmps_cell_id_valid(rec->cell) ||
        !host_str_ok(rec->plugin_id, HOST_PLUGIN_ID_MAX) ||
        rec->plugin_id_hash !=
            lvmps_fnv1a64(rec->plugin_id, strlen(rec->plugin_id)) ||
        rec->plugin_version == 0u ||
        (rec->hooks & ~(uint32_t)LV_PLUGIN_HOOK_MASK) != 0u) {
        return host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         LVMPS_DEPS_HOST_DETAIL_NOT_ACTIVE);
    }
    if (base != NULL) {
        if (base->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
            base->struct_size < (uint32_t)sizeof(*base) ||
            !host_tail_zero(base, sizeof(*base), base->struct_size) ||
            base->flags != 0u || base->version != rec->plugin_version ||
            base->hooks != rec->hooks || base->plugin_id == NULL ||
            strcmp(base->plugin_id, rec->plugin_id) != 0 ||
            base->plugin_id_hash != rec->plugin_id_hash) {
            return host_fail(diag, LV_E_TYPE_MISMATCH,
                             LV_REASON_ABI_INCOMPATIBLE,
                             LVMPS_DEPS_HOST_DETAIL_EXT_IDENTITY);
        }
    }
    if (ext == NULL) {
        return LV_OK;
    }
    if (ext->api_version != LVMPS_DEPENDENCY_PLUGIN_API_VERSION ||
        ext->struct_size < (uint32_t)sizeof(*ext) ||
        !host_tail_zero(ext, sizeof(*ext), ext->struct_size)) {
        return host_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_ABI_INCOMPATIBLE,
                         LVMPS_DEPS_HOST_DETAIL_EXT_ABI);
    }
    if (ext->flags != 0u || ext->reserved != 0u || ext->reserved2 != 0u ||
        ext->reserved3 != 0u || ext->plugin_id == NULL ||
        strcmp(ext->plugin_id, rec->plugin_id) != 0 ||
        ext->plugin_id_hash != rec->plugin_id_hash ||
        ext->plugin_version != rec->plugin_version) {
        return host_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_TYPE_MISMATCH,
                         LVMPS_DEPS_HOST_DETAIL_EXT_IDENTITY);
    }
    if (ext->dependency_decl_count >
            LVMPS_DEPS_HOST_MAX_DECLS_PER_PLUGIN ||
        ext->service_exposure_count >
            LVMPS_DEPS_HOST_MAX_EXPOSURES_PER_PLUGIN ||
        (ext->dependency_decl_count > 0u &&
         ext->dependency_decls == NULL) ||
        (ext->service_exposure_count > 0u &&
         ext->service_exposures == NULL)) {
        return host_fail(diag, LV_E_TYPE_MISMATCH,
                         LV_REASON_TYPE_MISMATCH,
                         LVMPS_DEPS_HOST_DETAIL_BOUNDS);
    }
    /* Duplicate active declarations/exposures inside one plugin are rejected
     * (they would map to duplicate edges / conflicting claims). */
    for (i = 0u; i < ext->dependency_decl_count; ++i) {
        uint32_t j;
        const lv_dep_plugin_decl *a = &ext->dependency_decls[i];
        for (j = 0u; j < i; ++j) {
            const lv_dep_plugin_decl *b = &ext->dependency_decls[j];
            if (a->realm == b->realm && a->role != NULL && b->role != NULL &&
                a->service_key != NULL && b->service_key != NULL &&
                strcmp(a->role, b->role) == 0 &&
                strcmp(a->service_key, b->service_key) == 0) {
                return host_fail(diag, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DEPS_HOST_DETAIL_BOUNDS);
            }
        }
    }
    for (i = 0u; i < ext->service_exposure_count; ++i) {
        uint32_t j;
        const lv_service_exposure *a = &ext->service_exposures[i];
        for (j = 0u; j < i; ++j) {
            const lv_service_exposure *b = &ext->service_exposures[j];
            if (a->realm == b->realm && a->service_key != NULL &&
                b->service_key != NULL &&
                strcmp(a->service_key, b->service_key) == 0) {
                return host_fail(diag, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DEPS_HOST_DETAIL_BOUNDS);
            }
        }
    }
    return LV_OK;
}

static lv_err host_map_declarations(lv_deps_host *h, host_reg *reg,
                                    lv_diag *diag)
{
    uint32_t i;
    if (h->deps == NULL || reg->decl_count == 0u) {
        return LV_OK;
    }
    reg->mapped_edge_ids = (uint64_t *)calloc(reg->decl_count,
                                              sizeof(uint64_t));
    reg->mapped_edge_gens = (uint64_t *)calloc(reg->decl_count,
                                               sizeof(uint64_t));
    if (reg->mapped_edge_ids == NULL || reg->mapped_edge_gens == NULL) {
        return host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEPS_HOST_DETAIL_CAPACITY);
    }
    for (i = 0u; i < reg->decl_count; ++i) {
        const host_decl *d = &reg->decls[i];
        lv_dep_edge e;
        lv_dep_edge out;
        lv_err err;
        memset(&e, 0, sizeof(e));
        e.struct_size = (uint32_t)sizeof(e);
        e.flags = d->rec.flags;
        e.consumer = reg->cell;
        e.role = d->role;
        e.realm = d->rec.realm;
        e.service_key = d->service_key;
        e.protocol = d->rec.protocol;
        e.required_capabilities = d->req_ptrs;
        e.required_capability_count = d->rec.required_capability_count;
        e.optional_capabilities = d->opt_ptrs;
        e.optional_capability_count = d->rec.optional_capability_count;
        e.constraint_ref = d->rec.constraint_ref;
        e.required_provider = d->rec.required_provider;
        e.required_provider_gen = d->rec.required_provider_gen;
        e.required_backend = d->rec.required_backend;
        e.required_backend_gen = d->rec.required_backend_gen;
        memset(&out, 0, sizeof(out));
        out.struct_size = (uint32_t)sizeof(out);
        if (h->deps->declare_edge == NULL) {
            err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DEPS_HOST_DETAIL_UNAVAILABLE);
        } else {
            err = h->deps->declare_edge(h->deps->ctx, &e, &out, diag);
        }
        if (err != LV_OK) {
            uint32_t j;
            lv_err rollback_err = LV_OK;
            h->stats.edge_declare_failures += 1u;
            for (j = 0u; j < i; ++j) {
                lv_dep_edge_withdraw wr;
                lv_err rerr;
                memset(&wr, 0, sizeof(wr));
                wr.struct_size = (uint32_t)sizeof(wr);
                wr.edge_id = reg->mapped_edge_ids[j];
                wr.expected_edge_gen = reg->mapped_edge_gens[j];
                wr.reason = LV_REASON_NONE;
                if (h->deps->withdraw_edge == NULL) {
                    rollback_err = LV_E_NOT_READY;
                    break;
                }
                rerr = h->deps->withdraw_edge(h->deps->ctx, &wr, NULL, NULL);
                if (rerr != LV_OK && rerr != LV_E_STALE_HANDLE) {
                    rollback_err = rerr;
                    break;
                }
            }
            h->stats.rollbacks += 1u;
            free(reg->mapped_edge_ids);
            reg->mapped_edge_ids = NULL;
            free(reg->mapped_edge_gens);
            reg->mapped_edge_gens = NULL;
            if (rollback_err != LV_OK) {
                return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 LVMPS_DEPS_HOST_DETAIL_ROLLBACK);
            }
            return err;
        }
        reg->mapped_edge_ids[i] = out.edge_id;
        reg->mapped_edge_gens[i] = out.edge_gen;
        reg->mapped_count += 1u;
    }
    return LV_OK;
}

lv_err lvmps_deps_host_register(lv_deps_host *host, uint64_t load_id,
                                lv_diag *diag)
{
    lv_err err;
    lv_user_plugin_record rec;
    const lv_user_plugin_desc *base = NULL;
    const lv_dependencies_desc *ext = NULL;
    void *instance_state = NULL;
    host_reg tmp;
    uint32_t i;
    uint32_t slot = UINT32_MAX;

    if (host == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&host->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (load_id == 0u || host->resolve == NULL) {
        host->stats.registration_rejects += 1u;
        err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DEPS_HOST_DETAIL_ARGS);
        goto done;
    }
    if (host_find(host, load_id) != NULL) {
        host->stats.registration_rejects += 1u;
        err = host_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_DEPS_HOST_DETAIL_DUPLICATE);
        goto done;
    }
    if (host->used >= host->max_extensions) {
        host->stats.registration_rejects += 1u;
        err = host_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DEPS_HOST_DETAIL_CAPACITY);
        goto done;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(diag);
    err = host->resolve(host->resolve_ctx, load_id, &rec, &base, &ext,
                        &instance_state, diag);
    if (err == LV_E_OUT_OF_SCOPE && diag != NULL &&
        diag->reason == LV_REASON_MISSING_COVERAGE) {
        ext = NULL;
        err = LV_OK;
    }
    if (err != LV_OK) {
        host->stats.registration_rejects += 1u;
        if (diag == NULL || diag->detail == NULL) {
            err = host_fail(diag, err == LV_E_INTERNAL ? LV_E_NOT_READY : err,
                            LV_REASON_NOT_READY,
                            LVMPS_DEPS_HOST_DETAIL_RESOLVE);
        }
        goto done;
    }
    if (rec.load_id != load_id) {
        rec.load_id = load_id;
    }
    err = host_validate_identity(&rec, base, ext, diag);
    if (err != LV_OK) {
        host->stats.registration_rejects += 1u;
        goto done;
    }
    memset(&tmp, 0, sizeof(tmp));
    tmp.used = 1;
    tmp.load_id = load_id;
    tmp.cell = rec.cell;
    (void)host_copy_str(tmp.plugin_id, sizeof(tmp.plugin_id), rec.plugin_id,
                        HOST_PLUGIN_ID_MAX);
    tmp.plugin_id_hash = rec.plugin_id_hash;
    tmp.plugin_version = rec.plugin_version;
    tmp.hooks = rec.hooks;
    if (ext != NULL) {
        tmp.decl_count = ext->dependency_decl_count;
        tmp.exposure_count = ext->service_exposure_count;
        if (tmp.decl_count > 0u) {
            tmp.decls = (host_decl *)calloc((size_t)tmp.decl_count,
                                            sizeof(*tmp.decls));
            if (tmp.decls == NULL) {
                err = host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_DEPS_HOST_DETAIL_CAPACITY);
                host->stats.registration_rejects += 1u;
                goto done;
            }
        }
        if (tmp.exposure_count > 0u) {
            tmp.exposures = (host_exposure *)calloc((size_t)tmp.exposure_count,
                                                    sizeof(*tmp.exposures));
            if (tmp.exposures == NULL) {
                free(tmp.decls);
                err = host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_DEPS_HOST_DETAIL_CAPACITY);
                host->stats.registration_rejects += 1u;
                goto done;
            }
        }
        for (i = 0u; i < tmp.decl_count; ++i) {
            err = host_copy_decl(&tmp.decls[i], &ext->dependency_decls[i],
                                 diag);
            if (err != LV_OK) {
                free(tmp.decls);
                free(tmp.exposures);
                host->stats.registration_rejects += 1u;
                goto done;
            }
        }
        for (i = 0u; i < tmp.exposure_count; ++i) {
            err = host_copy_exposure(&tmp.exposures[i],
                                     &ext->service_exposures[i], diag);
            if (err != LV_OK) {
                free(tmp.decls);
                free(tmp.exposures);
                host->stats.registration_rejects += 1u;
                goto done;
            }
        }
        if (ext->compensation != NULL) {
            err = host_validate_comp(&tmp.comp, ext->compensation, rec.hooks,
                                     diag);
            if (err != LV_OK) {
                free(tmp.decls);
                free(tmp.exposures);
                host->stats.registration_rejects += 1u;
                goto done;
            }
            tmp.has_comp = 1;
            tmp.instance_state = instance_state;
        }
    }
    err = host_map_declarations(host, &tmp, diag);
    if (err != LV_OK) {
        free(tmp.decls);
        free(tmp.exposures);
        free(tmp.mapped_edge_ids);
        free(tmp.mapped_edge_gens);
        host->stats.registration_rejects += 1u;
        goto done;
    }
    for (i = 0u; i < host->max_extensions; ++i) {
        if (host->regs[i].used == 0) {
            slot = i;
            break;
        }
    }
    if (slot == UINT32_MAX) {
        err = host_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DEPS_HOST_DETAIL_CAPACITY);
        free(tmp.decls);
        free(tmp.exposures);
        free(tmp.mapped_edge_ids);
        free(tmp.mapped_edge_gens);
        host->stats.registration_rejects += 1u;
        goto done;
    }
    host->regs[slot] = tmp;
    host->used += 1u;
    host->stats.registrations += 1u;
    host->stats.declarations_total += (uint64_t)tmp.decl_count;
    host->stats.declarations_mapped += (uint64_t)tmp.mapped_count;
    host->stats.exposures_total += (uint64_t)tmp.exposure_count;
    host_ok(diag);
    err = LV_OK;
done:
    (void)pthread_mutex_unlock(&host->lock);
    return err;
}

lv_err lvmps_deps_host_unregister(lv_deps_host *host, uint64_t load_id,
                                  lv_diag *diag)
{
    lv_err err = LV_OK;
    host_reg *reg;
    uint32_t i;

    if (host == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&host->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(host, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    if (reg->busy != 0) {
        err = host_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_BUSY);
        goto done;
    }
    if (host->deps != NULL && reg->mapped_count > 0u) {
        for (i = 0u; i < reg->mapped_count; ++i) {
            lv_dep_edge_withdraw wr;
            lv_err werr;
            memset(&wr, 0, sizeof(wr));
            wr.struct_size = (uint32_t)sizeof(wr);
            wr.edge_id = reg->mapped_edge_ids[i];
            wr.expected_edge_gen = reg->mapped_edge_gens[i];
            wr.reason = LV_REASON_NONE;
            if (host->deps->withdraw_edge == NULL) {
                err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_DEPS_HOST_DETAIL_UNAVAILABLE);
                goto done;
            }
            werr = host->deps->withdraw_edge(host->deps->ctx, &wr, NULL, diag);
            if (werr != LV_OK && werr != LV_E_STALE_HANDLE) {
                err = werr;
                goto done;
            }
        }
    }
    free(reg->decls);
    free(reg->exposures);
    free(reg->mapped_edge_ids);
    free(reg->mapped_edge_gens);
    memset(reg, 0, sizeof(*reg));
    host->used -= 1u;
    host->stats.unregistrations += 1u;
    host_ok(diag);
done:
    (void)pthread_mutex_unlock(&host->lock);
    return err;
}

/* ------------------------------------------------------------- queries */

static void host_fill_info(const host_reg *reg, lv_deps_host_plugin_info *out)
{
    memset(out, 0, sizeof(*out));
    out->load_id = reg->load_id;
    out->cell = reg->cell;
    memcpy(out->plugin_id, reg->plugin_id, sizeof(out->plugin_id));
    out->plugin_id_hash = reg->plugin_id_hash;
    out->plugin_version = reg->plugin_version;
    out->dependency_decl_count = reg->decl_count;
    out->service_exposure_count = reg->exposure_count;
    out->has_compensation = reg->has_comp != 0 ? 1u : 0u;
    out->mapped_edge_count = reg->mapped_count;
}

lv_err lvmps_deps_host_get_plugin(const lv_deps_host *host, uint64_t load_id,
                                  lv_deps_host_plugin_info *out,
                                  lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    host_reg *reg;
    lv_err err = LV_OK;
    if (h == NULL || out == NULL || load_id == 0u) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(h, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
    } else {
        host_fill_info(reg, out);
        host_ok(diag);
    }
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_deps_host_list_plugins(const lv_deps_host *host,
                                    lv_deps_host_plugin_info *out,
                                    size_t cap, size_t *out_count,
                                    lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    lv_err err = LV_OK;
    size_t total = 0u;
    size_t filled = 0u;
    uint32_t i;
    if (h == NULL || out_count == NULL || (cap > 0u && out == NULL)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    for (i = 0u; i < h->max_extensions; ++i) {
        if (h->regs[i].used == 0) {
            continue;
        }
        if (filled < cap) {
            host_fill_info(&h->regs[i], &out[filled]);
            filled += 1u;
        }
        total += 1u;
    }
    *out_count = total;
    if (filled < total) {
        err = host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_DEP_DETAIL_LIST);
    } else {
        host_ok(diag);
    }
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

static void host_export_decl(const host_decl *d, lv_dep_plugin_decl *out)
{
    *out = d->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    out->role = d->role;
    out->service_key = d->service_key;
    out->protocol.protocol_id = d->protocol_id;
    out->required_capabilities =
        d->rec.required_capability_count > 0u ? d->req_ptrs : NULL;
    out->optional_capabilities =
        d->rec.optional_capability_count > 0u ? d->opt_ptrs : NULL;
}

static void host_export_exposure(const host_exposure *e,
                                 lv_service_exposure *out)
{
    *out = e->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    out->service_key = e->service_key;
    out->protocol.protocol_id = e->protocol_id;
    out->capabilities = e->rec.capability_count > 0u ? e->cap_ptrs : NULL;
}

lv_err lvmps_deps_host_list_declarations(const lv_deps_host *host,
                                         uint64_t load_id,
                                         lv_dep_plugin_decl *out, size_t cap,
                                         size_t *out_count, lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    host_reg *reg;
    lv_err err = LV_OK;
    size_t filled = 0u;
    uint32_t i;
    if (h == NULL || out_count == NULL || (cap > 0u && out == NULL)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(h, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    *out_count = (size_t)reg->decl_count;
    for (i = 0u; i < reg->decl_count && filled < cap; ++i) {
        host_export_decl(&reg->decls[i], &out[filled]);
        filled += 1u;
    }
    if (filled < (size_t)reg->decl_count) {
        err = host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_DEP_DETAIL_LIST);
    } else {
        host_ok(diag);
    }
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_deps_host_list_exposures(const lv_deps_host *host,
                                      uint64_t load_id,
                                      lv_service_exposure *out, size_t cap,
                                      size_t *out_count, lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    host_reg *reg;
    lv_err err = LV_OK;
    size_t filled = 0u;
    uint32_t i;
    if (h == NULL || out_count == NULL || (cap > 0u && out == NULL)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(h, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    *out_count = (size_t)reg->exposure_count;
    for (i = 0u; i < reg->exposure_count && filled < cap; ++i) {
        host_export_exposure(&reg->exposures[i], &out[filled]);
        filled += 1u;
    }
    if (filled < (size_t)reg->exposure_count) {
        err = host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_DEP_DETAIL_LIST);
    } else {
        host_ok(diag);
    }
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

lv_err lvmps_deps_host_exposure_publication(
    const lv_deps_host *host, uint64_t load_id, uint32_t exposure_index,
    const lv_deps_exposure_binding *binding,
    lv_dep_provider_publication *out, lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    host_reg *reg;
    const host_exposure *ex;
    lv_err err = LV_OK;
    lv_dep_provider_publication pub;

    if (h == NULL || binding == NULL || out == NULL ||
        !host_out_size_ok(out->struct_size, sizeof(*out))) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (binding->struct_size != (uint32_t)sizeof(*binding) ||
        (binding->flags &
         ~(uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED) != 0u ||
        binding->provider_gen == 0u || binding->reserved != 0u ||
        binding->reserved2 != 0u || binding->reserved3 != 0u ||
        !host_evidence_ok(&binding->evidence)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(h, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    if (exposure_index >= reg->exposure_count) {
        err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DEPS_HOST_DETAIL_ARGS);
        goto done;
    }
    ex = &reg->exposures[exposure_index];
    memset(&pub, 0, sizeof(pub));
    pub.struct_size = (uint32_t)sizeof(pub);
    pub.flags = binding->flags;
    pub.realm = ex->rec.realm;
    pub.service_key = ex->service_key;
    pub.protocol.protocol_id = ex->protocol_id;
    pub.protocol.protocol_version = ex->rec.protocol.protocol_version;
    pub.protocol.content_hash = ex->rec.protocol.content_hash;
    pub.protocol.interface_hash = ex->rec.protocol.interface_hash;
    pub.provider_kind = ex->rec.provider_kind;
    pub.provider = reg->cell;
    pub.provider_gen = binding->provider_gen;
    pub.slot_id = binding->slot_id;
    pub.slot_epoch = binding->slot_epoch;
    if (ex->rec.provider_kind == (uint32_t)LV_DEP_PLUGIN_PROVIDER_DIRECT) {
        if (binding->backend.realm != 0u ||
            binding->backend.instance != 0u ||
            binding->backend.generation != 0u ||
            binding->backend_gen != 0u || binding->backend_visible != 0u ||
            binding->flags != 0u) {
            err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DEPS_HOST_DETAIL_ARGS);
            goto done;
        }
    } else {
        int backend_nonzero = lvmps_cell_id_valid(binding->backend) != 0;
        if (backend_nonzero != 0 &&
            binding->backend_gen == 0u) {
            err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DEPS_HOST_DETAIL_ARGS);
            goto done;
        }
        if (backend_nonzero == 0 &&
            (binding->backend_gen != 0u ||
             binding->backend_visible != 0u)) {
            err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DEPS_HOST_DETAIL_ARGS);
            goto done;
        }
        if (binding->backend_visible != 0u &&
            binding->backend_visible != 1u) {
            err = host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DEPS_HOST_DETAIL_ARGS);
            goto done;
        }
        pub.backend = binding->backend;
        pub.backend_gen = binding->backend_gen;
        pub.backend_visible = binding->backend_visible;
    }
    pub.capability_count = ex->rec.capability_count;
    pub.capabilities =
        ex->rec.capability_count > 0u ? ex->cap_ptrs : NULL;
    pub.op = binding->op;
    pub.actor = binding->actor;
    pub.evidence = binding->evidence;
    *out = pub;
    host_ok(diag);
done:
    (void)pthread_mutex_unlock(&h->lock);
    return err;
}

/* ------------------------------------------------ compensation routing */

static int comp_request_ok(const lv_compensation_request *req)
{
    if (req == NULL || req->struct_size != (uint32_t)sizeof(*req) ||
        req->flags != 0u || req->reserved != 0u || req->reserved2 != 0u ||
        req->reserved3 != 0u || req->reserved4 != 0u ||
        req->reserved5 != 0u || !host_evidence_ok(&req->evidence)) {
        return 0;
    }
    if (req->target.len > HOST_MAX_SLICE ||
        req->external_ref.len > HOST_MAX_SLICE ||
        req->idempotency_key.len > HOST_MAX_SLICE) {
        return 0;
    }
    if ((req->target.len > 0u && req->target.ptr == NULL) ||
        (req->external_ref.len > 0u && req->external_ref.ptr == NULL) ||
        (req->idempotency_key.len > 0u &&
         req->idempotency_key.ptr == NULL)) {
        return 0;
    }
    if ((req->target.len == 0u) != (req->target_codec == 0u)) {
        return 0;
    }
    if (req->target.len > 0u && req->target_codec != 1u) {
        return 0;
    }
    if ((req->external_ref.len == 0u) != (req->external_ref_codec == 0u)) {
        return 0;
    }
    if (req->external_ref.len > 0u && req->external_ref_codec != 1u) {
        return 0;
    }
    if ((req->idempotency_key.len == 0u) !=
        (req->idempotency_codec == 0u)) {
        return 0;
    }
    if (req->idempotency_key.len > 0u && req->idempotency_codec != 1u) {
        return 0;
    }
    return 1;
}

typedef struct comp_counts {
    uint64_t calls;
    uint64_t queries;
    uint64_t verifies;
    uint64_t verify_passed;
    uint64_t compensated;
    uint64_t pending;
    uint64_t refused;
    uint64_t failed;
    uint64_t unavailable;
} comp_counts;

static int comp_call_query(const lv_compensation_ops *c, void *state,
                           const lv_compensation_request *req,
                           lv_compensation_query_result *q,
                           comp_counts *cc, lv_err *out_err)
{
    lv_err rc;
    lv_diag qd;
    memset(q, 0, sizeof(*q));
    q->struct_size = (uint32_t)sizeof(*q);
    lvmps_diag_clear(&qd);
    cc->queries += 1u;
    rc = c->query(state, req, q, &qd);
    if (rc != LV_OK) {
        *out_err = rc;
        return 0;
    }
    if (!host_out_size_ok(q->struct_size, sizeof(*q)) ||
        q->status != LV_OK) {
        *out_err = q->status != LV_OK ? q->status : LV_E_TYPE_MISMATCH;
        return 0;
    }
    return 1;
}

static int comp_call_compensate(const lv_compensation_ops *c, void *state,
                                const lv_compensation_request *req,
                                lv_compensation_result *r, comp_counts *cc,
                                lv_err *out_err)
{
    lv_err rc;
    lv_diag rd;
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    lvmps_diag_clear(&rd);
    cc->calls += 1u;
    rc = c->compensate(state, req, r, &rd);
    *out_err = rc;
    if (rc != LV_OK) {
        return 0;
    }
    if (!host_out_size_ok(r->struct_size, sizeof(*r))) {
        *out_err = LV_E_TYPE_MISMATCH;
        return 0;
    }
    if (r->status != LV_OK) {
        *out_err = r->status;
        return 0;
    }
    return 1;
}

static int comp_call_verify(const lv_compensation_ops *c, void *state,
                            const lv_compensation_request *req,
                            lv_compensation_verify_result *v,
                            comp_counts *cc, lv_err *out_err)
{
    lv_err rc;
    lv_diag vd;
    if (c->verify == NULL) {
        return 0;
    }
    memset(v, 0, sizeof(*v));
    v->struct_size = (uint32_t)sizeof(*v);
    lvmps_diag_clear(&vd);
    cc->verifies += 1u;
    rc = c->verify(state, req, v, &vd);
    *out_err = rc;
    if (rc != LV_OK) {
        return 0;
    }
    if (!host_out_size_ok(v->struct_size, sizeof(*v)) ||
        v->status != LV_OK || v->verified != 1u) {
        *out_err = v->status != LV_OK ? v->status : LV_E_NOT_READY;
        return 0;
    }
    cc->verify_passed += 1u;
    return 1;
}

static void comp_result_unknown(lv_compensation_result *out, lv_err err,
                                lv_reason reason)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN;
    out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    out->status = err;
    out->reason = reason;
}

lv_err lvmps_deps_host_compensate(lv_deps_host *host, uint64_t load_id,
                                  const lv_compensation_request *request,
                                  lv_compensation_result *out,
                                  lv_diag *diag)
{
    host_reg *reg;
    lv_compensation_ops comp;
    void *instance_state;
    comp_counts cc;
    lv_compensation_result fin;
    lv_compensation_query_result q;
    lv_compensation_result cr;
    lv_compensation_verify_result vr;
    lv_err err = LV_OK;
    lv_err last_err = LV_OK;
    lv_reason last_reason = LV_REASON_NONE;
    uint32_t attempts = 0u;
    uint32_t max_attempts;
    uint32_t caps;
    uint32_t out_attempts = 0u;
    int q_ok;
    int done = 0;

    if (host == NULL || out == NULL ||
        !host_out_size_ok(out->struct_size, sizeof(*out))) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (!comp_request_ok(request)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    memset(&fin, 0, sizeof(fin));
    fin.struct_size = (uint32_t)sizeof(fin);
    fin.outcome = (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN;
    fin.state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    memset(&cc, 0, sizeof(cc));
    if (pthread_mutex_lock(&host->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(host, load_id);
    if (reg == NULL) {
        host->stats.compensation_unavailable += 1u;
        (void)pthread_mutex_unlock(&host->lock);
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        comp_result_unknown(out, err, LV_REASON_HANDLE_STALE);
        return err;
    }
    if (reg->has_comp == 0) {
        host->stats.compensation_unavailable += 1u;
        (void)pthread_mutex_unlock(&host->lock);
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE);
        comp_result_unknown(out, err, LV_REASON_NOT_READY);
        return err;
    }
    if (reg->busy != 0) {
        host->stats.reentrant_rejects += 1u;
        (void)pthread_mutex_unlock(&host->lock);
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_REENTRANT);
        comp_result_unknown(out, err, LV_REASON_NOT_READY);
        return err;
    }
    reg->busy = 1;
    comp = reg->comp;
    instance_state = reg->instance_state;
    (void)pthread_mutex_unlock(&host->lock);

    caps = comp.caps;
    max_attempts = 1u + (comp.max_retries > LVMPS_DEPS_HOST_MAX_RETRIES
                             ? LVMPS_DEPS_HOST_MAX_RETRIES
                             : comp.max_retries);
    /* Initial query: unknown starts by observing the target, never by blind
     * retry. COMPENSATED needs evidence (and verification when declared). */
    q_ok = comp_call_query(&comp, instance_state, request, &q, &cc, &last_err);
    if (q_ok != 0 && q.state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED) {
        if (host_evidence_present(&q.evidence) != 0) {
            int verified = 1;
            if ((caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) {
                lv_err verr = LV_OK;
                verified = comp_call_verify(&comp, instance_state, request,
                                            &vr, &cc, &verr);
                if (verified == 0) {
                    last_err = verr;
                    last_reason = LV_REASON_NOT_READY;
                }
            }
            if (verified != 0) {
                memset(&fin, 0, sizeof(fin));
                fin.struct_size = (uint32_t)sizeof(fin);
                fin.outcome =
                    (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
                fin.state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
                fin.status = LV_OK;
                fin.reason = (uint32_t)LV_REASON_NONE;
                fin.observed_version = q.observed_version;
                fin.evidence = q.evidence;
                out_attempts = attempts;
                done = 1;
                cc.compensated += 1u;
            }
        } else {
            /* Compensated without evidence is not provable success; never
             * call compensate again. */
            last_err = LV_E_NOT_READY;
            last_reason = LV_REASON_NOT_READY;
            done = 1;
        }
    }
    while (done == 0 && attempts < max_attempts) {
        lv_err cerr = LV_OK;
        int cok;
        if (attempts > 0u) {
            int idem = (caps & (uint32_t)LV_COMPENSATION_CAP_IDEMPOTENT) != 0u;
            int queryable =
                (caps & (uint32_t)LV_COMPENSATION_CAP_QUERYABLE) != 0u;
            if (idem == 0 && queryable == 0) {
                break;
            }
            if (queryable != 0) {
                q_ok = comp_call_query(&comp, instance_state, request, &q,
                                       &cc, &last_err);
                if (q_ok != 0 &&
                    q.state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED) {
                    if (host_evidence_present(&q.evidence) != 0) {
                        int verified = 1;
                        if ((caps &
                             (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) {
                            lv_err verr = LV_OK;
                            verified = comp_call_verify(
                                &comp, instance_state, request, &vr, &cc,
                                &verr);
                            if (verified == 0) {
                                last_err = verr;
                            }
                        }
                        if (verified != 0) {
                            memset(&fin, 0, sizeof(fin));
                            fin.struct_size = (uint32_t)sizeof(fin);
                            fin.outcome = (uint32_t)
                                LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
                            fin.state =
                                (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
                            fin.status = LV_OK;
                            fin.reason = (uint32_t)LV_REASON_NONE;
                            fin.observed_version = q.observed_version;
                            fin.evidence = q.evidence;
                            done = 1;
                            cc.compensated += 1u;
                            break;
                        }
                    } else {
                        last_err = LV_E_NOT_READY;
                        break;
                    }
                }
                if (idem == 0) {
                    int not_compensated =
                        q_ok != 0 &&
                        (q.state ==
                             (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED ||
                         q.state ==
                             (uint32_t)LV_COMPENSATION_STATE_APPLIED);
                    if (not_compensated == 0) {
                        break;
                    }
                }
            }
        }
        cok = comp_call_compensate(&comp, instance_state, request, &cr, &cc,
                                   &cerr);
        attempts += 1u;
        out_attempts = attempts;
        if (cok != 0) {
            uint32_t outcome = cr.outcome;
            if (outcome == (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED ||
                outcome == (uint32_t)LV_COMPENSATION_OUTCOME_FAILED) {
                fin = cr;
                fin.struct_size = (uint32_t)sizeof(fin);
                if (outcome == (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED) {
                    cc.refused += 1u;
                } else {
                    cc.failed += 1u;
                }
                done = 1;
                break;
            }
            if (outcome == (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED ||
                outcome ==
                    (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED) {
                int have_ev = host_evidence_present(&cr.evidence) != 0;
                lv_evidence ev = cr.evidence;
                uint64_t observed = cr.observed_version;
                if (have_ev == 0 && (caps & (uint32_t)
                                              LV_COMPENSATION_CAP_QUERYABLE) !=
                                        0u) {
                    lv_err qerr = LV_OK;
                    int qok2 = comp_call_query(&comp, instance_state, request,
                                               &q, &cc, &qerr);
                    if (qok2 != 0 &&
                        q.state ==
                            (uint32_t)LV_COMPENSATION_STATE_COMPENSATED &&
                        host_evidence_present(&q.evidence) != 0) {
                        have_ev = 1;
                        ev = q.evidence;
                        observed = q.observed_version;
                    }
                }
                if (have_ev == 0) {
                    last_err = LV_E_NOT_READY;
                    last_reason = LV_REASON_NOT_READY;
                    break;
                }
                if ((caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) {
                    lv_err verr = LV_OK;
                    int verified = comp_call_verify(&comp, instance_state,
                                                    request, &vr, &cc,
                                                    &verr);
                    if (verified == 0) {
                        last_err = verr;
                        last_reason = LV_REASON_NOT_READY;
                        break;
                    }
                }
                memset(&fin, 0, sizeof(fin));
                fin.struct_size = (uint32_t)sizeof(fin);
                fin.outcome = outcome;
                fin.state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
                fin.status = LV_OK;
                fin.reason = (uint32_t)LV_REASON_NONE;
                fin.observed_version = observed;
                fin.evidence = ev;
                fin.retry_after_ns = cr.retry_after_ns;
                cc.compensated += 1u;
                done = 1;
                break;
            }
            /* PENDING/UNKNOWN/NONE or an unknown outcome: responsibility is
             * retained; retry only when idempotent or a query permits it. */
            last_err = cr.status != LV_OK ? cr.status : LV_OK;
            last_reason = (lv_reason)cr.reason;
            fin = cr;
            fin.struct_size = (uint32_t)sizeof(fin);
            if (cr.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_PENDING ||
                cr.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN ||
                cr.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_NONE) {
                fin.outcome = cr.outcome ==
                                      (uint32_t)LV_COMPENSATION_OUTCOME_PENDING
                                  ? (uint32_t)
                                        LV_COMPENSATION_OUTCOME_PENDING
                                  : (uint32_t)
                                        LV_COMPENSATION_OUTCOME_UNKNOWN;
                fin.state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
            } else {
                fin.outcome =
                    (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN;
                fin.state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
                last_err = LV_E_NOT_READY;
            }
            if ((caps & (uint32_t)LV_COMPENSATION_CAP_IDEMPOTENT) == 0u &&
                (caps & (uint32_t)LV_COMPENSATION_CAP_QUERYABLE) == 0u) {
                break;
            }
        } else {
            /* Non-OK callback status: never compensated; query may recover. */
            last_err = cerr;
            last_reason = (lv_reason)cr.reason;
            if ((caps & (uint32_t)LV_COMPENSATION_CAP_QUERYABLE) != 0u) {
                lv_err qerr = LV_OK;
                int qok2 = comp_call_query(&comp, instance_state, request, &q,
                                           &cc, &qerr);
                if (qok2 != 0 &&
                    q.state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED &&
                    host_evidence_present(&q.evidence) != 0) {
                    int verified = 1;
                    if ((caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) {
                        lv_err verr = LV_OK;
                        verified = comp_call_verify(&comp, instance_state,
                                                    request, &vr, &cc,
                                                    &verr);
                    }
                    if (verified != 0) {
                        memset(&fin, 0, sizeof(fin));
                        fin.struct_size = (uint32_t)sizeof(fin);
                        fin.outcome = (uint32_t)
                            LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
                        fin.state =
                            (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
                        fin.status = LV_OK;
                        fin.reason = (uint32_t)LV_REASON_NONE;
                        fin.observed_version = q.observed_version;
                        fin.evidence = q.evidence;
                        cc.compensated += 1u;
                        done = 1;
                        break;
                    }
                }
            }
            if ((caps & (uint32_t)LV_COMPENSATION_CAP_IDEMPOTENT) == 0u) {
                break;
            }
        }
    }
    if (done == 0) {
        /* Final look: if a queryable adapter now reports COMPENSATED with
         * evidence, accept it (with verification when declared). */
        if ((caps & (uint32_t)LV_COMPENSATION_CAP_QUERYABLE) != 0u) {
            lv_err qerr = LV_OK;
            int qok2 = comp_call_query(&comp, instance_state, request, &q,
                                       &cc, &qerr);
            if (qok2 != 0 &&
                q.state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED &&
                host_evidence_present(&q.evidence) != 0) {
                int verified = 1;
                if ((caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u) {
                    lv_err verr = LV_OK;
                    verified = comp_call_verify(&comp, instance_state,
                                                request, &vr, &cc, &verr);
                }
                if (verified != 0) {
                    memset(&fin, 0, sizeof(fin));
                    fin.struct_size = (uint32_t)sizeof(fin);
                    fin.outcome = (uint32_t)
                        LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
                    fin.state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
                    fin.status = LV_OK;
                    fin.reason = (uint32_t)LV_REASON_NONE;
                    fin.observed_version = q.observed_version;
                    fin.evidence = q.evidence;
                    cc.compensated += 1u;
                    done = 1;
                }
            }
        }
    }
    if (done == 0) {
        if (fin.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN ||
            fin.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_NONE) {
            /* keep unknown if no result was ever produced */
        }
        if (fin.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_PENDING) {
            cc.pending += 1u;
        } else if (fin.outcome ==
                   (uint32_t)LV_COMPENSATION_OUTCOME_UNKNOWN) {
            cc.pending += 1u;
        }
        fin.status = last_err;
        fin.reason = (uint32_t)last_reason;
        err = (last_err != LV_OK) ? last_err : LV_E_NOT_READY;
        if (err == LV_OK) {
            err = LV_E_NOT_READY;
        }
        host_fail(diag, err, last_reason != LV_REASON_NONE
                                ? last_reason
                                : LV_REASON_NOT_READY,
                  (caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) != 0u &&
                          attempts > 0u
                      ? LVMPS_DEPS_HOST_DETAIL_COMP_UNVERIFIED
                      : LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE);
    } else {
        err = LV_OK;
        host_ok(diag);
    }
    if (pthread_mutex_lock(&host->lock) == 0) {
        host_reg *again = host_find(host, load_id);
        if (again != NULL) {
            again->busy = 0;
        }
        host->stats.compensation_calls += cc.calls;
        host->stats.compensation_compensated += cc.compensated;
        host->stats.compensation_pending += cc.pending;
        host->stats.compensation_refused += cc.refused;
        host->stats.compensation_failed += cc.failed;
        host->stats.query_calls += cc.queries;
        host->stats.verify_calls += cc.verifies;
        host->stats.verify_passed += cc.verify_passed;
        (void)pthread_mutex_unlock(&host->lock);
    }
    (void)out_attempts;
    *out = fin;
    return err;
}

lv_err lvmps_deps_host_query_compensation(
    lv_deps_host *host, uint64_t load_id,
    const lv_compensation_request *request,
    lv_compensation_query_result *out, lv_diag *diag)
{
    host_reg *reg;
    lv_compensation_ops comp;
    void *instance_state;
    lv_err err = LV_OK;
    lv_err cerr = LV_OK;
    lv_diag cd;
    lv_compensation_query_result q;

    if (host == NULL || out == NULL ||
        !host_out_size_ok(out->struct_size, sizeof(*out))) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    out->status = LV_E_NOT_READY;
    out->reason = LV_REASON_NOT_READY;
    if (!comp_request_ok(request)) {
        out->status = LV_E_INTERNAL;
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&host->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(host, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    if (reg->has_comp == 0) {
        host->stats.compensation_unavailable += 1u;
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE);
        goto done;
    }
    if (reg->busy != 0) {
        host->stats.reentrant_rejects += 1u;
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_REENTRANT);
        goto done;
    }
    reg->busy = 1;
    comp = reg->comp;
    instance_state = reg->instance_state;
    (void)pthread_mutex_unlock(&host->lock);
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    lvmps_diag_clear(&cd);
    cerr = comp.query(instance_state, request, &q, &cd);
    if (pthread_mutex_lock(&host->lock) == 0) {
        host_reg *again = host_find(host, load_id);
        if (again != NULL) {
            again->busy = 0;
        }
        host->stats.query_calls += 1u;
        (void)pthread_mutex_unlock(&host->lock);
    }
    if (cerr != LV_OK || q.status != LV_OK ||
        !host_out_size_ok(q.struct_size, sizeof(q))) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
        out->status = cerr != LV_OK ? cerr : q.status;
        if (out->status == LV_OK) {
            out->status = LV_E_NOT_READY;
        }
        out->reason = LV_REASON_NOT_READY;
        return host_fail(diag, out->status, LV_REASON_NOT_READY,
                         LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE);
    }
    *out = q;
    out->struct_size = (uint32_t)sizeof(*out);
    host_ok(diag);
    return LV_OK;
done:
    (void)pthread_mutex_unlock(&host->lock);
    return err;
}

lv_err lvmps_deps_host_verify_compensation(
    lv_deps_host *host, uint64_t load_id,
    const lv_compensation_request *request,
    lv_compensation_verify_result *out, lv_diag *diag)
{
    host_reg *reg;
    lv_compensation_ops comp;
    void *instance_state;
    lv_err err = LV_OK;
    lv_err cerr = LV_OK;
    lv_diag cd;
    lv_compensation_verify_result v;

    if (host == NULL || out == NULL ||
        !host_out_size_ok(out->struct_size, sizeof(*out))) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    out->status = LV_E_NOT_READY;
    out->reason = LV_REASON_NOT_READY;
    if (!comp_request_ok(request)) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&host->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    reg = host_find(host, load_id);
    if (reg == NULL) {
        err = host_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DEPS_HOST_DETAIL_UNKNOWN);
        goto done;
    }
    if (reg->has_comp == 0 ||
        (reg->comp.caps & (uint32_t)LV_COMPENSATION_CAP_VERIFY) == 0u ||
        reg->comp.verify == NULL) {
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_COMP_UNAVAILABLE);
        goto done;
    }
    if (reg->busy != 0) {
        host->stats.reentrant_rejects += 1u;
        err = host_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DEPS_HOST_DETAIL_REENTRANT);
        goto done;
    }
    reg->busy = 1;
    comp = reg->comp;
    instance_state = reg->instance_state;
    (void)pthread_mutex_unlock(&host->lock);
    memset(&v, 0, sizeof(v));
    v.struct_size = (uint32_t)sizeof(v);
    lvmps_diag_clear(&cd);
    cerr = comp.verify(instance_state, request, &v, &cd);
    if (pthread_mutex_lock(&host->lock) == 0) {
        host_reg *again = host_find(host, load_id);
        if (again != NULL) {
            again->busy = 0;
        }
        host->stats.verify_calls += 1u;
        if (cerr == LV_OK && v.status == LV_OK && v.verified == 1u) {
            host->stats.verify_passed += 1u;
        }
        (void)pthread_mutex_unlock(&host->lock);
    }
    if (cerr != LV_OK || v.status != LV_OK || v.verified != 1u ||
        !host_out_size_ok(v.struct_size, sizeof(v))) {
        out->verified = 0u;
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
        out->status = cerr != LV_OK ? cerr : (v.status != LV_OK ? v.status
                                                               : LV_E_NOT_READY);
        if (out->status == LV_OK) {
            out->status = LV_E_NOT_READY;
        }
        out->reason = LV_REASON_NOT_READY;
        return host_fail(diag, out->status, LV_REASON_NOT_READY,
                         LVMPS_DEPS_HOST_DETAIL_COMP_UNVERIFIED);
    }
    *out = v;
    out->struct_size = (uint32_t)sizeof(*out);
    host_ok(diag);
    return LV_OK;
done:
    (void)pthread_mutex_unlock(&host->lock);
    return err;
}

lv_err lvmps_deps_host_stats(const lv_deps_host *host, lv_deps_host_stats *out,
                             lv_diag *diag)
{
    lv_deps_host *h = (lv_deps_host *)host;
    if (h == NULL || out == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&h->lock) != 0) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    *out = h->stats;
    (void)pthread_mutex_unlock(&h->lock);
    host_ok(diag);
    return LV_OK;
}

/* ----------------------------------------------------------- create/free */

lv_err lvmps_deps_host_create(const lv_deps_host_config *cfg,
                              lv_deps_host **out, lv_diag *diag)
{
    lv_deps_host *h;
    uint32_t max_ext;
    if (out == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    *out = NULL;
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->resolve == NULL) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_CONFIG);
    }
    max_ext = cfg->max_extensions != 0u ? cfg->max_extensions
                                        : LVMPS_DEPS_HOST_MAX_EXTENSIONS;
    if (max_ext > LVMPS_DEPS_HOST_HARD_EXTENSIONS) {
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_CONFIG);
    }
    h = (lv_deps_host *)calloc(1u, sizeof(*h));
    if (h == NULL) {
        return host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEPS_HOST_DETAIL_CAPACITY);
    }
    h->regs = (host_reg *)calloc((size_t)max_ext, sizeof(*h->regs));
    if (h->regs == NULL) {
        free(h);
        return host_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         LVMPS_DEPS_HOST_DETAIL_CAPACITY);
    }
    if (pthread_mutex_init(&h->lock, NULL) != 0) {
        free(h->regs);
        free(h);
        return host_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEPS_HOST_DETAIL_ARGS);
    }
    h->resolve = cfg->resolve;
    h->resolve_ctx = cfg->resolve_ctx;
    h->deps = cfg->deps;
    h->deps_ctx = cfg->deps_ctx;
    h->max_extensions = max_ext;
    *out = h;
    host_ok(diag);
    return LV_OK;
}

void lvmps_deps_host_destroy(lv_deps_host *host)
{
    uint32_t i;
    if (host == NULL) {
        return;
    }
    for (i = 0u; i < host->max_extensions; ++i) {
        free(host->regs[i].decls);
        free(host->regs[i].exposures);
        free(host->regs[i].mapped_edge_ids);
        free(host->regs[i].mapped_edge_gens);
    }
    free(host->regs);
    (void)pthread_mutex_destroy(&host->lock);
    free(host);
}
