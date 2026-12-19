/* lv-MPS v1.11 implementation: kplug.control service core (M6c process.h):
 * open/close, durable monotonic control generations, control record
 * observation, command admission and shared helpers. ASCII-only. C17. */
#include "internal/process/control_internal.h"
#include "internal/process/process_internal.h"

#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/store.h>

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CTL_LOG_MAGIC UINT32_C(0x4C544D43)
#define CTL_REC_ALLOC 1u
#define CTL_REC_PUBLISH 2u
#define CTL_WRITER_TAG "lvmps.control.log.v1"

static void ctl_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void ctl_wr64(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static uint32_t ctl_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t ctl_rd64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static size_t ctl_put32(uint8_t *b, size_t o, uint32_t v)
{
    ctl_wr32(b + o, v);
    return o + 4u;
}

static size_t ctl_put64(uint8_t *b, size_t o, uint64_t v)
{
    ctl_wr64(b + o, v);
    return o + 8u;
}

static int ctl_get32(const uint8_t *b, size_t len, size_t *o, uint32_t *v)
{
    if (*o + 4u > len) {
        return 0;
    }
    *v = ctl_rd32(b + *o);
    *o += 4u;
    return 1;
}

static int ctl_get64(const uint8_t *b, size_t len, size_t *o, uint64_t *v)
{
    if (*o + 8u > len) {
        return 0;
    }
    *v = ctl_rd64(b + *o);
    *o += 8u;
    return 1;
}

lv_err ctl_fail(lv_diag *diag, lv_err status, lv_reason reason,
                const char *detail)
{
    if (diag != NULL) {
        diag->status = status;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = 0u;
        diag->component_version = CTL_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = CTL_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return status;
}

static lv_err ctl_args(lv_diag *diag)
{
    return ctl_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                    LVMPS_PROCESS_DETAIL_ARGS);
}

int ctl_str_ok(const char *s, size_t max)
{
    size_t n;
    if (s == NULL || s[0] == '\0') {
        return 0;
    }
    n = strnlen(s, max + 1u);
    return n <= max ? 1 : 0;
}

static int ctl_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;
    if (src == NULL || cap == 0u) {
        return 0;
    }
    n = strnlen(src, cap);
    if (n >= cap) {
        return 0;
    }
    memcpy(dst, src, n + 1u);
    return 1;
}

void ctl_ev_copy(lv_evidence *dst, uint8_t *buf, size_t cap,
                 const lv_evidence *src)
{
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return;
    }
    *dst = *src;
    if (src->data != NULL && src->len > 0u) {
        size_t n = src->len;
        if (n > cap) {
            n = cap;
        }
        memcpy(buf, src->data, n);
        dst->data = buf;
        dst->len = n;
    } else {
        dst->data = NULL;
        dst->len = 0u;
    }
}

int ctl_now_ns(const lv_control *h, uint64_t *out_ns)
{
    lv_mono_time now;
    if (h == NULL || out_ns == NULL || h->cfg.clock == NULL) {
        return 0;
    }
    memset(&now, 0, sizeof(now));
    if (h->cfg.clock(h->cfg.clock_ctx, &now) != LV_OK) {
        return 0;
    }
    if (now.boot_generation != h->boot_generation) {
        return 0;
    }
    *out_ns = now.ns;
    return 1;
}

ctl_call *ctl_find_call(lv_control *h, lv_op_id op)
{
    uint32_t i;
    for (i = 0u; i < CTL_MAX_CALLS; ++i) {
        ctl_call *c = &h->calls[i];
        if (c->used && c->op.issuance_domain == op.issuance_domain &&
            c->op.boot_generation == op.boot_generation &&
            c->op.sequence == op.sequence) {
            return c;
        }
    }
    return NULL;
}

ctl_call *ctl_new_call(lv_control *h)
{
    uint32_t i;
    if (h->call_count >= CTL_MAX_CALLS) {
        return NULL;
    }
    for (i = 0u; i < CTL_MAX_CALLS; ++i) {
        if (!h->calls[i].used) {
            memset(&h->calls[i], 0, sizeof(h->calls[i]));
            h->calls[i].used = 1;
            h->call_count += 1u;
            return &h->calls[i];
        }
    }
    return NULL;
}

ctl_proof *ctl_find_proof(lv_control *h, uint64_t proof_id)
{
    uint32_t i;
    for (i = 0u; i < LVMPS_CONTROL_MAX_PROOFS; ++i) {
        if (h->proofs[i].used && h->proofs[i].p.proof_id == proof_id) {
            return &h->proofs[i];
        }
    }
    return NULL;
}

void ctl_fill_result(const ctl_call *c, lv_remote_result *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = c->state;
    out->effect_state = c->effect_state;
    out->flags = c->flags;
    if (c->state == (uint32_t)LV_DELIVERY_EXECUTED && c->receipt_id != 0u) {
        out->flags |= (uint32_t)LV_REMOTE_RESULT_FLAG_RECEIPT_CONFIRMED;
    }
    if (c->state == (uint32_t)LV_DELIVERY_UNKNOWN) {
        out->flags |= (uint32_t)LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED;
    }
    out->op = c->op;
    out->target = c->target;
    out->target_generation = c->target_generation;
    out->message_id = c->message_id;
    out->receipt_id = c->receipt_id;
    out->status = c->status;
    out->reason = c->reason;
    out->detail = c->detail[0] != '\0' ? c->detail : NULL;
    out->evidence.data = c->ev_len > 0u ? c->ev : NULL;
    out->evidence.len = c->ev_len;
    out->evidence.digest = c->ev_len > 0u ? lvmps_fnv1a64(c->ev, c->ev_len) : 0u;
    out->observed_at = c->observed_at;
}

/* ---------------------------------------------------------- persistence */

static lv_err ctl_append_raw(lv_control *h, const uint8_t *payload,
                             size_t len, lv_diag *diag)
{
    lv_store_log_append spec;
    lv_store_log_append_result ares;
    lv_diag sd;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    memset(&ares, 0, sizeof(ares));
    memset(&sd, 0, sizeof(sd));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.writer_id = h->writer_id;
    spec.kind = (uint32_t)LV_LOG_KIND_CUSTOM;
    spec.payload.ptr = payload;
    spec.payload.len = len;
    spec.required_durability = h->cfg.required_durability;
    ares.struct_size = (uint32_t)sizeof(ares);
    err = h->cfg.store->append_log(h->cfg.store_handle, &spec, &ares, &sd);
    if (err != LV_OK) {
        if (diag != NULL) {
            *diag = sd;
        }
        return err;
    }
    if (ares.outcome != (uint32_t)LV_STORE_OUTCOME_COMPLETED ||
        ares.persisted != 1u ||
        ares.achieved_durability < h->cfg.required_durability ||
        ares.sequence == 0u) {
        return ctl_fail(diag, LV_E_NOT_READY,
                        ares.outcome == (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED
                            ? LV_REASON_NOT_READY : LV_REASON_UNKNOWN_OUTCOME,
                        LVMPS_CONTROL_DETAIL_DURABILITY);
    }
    return LV_OK;
}

static lv_err ctl_append_alloc(lv_control *h, uint64_t gen, lv_diag *diag)
{
    uint8_t buf[64];
    size_t o = 0u;
    uint64_t ts = 0u;
    (void)ctl_now_ns(h, &ts);
    o = ctl_put32(buf, o, CTL_LOG_MAGIC);
    o = ctl_put32(buf, o, CTL_REC_ALLOC);
    o = ctl_put64(buf, o, h->realm);
    o = ctl_put64(buf, o, h->boot_generation);
    o = ctl_put64(buf, o, gen);
    o = ctl_put64(buf, o, ts);
    o = ctl_put64(buf, o, 0u);
    return ctl_append_raw(h, buf, o, diag);
}

static size_t ctl_encode_publish(const lv_control_record *rec, const char *image,
                                 uint8_t *buf)
{
    size_t o = 0u;
    uint32_t i;
    uint32_t img_len = image != NULL ? (uint32_t)strlen(image) : 0u;
    o = ctl_put32(buf, o, CTL_LOG_MAGIC);
    o = ctl_put32(buf, o, CTL_REC_PUBLISH);
    o = ctl_put64(buf, o, rec->control.realm);
    o = ctl_put64(buf, o, rec->control.boot_generation);
    o = ctl_put64(buf, o, rec->control.generation);
    o = ctl_put64(buf, o, rec->previous_generation);
    o = ctl_put64(buf, o, rec->endpoint_id);
    o = ctl_put32(buf, o, rec->holder.role);
    o = ctl_put64(buf, o, rec->holder.issuance_domain);
    o = ctl_put64(buf, o, rec->holder.boot_generation);
    o = ctl_put64(buf, o, (uint64_t)rec->holder.pid);
    o = ctl_put64(buf, o, rec->holder.start_time);
    o = ctl_put64(buf, o, rec->holder.control_generation);
    o = ctl_put64(buf, o, rec->holder.instance_generation);
    o = ctl_put32(buf, o, rec->holder.flags);
    o = ctl_put64(buf, o, rec->domain.realm);
    o = ctl_put64(buf, o, rec->domain.instance);
    o = ctl_put64(buf, o, rec->domain.generation);
    o = ctl_put64(buf, o, rec->execution_generation);
    o = ctl_put32(buf, o, rec->alive_instances);
    o = ctl_put32(buf, o, rec->lost_instances);
    o = ctl_put32(buf, o, rec->unverifiable_instances);
    o = ctl_put32(buf, o, rec->blocked_instances);
    o = ctl_put32(buf, o, rec->phase);
    o = ctl_put32(buf, o, rec->flags);
    o = ctl_put32(buf, o, rec->old_isolated);
    o = ctl_put32(buf, o, rec->old_released);
    o = ctl_put32(buf, o, rec->kernel_bindings_changed);
    o = ctl_put32(buf, o, 0u);
    o = ctl_put64(buf, o, rec->published_at.ns);
    o = ctl_put64(buf, o, rec->published_at.boot_generation);
    o = ctl_put64(buf, o, rec->released_at.ns);
    o = ctl_put64(buf, o, rec->released_at.boot_generation);
    o = ctl_put32(buf, o, img_len);
    for (i = 0u; i < img_len; ++i) {
        buf[o + i] = (uint8_t)image[i];
    }
    return o + img_len;
}

static int ctl_decode_publish(const uint8_t *buf, size_t len, size_t *off,
                              lv_control_record *rec, char *image,
                              size_t image_cap)
{
    size_t o = *off;
    uint32_t u = 0u;
    uint64_t v = 0u;
    uint32_t img_len = 0u;
    uint32_t i;
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->control.realm = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->control.boot_generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->control.generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->previous_generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->endpoint_id = v;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->holder.role = u;
    rec->holder.struct_size = (uint32_t)sizeof(rec->holder);
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.issuance_domain = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.boot_generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.pid = (int64_t)v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.start_time = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.control_generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->holder.instance_generation = v;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->holder.flags = u;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->domain.realm = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->domain.instance = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->domain.generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->execution_generation = v;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->alive_instances = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->lost_instances = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->unverifiable_instances = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->blocked_instances = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->phase = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->flags = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->old_isolated = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->old_released = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    rec->kernel_bindings_changed = u;
    if (!ctl_get32(buf, len, &o, &u)) { return 0; }
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->published_at.ns = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->published_at.boot_generation = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->released_at.ns = v;
    if (!ctl_get64(buf, len, &o, &v)) { return 0; }
    rec->released_at.boot_generation = v;
    if (!ctl_get32(buf, len, &o, &img_len)) { return 0; }
    if (img_len >= image_cap || o + img_len > len) { return 0; }
    for (i = 0u; i < img_len; ++i) {
        image[i] = (char)buf[o + i];
    }
    image[img_len] = '\0';
    o += img_len;
    rec->published = (rec->flags & (uint32_t)LV_CONTROL_RECORD_FLAG_PUBLISHED) != 0u
                         ? 1u : 0u;
    rec->image_commit = image[0] != '\0' ? image : NULL;
    *off = o;
    return 1;
}

lv_err ctl_persist_publish(lv_control *h, const lv_control_record *rec,
                           const char *image, lv_diag *diag)
{
    uint8_t buf[640];
    size_t len;
    if (strnlen(image != NULL ? image : "", CTL_STR_IMAGE) >= CTL_STR_IMAGE) {
        return ctl_args(diag);
    }
    len = ctl_encode_publish(rec, image, buf);
    return ctl_append_raw(h, buf, len, diag);
}

static lv_err ctl_load(lv_control *h, lv_diag *diag)
{
    lv_store_log_scan spec;
    lv_store_log_scan_result sres;
    lv_diag sd;
    lv_log_record recs[16];
    uint8_t pbuf[4096];
    uint64_t from = 0u;
    lv_err err;
    for (;;) {
        uint32_t r;
        memset(&spec, 0, sizeof(spec));
        memset(&sres, 0, sizeof(sres));
        memset(&sd, 0, sizeof(sd));
        memset(recs, 0, sizeof(recs));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.writer_id = h->writer_id;
        spec.from_sequence = from;
        spec.out_records = recs;
        spec.record_cap = 16u;
        spec.payload_buf = pbuf;
        spec.payload_cap = sizeof(pbuf);
        sres.struct_size = (uint32_t)sizeof(sres);
        err = h->cfg.store->scan_log(h->cfg.store_handle, &spec, &sres, &sd);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = sd;
            }
            return err;
        }
        if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) != 0u) {
            return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_CONTROL_DETAIL_DURABILITY);
        }
        for (r = 0u; r < sres.records_read; ++r) {
            const uint8_t *p = recs[r].payload.ptr;
            size_t len = recs[r].payload.len;
            uint32_t magic;
            uint32_t type;
            size_t o;
            if (p == NULL || len < 16u) {
                return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_CONTROL_DETAIL_DURABILITY);
            }
            magic = ctl_rd32(p);
            type = ctl_rd32(p + 4);
            if (magic != CTL_LOG_MAGIC) {
                return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_CONTROL_DETAIL_DURABILITY);
            }
            o = 8u;
            if (type == CTL_REC_ALLOC) {
                uint64_t realm = 0u, boot = 0u, gen = 0u;
                if (len < 48u || !ctl_get64(p, len, &o, &realm) ||
                    !ctl_get64(p, len, &o, &boot) ||
                    !ctl_get64(p, len, &o, &gen)) {
                    return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_CONTROL_DETAIL_DURABILITY);
                }
                if (realm == h->realm && boot == h->boot_generation &&
                    gen > h->last_gen) {
                    h->last_gen = gen;
                }
            } else if (type == CTL_REC_PUBLISH) {
                lv_control_record rec;
                char img[CTL_STR_IMAGE];
                size_t used = o;
                memset(img, 0, sizeof(img));
                if (!ctl_decode_publish(p, len, &used, &rec, img, sizeof(img))) {
                    return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_CONTROL_DETAIL_DURABILITY);
                }
                if (rec.control.realm == h->realm &&
                    rec.control.boot_generation == h->boot_generation) {
                    (void)ctl_copy_str(h->rec_image, sizeof(h->rec_image), img);
                    rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
                    h->rec = rec;
                    h->have_published = rec.published != 0u ? 1 : 0;
                    if (rec.control.generation > h->last_gen) {
                        h->last_gen = rec.control.generation;
                    }
                }
            }
        }
        if (sres.records_read == 0u) {
            break;
        }
        if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_HAS_MORE) == 0u) {
            break;
        }
        from = sres.next_sequence;
    }
    if (h->have_published != 0) {
        h->rec.image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    }
    return LV_OK;
}

/* ---------------------------------------------------------- open/close */

lv_err lvmps_control_open(const lv_control_config *cfg, lv_control **out,
                          lv_diag *diag)
{
    lv_control *h;
    uint64_t tag;
    lv_err err;
    if (out == NULL) {
        return ctl_args(diag);
    }
    *out = NULL;
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->arena == NULL ||
        cfg->realm == 0u || cfg->boot_generation == 0u || cfg->store == NULL ||
        cfg->store_handle == NULL || cfg->clock == NULL ||
        cfg->max_instances == 0u ||
        cfg->max_instances > LVMPS_CONTROL_MAX_INSTANCES ||
        cfg->max_txns == 0u || cfg->max_txns > LVMPS_CONTROL_MAX_TXNS ||
        cfg->required_durability > (uint32_t)LV_AT2_MULTI_FILE) {
        return ctl_args(diag);
    }
    if (cfg->store->append_log == NULL || cfg->store->scan_log == NULL) {
        return ctl_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                        LVMPS_PROCESS_DETAIL_ARGS);
    }
    h = (lv_control *)calloc(1u, sizeof(*h));
    if (h == NULL) {
        return ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_CONTROL_DETAIL_CAPACITY);
    }
    h->cfg = *cfg;
    h->realm = cfg->realm;
    h->boot_generation = cfg->boot_generation;
    h->max_instances = cfg->max_instances;
    h->max_txns = cfg->max_txns;
    {
        pthread_mutexattr_t mattr;
        (void)pthread_mutexattr_init(&mattr);
        (void)pthread_mutexattr_settype(&mattr, PTHREAD_MUTEX_RECURSIVE);
        (void)pthread_mutex_init(&h->lock, &mattr);
        (void)pthread_mutexattr_destroy(&mattr);
    }
    tag = lvmps_fnv1a64(CTL_WRITER_TAG, sizeof(CTL_WRITER_TAG) - 1u);
    h->writer_id = tag ^ cfg->realm ^ (cfg->boot_generation * UINT64_C(0x9E3779B97F4A7C15));
    if (h->writer_id == 0u) {
        h->writer_id = 1u;
    }
    err = ctl_load(h, diag);
    if (err != LV_OK) {
        (void)pthread_mutex_destroy(&h->lock);
        free(h);
        return err;
    }
    *out = h;
    return LV_OK;
}

void ctl_txn_free(ctl_txn *t)
{
    if (t == NULL) {
        return;
    }
    free(t->insts);
    memset(t, 0, sizeof(*t));
}

lv_err lvmps_control_close(lv_control *control, lv_diag *diag)
{
    uint32_t i;
    if (control == NULL) {
        return ctl_args(diag);
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_TXNS; ++i) {
        ctl_txn_free(&control->txns[i]);
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_SHM; ++i) {
        if (control->shms[i].used && control->shms[i].fd >= 0) {
            (void)close(control->shms[i].fd);
        }
    }
    (void)pthread_mutex_destroy(&control->lock);
    free(control);
    return LV_OK;
}

/* -------------------------------------------------------- generation */

lv_err lvmps_control_allocate_generation(lv_control *control,
                                        uint64_t *out_generation,
                                        lv_diag *diag)
{
    lv_control *h = control;
    uint64_t gen;
    uint64_t now_ns = 0u;
    lv_err err;
    if (h == NULL || out_generation == NULL) {
        return ctl_args(diag);
    }
    *out_generation = 0u;
    (void)pthread_mutex_lock(&h->lock);
    if (h->last_gen == UINT64_MAX) {
        (void)pthread_mutex_unlock(&h->lock);
        return ctl_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_CONTROL_DETAIL_NOT_READY);
    }
    gen = h->last_gen + 1u;
    err = ctl_append_alloc(h, gen, diag);
    if (err != LV_OK) {
        /* Unknown outcome: never reuse the candidate generation. */
        if (diag != NULL && diag->reason == LV_REASON_UNKNOWN_OUTCOME) {
            h->last_gen = gen;
        }
        (void)pthread_mutex_unlock(&h->lock);
        return err;
    }
    h->last_gen = gen;
    h->stats.generations_allocated += 1u;
    (void)ctl_now_ns(h, &now_ns);
    if (!h->have_published) {
        lv_control_record nr;
        memset(&nr, 0, sizeof(nr));
        nr.struct_size = (uint32_t)sizeof(nr);
        nr.published = 1u;
        nr.flags = (uint32_t)LV_CONTROL_RECORD_FLAG_PUBLISHED;
        nr.control.realm = h->realm;
        nr.control.boot_generation = h->boot_generation;
        nr.control.generation = gen;
        nr.published_at.ns = now_ns;
        nr.published_at.boot_generation = h->boot_generation;
        err = ctl_persist_publish(h, &nr, "", diag);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&h->lock);
            return err;
        }
        h->rec = nr;
        h->rec_image[0] = '\0';
        h->have_published = 1;
        h->stats.published += 1u;
    }
    *out_generation = gen;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

/* ------------------------------------------------------- observation */

lv_err lvmps_control_get_control(const lv_control *control,
                                 lv_control_record *out, lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    if (h == NULL || out == NULL) {
        return ctl_args(diag);
    }
    if (out->struct_size != 0u && out->struct_size != (uint32_t)sizeof(*out)) {
        return ctl_args(diag);
    }
    (void)pthread_mutex_lock(&h->lock);
    if (h->have_published) {
        *out = h->rec;
        out->image_commit = h->rec_image[0] != '\0' ? h->rec_image : NULL;
    } else {
        memset(out, 0, sizeof(*out));
    }
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

ctl_txn *ctl_find_txn(lv_control *h, uint64_t txn_id)
{
    uint32_t i;
    if (txn_id == 0u) {
        return NULL;
    }
    for (i = 0u; i < LVMPS_CONTROL_MAX_TXNS; ++i) {
        if (h->txns[i].used && h->txns[i].t.txn_id == txn_id) {
            return &h->txns[i];
        }
    }
    return NULL;
}

static void ctl_txn_out(ctl_txn *t, lv_control_txn *out)
{
    *out = t->t;
    out->struct_size = (uint32_t)sizeof(*out);
    out->old_image_commit = t->old_image;
    out->new_image_commit = t->new_image;
    out->takeover_list_ref = t->list_ref;
    out->isolation_ref = t->isolation_ref;
}

lv_err lvmps_control_get_txn(const lv_control *control, uint64_t txn_id,
                             lv_control_txn *out, lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    ctl_txn *t;
    if (h == NULL || out == NULL ||
        (out->struct_size != 0u && out->struct_size != (uint32_t)sizeof(*out))) {
        return ctl_args(diag);
    }
    (void)pthread_mutex_lock(&h->lock);
    t = ctl_find_txn(h, txn_id);
    if (t == NULL) {
        (void)pthread_mutex_unlock(&h->lock);
        return ctl_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_CONTROL_DETAIL_UNKNOWN);
    }
    ctl_txn_out(t, out);
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

lv_err lvmps_control_list_instances(const lv_control *control,
                                    lv_control_instance *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    ctl_txn *last = NULL;
    uint32_t i;
    uint32_t n = 0u;
    if (h == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return ctl_args(diag);
    }
    (void)pthread_mutex_lock(&h->lock);
    for (i = 0u; i < LVMPS_CONTROL_MAX_TXNS; ++i) {
        if (h->txns[i].used) {
            if (last == NULL || h->txns[i].t.txn_id > last->t.txn_id) {
                last = &h->txns[i];
            }
        }
    }
    if (last == NULL) {
        *out_count = 0u;
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    *out_count = last->inst_count;
    for (i = 0u; i < last->inst_count && n < cap; ++i) {
        out[n] = last->insts[i].v;
        n += 1u;
    }
    (void)pthread_mutex_unlock(&h->lock);
    if (last->inst_count > cap) {
        return ctl_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                        LVMPS_CONTROL_DETAIL_CAPACITY);
    }
    return LV_OK;
}

lv_err lvmps_control_stats(const lv_control *control, lv_control_stats *out,
                           lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    if (h == NULL || out == NULL) {
        return ctl_args(diag);
    }
    (void)pthread_mutex_lock(&h->lock);
    *out = h->stats;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}

/* ------------------------------------------------- command admission */

static int ctl_identity_valid(const lv_process_identity *id)
{
    if (id == NULL || id->struct_size != (uint32_t)sizeof(*id)) {
        return 0;
    }
    if (id->role < (uint32_t)LV_PROCESS_ROLE_STAGE0 ||
        id->role > (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER) {
        return 0;
    }
    return id->issuance_domain != 0u && id->boot_generation != 0u &&
           id->pid > 0 && id->start_time != 0u;
}

static void ctl_cmd_reject(lv_control_command_result *out, uint32_t flags,
                           lv_err status, lv_reason reason, const char *detail,
                           lv_control_id current)
{
    out->flags = flags;
    out->accepted = 0u;
    out->current_control = current;
    out->status = status;
    out->reason = reason;
    out->detail = detail;
}

lv_err lvmps_control_authorize_command(const lv_control *control,
                                       const lv_control_command *cmd,
                                       lv_control_command_result *out,
                                       lv_diag *diag)
{
    lv_control *h = (lv_control *)(uintptr_t)control;
    lv_control_id current;
    uint64_t now_ns = 0u;
    if (h == NULL || cmd == NULL || out == NULL) {
        return ctl_args(diag);
    }
    if (cmd->struct_size != (uint32_t)sizeof(*cmd) || cmd->flags != 0u ||
        cmd->reserved != 0u) {
        return ctl_args(diag);
    }
    if (out->struct_size != 0u && out->struct_size != (uint32_t)sizeof(*out)) {
        return ctl_args(diag);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    memset(&current, 0, sizeof(current));
    (void)pthread_mutex_lock(&h->lock);
    if (h->have_published) {
        current = h->rec.control;
    }
    out->current_control = current;
    if (!ctl_identity_valid(&cmd->sender) ||
        !lvmps_op_id_valid(cmd->op) || !lvmps_cell_id_valid(cmd->target) ||
        cmd->target_generation == 0u || cmd->endpoint_id == 0u ||
        cmd->control.generation == 0u ||
        cmd->control.realm != h->realm ||
        cmd->control.boot_generation != h->boot_generation) {
        ctl_cmd_reject(out, (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_NOT_PUBLISHED,
                       LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (cmd->deadline.boot_generation != h->boot_generation ||
        !ctl_now_ns(h, &now_ns) || now_ns >= cmd->deadline.ns) {
        ctl_cmd_reject(out, 0u, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       LVMPS_XPROC_DETAIL_DEADLINE, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (!h->have_published) {
        ctl_cmd_reject(out,
                       (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_NOT_PUBLISHED,
                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_NOT_PUBLISHED, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (h->fenced != 0) {
        if (cmd->control.generation <= h->fenced_gen) {
            h->stats.old_commands_rejected += 1u;
            ctl_cmd_reject(out,
                           (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION,
                           LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_CONTROL_DETAIL_OLD_GENERATION, current);
        } else {
            ctl_cmd_reject(out,
                           (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_NOT_PUBLISHED,
                           LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_CONTROL_DETAIL_NOT_PUBLISHED, current);
        }
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (cmd->control.generation < h->rec.control.generation) {
        h->stats.old_commands_rejected += 1u;
        ctl_cmd_reject(out,
                       (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION,
                       LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_CONTROL_DETAIL_OLD_GENERATION, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (cmd->control.generation != h->rec.control.generation) {
        ctl_cmd_reject(out,
                       (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_NOT_PUBLISHED,
                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_CONTROL_DETAIL_NOT_PUBLISHED, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (h->rec.endpoint_id != 0u && cmd->endpoint_id != h->rec.endpoint_id) {
        ctl_cmd_reject(out, 0u, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (h->rec.holder.pid > 0) {
        if (cmd->sender.role != h->rec.holder.role ||
            cmd->sender.issuance_domain != h->rec.holder.issuance_domain ||
            cmd->sender.boot_generation != h->rec.holder.boot_generation ||
            cmd->sender.pid != h->rec.holder.pid ||
            cmd->sender.start_time != h->rec.holder.start_time ||
            (h->rec.holder.control_generation != 0u &&
             cmd->sender.control_generation != h->rec.holder.control_generation) ||
            cmd->sender.instance_generation != h->rec.holder.instance_generation) {
            ctl_cmd_reject(out, 0u, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH, current);
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
    } else if (cmd->sender.control_generation != 0u &&
               cmd->sender.control_generation != h->rec.control.generation) {
        ctl_cmd_reject(out, 0u, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH, current);
        (void)pthread_mutex_unlock(&h->lock);
        return LV_OK;
    }
    if (cmd->auth_ref != 0u) {
        ctl_proof *pr = ctl_find_proof(h, cmd->auth_ref);
        if (pr == NULL) {
            ctl_cmd_reject(out, 0u, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_MISSING,
                           LVMPS_PROOF_DETAIL_UNKNOWN, current);
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
        if (pr->p.target_instance.realm != cmd->target.realm ||
            pr->p.target_instance.instance != cmd->target.instance ||
            pr->p.target_instance.generation != cmd->target.generation ||
            pr->p.target_generation != cmd->target_generation ||
            pr->p.op.issuance_domain != cmd->op.issuance_domain ||
            pr->p.op.boot_generation != cmd->op.boot_generation ||
            pr->p.op.sequence != cmd->op.sequence) {
            ctl_cmd_reject(out, 0u, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_DENIED,
                           LVMPS_PROOF_DETAIL_UNAUTHORIZED, current);
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
        if (cmd->deadline.boot_generation != pr->p.expires_at.boot_generation ||
            now_ns >= pr->p.expires_at.ns) {
            ctl_cmd_reject(out, 0u, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           LVMPS_PROOF_DETAIL_EXPIRED, current);
            (void)pthread_mutex_unlock(&h->lock);
            return LV_OK;
        }
    }
    out->flags = (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED;
    out->accepted = 1u;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->detail = NULL;
    (void)pthread_mutex_unlock(&h->lock);
    return LV_OK;
}