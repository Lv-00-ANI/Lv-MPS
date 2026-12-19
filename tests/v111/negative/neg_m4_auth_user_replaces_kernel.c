/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M4.A negative: a user authorization provider claiming the kernel auth
 * provider identity is rejected (E_OUT_OF_SCOPE/binding.user_replaces_kernel)
 * and no binding is installed. */
#include "unit/m4_auth_test_util.h"

static lv_err dummy_decide(void *ctx, const lv_auth_query *q,
                           lv_auth_result *out) {
    (void)ctx;
    (void)q;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    return LV_OK;
}

int main(void) {
    m4au_env e;
    lv_binding_key key;
    lv_binding_record rec, out, got;
    lv_auth_ops v1;
    lv_err err;

    if (m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH) != LV_OK) {
        return 2;
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 1024u, 8u, &e.root);
    m4au_key_domain(&e, e.root.instance, &key);
    memset(&v1, 0, sizeof(v1));
    v1.api_version = LVMPS_AUTH_API_VERSION;
    v1.path_class = (uint32_t)LV_AUTH_FAST;
    v1.version = 1u;
    v1.provider_id = LVMPS_KERNEL_AUTH_PROVIDER_ID;
    v1.provider_id_hash =
        lvmps_fnv1a64(LVMPS_KERNEL_AUTH_PROVIDER_ID,
                      strlen(LVMPS_KERNEL_AUTH_PROVIDER_ID));
    v1.ctx = NULL;
    v1.decide = dummy_decide;
    m4au_user_binding(&key, LVMPS_KERNEL_AUTH_PROVIDER_ID, 1u,
                      (uint32_t)LV_AUTH_FAST, 0u,
                      (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                      M4AU_ISSUER_HASH, e.root, NULL, 0u, &rec);
    err = e.model->bind_provider(e.model->ctx, &rec, &v1, NULL, &out, &e.diag);
    {
        lv_err berr = err;
        int detail_ok = e.diag.detail != NULL &&
                        strcmp(e.diag.detail,
                               LVMPS_BINDING_DETAIL_USER_REPLACES_KERNEL) == 0;
        lv_err gerr = e.model->get_provider_binding(e.model->ctx, &key, &got,
                                                    &e.diag);
        int ok = berr == LV_E_OUT_OF_SCOPE && detail_ok &&
                 gerr == LV_E_NOT_READY;
        (void)m4au_stop(&e);
        if (ok) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            return 1;
        }
    }
    return 0;
}