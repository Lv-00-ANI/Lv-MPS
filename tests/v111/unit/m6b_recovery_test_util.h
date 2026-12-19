/* M6b.B recovery implementation-side test utility (real store + real type
 * system + real artifact service when available).
 *
 * Builds an independent /var/tmp structure repo/journal/cache through the
 * public store ops (lvmps_store_ops_v1), a real sealed type system (m1/m2
 * fixtures), snapshots, key bindings, instance registrations and retirement
 * records; then drives the public recovery ops (lvmps_recovery_ops_v1()).
 * No recovery mechanism is stubbed: only test-side construction helpers for
 * valid inputs and independent observation helpers live here.
 */
#ifndef M6B_RECOVERY_TEST_UTIL_H
#define M6B_RECOVERY_TEST_UTIL_H

#include "unit/m2_type_test_util.h"

#include "internal/recovery/recovery_internal.h"
#include "internal/artifact/artifact_internal.h"
#include "internal/store/store_hash.h"
#include "internal/store/store_internal.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define M6BREC_REALM UINT64_C(0x4D364252)
#define M6BREC_DOMAIN_ID UINT64_C(0x4D364244)
#define M6BREC_INSTANCE_ID UINT64_C(0x101)
#define M6BREC_ROOT_MAX 256u
#define M6BREC_CK_ID "user.m6brec.checker.a"

typedef struct m6brec_result {
    int passed;
    int failed;
} m6brec_result;

static inline void m6brec_check(m6brec_result *r, const char *name, int cond,
                                const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m6brec_check(m6brec_result *r, const char *name, int cond,
                                const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m6brec_finish(const m6brec_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline int m6brec_diag_is(const lv_diag *d, lv_err err, lv_reason reason,
                                 const char *detail)
{
    return d->status == err && d->reason == reason && d->detail != NULL &&
           strcmp(d->detail, detail) == 0;
}

typedef struct m6brec_env {
    m1ty_env ts;   /* source/authoritative registry */
    m1ty_env tgt;  /* recovery target registry */
    const lv_store_ops *sops;
    lv_store *store;
    char root[M6BREC_ROOT_MAX];
    char commit[80]; /* last structure commit (anchor) */
    int have_commit;
    const lv_artifact_ops *artifacts;
    lv_artifact_ops *art_ops;
    char art_root[320];
    lv_recovery *rec;
    lv_cell_id domain;
    lv_diag diag;
    int target_started;
} m6brec_env;

static inline uint64_t m6brec_read_u64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static inline void m6brec_write_u64(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static inline void m6brec_commit_take(m6brec_env *e,
                                      const lv_store_write_result *wr)
{
    if (wr != NULL && wr->commit.hex[0] != '\0') {
        (void)snprintf(e->commit, sizeof(e->commit), "%s", wr->commit.hex);
        e->have_commit = 1;
    }
}

static inline int m6brec_store_open_root(m6brec_env *e, const char *root,
                                         uint32_t req_dur, uint32_t flags)
{
    lv_store_open_config cfg;
    lv_store_caps caps;
    lv_store_info info;
    lv_diag d;

    memset(&cfg, 0, sizeof(cfg));
    memset(&caps, 0, sizeof(caps));
    memset(&info, 0, sizeof(info));
    memset(&d, 0, sizeof(d));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.flags = flags;
    cfg.root_path = root;
    cfg.backend_id = NULL;
    cfg.required_durability = req_dur;
    caps.struct_size = (uint32_t)sizeof(caps);
    info.struct_size = (uint32_t)sizeof(info);
    if (lvmps_store_ops_v1()->caps != NULL) {
        (void)lvmps_store_ops_v1()->caps(NULL, NULL, root, &caps, &d);
    }
    if (lvmps_store_ops_v1()->open(&cfg, &e->store, &d) != LV_OK) {
        printf("store open failed: status=%u reason=%u detail=%s\n",
               (unsigned)d.status, (unsigned)d.reason,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    (void)lvmps_store_ops_v1()->info(e->store, &info, &d);
    return 1;
}

/* Start a fresh source type registry + real store at a unique /var/tmp root.
 * require_durability is the store open floor (AT1 or AT2). */
static inline int m6brec_start(m6brec_env *e, const char *tag,
                               uint32_t required_durability)
{
    static unsigned counter = 0u;
    lv_err err;
    memset(e, 0, sizeof(*e));
    e->sops = lvmps_store_ops_v1();
    e->domain.realm = M6BREC_REALM;
    e->domain.instance = M6BREC_DOMAIN_ID;
    e->domain.generation = 1u;
    counter += 1u;
    (void)snprintf(e->root, sizeof(e->root),
                   "/var/tmp/lv-mps-m6brec-%ld-%u-%s", (long)getpid(), counter,
                   tag == NULL ? "t" : tag);
    if (m6brec_store_open_root(e, e->root, required_durability, 0u) == 0) {
        return 0;
    }
    err = m1ty_env_start(&e->ts, 1, 1);
    if (err != LV_OK) {
        printf("source type env start failed: %u\n", (unsigned)err);
        return 0;
    }
    return 1;
}

static inline int m6brec_start_target(m6brec_env *e)
{
    lv_err err;
    err = m1ty_env_start(&e->tgt, 1, 1);
    if (err != LV_OK) {
        printf("target type env start failed: %u\n", (unsigned)err);
        return 0;
    }
    e->target_started = 1;
    return 1;
}

static inline lv_err m6brec_open_rec_art(m6brec_env *e, int with_artifacts)
{
    lv_recovery_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.store = e->sops;
    cfg.store_handle = e->store;
    cfg.type_system = e->tgt.ts;
    cfg.artifacts = with_artifacts != 0 ? e->artifacts : NULL;
    cfg.recovery_id = "m6brec.ledger";
    memset(&e->diag, 0, sizeof(e->diag));
    {
        lv_err oe = lvmps_recovery_ops_v1()->open(NULL, &cfg, &e->rec, &e->diag);
        if (oe != LV_OK) {
            printf("recovery open failed: %u %s\n", (unsigned)oe,
                   e->diag.detail == NULL ? "" : e->diag.detail);
        }
        return oe;
    }
}

static inline lv_err m6brec_open_rec(m6brec_env *e)
{
    return m6brec_open_rec_art(e, 0);
}

static inline void m6brec_close_rec(m6brec_env *e)
{
    lv_diag d;
    if (e->rec != NULL) {
        memset(&d, 0, sizeof(d));
        (void)lvmps_recovery_ops_v1()->close(e->rec, &d);
        e->rec = NULL;
    }
}

static inline void m6brec_stop(m6brec_env *e)
{
    lv_diag d;
    m6brec_close_rec(e);
    memset(&d, 0, sizeof(d));
    if (e->art_ops != NULL) {
        lvmps_artifact_provider_close(e->art_ops);
        e->art_ops = NULL;
        e->artifacts = NULL;
    }
    if (e->store != NULL) {
        (void)e->sops->close(e->store, &d);
        e->store = NULL;
    }
    if (e->root[0] != '\0') {
        lvmps_store_rm_rf(e->root);
        e->root[0] = '\0';
    }
    if (e->target_started != 0) {
        m1ty_env_stop(&e->tgt);
        e->target_started = 0;
    }
    m1ty_env_stop(&e->ts);
}

/* Reopen the store/journal at the same root (crash-reopen scenario), then
 * reopen the recovery handle over the target registry. */
static inline int m6brec_reopen_store(m6brec_env *e, uint32_t required_durability)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->store != NULL) {
        (void)e->sops->close(e->store, &d);
        e->store = NULL;
    }
    return m6brec_store_open_root(e, e->root, required_durability, 0u);
}

/* Export the source registry snapshot, store it (AT3), update anchor. */
static inline int m6brec_publish_snapshot(m6brec_env *e,
                                          uint64_t *out_generation,
                                          uint64_t *out_hash)
{
    lv_bytes_out out;
    uint8_t *buf = NULL;
    lv_store_type_snapshot_put put;
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;

    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    err = e->ts.ts->export_snapshot(e->ts.ts->ctx, &out, NULL, &d);
    if (err != LV_E_ARENA_FULL || out.len == 0u) {
        printf("export_snapshot query failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    buf = (uint8_t *)malloc(out.len);
    if (buf == NULL) {
        return 0;
    }
    out.buf = buf;
    out.cap = out.len;
    err = e->ts.ts->export_snapshot(e->ts.ts->ctx, &out, NULL, &d);
    if (err != LV_OK) {
        free(buf);
        return 0;
    }
    memset(&put, 0, sizeof(put));
    memset(&wr, 0, sizeof(wr));
    put.struct_size = (uint32_t)sizeof(put);
    put.bytes.ptr = buf;
    put.bytes.len = out.len;
    put.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    wr.struct_size = (uint32_t)sizeof(wr);
    err = e->sops->put_type_snapshot(e->store, &put, &wr, &d);
    if (err != LV_OK) {
        printf("put_type_snapshot failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        free(buf);
        return 0;
    }
    if (out_generation != NULL) {
        *out_generation = m6brec_read_u64(buf + 24);
    }
    if (out_hash != NULL) {
        *out_hash = m6brec_read_u64(buf + 56);
    }
    m6brec_commit_take(e, &wr);
    free(buf);
    return 1;
}

static inline void m6brec_pending_item(lv_pending_item *in, uint64_t seq,
                                const char *scope, const char *target,
                                const char *disp, uint64_t expected_version,
                                const lv_cell_id *task)
{
    memset(in, 0, sizeof(*in));
    in->struct_size = (uint32_t)sizeof(*in);
    in->op.issuance_domain = M6BREC_REALM;
    in->op.boot_generation = 1u;
    in->op.sequence = seq;
    in->task = *task;
    in->execution_generation = 1u;
    in->block_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    in->resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    in->scope = scope;
    in->resources = "res.one";
    in->target_ref = target;
    in->expected_version = expected_version;
    in->disposition_ref = disp;
    in->responsible = "old.owner";
    in->deadline = "retry-after-evidence";
}

/* Open a real artifact provider rooted under the test /var/tmp root. */
static inline int m6brec_start_art(m6brec_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    (void)snprintf(e->art_root, sizeof(e->art_root), "%s/artifacts", e->root);
    if (lvmps_artifact_provider_open(e->art_root, 0u, &e->art_ops, &d) !=
        LV_OK) {
        printf("artifact provider open failed: %u %s\n", (unsigned)d.status,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    e->artifacts = e->art_ops;
    return 1;
}

/* Put an artifact into the DEV_LOCAL area; returns SHA-256 digest + size. */
static inline int m6brec_put_artifact(m6brec_env *e, const char *name,
                                      const uint8_t *data, size_t len,
                                      lv_digest *out_digest, uint64_t *out_size)
{
    lv_artifact_put put;
    lv_artifact_record rec;
    lv_diag d;
    lv_err err;
    memset(&put, 0, sizeof(put));
    memset(&rec, 0, sizeof(rec));
    memset(&d, 0, sizeof(d));
    put.struct_size = (uint32_t)sizeof(put);
    put.zone = (uint32_t)LV_ARTIFACT_ZONE_DEV_LOCAL;
    put.kind = (uint32_t)LV_ARTIFACT_KIND_PLUGIN;
    put.name = name;
    put.data.ptr = data;
    put.data.len = len;
    put.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    rec.struct_size = (uint32_t)sizeof(rec);
    err = e->art_ops->put(e->art_ops->ctx, &put, &rec, &d);
    if (err != LV_OK) {
        printf("artifact put failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    if (out_digest != NULL) {
        *out_digest = rec.digest;
    }
    if (out_size != NULL) {
        *out_size = rec.size;
    }
    return 1;
}

/* ------------------------------------------------ binding record builders */

static inline void m6brec_auth_default_record(const lv_cell_id *domain,
                                              lv_binding_record *rec)
{
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    rec->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec->flags = 0u;
    rec->key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec->key.realm = domain->realm;
    rec->key.domain = domain->instance;
    rec->record_generation = 1u;
    rec->issued_at_ns = 100u;
    rec->expires_at_ns = 0u;
    rec->boot_generation = lvmps_boot_generation();
    rec->u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    rec->u.auth.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    rec->u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    rec->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    rec->u.auth.provider_version = 1u;
    rec->u.auth.provider_caps = 0u;
    rec->u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    rec->u.auth.issuer_id_hash = UINT64_C(0x1234);
    rec->u.auth.issuer_cell = (lv_cell_id){0u, 0u, 0u};
    rec->u.auth.authority_proof = (lv_evidence){0};
    rec->content_hash = 0u;
    rec->content_hash = lvmps_binding_content_hash(rec);
}

static inline void m6brec_auth_user_record(const lv_cell_id *domain,
                                           lv_binding_record *rec)
{
    static uint8_t proof[4] = {1, 2, 3, 4};
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    rec->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec->key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec->key.realm = domain->realm;
    rec->key.domain = domain->instance;
    rec->record_generation = 1u;
    rec->issued_at_ns = 100u;
    rec->boot_generation = lvmps_boot_generation();
    rec->u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_USER_PLUGIN;
    rec->u.auth.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    rec->u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    rec->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    rec->u.auth.provider_version = 7u;
    rec->u.auth.provider_caps = 0u;
    rec->u.auth.provider_id_hash = UINT64_C(0x5555);
    rec->u.auth.issuer_id_hash = UINT64_C(0x1234);
    rec->u.auth.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rec->u.auth.authority_proof.data = proof;
    rec->u.auth.authority_proof.len = sizeof(proof);
    rec->content_hash = lvmps_binding_content_hash(rec);
}

static inline void m6brec_disposal_default_record(const lv_cell_id *domain,
                                                  lv_binding_record *rec)
{
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    rec->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec->key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec->key.realm = domain->realm;
    rec->key.domain = domain->instance;
    rec->record_generation = 1u;
    rec->issued_at_ns = 100u;
    rec->boot_generation = lvmps_boot_generation();
    rec->u.disposal.disposal_kind = (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    rec->u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    rec->u.disposal.provider_path_class = 0u;
    rec->u.disposal.provider_api_version = 0u;
    rec->u.disposal.provider_version = 0u;
    rec->u.disposal.provider_id_hash = 0u;
    rec->u.disposal.issuer_id_hash = UINT64_C(0x1234);
    rec->content_hash = lvmps_binding_content_hash(rec);
}

static inline void m6brec_mode_grant_record(const lv_cell_id *domain,
                                            lv_binding_record *rec)
{
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    rec->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec->key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    rec->key.realm = domain->realm;
    rec->key.domain = domain->instance;
    rec->record_generation = 1u;
    rec->issued_at_ns = 100u;
    rec->boot_generation = lvmps_boot_generation();
    rec->u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    rec->u.mode.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    rec->u.mode.scope_flags = (uint32_t)(LV_MODE_SCOPE_FLAG_CELL_ONLY |
                                         LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE);
    rec->u.mode.subject_relation = (uint32_t)LV_MODE_SUBJECT_REL_NONE;
    rec->u.mode.grantor_id_hash = UINT64_C(0x7777);
    rec->u.mode.grantor_cell = (lv_cell_id){0u, 0u, 0u};
    rec->u.mode.authority_binding_hash = 0u;
    rec->u.mode.parent_grant_generation = 0u;
    rec->u.mode.conditions.ptr = NULL;
    rec->u.mode.conditions.len = 0u;
    rec->u.mode.authority_proof = (lv_evidence){0};
    rec->content_hash = lvmps_binding_content_hash(rec);
}

/* Build a TYPE_BINDING for the base.memory v1 type and its base checker pin
 * from the source registry. */
static inline lv_err m6brec_type_binding_record(m6brec_env *e,
                                                const lv_cell_id *domain,
                                                lv_binding_record *rec)
{
    lv_type_record trec;
    lv_checker_record ck;
    lv_diag d;
    lv_err err;

    memset(&trec, 0, sizeof(trec));
    memset(&ck, 0, sizeof(ck));
    memset(&d, 0, sizeof(d));
    memset(rec, 0, sizeof(*rec));
    trec.struct_size = (uint32_t)sizeof(trec);
    ck.struct_size = (uint32_t)sizeof(ck);
    err = e->ts.ts->get_type(e->ts.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &trec,
                             &d);
    if (err != LV_OK) {
        return err;
    }
    err = e->ts.ts->get_checker(e->ts.ts->ctx, trec.checker.checker_id,
                                trec.checker.checker_version, &ck, &d);
    if (err != LV_OK) {
        return err;
    }
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->kind = (uint32_t)LV_BINDING_KIND_TYPE_BINDING;
    rec->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec->key.scope = (uint32_t)LV_BINDING_SCOPE_INSTANCE;
    rec->key.realm = domain->realm;
    rec->key.instance = M6BREC_INSTANCE_ID;
    rec->record_generation = 1u;
    rec->issued_at_ns = 100u;
    rec->boot_generation = lvmps_boot_generation();
    rec->u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    rec->u.type.pin_flags = 0u;
    rec->u.type.type_id = trec.type_id;
    rec->u.type.type_version = trec.type_version;
    rec->u.type.type_content_hash = trec.content_hash;
    rec->u.type.type_model_hash = trec.model.content_hash;
    rec->u.type.checker_pin_count = 1u;
    rec->u.type.checker_pins[0].checker_id = ck.checker_id;
    rec->u.type.checker_pins[0].checker_id_hash = ck.checker_id_hash;
    rec->u.type.checker_pins[0].checker_version = ck.checker_version;
    rec->u.type.checker_pins[0].path_class = ck.path_class;
    rec->u.type.checker_pins[0].content_hash = ck.content_hash;
    rec->content_hash = lvmps_binding_content_hash(rec);
    return LV_OK;
}

static inline int m6brec_put_binding(m6brec_env *e,
                                     const lv_binding_record *rec)
{
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    wr.struct_size = (uint32_t)sizeof(wr);
    err = e->sops->put_binding(e->store, rec,
                               (uint32_t)LV_AT3_REPO_COMMIT, &wr, &d);
    if (err != LV_OK) {
        printf("put_binding(kind=%u) failed: %u %s\n", rec->kind,
               (unsigned)err, d.detail == NULL ? "" : d.detail);
        return 0;
    }
    m6brec_commit_take(e, &wr);
    return 1;
}

/* Publish the standard binding set (AUTH explicit default, MODE grant,
 * TYPE_BINDING; disposal deliberately absent -> default disposition). */
static inline int m6brec_put_default_bindings(m6brec_env *e)
{
    lv_binding_record rec;
    m6brec_auth_default_record(&e->domain, &rec);
    if (m6brec_put_binding(e, &rec) == 0) {
        return 0;
    }
    m6brec_mode_grant_record(&e->domain, &rec);
    if (m6brec_put_binding(e, &rec) == 0) {
        return 0;
    }
    if (m6brec_type_binding_record(e, &e->domain, &rec) != LV_OK) {
        return 0;
    }
    if (m6brec_put_binding(e, &rec) == 0) {
        return 0;
    }
    return 1;
}

/* Publish an instance registration object; fills registration_digest. */
static inline int m6brec_publish_registration(m6brec_env *e,
                                              lv_recovery_instance *inst,
                                              const char *image_commit,
                                              const lv_store_registration_artifact *arts,
                                              uint32_t art_count)
{
    lv_store_instance_registration reg;
    lv_bytes_out out;
    uint8_t *buf = NULL;
    uint8_t dig[32];
    lv_store_object_spec spec;
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;

    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.format = LVMPS_STORE_REGISTRATION_FORMAT_V1;
    reg.cell = inst->cell;
    reg.instance_generation = inst->instance_generation;
    reg.instance_name = inst->registration_name;
    reg.image_repo = "test/repo";
    reg.image_commit = image_commit;
    reg.image_flags = (uint32_t)LV_IMAGE_FLAG_DEV_UNSIGNED;
    reg.image_format = 1u;
    reg.abi_major = 1u;
    reg.abi_minor = 0u;
    reg.abi_patch = 0u;
    reg.codec_version = 1u;
    reg.type_schema_version = 1u;
    reg.manifest_root = "";
    reg.compat_manifest = "";
    reg.signature_ref = "";
    reg.artifacts = arts;
    reg.artifact_count = art_count;
    reg.registered_at_ns = 1000u;
    reg.registration_generation = 1u;
    reg.registered_by = "m6brec.test";
    memset(&out, 0, sizeof(out));
    err = lvmps_store_registration_encode(&reg, &out, &e->diag);
    if (err != LV_E_ARENA_FULL || out.len == 0u) {
        printf("registration encode query failed: %u %s\n", (unsigned)err,
               e->diag.detail == NULL ? "" : e->diag.detail);
        return 0;
    }
    buf = (uint8_t *)malloc(out.len);
    if (buf == NULL) {
        return 0;
    }
    out.buf = buf;
    out.cap = out.len;
    err = lvmps_store_registration_encode(&reg, &out, &e->diag);
    if (err != LV_OK) {
        free(buf);
        return 0;
    }
    /* Digest the exact stored object bytes (SHA-256). */
    lvmps_sha256(buf, out.len, dig);
    memset(inst->registration_digest.bytes, 0, 32u);
    inst->registration_digest.algorithm = LVMPS_DIGEST_SHA256;
    inst->registration_digest.reserved = 0u;
    memcpy(inst->registration_digest.bytes, dig, 32u);
    memset(&spec, 0, sizeof(spec));
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
    spec.namespace = "instances";
    spec.name = inst->registration_name;
    spec.data.ptr = buf;
    spec.data.len = out.len;
    spec.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    wr.struct_size = (uint32_t)sizeof(wr);
    err = e->sops->publish_object(e->store, &spec, &wr, &d);
    free(buf);
    if (err != LV_OK) {
        printf("publish registration failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    m6brec_commit_take(e, &wr);
    return 1;
}

/* Standard crash-rebuild request: anchor at e->commit, explicit snapshot
 * generation/hash, fenced writers (new control generation > old). */
static inline void m6brec_request_init(lv_recovery_request *req,
                                       const m6brec_env *e,
                                       lv_recovery_anchor *anchor,
                                       uint64_t snap_gen, uint64_t snap_hash,
                                       uint32_t mode, uint32_t durability)
{
    memset(req, 0, sizeof(*req));
    memset(anchor, 0, sizeof(*anchor));
    anchor->struct_size = (uint32_t)sizeof(*anchor);
    anchor->structure_commit = e->commit;
    anchor->type_snapshot_generation = snap_gen;
    anchor->type_snapshot_hash = snap_hash;
    req->struct_size = (uint32_t)sizeof(*req);
    req->mode = mode;
    req->domain = e->domain;
    req->execution_generation = 1u;
    req->old_control_generation = 1u;
    req->new_control_generation = 2u;
    req->isolation_ref = "fence:test-crash";
    req->anchor = anchor;
    req->required_durability = durability;
}

/* Find the journal segment files for a writer under <root>/journal. */
static inline int m6brec_find_journal_file(const char *root, char *out,
                                           size_t cap)
{
    char dir[512];
    DIR *d;
    struct dirent *ent;
    (void)snprintf(dir, sizeof(dir), "%s/journal", root);
    d = opendir(dir);
    if (d == NULL) {
        return 0;
    }
    while ((ent = readdir(d)) != NULL) {
        char sub[800];
        DIR *d2;
        struct dirent *e2;
        if (ent->d_name[0] == '.') {
            continue;
        }
        (void)snprintf(sub, sizeof(sub), "%s/%s", dir, ent->d_name);
        d2 = opendir(sub);
        if (d2 == NULL) {
            continue;
        }
        while ((e2 = readdir(d2)) != NULL) {
            if (strstr(e2->d_name, ".log") != NULL) {
                (void)snprintf(out, cap, "%s/%s", sub, e2->d_name);
                closedir(d2);
                closedir(d);
                return 1;
            }
        }
        closedir(d2);
    }
    closedir(d);
    return 0;
}

/* Append raw bytes to the end of the first journal segment (torn-tail fault
 * injection on a real /var/tmp file). */
static inline int m6brec_append_journal_garbage(const char *root,
                                                const uint8_t *garbage,
                                                size_t len)
{
    char path[1500];
    FILE *f;
    if (m6brec_find_journal_file(root, path, sizeof(path)) == 0) {
        printf("journal file not found under %s\n", root);
        return 0;
    }
    printf("appending garbage to journal %s\n", path);
    f = fopen(path, "ab");
    if (f == NULL) {
        return 0;
    }
    if (fwrite(garbage, 1u, len, f) != len) {
        fclose(f);
        return 0;
    }
    (void)fflush(f);
    fclose(f);
    return 1;
}

#endif /* M6B_RECOVERY_TEST_UTIL_H */
