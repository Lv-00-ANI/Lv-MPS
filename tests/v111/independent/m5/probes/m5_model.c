/* M5 independent verification model helpers implementation. */
#include "m5_model.h"

#include <string.h>

uint64_t m5v_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

lv_cell_id m5_cell(uint64_t realm, uint64_t instance, uint64_t generation) {
    lv_cell_id c;
    c.realm = realm;
    c.instance = instance;
    c.generation = generation;
    return c;
}

bool m5_cell_zero(lv_cell_id c) {
    return c.realm == 0u && c.instance == 0u && c.generation == 0u;
}

bool m5_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

lv_op_id m5_op(uint64_t issuance, uint64_t seq) {
    lv_op_id o;
    o.issuance_domain = issuance;
    o.boot_generation = lvmps_boot_generation();
    o.sequence = seq;
    return o;
}

bool m5_op_eq(lv_op_id a, lv_op_id b) {
    return a.issuance_domain == b.issuance_domain &&
           a.boot_generation == b.boot_generation && a.sequence == b.sequence;
}

bool m5_detail_is(const lv_diag *d, const char *token) {
    if (d == NULL || token == NULL || d->detail == NULL) {
        return false;
    }
    return strcmp(d->detail, token) == 0;
}

lv_err m5_expect_err(lv_err got, lv_diag *d, lv_err want, lv_reason reason,
                     const char *detail, const char **why) {
    if (why != NULL) {
        *why = "";
    }
    if (got != want) {
        if (why != NULL) {
            *why = "status mismatch";
        }
        return got;
    }
    if (want == LV_OK) {
        return got;
    }
    if (d == NULL) {
        if (why != NULL) {
            *why = "missing diag";
        }
        return got;
    }
    if (d->reason != reason) {
        if (why != NULL) {
            *why = "reason mismatch";
        }
        return got;
    }
    if (!m5_detail_is(d, detail)) {
        if (why != NULL) {
            *why = "detail mismatch";
        }
        return got;
    }
    return got;
}

lv_evidence m5_evidence(uint32_t kind, const char *text) {
    lv_evidence e;
    memset(&e, 0, sizeof(e));
    e.kind = kind;
    e.version = 1u;
    if (text == NULL) {
        text = "m5v-evidence";
    }
    e.data = (const uint8_t *)text;
    e.len = strlen(text);
    e.digest = m5v_fnv1a64(text, e.len);
    return e;
}

lv_protocol_ref m5_proto(const char *id, uint64_t version, uint64_t content_hash,
                         uint64_t interface_hash) {
    lv_protocol_ref p;
    memset(&p, 0, sizeof(p));
    p.protocol_id = id;
    p.protocol_version = version;
    p.content_hash = content_hash;
    p.interface_hash = interface_hash;
    return p;
}

lv_dep_edge m5_edge(lv_cell_id consumer, uint64_t realm, const char *key,
                    const char *role, const char *proto_id, uint64_t content_hash,
                    uint32_t flags) {
    lv_dep_edge e;
    memset(&e, 0, sizeof(e));
    e.struct_size = (uint32_t)sizeof(e);
    e.flags = flags;
    e.consumer = consumer;
    e.role = role;
    e.realm = realm;
    e.service_key = key;
    e.protocol = m5_proto(proto_id, 1u, content_hash, 0u);
    return e;
}

void m5_ev_set(lv_independence_evidence *ev, uint64_t a, uint64_t b,
               uint64_t domain, uint64_t execgen) {
    static const char *observer_text = "m5v-independent-observer";
    static const char *basis_text = "m5v-independent-tests";
    memset(ev, 0, sizeof(*ev));
    ev->struct_size = (uint32_t)sizeof(*ev);
    ev->flags = LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE |
                LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B |
                LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A |
                LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B |
                LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A |
                LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED;
    ev->scale = LV_EQUIV_OBSERVABLE;
    ev->status = LV_INDEPENDENCE_PROVEN;
    ev->a.contribution_id = a;
    ev->a.effect_domain_id = domain;
    ev->a.execution_generation = execgen;
    ev->b.contribution_id = b;
    ev->b.effect_domain_id = domain;
    ev->b.execution_generation = execgen;
    ev->forward_commutative = 1u;
    ev->inverse_a_valid_after_b = 1u;
    ev->inverse_b_valid_after_a = 1u;
    ev->undo_a_after_b_equals_b = 1u;
    ev->undo_b_after_a_equals_a = 1u;
    ev->local_results_unchanged = 1u;
    ev->tests_run = LV_INDEPENDENCE_TEST_REQUIRED |
                    LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV |
                    LV_INDEPENDENCE_TEST_LOCAL_RESULTS;
    ev->observed_boot_generation = lvmps_boot_generation();
    ev->observer = observer_text;
    ev->observer_hash = m5v_fnv1a64(observer_text, strlen(observer_text));
    ev->basis_ref = basis_text;
    ev->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-independence-evidence");
}
