/* lv-MPS v1.11 kplug.deps implementation: catalog, resolution, service.
 *
 * Implements lvmps_deps_ops_v1 (kernel/deps.h) over the shared internal state
 * declared in internal/deps/deps_internal.h. Views/publish/retiring live in
 * src/v111/kernel/views/views_store.c; incremental refresh and cycle analysis
 * live in src/v111/kernel/deps/deps_refresh.c; the user-plugin extension host
 * lives in src/v111/kernel/deps/deps_plugin_host.c.
 *
 * No plugin callbacks are invoked by any operation; every operation holds the
 * instance mutex and is linearizable. There is no bare-name resolution: every
 * edge/publication/resolve/refresh/query carries a non-zero logical realm.
 * Dependency availability is never authority.
 *
 * ASCII-only by contract.
 */
#include "internal/deps/deps_internal.h"

#include <stdlib.h>
#include <string.h>

#define DEPS_COMPONENT "kplug.deps"
#define DEPS_COMPONENT_VERSION 1u
#define DEPS_EDGE_FLAGS_ALLOWED                                          \
    ((uint32_t)LV_DEP_EDGE_FLAG_REQUIRED |                               \
     (uint32_t)LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE |                     \
     (uint32_t)LV_DEP_EDGE_FLAG_PIN_PROVIDER |                           \
     (uint32_t)LV_DEP_EDGE_FLAG_PIN_BACKEND)
#define DEPS_PROVIDER_FLAGS_ALLOWED ((uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED)

/* ------------------------------------------------------------ diagnostics */

lv_err deps_fail(lv_deps_service *st, lv_diag *diag, lv_err err,
                 lv_reason reason, const char *detail, uint32_t counter)
{
    if (st != NULL) {
        switch (counter) {
        case DEPS_CNT_ARGS:
            st->counters.args_rejects += 1u;
            break;
        case DEPS_CNT_CAPACITY:
            st->counters.capacity_rejects += 1u;
            break;
        case DEPS_CNT_STALE_EPOCH:
            st->counters.stale_epoch_rejects += 1u;
            break;
        case DEPS_CNT_STALE_PROVIDER:
            st->counters.stale_provider_rejects += 1u;
            break;
        case DEPS_CNT_NONE:
        default:
            break;
        }
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = DEPS_COMPONENT;
        diag->component_version = DEPS_COMPONENT_VERSION;
        diag->detail = detail;
    }
    return err;
}

void deps_ok(lv_diag *diag)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
}

static int deps_out_size_ok(uint32_t size, size_t want)
{
    return size == 0u || size == (uint32_t)want;
}

/* --------------------------------------------------------------- strings */

int deps_name_valid(const char *s, size_t maxlen)
{
    size_t n;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    return n >= 1u && n <= maxlen;
}

static int deps_copy_name(char *dst, size_t cap, const char *src, size_t maxlen)
{
    size_t n;
    if (dst == NULL || cap == 0u || !deps_name_valid(src, maxlen)) {
        return 0;
    }
    n = strlen(src);
    if (n + 1u > cap) {
        return 0;
    }
    memcpy(dst, src, n + 1u);
    return 1;
}

static int deps_caps_input_ok(const char *const *caps, uint32_t count)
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
        if (!deps_name_valid(caps[i], LVMPS_DEP_CAPABILITY_NAME_MAX)) {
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

static int deps_caps_overlap(const char *const *a, uint32_t na,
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

/* -------------------------------------------------------------- evidence */

int deps_evidence_input_ok(const lv_evidence *ev)
{
    if (ev == NULL) {
        return 0;
    }
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (ev->len > LVMPS_DEPS_MAX_EVIDENCE) {
        return 0;
    }
    if (ev->len > 0u && ev->data == NULL) {
        return 0;
    }
    return 1;
}

static void deps_evidence_copy(deps_evidence *dst, const lv_evidence *src)
{
    memset(dst, 0, sizeof(*dst));
    dst->kind = src->kind;
    dst->version = src->version;
    dst->len = src->len;
    dst->digest = src->digest;
    dst->flags = src->flags;
    if (src->len > 0u && src->data != NULL) {
        memcpy(dst->data, src->data, src->len);
    }
}

static void deps_evidence_export(lv_evidence *out, const deps_evidence *src)
{
    memset(out, 0, sizeof(*out));
    out->kind = src->kind;
    out->version = src->version;
    out->data = src->len > 0u ? src->data : NULL;
    out->len = src->len;
    out->digest = src->digest;
    out->flags = src->flags;
    out->reserved = 0u;
}

static int deps_evidence_present(const lv_evidence *ev)
{
    return ev != NULL && ev->kind != (uint32_t)LV_EVIDENCE_NONE &&
           (ev->len > 0u || ev->digest != 0u);
}

/* ------------------------------------------------------------- lookups */

lv_deps_service *deps_service_from_ctx(void *ctx)
{
    return (lv_deps_service *)ctx;
}

int deps_cell_known(const lv_deps_service *st, lv_cell_id cell)
{
    lv_cell_info info;
    if (!lvmps_cell_id_valid(cell)) {
        return 0;
    }
    if (st->cells == NULL) {
        return 1;
    }
    memset(&info, 0, sizeof(info));
    return lvmps_cell_core_get(st->cells, &cell, &info) == LV_OK;
}

int deps_cell_live(const lv_deps_service *st, lv_cell_id cell)
{
    lv_cell_info info;
    if (st->cells == NULL) {
        return 1;
    }
    memset(&info, 0, sizeof(info));
    if (lvmps_cell_core_get(st->cells, &cell, &info) != LV_OK) {
        return 0;
    }
    return info.state == (uint32_t)LV_CELL_READY ||
           info.state == (uint32_t)LV_CELL_RUNNING;
}

deps_edge *deps_edge_find(lv_deps_service *st, uint64_t edge_id)
{
    uint32_t i;
    for (i = 0u; i < st->max_edges; ++i) {
        if (st->edges[i].used != 0 && st->edges[i].rec.edge_id == edge_id) {
            return &st->edges[i];
        }
    }
    return NULL;
}

deps_provider_slot *deps_provider_find(lv_deps_service *st, uint64_t realm,
                                       const char *service_key)
{
    uint32_t i;
    if (service_key == NULL) {
        return NULL;
    }
    for (i = 0u; i < st->max_providers; ++i) {
        deps_provider_slot *p = &st->providers[i];
        if (p->used != 0 && p->realm == realm &&
            strcmp(p->service_key, service_key) == 0) {
            return p;
        }
    }
    return NULL;
}

deps_view *deps_view_find(lv_deps_service *st, lv_cell_id cell)
{
    uint32_t i;
    for (i = 0u; i < st->max_cells; ++i) {
        deps_view *v = &st->views[i];
        if (v->used != 0 && v->cell.realm == cell.realm &&
            v->cell.instance == cell.instance &&
            v->cell.generation == cell.generation) {
            return v;
        }
    }
    return NULL;
}

deps_view *deps_view_alloc(lv_deps_service *st, lv_cell_id cell)
{
    deps_view *v;
    uint32_t i;
    v = deps_view_find(st, cell);
    if (v != NULL) {
        return v;
    }
    if (st->views_used >= st->max_cells) {
        return NULL;
    }
    for (i = 0u; i < st->max_cells; ++i) {
        if (st->views[i].used == 0) {
            v = &st->views[i];
            memset(v, 0, sizeof(*v));
            v->used = 1;
            v->cell = cell;
            v->status = (uint32_t)LV_VIEW_STATUS_EMPTY;
            v->desired_status = (uint32_t)LV_VIEW_STATUS_EMPTY;
            st->views_used += 1u;
            return v;
        }
    }
    return NULL;
}

uint32_t deps_view_count(const lv_deps_service *st)
{
    return st->views_used;
}

uint32_t deps_declared_count(const lv_deps_service *st, lv_cell_id cell,
                             int required_only)
{
    uint32_t i;
    uint32_t n = 0u;
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used == 0 || e->rec.active == 0u) {
            continue;
        }
        if (e->rec.consumer.realm != cell.realm ||
            e->rec.consumer.instance != cell.instance ||
            e->rec.consumer.generation != cell.generation) {
            continue;
        }
        if (required_only != 0 &&
            (e->rec.flags & (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED) == 0u) {
            continue;
        }
        n += 1u;
    }
    return n;
}

/* ------------------------------------------------------- edge input copy */

static lv_err deps_validate_edge(lv_deps_service *st, const lv_dep_edge *in,
                                 lv_diag *diag)
{
    if (in == NULL) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (in->struct_size != (uint32_t)sizeof(*in) ||
        (in->flags & ~DEPS_EDGE_FLAGS_ALLOWED) != 0u || in->reserved != 0u ||
        in->reserved2 != 0u) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!deps_name_valid(in->protocol.protocol_id,
                         LVMPS_DEP_PROTOCOL_ID_MAX) ||
        in->protocol.content_hash == 0u) {
        return deps_fail(st, diag, LV_E_OUT_OF_SCOPE,
                         LV_REASON_MISSING_COVERAGE,
                         LVMPS_DEP_DETAIL_PROTOCOL_REQUIRED, DEPS_CNT_NONE);
    }
    if (in->realm == 0u || !deps_name_valid(in->role, LVMPS_DEP_ROLE_MAX) ||
        !deps_name_valid(in->service_key, LVMPS_DEP_SERVICE_KEY_MAX)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!deps_caps_input_ok(in->required_capabilities,
                            in->required_capability_count) ||
        !deps_caps_input_ok(in->optional_capabilities,
                            in->optional_capability_count) ||
        deps_caps_overlap(in->required_capabilities,
                          in->required_capability_count,
                          in->optional_capabilities,
                          in->optional_capability_count)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if ((in->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_PROVIDER) != 0u &&
        !lvmps_cell_id_valid(in->required_provider)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if ((in->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_BACKEND) != 0u &&
        !lvmps_cell_id_valid(in->required_backend)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (in->required_provider_gen != 0u &&
        !lvmps_cell_id_valid(in->required_provider)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (in->required_backend_gen != 0u &&
        !lvmps_cell_id_valid(in->required_backend)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!lvmps_cell_id_valid(in->consumer) ||
        !deps_evidence_input_ok(&in->evidence)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!deps_cell_known(st, in->consumer)) {
        return deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                         LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
    }
    return LV_OK;
}

static void deps_edge_fill(deps_edge *slot, const lv_dep_edge *in,
                           uint64_t edge_id, lv_mono_time now)
{
    uint32_t i;
    memset(slot, 0, sizeof(*slot));
    slot->used = 1;
    (void)deps_copy_name(slot->role, sizeof(slot->role), in->role,
                         LVMPS_DEP_ROLE_MAX);
    (void)deps_copy_name(slot->service_key, sizeof(slot->service_key),
                         in->service_key, LVMPS_DEP_SERVICE_KEY_MAX);
    (void)deps_copy_name(slot->protocol_id, sizeof(slot->protocol_id),
                         in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX);
    for (i = 0u; i < in->required_capability_count; ++i) {
        (void)deps_copy_name(slot->req_caps[i], sizeof(slot->req_caps[i]),
                             in->required_capabilities[i],
                             LVMPS_DEP_CAPABILITY_NAME_MAX);
        slot->req_ptrs[i] = slot->req_caps[i];
    }
    for (i = 0u; i < in->optional_capability_count; ++i) {
        (void)deps_copy_name(slot->opt_caps[i], sizeof(slot->opt_caps[i]),
                             in->optional_capabilities[i],
                             LVMPS_DEP_CAPABILITY_NAME_MAX);
        slot->opt_ptrs[i] = slot->opt_caps[i];
    }
    deps_evidence_copy(&slot->evidence, &in->evidence);
    slot->last_binding_gen = 0u;
    memset(&slot->rec, 0, sizeof(slot->rec));
    slot->rec.struct_size = (uint32_t)sizeof(lv_dep_edge);
    slot->rec.flags = in->flags;
    slot->rec.edge_id = edge_id;
    slot->rec.edge_gen = 1u;
    slot->rec.consumer = in->consumer;
    slot->rec.role = slot->role;
    slot->rec.realm = in->realm;
    slot->rec.service_key = slot->service_key;
    slot->rec.protocol.protocol_id = slot->protocol_id;
    slot->rec.protocol.protocol_version = in->protocol.protocol_version;
    slot->rec.protocol.content_hash = in->protocol.content_hash;
    slot->rec.protocol.interface_hash = in->protocol.interface_hash;
    slot->rec.required_capabilities =
        in->required_capability_count > 0u ? slot->req_ptrs : NULL;
    slot->rec.required_capability_count = in->required_capability_count;
    slot->rec.optional_capabilities =
        in->optional_capability_count > 0u ? slot->opt_ptrs : NULL;
    slot->rec.optional_capability_count = in->optional_capability_count;
    slot->rec.constraint_ref = in->constraint_ref;
    slot->rec.required_provider = in->required_provider;
    slot->rec.required_provider_gen = in->required_provider_gen;
    slot->rec.required_backend = in->required_backend;
    slot->rec.required_backend_gen = in->required_backend_gen;
    slot->rec.active = 1u;
    slot->rec.withdrawn_reason = 0u;
    slot->rec.declared_op = in->declared_op;
    slot->rec.declared_at = now;
    slot->rec.withdrawn_at = (lv_mono_time){0u, 0u};
}

void deps_edge_export(const deps_edge *e, lv_dep_edge *out)
{
    *out = e->rec;
    out->struct_size = (uint32_t)sizeof(*out);
    out->role = e->role;
    out->service_key = e->service_key;
    out->protocol.protocol_id = e->protocol_id;
    out->required_capabilities =
        e->rec.required_capability_count > 0u ? e->req_ptrs : NULL;
    out->optional_capabilities =
        e->rec.optional_capability_count > 0u ? e->opt_ptrs : NULL;
    deps_evidence_export(&out->evidence, &e->evidence);
}

/* --------------------------------------------- provider publication check */

static void deps_provider_fill_from_input(deps_provider_slot *p,
                                          const lv_dep_provider_publication *in,
                                          uint64_t publication_id,
                                          lv_mono_time now)
{
    uint32_t i;
    p->provider_kind = in->provider_kind;
    (void)deps_copy_name(p->protocol_id, sizeof(p->protocol_id),
                         in->protocol.protocol_id,
                         LVMPS_DEP_PROTOCOL_ID_MAX);
    p->protocol.protocol_id = p->protocol_id;
    p->protocol.protocol_version = in->protocol.protocol_version;
    p->protocol.content_hash = in->protocol.content_hash;
    p->protocol.interface_hash = in->protocol.interface_hash;
    p->provider = in->provider;
    p->provider_gen = in->provider_gen;
    p->slot_id = in->slot_id;
    p->slot_epoch = in->slot_epoch;
    p->backend = in->backend;
    p->backend_gen = in->backend_gen;
    p->backend_visible = in->backend_visible;
    p->flags = in->flags;
    p->cap_count = in->capability_count;
    for (i = 0u; i < in->capability_count; ++i) {
        (void)deps_copy_name(p->caps[i], sizeof(p->caps[i]),
                             in->capabilities[i],
                             LVMPS_DEP_CAPABILITY_NAME_MAX);
        p->cap_ptrs[i] = p->caps[i];
    }
    p->publication_id = publication_id;
    p->op = in->op;
    p->actor = in->actor;
    deps_evidence_copy(&p->evidence, &in->evidence);
    p->published_at = now;
    p->has_current = 1;
}

void deps_provider_export(const deps_provider_slot *p,
                          lv_dep_provider_publication *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = p->flags;
    out->publication_id = p->publication_id;
    out->realm = p->realm;
    out->service_key = p->service_key;
    out->protocol.protocol_id = p->protocol_id;
    out->protocol.protocol_version = p->protocol.protocol_version;
    out->protocol.content_hash = p->protocol.content_hash;
    out->protocol.interface_hash = p->protocol.interface_hash;
    out->provider_kind = p->provider_kind;
    out->provider = p->provider;
    out->provider_gen = p->provider_gen;
    out->slot_id = p->slot_id;
    out->slot_epoch = p->slot_epoch;
    out->backend = p->backend;
    out->backend_gen = p->backend_gen;
    out->backend_visible = p->backend_visible;
    out->capability_count = p->cap_count;
    out->capabilities = p->cap_count > 0u ? p->cap_ptrs : NULL;
    out->op = p->op;
    out->actor = p->actor;
    deps_evidence_export(&out->evidence, &p->evidence);
    out->published_at = p->published_at;
}

static int deps_same_protocol(const lv_dep_provider_publication *a,
                              const deps_provider_slot *b)
{
    return a->protocol.content_hash == b->protocol.content_hash &&
           a->protocol.interface_hash == b->protocol.interface_hash &&
           a->protocol.protocol_version == b->protocol.protocol_version &&
           strcmp(a->protocol.protocol_id, b->protocol_id) == 0;
}

static int deps_same_caps(const lv_dep_provider_publication *a,
                          const deps_provider_slot *b)
{
    uint32_t i;
    if (a->capability_count != b->cap_count) {
        return 0;
    }
    for (i = 0u; i < a->capability_count; ++i) {
        if (strcmp(a->capabilities[i], b->caps[i]) != 0) {
            return 0;
        }
    }
    return 1;
}

static lv_err deps_validate_provider(lv_deps_service *st,
                                     const lv_dep_provider_publication *in,
                                     lv_diag *diag)
{
    if (in == NULL) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (in->struct_size != (uint32_t)sizeof(*in) ||
        (in->flags & ~DEPS_PROVIDER_FLAGS_ALLOWED) != 0u ||
        in->reserved != 0u || in->reserved2 != 0u || in->reserved3 != 0u) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!deps_name_valid(in->protocol.protocol_id,
                         LVMPS_DEP_PROTOCOL_ID_MAX) ||
        in->protocol.content_hash == 0u) {
        return deps_fail(st, diag, LV_E_OUT_OF_SCOPE,
                         LV_REASON_MISSING_COVERAGE,
                         LVMPS_DEP_DETAIL_PROTOCOL_REQUIRED, DEPS_CNT_NONE);
    }
    if (in->realm == 0u ||
        !deps_name_valid(in->service_key, LVMPS_DEP_SERVICE_KEY_MAX) ||
        !deps_caps_input_ok(in->capabilities, in->capability_count) ||
        !deps_evidence_input_ok(&in->evidence)) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (in->provider_kind != (uint32_t)LV_DEP_PROVIDER_DIRECT &&
        in->provider_kind != (uint32_t)LV_DEP_PROVIDER_BROKER) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!lvmps_cell_id_valid(in->provider) || in->provider_gen == 0u) {
        return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
    }
    if (!deps_cell_known(st, in->provider)) {
        return deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                         LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
    }
    if (in->provider_kind == (uint32_t)LV_DEP_PROVIDER_DIRECT) {
        if (in->backend.realm != 0u || in->backend.instance != 0u ||
            in->backend.generation != 0u || in->backend_gen != 0u ||
            in->backend_visible != 0u ||
            (in->flags & DEPS_PROVIDER_FLAGS_ALLOWED) != 0u) {
            return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        }
    } else {
        if (in->backend_visible != 0u && in->backend_visible != 1u) {
            return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        }
        if (in->backend.realm == 0u && in->backend.instance == 0u &&
            in->backend.generation == 0u) {
            if (in->backend_gen != 0u || in->backend_visible != 0u) {
                return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
            }
        } else {
            if (!lvmps_cell_id_valid(in->backend) || in->backend_gen == 0u) {
                return deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                 LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
            }
            if (!deps_cell_known(st, in->backend)) {
                return deps_fail(st, diag, LV_E_STALE_HANDLE,
                                 LV_REASON_HANDLE_STALE,
                                 LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
            }
        }
    }
    return LV_OK;
}

/* ----------------------------------------------------------- readiness */

static int deps_cell_view_ready(lv_deps_service *st, lv_cell_id cell)
{
    deps_view *v = deps_view_find(st, cell);
    uint32_t declared_req = deps_declared_count(st, cell, 1);
    uint32_t declared_all;
    uint32_t status;
    if (v == NULL || v->committed_count == 0u) {
        return declared_req == 0u;
    }
    declared_all = deps_declared_count(st, cell, 0);
    status = deps_view_status_committed(st, v, declared_all);
    return status == (uint32_t)LV_VIEW_STATUS_SATISFIED;
}

int deps_provider_ready(lv_deps_service *st, const deps_provider_slot *pub)
{
    int has_backend;
    if (pub == NULL || pub->has_current == 0) {
        return 0;
    }
    has_backend = pub->provider_kind == (uint32_t)LV_DEP_PROVIDER_BROKER &&
                  pub->backend.realm != 0u && pub->backend.instance != 0u &&
                  pub->backend.generation != 0u;
    if (st->cells != NULL) {
        if (!deps_cell_live(st, pub->provider)) {
            return 0;
        }
        if (has_backend && !deps_cell_live(st, pub->backend)) {
            return 0;
        }
    }
    if (!deps_cell_view_ready(st, pub->provider)) {
        return 0;
    }
    if (has_backend && !deps_cell_view_ready(st, pub->backend)) {
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------ resolution */

static uint32_t deps_policy_flags(const lv_dep_edge *e)
{
    uint32_t f = 0u;
    if ((e->flags & (uint32_t)LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE) != 0u) {
        f |= (uint32_t)LV_RESOLUTION_FLAG_IDENTITY_SENSITIVE;
    }
    if ((e->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_PROVIDER) != 0u) {
        f |= (uint32_t)LV_RESOLUTION_FLAG_PIN_PROVIDER;
    }
    if ((e->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_BACKEND) != 0u) {
        f |= (uint32_t)LV_RESOLUTION_FLAG_PIN_BACKEND;
    }
    return f;
}

static int deps_req_caps_offered(const lv_dep_edge *e,
                                 const deps_provider_slot *pub)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < e->required_capability_count; ++i) {
        int found = 0;
        for (j = 0u; j < pub->cap_count; ++j) {
            if (strcmp(e->required_capabilities[i], pub->caps[j]) == 0) {
                found = 1;
                break;
            }
        }
        if (found == 0) {
            return 0;
        }
    }
    return 1;
}

static void deps_res_set_failure(lv_resolution_binding *out, uint32_t state,
                                 const char *detail, lv_err err,
                                 lv_reason reason)
{
    out->state = state;
    out->state_detail = detail;
    out->last_error = err;
    out->last_reason = (uint32_t)reason;
}

static void deps_res_clear_binding(lv_resolution_binding *out)
{
    out->source = (uint32_t)LV_RESOLUTION_SOURCE_NONE;
    out->provider_kind = (uint32_t)LV_DEP_PROVIDER_NONE;
    out->provider = (lv_cell_id){0u, 0u, 0u};
    out->provider_gen = 0u;
    out->slot_id = 0u;
    out->slot_epoch = 0u;
    out->backend = (lv_cell_id){0u, 0u, 0u};
    out->backend_gen = 0u;
    out->backend_visible = 0u;
}

/* Resolve one edge deterministically. Cycle analysis is applied by refresh()
 * after all base resolutions for the affected closure are known. */
void deps_resolve_one(lv_deps_service *st, const deps_edge *e,
                      lv_resolution_binding *out, lv_mono_time now)
{
    const lv_dep_edge *rec = &e->rec;
    const deps_provider_slot *pub;
    int required = (rec->flags & (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED) != 0u;
    int identity;
    int pin_backend;

    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = deps_policy_flags(rec);
    out->edge_id = rec->edge_id;
    out->edge_gen = rec->edge_gen;
    out->consumer = rec->consumer;
    out->role = rec->role;
    out->realm = rec->realm;
    out->service_key = rec->service_key;
    out->protocol.protocol_id = rec->protocol.protocol_id;
    out->protocol.protocol_version = rec->protocol.protocol_version;
    out->protocol.content_hash = rec->protocol.content_hash;
    out->protocol.interface_hash = rec->protocol.interface_hash;
    out->required_capabilities = rec->required_capabilities;
    out->required_capability_count = rec->required_capability_count;
    out->optional_capabilities = rec->optional_capabilities;
    out->optional_capability_count = rec->optional_capability_count;
    out->constraint_ref = rec->constraint_ref;
    out->resolved_at = now;
    deps_res_clear_binding(out);
    identity = (rec->flags & (uint32_t)LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE) != 0u;
    pin_backend = (rec->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_BACKEND) != 0u;

    pub = deps_provider_find(st, rec->realm, rec->service_key);
    if (pub == NULL || pub->has_current == 0) {
        if (required != 0) {
            deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_UNSATISFIED,
                                 LVMPS_DEP_DETAIL_PROVIDER_ABSENT,
                                 LV_E_NOT_READY, LV_REASON_NOT_READY);
        } else {
            out->state = (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT;
            out->state_detail = NULL;
            out->last_error = LV_OK;
            out->last_reason = (uint32_t)LV_REASON_NONE;
        }
        return;
    }

    out->source = pub->provider_kind == (uint32_t)LV_DEP_PROVIDER_DIRECT
                      ? (uint32_t)LV_RESOLUTION_SOURCE_DIRECT
                      : (uint32_t)LV_RESOLUTION_SOURCE_BROKER;
    out->provider_kind = pub->provider_kind;
    out->provider = pub->provider;
    out->provider_gen = pub->provider_gen;
    out->slot_id = pub->slot_id;
    out->slot_epoch = pub->slot_epoch;
    if (pub->provider_kind == (uint32_t)LV_DEP_PROVIDER_BROKER) {
        out->flags |= (uint32_t)LV_RESOLUTION_FLAG_STABLE_PROXY;
        if (pub->backend_visible != 0u) {
            out->flags |= (uint32_t)LV_RESOLUTION_FLAG_BACKEND_VISIBLE;
            out->backend = pub->backend;
            out->backend_gen = pub->backend_gen;
            out->backend_visible = 1u;
        }
        if ((pub->flags & (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED) !=
            0u) {
            out->flags |= (uint32_t)LV_RESOLUTION_FLAG_REVALIDATED;
        }
    }

    /* 1. provider readiness (cell live + committed view has no unsatisfied
     * required edge; epoch 0 with declared required edges is not ready). */
    if (deps_provider_ready(st, pub) == 0) {
        if (required != 0) {
            deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_UNSATISFIED,
                                 LVMPS_DEP_DETAIL_PROVIDER_NOT_READY,
                                 LV_E_NOT_READY, LV_REASON_NOT_READY);
        } else {
            out->state = (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT;
            out->state_detail = NULL;
            out->last_error = LV_OK;
            out->last_reason = (uint32_t)LV_REASON_NONE;
        }
        return;
    }

    /* 2. protocol identity: content address, then interface hash. */
    if (strcmp(rec->protocol.protocol_id, pub->protocol_id) != 0 ||
        rec->protocol.content_hash != pub->protocol.content_hash) {
        deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_CONFLICT,
                             LVMPS_DEP_DETAIL_PROTOCOL_CONFLICT,
                             LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);
        return;
    }
    if (rec->protocol.interface_hash != 0u &&
        rec->protocol.interface_hash != pub->protocol.interface_hash) {
        deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_CONFLICT,
                             LVMPS_DEP_DETAIL_INTERFACE_CONFLICT,
                             LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);
        return;
    }

    /* 3. required capabilities. */
    if (deps_req_caps_offered(rec, pub) == 0) {
        deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_UNRESOLVABLE,
                             LVMPS_DEP_DETAIL_CAPABILITY_MISSING,
                             LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE);
        return;
    }

    /* 4. provider pin. */
    if ((rec->flags & (uint32_t)LV_DEP_EDGE_FLAG_PIN_PROVIDER) != 0u) {
        if (rec->required_provider.realm != pub->provider.realm ||
            rec->required_provider.instance != pub->provider.instance ||
            rec->required_provider.generation != pub->provider.generation ||
            (rec->required_provider_gen != 0u &&
             rec->required_provider_gen != pub->provider_gen)) {
            deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_CONFLICT,
                                 LVMPS_DEP_DETAIL_PIN_CONFLICT,
                                 LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);
            return;
        }
    }

    /* 5. broker backend: absent, then backend pin, then identity visibility. */
    if (pub->provider_kind == (uint32_t)LV_DEP_PROVIDER_BROKER) {
        if (pub->backend.realm == 0u && pub->backend.instance == 0u &&
            pub->backend.generation == 0u) {
            if (required != 0) {
                deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_UNSATISFIED,
                                     LVMPS_DEP_DETAIL_BACKEND_ABSENT,
                                     LV_E_NOT_READY, LV_REASON_NOT_READY);
            } else {
                out->state = (uint32_t)LV_DEP_STATE_OPTIONAL_ABSENT;
                out->state_detail = NULL;
                out->last_error = LV_OK;
                out->last_reason = (uint32_t)LV_REASON_NONE;
            }
            return;
        }
        if (pin_backend != 0) {
            if (rec->required_backend.realm != pub->backend.realm ||
                rec->required_backend.instance != pub->backend.instance ||
                rec->required_backend.generation != pub->backend.generation ||
                (rec->required_backend_gen != 0u &&
                 rec->required_backend_gen != pub->backend_gen)) {
                deps_res_set_failure(
                    out, (uint32_t)LV_DEP_STATE_CONFLICT,
                    LVMPS_DEP_DETAIL_BACKEND_PIN_CONFLICT,
                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);
                return;
            }
        }
        if ((identity != 0 || pin_backend != 0) && pub->backend_visible == 0u) {
            out->backend = (lv_cell_id){0u, 0u, 0u};
            out->backend_gen = 0u;
            out->backend_visible = 0u;
            out->flags &= ~(uint32_t)LV_RESOLUTION_FLAG_BACKEND_VISIBLE;
            deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_UNRESOLVABLE,
                                 LVMPS_DEP_DETAIL_IDENTITY_HIDDEN,
                                 LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE);
            return;
        }
    } else {
        if (pin_backend != 0) {
            deps_res_set_failure(out, (uint32_t)LV_DEP_STATE_CONFLICT,
                                 LVMPS_DEP_DETAIL_BACKEND_PIN_CONFLICT,
                                 LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH);
            return;
        }
    }

    out->state = (uint32_t)LV_DEP_STATE_SATISFIED;
    out->state_detail = NULL;
    out->last_error = LV_OK;
    out->last_reason = (uint32_t)LV_REASON_NONE;
}

/* ---------------------------------------------------------------- configure */

static lv_err deps_op_configure(void *ctx, const lv_deps_config *cfg,
                                lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    uint32_t max_edges;
    uint32_t max_providers;
    uint32_t max_cells;
    deps_edge *edges;
    deps_provider_slot *providers;
    deps_view *views;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured != 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->arena == NULL) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    max_edges = cfg->max_edges != 0u ? cfg->max_edges
                                     : LVMPS_DEPS_DEFAULT_MAX_EDGES;
    max_providers = cfg->max_providers != 0u
                        ? cfg->max_providers
                        : LVMPS_DEPS_DEFAULT_MAX_PROVIDERS;
    max_cells = cfg->max_cells != 0u ? cfg->max_cells
                                     : LVMPS_DEPS_DEFAULT_MAX_CELLS;
    if (max_edges > LVMPS_DEPS_MAX_EDGES_CAP ||
        max_providers > LVMPS_DEPS_MAX_PROVIDERS_CAP ||
        max_cells > LVMPS_DEPS_MAX_CELLS_CAP) {
        rc = deps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    edges = (deps_edge *)calloc((size_t)max_edges, sizeof(*edges));
    providers = (deps_provider_slot *)calloc((size_t)max_providers,
                                             sizeof(*providers));
    views = (deps_view *)calloc((size_t)max_cells, sizeof(*views));
    if (edges == NULL || providers == NULL || views == NULL) {
        free(edges);
        free(providers);
        free(views);
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    st->max_edges = max_edges;
    st->max_providers = max_providers;
    st->max_cells = max_cells;
    st->max_retiring_total = (uint64_t)max_edges * LVMPS_DEPS_RETIRING_FACTOR;
    if (st->max_retiring_total < LVMPS_DEPS_RETIRING_MIN) {
        st->max_retiring_total = LVMPS_DEPS_RETIRING_MIN;
    }
    st->arena = cfg->arena;
    st->cells = cfg->cells;
    st->faults = cfg->faults;
    st->edges = edges;
    st->providers = providers;
    st->views = views;
    st->next_edge_id = 0u;
    st->next_publication_id = 0u;
    st->next_resolution_id = 0u;
    st->round_counter = 0u;
    st->views_used = 0u;
    st->retiring_total = 0u;
    st->configured = 1;
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------------- edge ops */

static lv_err deps_op_declare_edge(void *ctx, const lv_dep_edge *edge,
                                   lv_dep_edge *out, lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    lv_mono_time now;
    uint32_t i;
    deps_edge *slot = NULL;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (out != NULL && !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    rc = deps_validate_edge(st, edge, diag);
    if (rc != LV_OK) {
        goto out;
    }
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used != 0 && e->rec.active != 0u &&
            e->rec.consumer.realm == edge->consumer.realm &&
            e->rec.consumer.instance == edge->consumer.instance &&
            e->rec.consumer.generation == edge->consumer.generation &&
            e->rec.realm == edge->realm &&
            strcmp(e->role, edge->role) == 0 &&
            strcmp(e->service_key, edge->service_key) == 0) {
            rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DEP_DETAIL_EDGE_DUPLICATE, DEPS_CNT_NONE);
            goto out;
        }
    }
    for (i = 0u; i < st->max_edges; ++i) {
        if (st->edges[i].used == 0) {
            slot = &st->edges[i];
            break;
        }
    }
    if (slot == NULL) {
        rc = deps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
        goto out;
    }
    (void)lvmps_clock_mono(&now);
    st->next_edge_id += 1u;
    if (st->next_edge_id == 0u) {
        st->next_edge_id = 1u;
    }
    deps_edge_fill(slot, edge, st->next_edge_id, now);
    st->counters.declarations += 1u;
    if (out != NULL) {
        deps_edge_export(slot, out);
    }
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

static lv_err deps_op_withdraw_edge(void *ctx,
                                    const lv_dep_edge_withdraw *request,
                                    lv_dep_edge *out, lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_edge *e;
    lv_mono_time now;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->edge_id == 0u ||
        !deps_evidence_input_ok(&request->evidence) ||
        (out != NULL && !deps_out_size_ok(out->struct_size, sizeof(*out)))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    e = deps_edge_find(st, request->edge_id);
    if (e == NULL) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_EDGE_UNKNOWN, DEPS_CNT_NONE);
        goto out;
    }
    if (e->rec.active == 0u) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_EDGE_WITHDRAWN, DEPS_CNT_NONE);
        goto out;
    }
    if (request->expected_edge_gen != 0u &&
        request->expected_edge_gen != e->rec.edge_gen) {
        rc = deps_fail(st, diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE, LVMPS_DEP_DETAIL_EDGE_GEN,
                       DEPS_CNT_NONE);
        goto out;
    }
    (void)lvmps_clock_mono(&now);
    e->rec.active = 0u;
    e->rec.withdrawn_reason = (uint32_t)request->reason;
    e->rec.withdrawn_op = request->op;
    e->rec.withdrawn_at = now;
    deps_evidence_copy(&e->evidence, &request->evidence);
    e->rec.edge_gen += 1u;
    st->counters.withdrawals += 1u;
    if (out != NULL) {
        deps_edge_export(e, out);
    }
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

static lv_err deps_op_get_edge(void *ctx, uint64_t edge_id, lv_dep_edge *out,
                               lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_edge *e;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (edge_id == 0u || out == NULL ||
        !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    e = deps_edge_find(st, edge_id);
    if (e == NULL) {
        rc = deps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_DEP_DETAIL_EDGE_UNKNOWN, DEPS_CNT_NONE);
        goto out;
    }
    deps_edge_export(e, out);
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

static lv_err deps_op_list_edges(void *ctx, const lv_cell_id *consumer,
                                 lv_dep_edge *out, size_t cap,
                                 size_t *out_count, lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    uint32_t i;
    size_t total = 0u;
    size_t filled = 0u;
    int filter = 0;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (out_count == NULL || (cap > 0u && out == NULL)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    if (consumer != NULL) {
        if (!lvmps_cell_id_valid(*consumer)) {
            rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
            goto out;
        }
        if (!deps_cell_known(st, *consumer)) {
            rc = deps_fail(st, diag, LV_E_STALE_HANDLE,
                           LV_REASON_HANDLE_STALE,
                           LVMPS_DEP_DETAIL_CELL_UNKNOWN, DEPS_CNT_NONE);
            goto out;
        }
        filter = 1;
    }
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used == 0) {
            continue;
        }
        if (filter != 0 &&
            (e->rec.consumer.realm != consumer->realm ||
             e->rec.consumer.instance != consumer->instance ||
             e->rec.consumer.generation != consumer->generation)) {
            continue;
        }
        if (filled < cap) {
            deps_edge_export(e, &out[filled]);
            filled += 1u;
        }
        total += 1u;
    }
    *out_count = total;
    if (filled < total) {
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_LIST, DEPS_CNT_NONE);
        goto out;
    }
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* --------------------------------------------------------- provider ops */

static lv_err deps_op_announce_provider(void *ctx,
                                        const lv_dep_provider_publication *pub,
                                        lv_dep_provider_publication *out,
                                        lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_provider_slot *slot;
    lv_mono_time now;
    int new_slot = 0;
    int switch_backend = 0;
    int visibility_only = 0;
    int idempotent = 0;
    uint32_t i;
    uint64_t new_pub_id;
    uint64_t last_backend;
    int new_backend_nonzero;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (out == NULL || !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    rc = deps_validate_provider(st, pub, diag);
    if (rc != LV_OK) {
        goto out;
    }
    slot = deps_provider_find(st, pub->realm, pub->service_key);
    if (slot == NULL) {
        for (i = 0u; i < st->max_providers; ++i) {
            if (st->providers[i].used == 0) {
                slot = &st->providers[i];
                break;
            }
        }
        if (slot == NULL) {
            rc = deps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                           LVMPS_DEP_DETAIL_CAPACITY, DEPS_CNT_CAPACITY);
            goto out;
        }
        memset(slot, 0, sizeof(*slot));
        slot->used = 1;
        slot->realm = pub->realm;
        (void)deps_copy_name(slot->service_key, sizeof(slot->service_key),
                             pub->service_key, LVMPS_DEP_SERVICE_KEY_MAX);
        new_slot = 1;
    }
    new_backend_nonzero = pub->provider_kind == (uint32_t)LV_DEP_PROVIDER_BROKER &&
                          pub->backend.realm != 0u &&
                          pub->backend.instance != 0u &&
                          pub->backend.generation != 0u;

    if (slot->has_current != 0) {
        if (pub->provider.realm == slot->provider.realm &&
            pub->provider.instance == slot->provider.instance &&
            pub->provider.generation == slot->provider.generation &&
            pub->provider_gen == slot->provider_gen) {
            /* Same provider/generation: idempotent re-announce, backend switch
             * or visibility update. */
            if (pub->provider_kind != slot->provider_kind) {
                rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT,
                               DEPS_CNT_NONE);
                goto out;
            }
            if (pub->backend.realm == slot->backend.realm &&
                pub->backend.instance == slot->backend.instance &&
                pub->backend.generation == slot->backend.generation &&
                pub->backend_gen == slot->backend_gen) {
                if (pub->backend_visible != slot->backend_visible) {
                    visibility_only = 1;
                } else {
                    idempotent = 1;
                }
            } else {
                switch_backend = 1;
            }
        } else {
            /* Replacement: provider generation must strictly advance. */
            if (pub->provider_gen <= slot->provider_gen) {
                rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DEP_DETAIL_PROVIDER_GEN,
                               DEPS_CNT_STALE_PROVIDER);
                goto out;
            }
        }
    } else if (slot->last_provider_gen != 0u) {
        /* Tombstone: a late/old provider generation must not resurrect. */
        if (pub->provider_gen <= slot->last_provider_gen) {
            rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DEP_DETAIL_PROVIDER_GEN,
                           DEPS_CNT_STALE_PROVIDER);
            goto out;
        }
    }

    if (idempotent != 0) {
        if (deps_same_protocol(pub, slot) == 0 ||
            deps_same_caps(pub, slot) == 0) {
            rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT,
                           DEPS_CNT_NONE);
            goto out;
        }
        if (pub->flags != slot->flags ||
            deps_evidence_present(&pub->evidence) !=
                (slot->evidence.kind != (uint32_t)LV_EVIDENCE_NONE &&
                 (slot->evidence.len > 0u || slot->evidence.digest != 0u))) {
            /* Flags/evidence are metadata of the switch; a same-binding
             * re-announce that changes only revalidation metadata is treated
             * as idempotent and the current record is kept. */
        }
        st->counters.provider_announces += 1u;
        deps_provider_export(slot, out);
        deps_ok(diag);
        rc = LV_OK;
        goto out;
    }

    if (visibility_only != 0) {
        if (deps_same_protocol(pub, slot) == 0 ||
            deps_same_caps(pub, slot) == 0) {
            rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT,
                           DEPS_CNT_NONE);
            goto out;
        }
    } else if (switch_backend != 0) {
        if (new_backend_nonzero != 0) {
            if ((pub->flags &
                 (uint32_t)LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED) == 0u ||
                deps_evidence_present(&pub->evidence) == 0) {
                rc = deps_fail(st, diag, LV_E_NOT_READY,
                               LV_REASON_NOT_READY,
                               LVMPS_DEP_DETAIL_REVALIDATION_MISSING,
                               DEPS_CNT_NONE);
                goto out;
            }
            if (pub->backend_gen <= slot->last_backend_gen) {
                rc = deps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT,
                               DEPS_CNT_NONE);
                goto out;
            }
        } else {
            /* Moving to "no current backend": backend/backend_gen are zero
             * (validated); backend generation history is retained. */
        }
    }

    (void)lvmps_clock_mono(&now);
    st->next_publication_id += 1u;
    if (st->next_publication_id == 0u) {
        st->next_publication_id = 1u;
    }
    new_pub_id = st->next_publication_id;
    last_backend = slot->last_backend_gen;
    if (new_slot != 0) {
        slot->last_provider_gen = 0u;
        slot->last_backend_gen = 0u;
        last_backend = 0u;
    }
    deps_provider_fill_from_input(slot, pub, new_pub_id, now);
    if (switch_backend != 0 || visibility_only != 0) {
        if (new_backend_nonzero != 0) {
            if (pub->backend_gen > last_backend) {
                last_backend = pub->backend_gen;
            }
        }
        slot->last_backend_gen = last_backend;
        slot->last_provider_gen = slot->provider_gen;
    } else {
        slot->last_provider_gen = pub->provider_gen;
        slot->last_backend_gen = new_backend_nonzero != 0 ? pub->backend_gen : 0u;
    }
    st->counters.provider_announces += 1u;
    if (switch_backend != 0) {
        st->counters.backend_switches += 1u;
    }
    deps_provider_export(slot, out);
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

static lv_err deps_op_withdraw_provider(void *ctx,
                                        const lv_dep_provider_withdraw *request,
                                        lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_provider_slot *slot;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || request->realm == 0u ||
        !deps_name_valid(request->service_key,
                         LVMPS_DEP_SERVICE_KEY_MAX) ||
        !deps_evidence_input_ok(&request->evidence)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    slot = deps_provider_find(st, request->realm, request->service_key);
    if (slot == NULL || slot->has_current == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_PROVIDER_ABSENT, DEPS_CNT_NONE);
        goto out;
    }
    if (request->expected_provider_gen != 0u &&
        request->expected_provider_gen != slot->provider_gen) {
        rc = deps_fail(st, diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_BINDING_STALE, LVMPS_DEP_DETAIL_PROVIDER_GEN,
                       DEPS_CNT_STALE_PROVIDER);
        goto out;
    }
    /* Keep the generation history; only discoverability is withdrawn. Old
     * committed/retiring views are untouched until refresh/publish/release. */
    slot->has_current = 0;
    st->counters.provider_withdrawals += 1u;
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

static lv_err deps_op_get_provider(void *ctx, uint64_t realm,
                                   const char *service_key,
                                   lv_dep_provider_publication *out,
                                   lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_provider_slot *slot;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (realm == 0u || !deps_name_valid(service_key,
                                        LVMPS_DEP_SERVICE_KEY_MAX) ||
        out == NULL || !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    slot = deps_provider_find(st, realm, service_key);
    if (slot == NULL || slot->has_current == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_PROVIDER_ABSENT, DEPS_CNT_NONE);
        goto out;
    }
    deps_provider_export(slot, out);
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ---------------------------------------------------- resolve_service */

static void deps_fill_temp_edge(const lv_dep_edge *in, deps_edge *tmp,
                                deps_scratch *sc)
{
    uint32_t i;
    memset(tmp, 0, sizeof(*tmp));
    memset(sc, 0, sizeof(*sc));
    (void)deps_copy_name(sc->role, sizeof(sc->role), in->role,
                         LVMPS_DEP_ROLE_MAX);
    (void)deps_copy_name(sc->service_key, sizeof(sc->service_key),
                         in->service_key, LVMPS_DEP_SERVICE_KEY_MAX);
    (void)deps_copy_name(sc->protocol_id, sizeof(sc->protocol_id),
                         in->protocol.protocol_id, LVMPS_DEP_PROTOCOL_ID_MAX);
    for (i = 0u; i < in->required_capability_count; ++i) {
        (void)deps_copy_name(sc->req_caps[i], sizeof(sc->req_caps[i]),
                             in->required_capabilities[i],
                             LVMPS_DEP_CAPABILITY_NAME_MAX);
        sc->req_ptrs[i] = sc->req_caps[i];
    }
    for (i = 0u; i < in->optional_capability_count; ++i) {
        (void)deps_copy_name(sc->opt_caps[i], sizeof(sc->opt_caps[i]),
                             in->optional_capabilities[i],
                             LVMPS_DEP_CAPABILITY_NAME_MAX);
        sc->opt_ptrs[i] = sc->opt_caps[i];
    }
    tmp->used = 1;
    tmp->role[0] = '\0';
    tmp->rec.struct_size = (uint32_t)sizeof(lv_dep_edge);
    tmp->rec.flags = in->flags;
    tmp->rec.consumer = in->consumer;
    tmp->rec.role = sc->role;
    tmp->rec.realm = in->realm;
    tmp->rec.service_key = sc->service_key;
    tmp->rec.protocol.protocol_id = sc->protocol_id;
    tmp->rec.protocol.protocol_version = in->protocol.protocol_version;
    tmp->rec.protocol.content_hash = in->protocol.content_hash;
    tmp->rec.protocol.interface_hash = in->protocol.interface_hash;
    tmp->rec.required_capabilities =
        in->required_capability_count > 0u ? sc->req_ptrs : NULL;
    tmp->rec.required_capability_count = in->required_capability_count;
    tmp->rec.optional_capabilities =
        in->optional_capability_count > 0u ? sc->opt_ptrs : NULL;
    tmp->rec.optional_capability_count = in->optional_capability_count;
    tmp->rec.constraint_ref = in->constraint_ref;
    tmp->rec.required_provider = in->required_provider;
    tmp->rec.required_provider_gen = in->required_provider_gen;
    tmp->rec.required_backend = in->required_backend;
    tmp->rec.required_backend_gen = in->required_backend_gen;
    tmp->rec.active = 1u;
    tmp->rec.declared_op = in->declared_op;
}

static lv_err deps_op_resolve_service(void *ctx, const lv_dep_edge *edge,
                                      lv_resolution_binding *out,
                                      lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    deps_edge tmp;
    lv_resolution_binding res;
    lv_mono_time now;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (out == NULL || !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    rc = deps_validate_edge(st, edge, diag);
    if (rc != LV_OK) {
        goto out;
    }
    deps_fill_temp_edge(edge, &tmp, &st->scratch);
    (void)lvmps_clock_mono(&now);
    deps_resolve_one(st, &tmp, &res, now);
    res.resolution_id = 0u;
    res.edge_id = 0u;
    res.edge_gen = 0u;
    res.round = 0u;
    res.binding_gen = 0u;
    st->counters.resolves += 1u;
    *out = res;
    out->struct_size = (uint32_t)sizeof(*out);
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------ candidate index */

static lv_err deps_op_candidate_index(void *ctx, uint64_t realm,
                                      const char *service_key,
                                      lv_dep_edge *out, size_t cap,
                                      size_t *out_count, lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    uint32_t i;
    size_t total = 0u;
    size_t filled = 0u;
    int wildcard;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    wildcard = service_key == NULL || service_key[0] == '\0';
    if (realm == 0u || (!wildcard && !deps_name_valid(service_key,
                                                      LVMPS_DEP_SERVICE_KEY_MAX)) ||
        out_count == NULL || (cap > 0u && out == NULL)) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    for (i = 0u; i < st->max_edges; ++i) {
        const deps_edge *e = &st->edges[i];
        if (e->used == 0 || e->rec.active == 0u || e->rec.realm != realm) {
            continue;
        }
        if (wildcard == 0 && strcmp(e->service_key, service_key) != 0) {
            continue;
        }
        if (filled < cap) {
            deps_edge_export(e, &out[filled]);
            filled += 1u;
        }
        total += 1u;
    }
    *out_count = total;
    if (filled < total) {
        rc = deps_fail(st, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_DEP_DETAIL_LIST, DEPS_CNT_NONE);
        goto out;
    }
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* ------------------------------------------------------------------ stats */

static lv_err deps_op_stats(void *ctx, lv_deps_stats *out, lv_diag *diag)
{
    lv_deps_service *st = deps_service_from_ctx(ctx);
    lv_err rc;
    uint32_t i;
    lv_deps_stats s;

    if (st == NULL) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return deps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_NONE);
    }
    if (st->configured == 0) {
        rc = deps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DEP_DETAIL_CONFIG, DEPS_CNT_NONE);
        goto out;
    }
    if (out == NULL || !deps_out_size_ok(out->struct_size, sizeof(*out))) {
        rc = deps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DEP_DETAIL_ARGS, DEPS_CNT_ARGS);
        goto out;
    }
    s = st->counters;
    s.struct_size = (uint32_t)sizeof(*out);
    s.flags = 0u;
    s.edges_total = 0u;
    s.edges_active = 0u;
    s.edges_withdrawn = 0u;
    s.providers_current = 0u;
    for (i = 0u; i < st->max_edges; ++i) {
        if (st->edges[i].used == 0) {
            continue;
        }
        s.edges_total += 1u;
        if (st->edges[i].rec.active != 0u) {
            s.edges_active += 1u;
        } else {
            s.edges_withdrawn += 1u;
        }
    }
    for (i = 0u; i < st->max_providers; ++i) {
        if (st->providers[i].used != 0 && st->providers[i].has_current != 0) {
            s.providers_current += 1u;
        }
    }
    s.views = st->views_used;
    *out = s;
    deps_ok(diag);
    rc = LV_OK;
out:
    (void)pthread_mutex_unlock(&st->lock);
    return rc;
}

/* --------------------------------------------------------- lifecycle API */

lv_err lvmps_deps_service_create(const lv_kernel_plugin_env *env,
                                 void **out_state,
                                 const lv_deps_ops **out_ops)
{
    lv_deps_service *st;
    if (env == NULL || out_state == NULL || out_ops == NULL ||
        env->struct_size != (uint32_t)sizeof(*env) || env->arena == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    st = (lv_deps_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->arena = env->arena;
    st->cells = env->cells;
    st->faults = env->faults;
    st->ops.api_version = LVMPS_DEPS_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_deps_ops);
    st->ops.ctx = st;
    st->ops.configure = deps_op_configure;
    st->ops.declare_edge = deps_op_declare_edge;
    st->ops.withdraw_edge = deps_op_withdraw_edge;
    st->ops.get_edge = deps_op_get_edge;
    st->ops.list_edges = deps_op_list_edges;
    st->ops.announce_provider = deps_op_announce_provider;
    st->ops.withdraw_provider = deps_op_withdraw_provider;
    st->ops.get_provider = deps_op_get_provider;
    st->ops.resolve_service = deps_op_resolve_service;
    st->ops.refresh = deps_op_refresh;
    st->ops.get_view = deps_op_get_view;
    st->ops.list_view_entries = deps_op_list_view_entries;
    st->ops.publish_view = deps_op_publish_view;
    st->ops.release_retiring = deps_op_release_retiring;
    st->ops.candidate_index = deps_op_candidate_index;
    st->ops.actual_refs = deps_op_actual_refs;
    st->ops.stats = deps_op_stats;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

void lvmps_deps_service_destroy(void *state)
{
    lv_deps_service *st = (lv_deps_service *)state;
    uint32_t i;
    if (st == NULL) {
        return;
    }
    if (st->views != NULL) {
        for (i = 0u; i < st->max_cells; ++i) {
            deps_view *v = &st->views[i];
            free(v->desired);
            free(v->committed);
            free(v->retiring);
        }
    }
    free(st->edges);
    free(st->providers);
    free(st->views);
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}
