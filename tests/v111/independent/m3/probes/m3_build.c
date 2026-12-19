/* M3 independent verification: builders implementation. */
#include "m3_build.h"

#include <string.h>

uint64_t m3_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static const uint8_t m3_ev_bytes[] = "m3v-evidence";

lv_evidence m3_evidence(void) {
    return m3_evidence_named("m3v-evidence");
}

lv_evidence m3_evidence_named(const char *tag) {
    lv_evidence e;
    const uint8_t *p = (const uint8_t *)(tag != NULL ? tag : "m3v-evidence");
    memset(&e, 0, sizeof(e));
    e.kind = LV_EVIDENCE_POLICY;
    e.version = 1u;
    e.data = p;
    e.len = strlen((const char *)p);
    e.digest = m3_fnv1a64(p, e.len);
    (void)m3_ev_bytes;
    return e;
}

lv_protocol_method m3_method(const char *name, const char *signature,
                             uint32_t flags, uint32_t effect_kind) {
    lv_protocol_method m;
    memset(&m, 0, sizeof(m));
    m.name = name;
    m.signature = signature;
    m.flags = flags;
    m.effect_kind = effect_kind;
    return m;
}

lv_protocol_capability m3_cap(const char *name) {
    lv_protocol_capability c;
    memset(&c, 0, sizeof(c));
    c.name = name;
    c.name_hash = m3_fnv1a64(name, strlen(name));
    c.flags = 0u;
    return c;
}

void m3_sem_default(lv_protocol_semantics *sem) {
    memset(sem, 0, sizeof(*sem));
    sem->applicable_scope = "m3v demo realm";
    sem->io = "bytes in; bytes out";
    sem->pre_post = "caller authorized; success means returned";
    sem->timing = "idempotent by op id";
    sem->effects = "none";
    sem->ownership = "borrow during call";
    sem->observation = "content equality; re-resolve on failure";
}

void m3_def_init(lv_protocol_definition *def, const char *id,
                 uint64_t version, uint32_t handover_class,
                 lv_protocol_method *methods, uint32_t method_count,
                 lv_protocol_capability *caps, uint32_t cap_count,
                 const lv_protocol_semantics *sem) {
    memset(def, 0, sizeof(*def));
    def->struct_size = (uint32_t)sizeof(*def);
    def->definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    def->encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    def->protocol_id = id;
    def->protocol_version = version;
    def->major = (uint32_t)(version >> 32);
    def->minor = (uint32_t)(version & 0xffffffffu);
    def->handover_class = handover_class;
    def->method_count = method_count;
    def->methods = methods;
    def->capability_count = cap_count;
    def->capabilities = caps;
    if (sem != NULL) {
        def->semantics = *sem;
    } else {
        m3_sem_default(&def->semantics);
    }
}

void m3_gov_init(lv_protocol_governance *gov, uint64_t realm, lv_op_id op,
                 lv_cell_id actor, uint64_t control_gen,
                 lv_cell_id controller, uint64_t auth_version) {
    memset(gov, 0, sizeof(*gov));
    gov->struct_size = (uint32_t)sizeof(*gov);
    gov->realm = realm;
    gov->op = op;
    gov->actor = actor;
    gov->control_gen = control_gen;
    gov->controller = controller;
    gov->auth_version = auth_version != 0u ? auth_version : 1u;
    gov->mode = LV_MODE_RESTRICTED;
    gov->evidence = m3_evidence();
}

void m3_attest_init(lv_protocol_attestation *att, uint32_t flags,
                    lv_op_id op) {
    memset(att, 0, sizeof(*att));
    att->struct_size = (uint32_t)sizeof(*att);
    att->flags = flags;
    att->op = op;
    att->evidence = m3_evidence();
}

lv_protocol_impl_ref m3_impl_ref(const char *protocol_id,
                                 uint64_t version, uint64_t content_hash,
                                 uint64_t interface_hash,
                                 const char *const *caps,
                                 uint32_t cap_count) {
    lv_protocol_impl_ref r;
    memset(&r, 0, sizeof(r));
    r.protocol_id = protocol_id;
    r.protocol_version = version;
    r.content_hash = content_hash;
    r.interface_hash = interface_hash;
    r.capability_count = cap_count;
    r.capabilities = caps;
    return r;
}

/* ---------------------------------------------------------------- unit */

void m3_unit_init(m3_unit_buf *b, uint64_t realm, const char *unit_id,
                  uint64_t unit_version) {
    memset(b, 0, sizeof(*b));
    b->decl.struct_size = (uint32_t)sizeof(b->decl);
    b->decl.realm = realm;
    b->decl.unit_id = unit_id;
    b->decl.unit_version = unit_version;
    b->decl.faces = b->faces;
    b->decl.entries = b->entries;
    b->decl.edges = b->edges;
}

int m3_unit_add_face(m3_unit_buf *b, uint32_t face_id, uint32_t visibility,
                     uint32_t kind, uint64_t rule_id, const char *name,
                     const char *signature) {
    lv_unit_face *f;
    if (b->face_count >= M3_UNIT_MAX_FACES) {
        return -1;
    }
    f = &b->faces[b->face_count];
    memset(f, 0, sizeof(*f));
    f->struct_size = (uint32_t)sizeof(*f);
    f->face_id = face_id;
    f->visibility = visibility;
    f->kind = kind;
    f->rule_id = rule_id;
    f->name = name;
    f->signature = signature;
    return (int)b->face_count++;
}

int m3_unit_add_entry(m3_unit_buf *b, uint32_t face_id, uint32_t role) {
    lv_unit_entry_binding *e;
    if (b->entry_count >= M3_UNIT_MAX_ENTRIES) {
        return -1;
    }
    e = &b->entries[b->entry_count];
    memset(e, 0, sizeof(*e));
    e->struct_size = (uint32_t)sizeof(*e);
    e->face_id = face_id;
    e->role = role;
    return (int)b->entry_count++;
}

int m3_unit_add_edge(m3_unit_buf *b, uint32_t kind, const char *target_id,
                     uint64_t target_version, uint32_t target_face_id,
                     uint32_t order, uint64_t target_content_hash) {
    lv_unit_edge *e;
    if (b->edge_count >= M3_UNIT_MAX_EDGES) {
        return -1;
    }
    e = &b->edges[b->edge_count];
    memset(e, 0, sizeof(*e));
    e->struct_size = (uint32_t)sizeof(*e);
    e->kind = kind;
    e->target_unit_id = target_id;
    e->target_unit_version = target_version;
    e->target_face_id = target_face_id;
    e->order = order;
    e->target_content_hash = target_content_hash;
    return (int)b->edge_count++;
}

void m3_unit_finalize(m3_unit_buf *b) {
    b->decl.face_count = b->face_count;
    b->decl.entry_count = b->entry_count;
    b->decl.edge_count = b->edge_count;
    b->decl.faces = b->faces;
    b->decl.entries = b->entries;
    b->decl.edges = b->edges;
}

/* --------------------------------------------------------------- slots */

void m3_slot_spec_init(lv_slot_spec *spec, uint64_t realm,
                       const char *service_key, const char *protocol_id) {
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = (uint32_t)sizeof(*spec);
    spec->realm = realm;
    spec->service_key = service_key;
    spec->protocol_id = protocol_id;
    spec->evidence = m3_evidence();
}

void m3_slot_bind_init(lv_slot_bind_spec *spec, uint64_t slot_id,
                       lv_cell_id provider, uint32_t provider_kind,
                       uint32_t handover_class, uint64_t protocol_version,
                       uint64_t content_hash, uint64_t interface_hash,
                       uint64_t expected_epoch, lv_op_id op, lv_cell_id actor) {
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = (uint32_t)sizeof(*spec);
    spec->slot_id = slot_id;
    spec->provider = provider;
    spec->provider_kind = provider_kind;
    spec->handover_class = handover_class;
    spec->protocol_version = protocol_version;
    spec->content_hash = content_hash;
    spec->interface_hash = interface_hash;
    spec->expected_slot_epoch = expected_epoch;
    spec->op = op;
    spec->actor = actor;
    spec->evidence = m3_evidence();
}

void m3_handover_ctl_init(lv_handover_control *ctl, lv_op_id op,
                          lv_cell_id actor, uint64_t auth_version,
                          uint64_t control_gen) {
    memset(ctl, 0, sizeof(*ctl));
    ctl->struct_size = (uint32_t)sizeof(*ctl);
    ctl->op = op;
    ctl->actor = actor;
    ctl->auth_version = auth_version != 0u ? auth_version : 1u;
    ctl->control_gen = control_gen;
    ctl->evidence = m3_evidence();
}

void m3_handover_compat_init(lv_handover_compat *c, uint32_t old_mode,
                             uint32_t new_mode, uint32_t old_class,
                             uint32_t new_class, uint64_t old_auth,
                             uint64_t new_auth, uint64_t old_constraint,
                             uint64_t new_constraint, uint64_t old_disposal,
                             uint64_t new_disposal, uint64_t old_protocol_ver,
                             uint64_t new_protocol_ver,
                             uint64_t old_content, uint64_t new_content,
                             uint64_t old_interface, uint64_t new_interface) {
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->old_mode = old_mode;
    c->new_mode = new_mode;
    c->old_handover_class = old_class;
    c->new_handover_class = new_class;
    c->old_auth_version = old_auth;
    c->new_auth_version = new_auth;
    c->old_constraint_version = old_constraint;
    c->new_constraint_version = new_constraint;
    c->old_disposal_version = old_disposal;
    c->new_disposal_version = new_disposal;
    c->old_protocol_version = old_protocol_ver;
    c->new_protocol_version = new_protocol_ver;
    c->old_protocol_content_hash = old_content;
    c->new_protocol_content_hash = new_content;
    c->old_protocol_interface_hash = old_interface;
    c->new_protocol_interface_hash = new_interface;
}

void m3_baseline_decl_init(lv_handover_baseline_decl *b, uint32_t format,
                           uint32_t digest_algo, uint32_t scope,
                           const char *exclusions) {
    memset(b, 0, sizeof(*b));
    b->struct_size = (uint32_t)sizeof(*b);
    b->format = format;
    b->digest_algo = digest_algo;
    b->scope = scope;
    b->exclusions = exclusions != NULL ? exclusions : "none";
}
