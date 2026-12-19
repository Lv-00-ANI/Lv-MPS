/* lv-MPS v1.11 unit test: CIC workspace life cycle, handle translation table
 * and resource boundaries (uses the internal module header, not public ABI). */
#include <lvmps/common.h>

#include "internal/cic/cic_internal.h"
#include "unit/cic_test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char g_buf_a[65536] __attribute__((aligned(16)));
static unsigned char g_buf_b[65536] __attribute__((aligned(16)));
static unsigned char g_buf_small[4096] __attribute__((aligned(16)));

static int build_three_decl_model(lv_cic_model *m)
{
    uint32_t sort0, c0, c1, c2;

    lvcic_model_reset(m);
    CIC_CHECK(lvcic_model_set_meta(m, "test.three", "none", "none") == LV_OK);
    CIC_CHECK(lvcic_term_sort(m, 0u, &sort0) == LV_OK);
    CIC_CHECK(lvcic_term_const(m, 0u, &c0) == LV_OK);
    CIC_CHECK(lvcic_term_const(m, 1u, &c1) == LV_OK);
    CIC_CHECK(lvcic_term_const(m, 2u, &c2) == LV_OK);
    CIC_CHECK(lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL) == LV_OK);
    CIC_CHECK(lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL) == LV_OK);
    CIC_CHECK(lvcic_model_add_decl(m, 0u, sort0, LVCIC_MODEL_NONE, NULL) == LV_OK);
    (void)c0; (void)c1; (void)c2;
    return 0;
}

int main(void)
{
    static lv_cic_model m;
    static lv_cic_model tmp;
    static lv_cic_workspace ws1;
    static lv_cic_workspace ws2;
    lv_cic_limits lim;
    lv_cic_workspace_info info;
    uint8_t bytes[LVCIC_MODEL_MAX_BYTES];
    size_t len = 0u;
    lv_err werr = LV_OK;

    /* 1. Limits validation and workspace sizing. */
    lvcic_limits_default(&lim);
    CIC_CHECK(lim.term_cap == 1536u && lim.pool_cap == 16u && lim.theta_cap == 64u);
    CIC_CHECK(lvcic_limits_validate(&lim) == LV_OK);
    CIC_CHECK(lvcic_limits_validate(NULL) == LV_E_INTERNAL);
    {
        lv_cic_limits bad = lim;
        bad.reserved = 1u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_INTERNAL);
        bad = lim; bad.term_cap = 63u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
        bad = lim; bad.term_cap = 16385u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
        bad = lim; bad.pool_cap = 1u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
        bad = lim; bad.pool_cap = 257u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
        bad = lim; bad.theta_cap = 3u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
        bad = lim; bad.theta_cap = 129u;
        CIC_CHECK(lvcic_limits_validate(&bad) == LV_E_TYPE_MISMATCH);
    }
    {
        size_t need = lvcic_workspace_bytes(&lim, &werr);
        CIC_CHECK(werr == LV_OK && need > 0u);
        CIC_CHECK(need <= 49152u);
        CIC_CHECK(need + LVCIC_MODEL_MAX_BYTES <= 65536u);
        CIC_CHECK(lvcic_workspace_bytes(NULL, &werr) == 0u && werr != LV_OK);
        CIC_CHECK(lvcic_workspace_bytes(&(lv_cic_limits){0}, &werr) == 0u &&
                  werr != LV_OK);
    }

    /* 2. Init preconditions. */
    CIC_CHECK(lvcic_workspace_init(NULL, &lim, g_buf_a, sizeof(g_buf_a)) == LV_E_INTERNAL);
    CIC_CHECK(lvcic_workspace_init(&ws1, NULL, g_buf_a, sizeof(g_buf_a)) == LV_E_INTERNAL);
    CIC_CHECK(lvcic_workspace_init(&ws1, &lim, NULL, sizeof(g_buf_a)) == LV_E_INTERNAL);
    CIC_CHECK(lvcic_workspace_init(&ws1, &lim, g_buf_a + 1, sizeof(g_buf_a) - 1u) == LV_E_INTERNAL);
    CIC_CHECK(lvcic_workspace_init(&ws1, &lim, g_buf_small, sizeof(g_buf_small)) == LV_E_ARENA_FULL);

    /* 3. Init/reset/fini life cycle; generation and arena generation advance. */
    CIC_CHECK(lvcic_workspace_init(&ws1, &lim, g_buf_a, sizeof(g_buf_a)) == LV_OK);
    CIC_CHECK(lvcic_workspace_info_get(&ws1, &info) == LV_OK);
    CIC_CHECK(info.initialized == 1u && info.generation == 1u && info.resets == 1u);
    CIC_CHECK(info.arena_generation >= 1u);
    CIC_CHECK(info.term_cap == 1536u && info.pool_cap == 16u && info.theta_cap == 64u);
    {
        uint32_t agen0 = info.arena_generation;
        CIC_CHECK(lvcic_ws_reset(&ws1, NULL) == LV_OK);
        CIC_CHECK(lvcic_workspace_info_get(&ws1, &info) == LV_OK);
        CIC_CHECK(info.generation == 2u && info.resets == 2u);
        CIC_CHECK(info.arena_generation > agen0);
    }
    CIC_CHECK(lvcic_workspace_init(&ws2, &lim, g_buf_b, sizeof(g_buf_b)) == LV_OK);
    {
        lv_cic_workspace_info i2;
        CIC_CHECK(lvcic_workspace_info_get(&ws2, &i2) == LV_OK);
        CIC_CHECK(i2.generation == 1u); /* independent of ws1 */
    }

    /* 4. Translation table and cid mapping. */
    CIC_CHECK(cic_test_model_id(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvcic_model_decode(&tmp, bytes, len) == LV_OK);
    CIC_CHECK(lvcic_ws_translate(&ws1, &tmp, NULL) == LV_OK);
    {
        struct lv_cic_ws_impl *impl = lvcic_ws_impl(&ws1);
        uint32_t i;
        int found_const = 0;

        CIC_CHECK(impl != NULL);
        CIC_CHECK(impl->translated_terms == tmp.term_count);
        CIC_CHECK(impl->arena_gen == lz2_arena_gen(&impl->arena));
        CIC_CHECK(impl->decl_cid[0] == LVCIC_CID_BASE);
        CIC_CHECK(impl->decl_cid[0] > 13u); /* default kind cids 1..13 avoided */
        for (i = 0u; i < tmp.term_count; i++) {
            CIC_CHECK(impl->term_map[i] != LZ2_TERM_NONE);
            CIC_CHECK(lz2_get(&impl->arena, impl->term_map[i]) != NULL);
            if (tmp.terms[i].kind == (uint8_t)LVCIC_KIND_CONST) {
                uint32_t cid = 0u;
                CIC_CHECK(lz2_try_const_obj(&impl->arena, impl->term_map[i], &cid) == LZ_OK);
                CIC_CHECK(cid == LVCIC_CID_BASE + tmp.terms[i].a);
                found_const = 1;
            }
        }
        CIC_CHECK(found_const == 1);
    }

    /* 5. Declare + kernel init; constant resolves in the pool to the same term. */
    CIC_CHECK(lvcic_ws_declare(&ws1, &tmp, NULL) == LV_OK);
    CIC_CHECK(lvcic_ws_kernel_init(&ws1, NULL) == LV_OK);
    {
        struct lv_cic_ws_impl *impl = lvcic_ws_impl(&ws1);
        lz2_handle h = LZ2_HANDLE_NONE;
        lz2_term ty = LZ2_TERM_NONE;
        lz2_term body = LZ2_TERM_NONE;
        int has_body = 1;

        CIC_CHECK(lz2_obj_find(impl->pool, LVCIC_CID_BASE, &h) == LZ_OK);
        CIC_CHECK(h == impl->decl_handle[0]);
        CIC_CHECK(lz2_obj_decl_type(impl->pool, LVCIC_CID_BASE, &ty) == LZ_OK);
        CIC_CHECK(ty == impl->term_map[tmp.decls[0].type]);
        CIC_CHECK(lz2_obj_decl_body(impl->pool, LVCIC_CID_BASE, &body, &has_body) == LZ_OK);
        CIC_CHECK(has_body == 0 && body == LZ2_TERM_NONE);
        CIC_CHECK(lz2_obj_decl_transparent(impl->pool, LVCIC_CID_BASE) == 0);
    }
    CIC_CHECK(lvcic_workspace_info_get(&ws1, &info) == LV_OK);
    CIC_CHECK(info.translated_terms == tmp.term_count && info.declared_consts == 1u);

    /* 6. Reset invalidates translated handles; re-translation rebuilds them. */
    {
        struct lv_cic_ws_impl *impl = lvcic_ws_impl(&ws1);
        uint32_t agen0 = impl->arena_gen;
        uint32_t old_term = impl->term_map[0];

        CIC_CHECK(lvcic_ws_reset(&ws1, NULL) == LV_OK);
        CIC_CHECK(impl->translated_terms == 0u && impl->declared_consts == 0u);
        CIC_CHECK(impl->term_map[0] == 0u);
        CIC_CHECK(impl->arena_gen > agen0);
        CIC_CHECK(lvcic_ws_translate(&ws1, &tmp, NULL) == LV_OK);
        CIC_CHECK(impl->translated_terms == tmp.term_count);
        CIC_CHECK(lz2_get(&impl->arena, impl->term_map[0]) != NULL);
        CIC_CHECK(impl->term_map[0] == old_term); /* numeric reuse is fine: new arena gen */
    }

    /* 7. Two workspaces are independent; model bytes/hash are workspace-free. */
    {
        struct lv_cic_ws_impl *ia = lvcic_ws_impl(&ws1);
        struct lv_cic_ws_impl *ib = lvcic_ws_impl(&ws2);
        uint64_t ha = 0u, hb = 0u;

        CIC_CHECK(ia != NULL && ib != NULL && ia != ib);
        CIC_CHECK(lvcic_ws_install(&ws2, &tmp, 8u, NULL) == LV_OK);
        CIC_CHECK(lvcic_model_hash(&m, &ha) == LV_OK);
        CIC_CHECK(lvcic_model_hash(&tmp, &hb) == LV_OK);
        CIC_CHECK(ha == hb);
        CIC_CHECK(ia->arena_buf != ib->arena_buf);
        CIC_CHECK(ib->translated_terms == tmp.term_count);
    }

    /* 8. Translate v1 rejects inductive/fix constructors explicitly. */
    CIC_CHECK(cic_test_model_fix(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvcic_model_decode(&tmp, bytes, len) == LV_OK);
    CIC_CHECK(lvcic_ws_install(&ws1, &tmp, 8u, NULL) == LV_E_OUT_OF_SCOPE);

    CIC_CHECK(cic_test_model_ind(&m) == LV_OK);
    CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
    CIC_CHECK(lvcic_model_decode(&tmp, bytes, len) == LV_OK);
    CIC_CHECK(lvcic_ws_install(&ws1, &tmp, 8u, NULL) == LV_E_OUT_OF_SCOPE);

    /* 9. Arena capacity: a model with more terms than the arena cap fails with
     * LV_E_ARENA_FULL (named resource failure, never truncated). */
    {
        static lv_cic_workspace wsc;
        unsigned char cbuf[16384] __attribute__((aligned(16)));
        lv_cic_limits small = lim;

        small.term_cap = 64u;
        small.pool_cap = 8u;
        small.theta_cap = 16u;
        CIC_CHECK(lvcic_workspace_init(&wsc, &small, cbuf, sizeof(cbuf)) == LV_OK);
        CIC_CHECK(cic_test_model_many_terms(&m, 90u) == LV_OK);
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
        CIC_CHECK(lvcic_model_decode(&tmp, bytes, len) == LV_OK);
        CIC_CHECK(tmp.term_count > 64u);
        CIC_CHECK(lvcic_ws_install(&wsc, &tmp, 8u, NULL) == LV_E_ARENA_FULL);
        lvcic_workspace_fini(&wsc);
    }

    /* 10. Pool capacity: three declarations with a pool of two fails with
     * LV_E_ARENA_FULL at declaration time. */
    {
        static lv_cic_workspace wsp;
        unsigned char pbuf[16384] __attribute__((aligned(16)));
        lv_cic_limits small = lim;

        small.term_cap = 256u;
        small.pool_cap = 2u;
        small.theta_cap = 16u;
        CIC_CHECK(lvcic_workspace_init(&wsp, &small, pbuf, sizeof(pbuf)) == LV_OK);
        CIC_CHECK(build_three_decl_model(&m) == 0);
        CIC_CHECK(lvcic_model_encode(&m, bytes, sizeof(bytes), &len) == LV_OK);
        CIC_CHECK(lvcic_model_decode(&tmp, bytes, len) == LV_OK);
        CIC_CHECK(lvcic_ws_install(&wsp, &tmp, 8u, NULL) == LV_E_ARENA_FULL);
        lvcic_workspace_fini(&wsp);
    }

    lvcic_workspace_fini(&ws1);
    lvcic_workspace_fini(&ws2);
    {
        lv_cic_workspace_info dead;
        CIC_CHECK(lvcic_workspace_info_get(&ws1, &dead) == LV_E_INTERNAL);
    }

    printf("PASS cic_workspace_test\n");
    return 0;
}
