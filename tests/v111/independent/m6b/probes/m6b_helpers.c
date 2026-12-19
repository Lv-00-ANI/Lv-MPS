/* M6b independent verification scenario helpers implementation. */
#include "m6b_helpers.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

void m6b_fmt_diag(const lv_diag *diag, lv_err err, char *buf, size_t cap) {
    (void)snprintf(buf, cap, "err=%d(%s) reason=%d(%s) detail=%s",
                   (int)err, lvmps_err_name(err),
                   diag != NULL ? (int)diag->reason : -1,
                   diag != NULL ? lvmps_reason_name(diag->reason) : "NULL",
                   (diag != NULL && diag->detail != NULL) ? diag->detail : "NULL");
}

int m6b_expect_err(lv_err err, const lv_diag *diag, lv_err want_err,
                   lv_reason want_reason, const char *want_detail) {
    if (err != want_err || diag == NULL || diag->reason != want_reason) return 0;
    if (want_detail == NULL) return 1;
    return diag->detail != NULL && strcmp(diag->detail, want_detail) == 0;
}

int m6b_expect_err_alt(lv_err err, const lv_diag *diag,
                       lv_err e1, lv_reason r1,
                       lv_err e2, lv_reason r2, const char *want_detail) {
    if (m6b_expect_err(err, diag, e1, r1, want_detail)) return 1;
    return m6b_expect_err(err, diag, e2, r2, want_detail);
}

int m6b_expect_err_detail(lv_err err, const lv_diag *diag, const char *want_detail) {
    if (err == LV_OK || diag == NULL || want_detail == NULL) return 0;
    return diag->detail != NULL && strcmp(diag->detail, want_detail) == 0;
}

int m6b_dir_exists(const char *path) {
    struct stat st;
    return path != NULL && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int m6b_file_exists(const char *path) {
    struct stat st;
    return path != NULL && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int m6b_mkdir_p(const char *path) {
    char tmp[1024];
    size_t len;
    if (path == NULL) return -1;
    (void)snprintf(tmp, sizeof(tmp), "%s", path);
    len = strlen(tmp);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

int m6b_run_capture(const char *cmd, char *out, size_t cap) {
    FILE *f;
    size_t off = 0;
    int status;
    if (out != NULL && cap > 0) out[0] = '\0';
    f = popen(cmd, "r");
    if (f == NULL) return -1;
    while (out != NULL && off + 1 < cap) {
        size_t n = fread(out + off, 1, cap - 1 - off, f);
        if (n == 0) break;
        off += n;
    }
    if (out != NULL && cap > 0) out[off] = '\0';
    status = pclose(f);
    if (status < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + WTERMSIG(status);
}

int m6b_git_capture(const char *repo, const char *args, char *out, size_t cap) {
    char cmd[4096];
    (void)snprintf(cmd, sizeof(cmd), "git -C %s %s 2>&1", repo, args);
    return m6b_run_capture(cmd, out, cap);
}

int m6b_copy_file(const char *src, const char *dst) {
    unsigned char buf[65536];
    int in = open(src, O_RDONLY);
    int out;
    if (in < 0) return -1;
    out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { close(in); return -1; }
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0) { close(in); close(out); return -1; }
        if (n == 0) break;
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w <= 0) { close(in); close(out); return -1; }
            off += w;
        }
    }
    close(in);
    return close(out) == 0 ? 0 : -1;
}

/* ------------------------------------------------------------- store ops */
lv_err m6b_store_publish(lv_store *s, uint32_t area, const char *ns,
                         const char *name, const void *data, size_t len,
                         const char *source_path, uint32_t required,
                         lv_store_write_result *out, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_object_spec spec;
    if (ops == NULL || ops->publish_object == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = area;
    spec.namespace = ns;
    spec.name = name;
    spec.data.ptr = (const uint8_t *)data;
    spec.data.len = data != NULL ? len : 0u;
    spec.source_path = source_path;
    spec.required_durability = required;
    if (out != NULL) memset(out, 0, sizeof(*out));
    return ops->publish_object(s, &spec, out, diag);
}

lv_err m6b_store_read(lv_store *s, uint32_t area, const char *ns,
                      const char *name, const char *revision,
                      const lv_digest *expected_digest,
                      uint8_t *buf, size_t cap, size_t *out_len,
                      lv_store_object_info *info, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_object_read spec;
    lv_bytes_out out;
    if (ops == NULL || ops->read_object == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = area;
    spec.namespace = ns;
    spec.name = name;
    spec.revision = revision;
    if (expected_digest != NULL) spec.expected_digest = *expected_digest;
    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = cap;
    if (info != NULL) memset(info, 0, sizeof(*info));
    lv_err err = ops->read_object(s, &spec, &out, info, diag);
    if (out_len != NULL) *out_len = out.len;
    return err;
}

lv_err m6b_store_append_log(lv_store *s, uint64_t writer_id, uint32_t kind,
                            lv_op_id op, lv_cell_id subject,
                            const void *payload, size_t len,
                            uint32_t required,
                            lv_store_log_append_result *out, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_log_append spec;
    if (ops == NULL || ops->append_log == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.writer_id = writer_id;
    spec.kind = kind;
    spec.op = op;
    spec.subject = subject;
    spec.payload.ptr = (const uint8_t *)payload;
    spec.payload.len = len;
    spec.required_durability = required;
    if (out != NULL) memset(out, 0, sizeof(*out));
    return ops->append_log(s, &spec, out, diag);
}

lv_err m6b_store_scan_log(lv_store *s, uint64_t writer_id,
                          uint64_t from_sequence,
                          lv_log_record *records, uint32_t record_cap,
                          uint8_t *payload_buf, size_t payload_cap,
                          lv_store_log_scan_result *out, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_log_scan spec;
    if (ops == NULL || ops->scan_log == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.writer_id = writer_id;
    spec.from_sequence = from_sequence;
    spec.out_records = records;
    spec.record_cap = record_cap;
    spec.payload_buf = payload_buf;
    spec.payload_cap = payload_cap;
    if (out != NULL) memset(out, 0, sizeof(*out));
    return ops->scan_log(s, &spec, out, diag);
}

void m6b_cache_key_init(lv_cache_key *k, uint64_t type_id, uint64_t type_version,
                        uint64_t content_hash, uint64_t created_by,
                        const void *payload, size_t len) {
    memset(k, 0, sizeof(*k));
    k->struct_size = (uint32_t)sizeof(*k);
    k->representation_version = LVMPS_CACHE_REPRESENTATION_V1;
    k->type_id = type_id;
    k->type_version = type_version;
    k->content_hash = content_hash;
    k->cache_digest = m6bv_fnv1a64(payload, len);
    k->created_by = created_by;
}

lv_err m6b_store_cache_put(lv_store *s, uint64_t type_id, uint64_t type_version,
                           uint64_t content_hash, uint64_t created_by,
                           const void *payload, size_t len, uint32_t required,
                           lv_store_write_result *out, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_cache_put spec;
    if (ops == NULL || ops->cache_put == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.required_durability = required;
    m6b_cache_key_init(&spec.key, type_id, type_version, content_hash, created_by, payload, len);
    spec.payload.ptr = (const uint8_t *)payload;
    spec.payload.len = len;
    if (out != NULL) memset(out, 0, sizeof(*out));
    return ops->cache_put(s, &spec, out, diag);
}

lv_err m6b_store_cache_get(lv_store *s, uint64_t type_id, uint64_t type_version,
                           uint64_t content_hash, uint64_t cache_digest,
                           uint64_t created_by, uint8_t *buf, size_t cap,
                           size_t *out_len, lv_cache_info *info, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_cache_key key;
    lv_bytes_out out;
    if (ops == NULL || ops->cache_get == NULL) return LV_E_NOT_READY;
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.representation_version = LVMPS_CACHE_REPRESENTATION_V1;
    key.type_id = type_id;
    key.type_version = type_version;
    key.content_hash = content_hash;
    key.cache_digest = cache_digest;
    key.created_by = created_by;
    memset(&out, 0, sizeof(out));
    out.buf = buf;
    out.cap = cap;
    if (info != NULL) memset(info, 0, sizeof(*info));
    lv_err err = ops->cache_get(s, &key, &out, info, diag);
    if (out_len != NULL) *out_len = out.len;
    return err;
}

/* -------------------------------------------------------- binding builders */
static void m6b_key_domain(lv_binding_key *k, uint64_t realm, uint64_t domain) {
    memset(k, 0, sizeof(*k));
    k->scope = LV_BINDING_SCOPE_DOMAIN;
    k->realm = realm;
    k->domain = domain;
}

void m6b_bind_auth_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                           uint64_t gen) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_AUTH_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.auth.auth_kind = LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    r->u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.auth.provider_path_class = LV_AUTH_FAST;
    r->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r->u.auth.provider_version = 1u;
    r->u.auth.provider_caps = 0u;
    r->u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    r->u.auth.issuer_id_hash = UINT64_C(0x1111222233334444);
    r->u.auth.reserved = 0;
    r->u.auth.reserved2 = 0;
}

void m6b_bind_auth_user(lv_binding_record *r, uint64_t realm, uint64_t domain,
                        uint64_t gen, uint64_t provider_id_hash, uint64_t issuer_id_hash) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_AUTH_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.auth.auth_kind = LV_BINDING_AUTH_USER_PLUGIN;
    r->u.auth.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.auth.provider_path_class = LV_AUTH_SLOW;
    r->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r->u.auth.provider_version = 2u;
    r->u.auth.provider_caps = 0u;
    r->u.auth.provider_id_hash = provider_id_hash;
    r->u.auth.issuer_id_hash = issuer_id_hash;
    r->u.auth.reserved = 0;
    r->u.auth.reserved2 = 0;
}

void m6b_bind_disposal_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                               uint64_t gen, uint64_t issuer_id_hash) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r->u.disposal.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.disposal.issuer_id_hash = issuer_id_hash;
}

void m6b_bind_mode_grant(lv_binding_record *r, uint64_t realm, uint64_t domain,
                         uint64_t gen, uint64_t grantor_id_hash,
                         uint32_t subject_relation) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_MODE_GRANT;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_domain(&r->key, realm, domain);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.mode.mode = LV_MODE_UNRESTRICTED;
    r->u.mode.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.mode.scope_flags = LV_MODE_SCOPE_FLAG_NONE;
    r->u.mode.subject_relation = subject_relation;
    r->u.mode.grantor_id_hash = grantor_id_hash;
}

static void m6b_key_cell(lv_binding_key *k, const lv_cell_id *cell) {
    memset(k, 0, sizeof(*k));
    k->scope = LV_BINDING_SCOPE_CELL;
    k->realm = cell->realm;
    k->cell = *cell;
}

void m6b_bind_type_match(lv_binding_record *r, const lv_type_record *type,
                         const lv_cell_id *cell, uint64_t gen) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_TYPE_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_cell(&r->key, cell);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    r->u.type.pin_flags = 0;
    r->u.type.type_id = type->type_id;
    r->u.type.type_version = type->type_version;
    r->u.type.type_content_hash = type->content_hash;
    r->u.type.type_model_hash = type->model.content_hash;
    r->u.type.checker_pin_count = 1u;
    r->u.type.checker_pins[0].checker_id = type->checker.checker_id;
    r->u.type.checker_pins[0].checker_id_hash = type->checker.checker_id_hash;
    r->u.type.checker_pins[0].checker_version = type->checker.checker_version;
    r->u.type.checker_pins[0].path_class = type->checker.path_class;
    r->u.type.checker_pins[0].content_hash = type->checker.content_hash;
}

void m6b_bind_type_foreign(lv_binding_record *r, const lv_cell_id *cell,
                           uint64_t gen) {
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = LV_BINDING_KIND_TYPE_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    m6b_key_cell(&r->key, cell);
    r->record_generation = gen;
    r->issued_at_ns = 1000000000ull;
    r->u.type.format = LVMPS_TYPE_BINDING_FORMAT_V1;
    r->u.type.pin_flags = 0;
    r->u.type.type_id = UINT64_C(0x7f7f7f7f7f7f7f7f);
    r->u.type.type_version = 99u;
    r->u.type.type_content_hash = UINT64_C(0x123456789abcdef0);
    r->u.type.type_model_hash = 0;
    r->u.type.checker_pin_count = 1u;
    r->u.type.checker_pins[0].checker_id = "foreign.checker";
    r->u.type.checker_pins[0].checker_id_hash = m6bv_fnv1a64("foreign.checker", 15u);
    r->u.type.checker_pins[0].checker_version = 1u;
    r->u.type.checker_pins[0].path_class = LV_CHECKER_SLOW;
    r->u.type.checker_pins[0].content_hash = UINT64_C(0x0fedcba987654321);
}

lv_cell_id m6b_cell_id(uint64_t instance, uint64_t generation) {
    lv_cell_id c;
    c.realm = M6B_FX_REALM;
    c.instance = instance;
    c.generation = generation;
    return c;
}

lv_op_id m6b_op_id(uint64_t seq) {
    lv_op_id op;
    op.issuance_domain = M6B_FX_ISSUANCE_DOMAIN;
    op.boot_generation = 1u;
    op.sequence = seq;
    return op;
}
