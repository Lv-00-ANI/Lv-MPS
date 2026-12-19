/* M4 probe-local user authorization provider fixtures implementation. */
#include "m4_user_providers.h"

#include <string.h>

static lv_err m4_fill(lv_auth_result *out, lv_tri verdict, uint32_t action,
                      lv_err status, lv_reason reason, uint64_t policy_version) {
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->verdict = verdict;
    out->action = action;
    out->status = status;
    out->reason = reason;
    out->policy_version = policy_version;
    return status == LV_OK ? LV_OK : status;
}

static lv_err m4_prov_decide_v1(void *ctx, const lv_auth_query *q, lv_auth_result *out) {
    m4_prov_state *s = (m4_prov_state *)ctx;
    if (s == NULL || q == NULL) return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u);
    s->calls++;
    s->last_flags = q->flags;
    s->last_facts_codec = q->facts_codec;
    s->last_policy_version = q->policy_version;
    s->last_query = *q;
    if ((q->flags & (LV_AUTH_QUERY_FLAG_CROSS_OBJECT | LV_AUTH_QUERY_FLAG_MODE_GRANT)) != 0u) {
        /* A v1-only provider must never be sent M4-special queries by the host.
         * If it is, count it and refuse to allow. */
        s->special_in_v1++;
        return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
    }
    switch ((m4_prov_mode)s->mode) {
    case M4_PROV_ALLOW:
        return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_OK, LV_REASON_NONE, q->policy_version);
    case M4_PROV_DENY:
        return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
    case M4_PROV_UNDECIDED:
        return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
    case M4_PROV_ERROR:
        return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_E_INTERNAL, LV_REASON_AUTH_UNAVAILABLE, q->policy_version);
    case M4_PROV_INVALID_VERDICT:
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            out->verdict = (lv_tri)99;
            out->action = (uint32_t)LV_AUTH_ALLOW;
            out->status = LV_OK;
            out->reason = LV_REASON_NONE;
            out->policy_version = q->policy_version;
        }
        return LV_OK;
    case M4_PROV_NONOK_LEGAL:
        return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_E_INTERNAL, LV_REASON_AUTH_UNAVAILABLE, q->policy_version);
    case M4_PROV_BAD_POLICY:
        return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_OK, LV_REASON_NONE, q->policy_version + 1u);
    case M4_PROV_BUDGET:
        return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_BUDGET_EXHAUSTED, q->policy_version);
    case M4_PROV_WAIT:
        return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_WAIT, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
    case M4_PROV_CROSS_ALLOW:
    case M4_PROV_CROSS_DENY:
    case M4_PROV_MODE_ALLOW:
    case M4_PROV_MODE_DENY:
    case M4_PROV_MODE_UNDECIDED:
        /* M4-special modes are only meaningful via decide_m4; a normal v1
         * decision under them behaves like an ordinary allow. */
        return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_OK, LV_REASON_NONE, q->policy_version);
    default:
        return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
    }
}

static lv_err m4_prov_decide_m4(void *ctx, const lv_auth_query *q, lv_auth_result *out) {
    m4_prov_state *s = (m4_prov_state *)ctx;
    if (s == NULL || q == NULL) return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u);
    s->m4_calls++;
    s->last_flags = q->flags;
    s->last_facts_codec = q->facts_codec;
    s->last_policy_version = q->policy_version;
    s->last_query = *q;
    if ((q->flags & LV_AUTH_QUERY_FLAG_CROSS_OBJECT) != 0u) {
        if ((s->caps & LV_AUTH_M4_CAP_CROSS_OBJECT) == 0u) {
            s->wrong_cap_calls++;
            return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
        }
        if (q->facts_codec != LVMPS_AUTH_FACTS_CODEC_OP_V1) {
            return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_MISSING_COVERAGE, q->policy_version);
        }
        lv_auth_op_facts f;
        lv_diag d;
        if (lvmps_auth_op_facts_decode(q->facts, &f, &d) != LV_OK) {
            return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_MISSING_COVERAGE, q->policy_version);
        }
        if (s->mode == M4_PROV_CROSS_ALLOW) {
            if ((f.flags & LV_AUTH_OP_FLAG_REQUIRE_PROCESS) != 0u && f.required_process == 0u) {
                return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
            }
            if (f.policy_version != 0u && f.policy_version != q->policy_version) {
                return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
            }
            return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_OK, LV_REASON_NONE, q->policy_version);
        }
        return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
    }
    if ((q->flags & LV_AUTH_QUERY_FLAG_MODE_GRANT) != 0u) {
        if ((s->caps & LV_AUTH_M4_CAP_MODE_GRANT) == 0u) {
            s->wrong_cap_calls++;
            return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
        }
        if (s->mode == M4_PROV_MODE_ALLOW) {
            return m4_fill(out, LV_TRI_LEGAL, LV_AUTH_ALLOW, LV_OK, LV_REASON_NONE, q->policy_version);
        }
        if (s->mode == M4_PROV_MODE_UNDECIDED) {
            return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
        }
        return m4_fill(out, LV_TRI_PROBLEM, LV_AUTH_DENY, LV_OK, LV_REASON_AUTH_DENIED, q->policy_version);
    }
    return m4_fill(out, LV_TRI_UNDECIDABLE, LV_AUTH_UNDECIDED, LV_OK, LV_REASON_AUTH_MISSING, q->policy_version);
}

void m4_prov_init(m4_prov *p, const char *provider_id, uint32_t version,
                  uint32_t path_class, uint32_t mode, int has_m4, uint32_t caps) {
    if (p == NULL) return;
    memset(p, 0, sizeof(*p));
    p->state.provider_id = provider_id;
    p->state.version = version;
    p->state.path_class = path_class;
    p->state.mode = mode;
    p->state.has_m4 = has_m4;
    p->state.caps = caps;
    p->v1.api_version = LVMPS_AUTH_API_VERSION;
    p->v1.path_class = path_class;
    p->v1.version = version;
    p->v1.flags = 0u;
    p->v1.provider_id = provider_id;
    p->v1.provider_id_hash = lvmps_fnv1a64(provider_id, strlen(provider_id));
    p->v1.ctx = &p->state;
    p->v1.decide = m4_prov_decide_v1;
    p->v1.observe = NULL;
    p->m4.api_version = LVMPS_AUTH_M4_API_VERSION;
    p->m4.struct_size = (uint32_t)sizeof(p->m4);
    p->m4.caps = caps;
    p->m4.flags = 0u;
    p->m4.ctx = &p->state;
    p->m4.decide_m4 = m4_prov_decide_m4;
}

void m4_prov_reset_counts(m4_prov *p) {
    if (p == NULL) return;
    p->state.calls = 0u;
    p->state.m4_calls = 0u;
    p->state.special_in_v1 = 0u;
    p->state.wrong_cap_calls = 0u;
    p->state.last_flags = 0u;
    p->state.last_facts_codec = 0u;
    p->state.last_policy_version = 0u;
    memset(&p->state.last_query, 0, sizeof(p->state.last_query));
}

lv_binding_record m4_prov_binding(const m4_prov *p, lv_binding_key key,
                                  uint32_t authority, uint64_t issuer_id_hash,
                                  const uint8_t *proof, uint32_t proof_len) {
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.kind = LV_BINDING_KIND_AUTH_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = 0u;
    r.key = key;
    r.u.auth.auth_kind = LV_BINDING_AUTH_USER_PLUGIN;
    r.u.auth.authority = authority;
    r.u.auth.provider_path_class = p->state.path_class;
    r.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    r.u.auth.provider_version = p->state.version;
    r.u.auth.provider_caps = p->state.caps;
    r.u.auth.provider_id_hash = p->v1.provider_id_hash;
    r.u.auth.issuer_id_hash = issuer_id_hash;
    memset(&r.u.auth.issuer_cell, 0, sizeof(r.u.auth.issuer_cell));
    r.u.auth.authority_proof.kind = proof != NULL ? LV_EVIDENCE_POLICY : LV_EVIDENCE_NONE;
    r.u.auth.authority_proof.version = proof != NULL ? 1u : 0u;
    r.u.auth.authority_proof.data = proof;
    r.u.auth.authority_proof.len = proof_len;
    r.u.auth.authority_proof.digest = proof != NULL ? lvmps_fnv1a64(proof, proof_len) : 0u;
    return r;
}
