/* neg_bridge_ref_table_grow_fail.c -- 必须失败的违规样例（B8-b：记账表容量）
 *
 * 违规主张：记账表满（需要扩容）时搬入仍成功，或扩容失败前已经调用了语言侧 retain、
 *           或扩容失败后账目被写坏。
 * 正确行为：扩容分配失败 -> E_ARENA_FULL；语言侧 retain 一次不被调用（零效果）；
 *           已有 16 笔记账完好（detach 仍被拒），逐笔归还后 detach 成功。
 *
 * 构造方法：先用探测 arena 量出 create 的精确占用，再用「刚好够 create + 64 B」的 arena
 * 重建桥 —— 第 17 个不同句柄需要 16 -> 32 项的扩容（1024 B），必然分配失败。
 */
#include <stdint.h>
#include <stdio.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

#define N_KEEP 16u

static unsigned g_retain_calls;
static unsigned g_detach_calls;

static lv_err st_attach(void **out_rt) { *out_rt = (void *)(uintptr_t)0x33u; return LV_OK; }
static lv_err st_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err st_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err st_release(const lv_handle *h) { (void)h; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release,
                                     st_refcount };

int main(void)
{
    lv_arena *ht_arena = lv_arena_create((size_t)1u << 20);
    lv_handletab *ht;
    lv_arena *probe;
    lv_arena *a;
    lv_bridge *b;
    lv_handle hs[N_KEEP + 1u];
    size_t need;
    unsigned i;
    unsigned retain_before;

    if (ht_arena == NULL) { SETUP(); }
    ht = lv_ht_create(ht_arena, 64u);
    if (ht == NULL) { lv_arena_destroy(ht_arena); SETUP(); }
    for (i = 0u; i <= N_KEEP; ++i) {
        if (lv_ht_insert(ht, KIND_READ, &hs[i]) != LV_OK) {
            lv_arena_destroy(ht_arena); SETUP();
        }
    }

    /* 量出 create 的 arena 占用 */
    probe = lv_arena_create(4096u);
    if (probe == NULL) { lv_arena_destroy(ht_arena); SETUP(); }
    b = lv_bridge_create(probe, 1u);
    if (b == NULL) { lv_arena_destroy(probe); lv_arena_destroy(ht_arena); SETUP(); }
    need = lv_arena_used(probe);
    lv_arena_destroy(probe);

    a = lv_arena_create(need + 64u);
    if (a == NULL) { lv_arena_destroy(ht_arena); SETUP(); }
    b = lv_bridge_create(a, 1u);
    if (b == NULL) { lv_arena_destroy(a); lv_arena_destroy(ht_arena); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); lv_arena_destroy(ht_arena); SETUP();
    }

    /* 前 16 个不同句柄：初始表容量内，零分配、全部成功 */
    for (i = 0u; i < N_KEEP; ++i) {
        if (lv_bridge_transfer_in(b, "python", &hs[i]) != LV_OK) {
            lv_arena_destroy(a); lv_arena_destroy(ht_arena); SETUP();
        }
    }

    /* 第 17 个：需要扩容，arena 已无余量 -> 必须 E_ARENA_FULL 且零效果 */
    retain_before = g_retain_calls;
    if (lv_bridge_transfer_in(b, "python", &hs[N_KEEP]) == LV_OK) {
        BAD("记账表扩容失败却搬入成功（静默截断/丢项）");
    }
    if (lv_bridge_transfer_in(b, "python", &hs[N_KEEP]) != E_ARENA_FULL) {
        BAD("扩容失败没有报 E_ARENA_FULL");
    }
    if (g_retain_calls != retain_before) {
        BAD("扩容失败前调用了语言侧 retain（产生无法记账的引用）");
    }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("16 笔在途时 detach 被放行");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("16 笔在途时 detach 没有报 E_NOT_READY");
    }

    /* 已有 16 笔记账完好：逐笔归还后 detach 成功 */
    for (i = 0u; i < N_KEEP; ++i) {
        if (lv_bridge_transfer_out(b, "python", &hs[i]) != LV_OK) {
            BAD("扩容失败后已有记账项无法归还（表被写坏）");
        }
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("全部归零后 detach 仍失败");
    }
    if (g_detach_calls != 1u) {
        BAD("detach 回调调用次数不是 1");
    }
    lv_arena_destroy(a);
    lv_arena_destroy(ht_arena);
    GOOD("ref-table growth failure is explicit E_ARENA_FULL and zero-effect");
}
