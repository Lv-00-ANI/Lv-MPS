/* neg_blocks_selfcheck_false_green.c -- 必须失败的违规样例（规格 §4.1 A + §13.0 I-R1/I-R2）
 *
 * 违规主张：自检对「自身完整性缺失」返回 LEGAL（假绿）。
 * 覆盖四种禁用输入：NULL 上下文 / 固定点无自检入口 / 固定点与插件同 id / create 后隐藏分配。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include <string.h>
#include "meta/blocks.h"

#define HX "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define Y_MOD "module: g\nprotocols:\n  - id: demo.x\n    version: 1.0\n    interface_hash: " HX "\n"
#define Y_MOD2 "module: h\nrequires_modules:\n  - g\n"
#define Y_PL "id: p\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.x@1.0\n    content: content:" HX "\n"
#define Y_PL_NONE "id: q\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n"

static int g_violation = 0;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static lv_tri ok_fn(const lv_meta *m, void *user)
{
    (void)m;
    (void)user;
    return TRI_LEGAL;
}

int main(void)
{
    lv_report rep;

    /* 禁用行为 1：输入缺失却返回 LEGAL（I-R1/I-R2：零判据不得返回通过） */
    if (lv_selfcheck(NULL, &rep) == TRI_LEGAL) {
        note("selfcheck(NULL) returned LEGAL");
    }
    if (rep.checked != LV_META_SELFCHECK_CHECKS
        || rep.checked != (uint32_t)(rep.passes + rep.failures + rep.unknowns)) {
        note("selfcheck(NULL) accounting broken (I-R3/I-R1)");
    }

    /* 禁用行为 2：固定点没有检查入口却被判通过（「不能给出逆又没有自检载体」） */
    {
        lv_arena *a = lv_arena_create(1u << 20);
        lv_arena *ra = lv_arena_create(1u << 20);
        lv_registry *r = lv_reg_create(ra, 8u);
        lv_meta_config cfg = { 4u, 4u, 8u };
        lv_meta *m = lv_meta_create(a, r, &cfg);
        if (m != NULL) {
            (void)lv_meta_register_fixed_point(m, "kernel.no_check", NULL, NULL);
            if (lv_selfcheck(m, &rep) == TRI_LEGAL) {
                note("fixed point without check entry passed selfcheck");
            }
            /* 禁用行为 2b：固定点重复登记返回 0（id 是身份，不是可覆盖标签） */
            if (lv_meta_register_fixed_point(m, "kernel.arena", NULL, NULL) == LV_OK) {
                note("duplicate fixed point id accepted");
            }
        }
        lv_arena_destroy(a);
        lv_arena_destroy(ra);
    }

    /* 禁用行为 3：同一个 id 既在固定点清单又在插件清单（§1.5.1 判据违反） */
    {
        lv_arena *a = lv_arena_create(1u << 20);
        lv_arena *ra = lv_arena_create(1u << 20);
        lv_arena *sa = lv_arena_create(1u << 20);
        lv_registry *r = lv_reg_create(ra, 8u);
        lv_meta_config cfg = { 4u, 4u, 32u };
        lv_meta *m = lv_meta_create(a, r, &cfg);
        lv_load_result lr;
        if (m != NULL) {
            (void)lv_meta_load_text(m, sa, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN,
                                    NULL, &lr);
            (void)lv_meta_register_fixed_point(m, "q", ok_fn, NULL);
            if (lv_selfcheck(m, &rep) == TRI_LEGAL) {
                note("id present in both fixed-point and plugin domains passed selfcheck");
            }
        }
        lv_arena_destroy(a);
        lv_arena_destroy(ra);
        lv_arena_destroy(sa);
    }

    /* 禁用行为 4：create 之后状态 arena 还有分配（热路径零分配判据被破坏）却判通过 */
    {
        lv_arena *a = lv_arena_create(1u << 20);
        lv_arena *ra = lv_arena_create(1u << 20);
        lv_registry *r = lv_reg_create(ra, 8u);
        lv_meta_config cfg = { 4u, 4u, 8u };
        lv_meta *m = lv_meta_create(a, r, &cfg);
        if (m != NULL) {
            (void)lv_arena_alloc(a, 8u, 1u); /* 隐藏分配 */
            if (lv_selfcheck(m, &rep) == TRI_LEGAL) {
                note("hidden allocation after create passed selfcheck");
            }
        }
        lv_arena_destroy(a);
        lv_arena_destroy(ra);
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_selfcheck_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: selfcheck false-green forbidden; this sample fails as expected.\n");
    return 1;
}
