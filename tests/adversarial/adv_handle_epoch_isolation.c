/* adv_handle_epoch_isolation.c —— A5 证伪攻击用例（第 2 轮）：跨表 epoch 隔离
 *
 * 被攻击契约（src/lv_mps.h 23:39 新增，采纳自 A5 第 1 轮 §5.1 跨池缺陷）：
 *   「每张句柄表携带自己的 pool_epoch；insert 时写入句柄，get 时必须匹配。
 *     两张不同 epoch 的表互不接受对方的句柄（防止跨池碰撞）。」
 *   API：lv_ht_create_epoch(a, capacity, pool_epoch)、lv_ht_epoch(ht)。
 * 主张者：k-handle（实现）+ lead（接口裁决）；论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/：本文件必须 PASS（退出码 0 = 未找到反例）。
 *   实现正确 → exit 0；发现缺陷 → exit 非 0（make adversarial 报 BUG FOUND）。
 *
 * 攻击方向：
 *   A. 不同 epoch 两表互不接受（含 epoch 0 / UINT64_MAX / >2^32 的高位值，防 32 位截断）
 *   B. 句柄 epoch 盖戳 = lv_ht_epoch(ht)（legacy create 与 create_epoch 均须一致）
 *   C. bump_epoch 只影响本表：另一表句柄不受影响、且另一表不接受本表新句柄
 *   D. epoch 与 resource_id 混淆 / gen / rid 伪造一律 E_STALE
 *   E. 两表【同】epoch 的残余风险：是否能互相接受（k-handle 报告的设计问题，本用例实测并报告）
 *   F. legacy lv_ht_create 的默认 epoch 是否仍会跨表碰撞（同上，实测并报告）
 *   G. create_epoch 的容量上限与 NULL 入参
 *
 * 说明：同 epoch 两表的互接受在本契约下**不可由句柄字段区分**（句柄没有表身份），
 *   故本用例不把它判为缺陷，只实测打印（NOTE）；隔离的前提是调用方保证 epoch 唯一。
 */
#include "lv_mps.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...) \
    do { if (!(cond)) { adv_fail(__FILE__, __LINE__, __VA_ARGS__); } } while (0)

#define ISO_ARENA_BYTES (1u << 16)
#define ISO_CAP         4u

static lv_arena *new_arena(void)
{
    return lv_arena_create(ISO_ARENA_BYTES);
}

int main(void)
{
    /* ---------- A. 不同 epoch 两表互不接受（含 0 / UINT64_MAX / >2^32） ---------- */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *ta;
        lv_handletab *tb;
        lv_handle ha;
        lv_handle hb;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ta = lv_ht_create_epoch(aa, ISO_CAP, 0u);                 /* epoch 0 */
        tb = lv_ht_create_epoch(ab, ISO_CAP, UINT64_MAX);         /* epoch UINT64_MAX */
        ADV_CHECK(ta != NULL && tb != NULL, "create_epoch(0)/create_epoch(UINT64_MAX) 必须成功");
        if (ta != NULL && tb != NULL) {
            ADV_CHECK(lv_ht_epoch(ta) == 0u, "create_epoch(ep=0) 后 epoch 必须为 0，实际 %llu",
                      (unsigned long long)lv_ht_epoch(ta));
            ADV_CHECK(lv_ht_epoch(tb) == UINT64_MAX,
                      "create_epoch(ep=UINT64_MAX) 后 epoch 必须为 UINT64_MAX，实际 %llu",
                      (unsigned long long)lv_ht_epoch(tb));
            ADV_CHECK(lv_ht_insert(ta, KIND_READ, &ha) == LV_OK, "epoch=0 表 insert 必须成功");
            ADV_CHECK(lv_ht_insert(tb, KIND_PERM, &hb) == LV_OK, "epoch=UINT64_MAX 表 insert 必须成功");
            ADV_CHECK(ha.pool_epoch == 0u,
                      "epoch=0 表签发的句柄 pool_epoch 必须为 0，实际 %llu",
                      (unsigned long long)ha.pool_epoch);
            ADV_CHECK(hb.pool_epoch == UINT64_MAX,
                      "epoch=UINT64_MAX 表签发的句柄 pool_epoch 必须为 UINT64_MAX，实际 %llu",
                      (unsigned long long)hb.pool_epoch);
            ADV_CHECK(lv_ht_get(ta, &hb, &ty) == E_STALE_HANDLE,
                      "epoch=UINT64_MAX 的句柄在 epoch=0 表上必须 E_STALE");
            ADV_CHECK(lv_ht_get(tb, &ha, &ty) == E_STALE_HANDLE,
                      "epoch=0 的句柄在 epoch=UINT64_MAX 表上必须 E_STALE");
            /* epoch 高位值：防 32 位截断（0x1_0000_0007 不得截断成 7） */
            {
                lv_arena *a2 = new_arena();
                lv_arena *a3 = new_arena();
                lv_handletab *t2 = (a2 != NULL) ? lv_ht_create_epoch(a2, ISO_CAP, 0x100000007ull) : NULL;
                lv_handletab *t3 = (a3 != NULL) ? lv_ht_create_epoch(a3, ISO_CAP, 0x100000009ull) : NULL;
                lv_handle h2;

                ADV_CHECK(t2 != NULL && t3 != NULL, "高位 epoch 表创建必须成功");
                if (t2 != NULL && t3 != NULL) {
                    ADV_CHECK(lv_ht_insert(t2, KIND_NET, &h2) == LV_OK, "高位 epoch 表 insert 必须成功");
                    ADV_CHECK(h2.pool_epoch == 0x100000007ull,
                              "高位 epoch 不得被截断：期望 0x100000007，实际 %llu",
                              (unsigned long long)h2.pool_epoch);
                    ADV_CHECK(lv_ht_get(t3, &h2, &ty) == E_STALE_HANDLE,
                              "0x100000007 句柄不得被 0x100000009 表接受（低 32 位相同）");
                    {
                        lv_handle forge = h2;

                        forge.pool_epoch = 7u; /* 低 32 位值：若实现只比低 32 位则会误接受 */
                        ADV_CHECK(lv_ht_get(t2, &forge, &ty) == E_STALE_HANDLE,
                                  "epoch 低 32 位相同的高位句柄不得被接受（32 位截断缺陷）");
                    }
                }
                if (a2 != NULL) { lv_arena_destroy(a2); }
                if (a3 != NULL) { lv_arena_destroy(a3); }
            }
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
    }

    /* ---------- B. bump_epoch 只影响本表；异表不受影响且拒绝本表新句柄 ---------- */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *ta;
        lv_handletab *tb;
        lv_handle old_a;
        lv_handle new_a;
        lv_handle hb;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ta = lv_ht_create_epoch(aa, ISO_CAP, 7u);
        tb = lv_ht_create_epoch(ab, ISO_CAP, 9u);
        ADV_CHECK(ta != NULL && tb != NULL, "两表创建必须成功");
        if (ta != NULL && tb != NULL) {
            ADV_CHECK(lv_ht_epoch(tb) == 9u, "B 表 epoch 必须为 9");
            ADV_CHECK(lv_ht_insert(ta, KIND_WRITE, &old_a) == LV_OK, "A 表 insert 必须成功");
            ADV_CHECK(lv_ht_insert(tb, KIND_EXEC, &hb) == LV_OK, "B 表 insert 必须成功");
            ADV_CHECK(lv_ht_bump_epoch(ta, 11u) == LV_OK, "A 表 bump_epoch(11) 必须成功");
            ADV_CHECK(lv_ht_epoch(ta) == 11u, "bump 后 A 表 epoch 必须为 11");
            ADV_CHECK(lv_ht_get(ta, &old_a, &ty) == E_STALE_HANDLE, "A 表旧句柄必须 stale");
            ADV_CHECK(lv_ht_epoch(tb) == 9u, "A 表 bump 不得改变 B 表 epoch（仍应为 9）");
            ADV_CHECK(lv_ht_get(tb, &hb, &ty) == LV_OK, "B 表句柄不得受 A 表 bump 影响");
            ADV_CHECK(lv_ht_get(tb, &old_a, &ty) == E_STALE_HANDLE, "B 表不得接受 A 表旧句柄");
            ADV_CHECK(lv_ht_insert(ta, KIND_META, &new_a) == LV_OK, "bump 后 A 表 insert 必须成功");
            ADV_CHECK(new_a.pool_epoch == 11u, "bump 后 A 表新句柄 epoch 必须为 11");
            ADV_CHECK(lv_ht_get(ta, &new_a, &ty) == LV_OK, "A 表新句柄必须有效");
            ADV_CHECK(lv_ht_get(tb, &new_a, &ty) == E_STALE_HANDLE,
                      "B 表不得接受 A 表 epoch=11 的新句柄");
            /* bump 到 B 表同值：隔离只能靠 epoch 唯一性（实测打印残余风险） */
            ADV_CHECK(lv_ht_bump_epoch(ta, 9u) == LV_OK, "A 表 bump 到 B 表同值必须成功");
            ADV_CHECK(lv_ht_get(ta, &new_a, &ty) == E_STALE_HANDLE, "epoch 回退后 A 表旧句柄必须 stale");
            {
                lv_handle same_ep;

                if (lv_ht_insert(ta, KIND_NET, &same_ep) == LV_OK) {
                    uint32_t ty2 = 0u;
                    lv_err cross = lv_ht_get(tb, &same_ep, &ty2);

                    (void)printf("NOTE: A bump 到 B 的 epoch(9) 后，A 新句柄在 B 表 get -> %d（%s）；"
                                 "同 epoch 两表不可由句柄区分，需调用方保证 epoch 唯一\n",
                                 (int)cross, cross == LV_OK ? "接受" : "拒绝");
                }
            }
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
    }

    /* ---------- C. legacy lv_ht_create 的默认 epoch 与跨表接受 ---------- */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *la;
        lv_handletab *lb;
        lv_handle ha;
        lv_handle hb;
        uint64_t ea;
        uint64_t eb;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        la = lv_ht_create(aa, ISO_CAP);
        lb = lv_ht_create(ab, ISO_CAP);
        ADV_CHECK(la != NULL && lb != NULL, "legacy create 必须成功");
        if (la != NULL && lb != NULL) {
            ea = lv_ht_epoch(la);
            eb = lv_ht_epoch(lb);
            ADV_CHECK(lv_ht_insert(la, KIND_READ, &ha) == LV_OK, "legacy A insert 必须成功");
            ADV_CHECK(lv_ht_insert(lb, KIND_READ, &hb) == LV_OK, "legacy B insert 必须成功");
            /* 盖戳一致性：句柄 epoch 必须等于本表 epoch（legacy 也必须） */
            ADV_CHECK(ha.pool_epoch == ea,
                      "legacy 表签发句柄 epoch 必须等于 lv_ht_epoch(ht)：期望 %llu，实际 %llu",
                      (unsigned long long)ea, (unsigned long long)ha.pool_epoch);
            ADV_CHECK(hb.pool_epoch == eb,
                      "legacy 表签发句柄 epoch 必须等于 lv_ht_epoch(ht)");
            if (ea != eb) {
                ADV_CHECK(lv_ht_get(lb, &ha, &ty) == E_STALE_HANDLE,
                          "legacy 两表 epoch 不同时必须互不接受");
                ADV_CHECK(lv_ht_get(la, &hb, &ty) == E_STALE_HANDLE,
                          "legacy 两表 epoch 不同时必须互不接受");
            } else {
                lv_err cross = lv_ht_get(lb, &ha, &ty);

                (void)printf("NOTE: legacy lv_ht_create 两表 epoch 同为 %llu，"
                             "get -> %d（%s）。legacy 接口不保证 epoch 唯一；"
                             "跨池隔离必须用 lv_ht_create_epoch 或 create 后立即 bump\n",
                             (unsigned long long)ea, (int)cross,
                             cross == LV_OK ? "接受（残余风险）" : "拒绝");
            }
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
    }

    /* ---------- D. epoch 与 resource_id / gen 混淆：伪造一律 E_STALE ---------- */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *ta;
        lv_handletab *tb;
        lv_handle good;
        lv_handle f;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ta = lv_ht_create_epoch(aa, ISO_CAP, 0x123456789ull);
        tb = lv_ht_create_epoch(ab, ISO_CAP, 0x123456789ull + 2ull);
        ADV_CHECK(ta != NULL && tb != NULL, "两表创建必须成功");
        if (ta != NULL && tb != NULL) {
            ADV_CHECK(lv_ht_insert(ta, KIND_META, &good) == LV_OK, "基准 insert 必须成功");
            f = good; f.pool_epoch = good.resource_id;      /* 把 rid 当 epoch */
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "epoch=rid 伪造必须 stale");
            f = good; f.pool_epoch = 0u;
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "epoch=0 伪造必须 stale");
            f = good; f.pool_epoch = UINT64_MAX;
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "epoch=UINT64_MAX 伪造必须 stale");
            f = good; f.pool_epoch = good.pool_epoch + 1ull;
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "epoch+1 伪造必须 stale");
            f = good; f.resource_id = good.pool_epoch;       /* 把 epoch 当 rid */
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "rid=epoch 伪造必须 stale");
            f = good; f.gen = good.gen + 1u;
            ADV_CHECK(lv_ht_get(ta, &f, &ty) == E_STALE_HANDLE, "gen+1 伪造必须 stale");
            /* 正确 epoch + 正确 rid/gen 但换表：必须 stale */
            f = good; f.pool_epoch = lv_ht_epoch(tb);
            ADV_CHECK(lv_ht_get(tb, &f, &ty) == E_STALE_HANDLE,
                      "同 rid/gen 但换表 epoch 的句柄必须 stale");
            ADV_CHECK(lv_ht_remove(tb, &good) == E_STALE_HANDLE,
                      "异 epoch 表的 remove 不得删除本表资源");
            ADV_CHECK(lv_ht_get(ta, &good, &ty) == LV_OK, "本表资源不得被异表 remove 误删");
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
    }

    /* ---------- D2. 显式同 epoch 两表：k-handle 定义为「同一池的两个视图」 ----------
     * 设计问题实测（lead 点名）：同 epoch 的两张表在字段层面不可区分，会互相接受。
     * 本契约把它定义为预期语义（不是缺陷），但调用方必须保证「一 epoch 一池实例」。
     */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *ta = (aa != NULL) ? lv_ht_create_epoch(aa, ISO_CAP, 42u) : NULL;
        lv_handletab *tb = (ab != NULL) ? lv_ht_create_epoch(ab, ISO_CAP, 42u) : NULL;
        lv_handle ha;
        lv_handle hb;
        uint32_t ty = 0u;

        ADV_CHECK(ta != NULL && tb != NULL, "同 epoch(42) 两表创建必须成功");
        if (ta != NULL && tb != NULL) {
            ADV_CHECK(lv_ht_insert(ta, KIND_READ, &ha) == LV_OK, "A insert 必须成功");
            ADV_CHECK(lv_ht_insert(tb, KIND_PERM, &hb) == LV_OK, "B insert 必须成功");
            ADV_CHECK(ha.pool_epoch == 42u && hb.pool_epoch == 42u,
                      "同 epoch 表签发的句柄 epoch 必须都是 42");
            /* 两表各自首次 insert：rid=1、gen=1、epoch=42 —— 字段完全相同 */
            ADV_CHECK(lv_ht_get(tb, &ha, &ty) == LV_OK,
                      "同 epoch(42) 两表按设计应互相接受（同一池的两个视图）；实际拒绝");
            ADV_CHECK(lv_ht_get(ta, &hb, &ty) == LV_OK,
                      "同 epoch(42) 两表按设计应互相接受（反向）");
            (void)printf("NOTE: 同 epoch(42) 两表互相接受（by design：同一池的两个视图）；"
                         "调用方必须保证 epoch 唯一，否则不同池资源会被别名化\n");
        }
        if (aa != NULL) { lv_arena_destroy(aa); }
        if (ab != NULL) { lv_arena_destroy(ab); }
    }

    /* ---------- D3. epoch 复用别名化：把 A bump 成 B 的 epoch，再让 rid/gen 对齐 ----------
     * 残余风险的极限演示（合同要求调用方保证 epoch 唯一；此处只记录，不判缺陷）。
     */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_handletab *ta;
        lv_handletab *tb;
        lv_handle hb;
        lv_handle hijack;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        tb = lv_ht_create_epoch(ab, ISO_CAP, 9u);
        ta = lv_ht_create_epoch(aa, ISO_CAP, 7u); /* A 尚无槽位使用 */
        ADV_CHECK(ta != NULL && tb != NULL, "两表创建必须成功");
        if (ta != NULL && tb != NULL) {
            ADV_CHECK(lv_ht_insert(tb, KIND_EXEC, &hb) == LV_OK, "B insert 必须成功");
            ADV_CHECK(lv_ht_bump_epoch(ta, 9u) == LV_OK,
                      "A bump 到 B 的 epoch(9) 必须成功（同值检查只比本表旧值）");
            ADV_CHECK(lv_ht_epoch(ta) == 9u, "A epoch 必须变为 9");
            ADV_CHECK(lv_ht_insert(ta, KIND_META, &hijack) == LV_OK, "A bump 后 insert 必须成功");
            /* A 新句柄 rid=1 gen=1 epoch=9；B 的 hb 也是 rid=1 gen=1 epoch=9 */
            if (hijack.resource_id == hb.resource_id && hijack.gen == hb.gen) {
                lv_err cross = lv_ht_get(tb, &hijack, &ty);

                (void)printf("NOTE: epoch 复用（A bump 到 B 的 9）后 A 新句柄在 B 表 get -> %d（%s）——"
                             "调用方必须保证一个 epoch 只对应一个池实例\n",
                             (int)cross, cross == LV_OK ? "接受（别名化）" : "拒绝");
            }
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
    }

    /* ---------- E. create_epoch 的容量上限与 NULL 入参 ---------- */
    {
        lv_arena *aa = new_arena();

        if (aa == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ADV_CHECK(lv_ht_create_epoch(aa, 0u, 5u) == NULL, "create_epoch(cap=0) 必须 NULL");
        ADV_CHECK(lv_ht_create_epoch(aa, 0x100000u, 5u) == NULL,
                  "create_epoch(cap=0x100000) 必须显式拒绝（上限 0xFFFFF 仍适用）");
        ADV_CHECK(lv_ht_create_epoch(NULL, ISO_CAP, 5u) == NULL, "create_epoch(arena=NULL) 必须 NULL");
        {
            uint64_t e = lv_ht_epoch(NULL); /* 未定义语义：只要求不崩溃 */

            (void)printf("NOTE: lv_ht_epoch(NULL) -> %llu（契约未定义，仅验证不崩溃）\n",
                         (unsigned long long)e);
        }
        lv_arena_destroy(aa);
    }

    /* ---------- F. 同值 bump 不得改变 epoch 语义（若成功则 epoch 不变，若有错则状态不变） ---------- */
    {
        lv_arena *aa = new_arena();
        lv_handletab *ta;
        lv_handle h;
        uint32_t ty = 0u;

        if (aa == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        ta = lv_ht_create_epoch(aa, ISO_CAP, 42u);
        ADV_CHECK(ta != NULL, "create_epoch(42) 必须成功");
        if (ta != NULL) {
            lv_err e;

            ADV_CHECK(lv_ht_insert(ta, KIND_READ, &h) == LV_OK, "insert 必须成功");
            e = lv_ht_bump_epoch(ta, 42u);
            if (e == LV_OK) {
                ADV_CHECK(lv_ht_get(ta, &h, &ty) == E_STALE_HANDLE,
                          "同值 bump 宣称成功时旧句柄必须失效");
            } else {
                ADV_CHECK(lv_ht_get(ta, &h, &ty) == LV_OK,
                          "同值 bump 被拒绝（err=%d）后原句柄不得失效", (int)e);
            }
            ADV_CHECK(lv_ht_epoch(ta) == 42u, "同值 bump 后 epoch 必须仍为 42");
        }
        lv_arena_destroy(aa);
    }

    /* ---------- G. 连续 100 张自动 epoch 表：唯一、单调、互不接受（第 3 轮） ---------- */
    {
        enum { N_TABLES = 100 };
        lv_arena *arenas[N_TABLES];
        lv_handletab *tabs[N_TABLES];
        lv_handle hs[N_TABLES];
        uint64_t ep[N_TABLES];
        size_t n_ok = 0u;
        size_t i;
        size_t j;
        int setup_ok = 1;

        for (i = 0u; i < N_TABLES; ++i) {
            arenas[i] = NULL;
            tabs[i] = NULL;
            hs[i].resource_id = 0u;
            hs[i].gen = 0u;
            hs[i].pool_epoch = 0u;
            hs[i].type = 0u;
            ep[i] = 0u;
        }
        for (i = 0u; i < N_TABLES; ++i) {
            lv_err e;

            arenas[i] = lv_arena_create(8192u);
            if (arenas[i] == NULL) { setup_ok = 0; break; }
            tabs[i] = lv_ht_create(arenas[i], 4u);
            if (tabs[i] == NULL) { setup_ok = 0; break; }
            ep[i] = lv_ht_epoch(tabs[i]);
            e = lv_ht_insert(tabs[i], KIND_READ, &hs[i]);
            if (e != LV_OK) { setup_ok = 0; break; }
            n_ok = i + 1u;
        }
        ADV_CHECK(setup_ok != 0, "100 张自动 epoch 表创建/插入失败（成功 %zu 张）", n_ok);
        if (setup_ok) {
            int dup = 0;
            int non_mono = 0;
            int own_bad = 0;
            int cross_accept = 0;
            uint32_t ty = 0u;

            for (i = 0u; i < N_TABLES; ++i) {
                if (ep[i] == 0u) {
                    ADV_CHECK(0, "第 %zu 张自动 epoch 表的 epoch 为 0（0 保留给未初始化/伪造）", i);
                }
                if (i > 0u && ep[i] <= ep[i - 1u]) {
                    non_mono++;
                }
                if (lv_ht_get(tabs[i], &hs[i], &ty) != LV_OK) {
                    own_bad++;
                }
                for (j = i + 1u; j < N_TABLES; ++j) {
                    if (ep[i] == ep[j]) {
                        dup++;
                    }
                    if (lv_ht_get(tabs[j], &hs[i], &ty) != E_STALE_HANDLE) {
                        cross_accept++;
                    }
                }
            }
            ADV_CHECK(dup == 0, "100 张自动 epoch 表出现 %d 对重复 epoch（唯一性被破坏）", dup);
            ADV_CHECK(non_mono == 0, "自动 epoch 未单调递增（%d 处逆序或相等）", non_mono);
            ADV_CHECK(own_bad == 0, "100 张表中有 %d 张的本表句柄 get 失败", own_bad);
            ADV_CHECK(cross_accept == 0,
                      "100 张自动 epoch 表中有 %d 次跨表句柄被接受（隔离被破坏）", cross_accept);
            (void)printf("NOTE: 100 张自动 epoch 表 epoch 范围 [%llu, %llu]，唯一且单调，"
                         "跨表句柄互不接受\n",
                         (unsigned long long)ep[0], (unsigned long long)ep[N_TABLES - 1u]);
        }
        for (i = 0u; i < N_TABLES; ++i) {
            if (arenas[i] != NULL) {
                lv_arena_destroy(arenas[i]);
            }
        }
    }

    /* ---------- H. 自动分配 vs 显式指定：混用隔离（第 3 轮） ---------- */
    {
        lv_arena *aa = new_arena();
        lv_arena *ab = new_arena();
        lv_arena *ac = new_arena();
        lv_arena *ad = new_arena();
        lv_handletab *t_auto;
        lv_handletab *t_exp;
        lv_handletab *t_x;
        lv_handletab *t_b;
        lv_handle h_auto;
        lv_handle h_exp;
        uint64_t e_auto;
        uint32_t ty = 0u;

        if (aa == NULL || ab == NULL || ac == NULL || ad == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena create\n");
            return EXIT_FAILURE;
        }
        t_auto = lv_ht_create(aa, ISO_CAP);
        ADV_CHECK(t_auto != NULL, "自动 epoch 表创建必须成功");
        if (t_auto != NULL) {
            e_auto = lv_ht_epoch(t_auto);
            /* 显式 epoch 与自动 epoch 不同：双向必须隔离 */
            t_exp = lv_ht_create_epoch(ab, ISO_CAP, e_auto + 1000u);
            ADV_CHECK(t_exp != NULL, "显式 epoch 表创建必须成功");
            if (t_exp != NULL) {
                ADV_CHECK(lv_ht_epoch(t_exp) != e_auto, "显式 epoch 不应等于自动 epoch");
                ADV_CHECK(lv_ht_insert(t_auto, KIND_READ, &h_auto) == LV_OK,
                          "自动表 insert 必须成功");
                ADV_CHECK(lv_ht_insert(t_exp, KIND_PERM, &h_exp) == LV_OK,
                          "显式表 insert 必须成功");
                ADV_CHECK(lv_ht_get(t_exp, &h_auto, &ty) == E_STALE_HANDLE,
                          "显式表不得接受自动表句柄（epoch 不同）");
                ADV_CHECK(lv_ht_get(t_auto, &h_exp, &ty) == E_STALE_HANDLE,
                          "自动表不得接受显式表句柄（epoch 不同）");
            }
            /* 构造混用撞值：显式声明「下一个自动 epoch」，再看自动分配是否撞上 */
            t_x = lv_ht_create_epoch(ac, ISO_CAP, e_auto + 1u);
            t_b = lv_ht_create(ad, ISO_CAP);
            ADV_CHECK(t_x != NULL && t_b != NULL, "混用撞值场景两表创建必须成功");
            if (t_x != NULL && t_b != NULL) {
                if (lv_ht_epoch(t_b) == lv_ht_epoch(t_x)) {
                    lv_handle hx;
                    lv_handle hb;

                    (void)printf("NOTE: 混用撞值：显式 create_epoch(%llu) 与随后自动分配 %llu "
                                 "同值（自动分配不避让显式 epoch）\n",
                                 (unsigned long long)lv_ht_epoch(t_x),
                                 (unsigned long long)lv_ht_epoch(t_b));
                    if (lv_ht_insert(t_x, KIND_META, &hx) == LV_OK
                        && lv_ht_insert(t_b, KIND_NET, &hb) == LV_OK) {
                        lv_err cross = lv_ht_get(t_b, &hx, &ty);

                        (void)printf("NOTE: 撞值后跨表 get -> %d（%s）——"
                                     "「进程内唯一」若按字面读则此处为反例，需裁定口径\n",
                                     (int)cross, cross == LV_OK ? "接受（别名化）" : "拒绝");
                    }
                } else {
                    ADV_CHECK(lv_ht_get(t_b, &h_auto, &ty) == E_STALE_HANDLE,
                              "自动表之间不得互相接受");
                }
            }
        }
        lv_arena_destroy(aa);
        lv_arena_destroy(ab);
        lv_arena_destroy(ac);
        lv_arena_destroy(ad);
    }

    /* ---------- I. 自动 epoch 配额：失败创建不得消耗配额（单调且连续） ---------- */
    {
        lv_arena *a1 = new_arena();
        lv_arena *a2 = new_arena();
        lv_arena *tiny = lv_arena_create(40u); /* 够放 ht、不够放 slots(4*16B) */
        lv_handletab *t1;
        lv_handletab *t_fail;
        lv_handletab *t2;
        lv_handletab *t3;
        uint64_t e1;

        ADV_CHECK(a1 != NULL && a2 != NULL && tiny != NULL, "SETUP: arena create 失败");
        if (a1 != NULL && a2 != NULL && tiny != NULL) {
            t1 = lv_ht_create(a1, ISO_CAP);
            ADV_CHECK(t1 != NULL, "自动表 t1 创建必须成功");
            if (t1 != NULL) {
                e1 = lv_ht_epoch(t1);
                t_fail = lv_ht_create(tiny, ISO_CAP); /* 槽位数组放不下 -> NULL */
                ADV_CHECK(t_fail == NULL, "arena 不足时 create 必须 NULL");
                t2 = lv_ht_create(a2, ISO_CAP);
                ADV_CHECK(t2 != NULL, "自动表 t2 创建必须成功");
                if (t2 != NULL) {
                    ADV_CHECK(lv_ht_epoch(t2) == e1 + 1u,
                              "失败创建消耗了 epoch 配额：t1=%llu t2=%llu（应为 t1+1）",
                              (unsigned long long)e1,
                              (unsigned long long)lv_ht_epoch(t2));
                }
                /* 非法容量失败也不得消耗 */
                ADV_CHECK(lv_ht_create(a1, 0u) == NULL, "cap=0 必须 NULL");
                t3 = lv_ht_create(a1, ISO_CAP);
                ADV_CHECK(t3 != NULL, "自动表 t3 创建必须成功");
                if (t3 != NULL && t2 != NULL) {
                    ADV_CHECK(lv_ht_epoch(t3) == lv_ht_epoch(t2) + 1u,
                              "非法容量失败消耗了 epoch 配额（t2=%llu t3=%llu）",
                              (unsigned long long)lv_ht_epoch(t2),
                              (unsigned long long)lv_ht_epoch(t3));
                }
            }
        }
        if (a1 != NULL) { lv_arena_destroy(a1); }
        if (a2 != NULL) { lv_arena_destroy(a2); }
        if (tiny != NULL) { lv_arena_destroy(tiny); }
    }

    /* ---------- J. 裁定 ④：显式 epoch 成功后推进计数器，自动分配不撞值（第 4 轮） ---------- */
    {
        lv_arena *a1 = new_arena();
        lv_arena *a2 = new_arena();
        lv_arena *a3 = new_arena();
        lv_arena *a4 = new_arena();
        lv_handletab *t_obs = NULL;
        lv_handletab *t_exp = NULL;
        lv_handletab *t_next = NULL;
        lv_handletab *t_dup = NULL;
        lv_handletab *t_after = NULL;
        lv_handle h_exp;
        lv_handle h_next;
        uint64_t e_obs = 0u;
        uint64_t e_next = 0u;
        uint32_t ty = 0u;

        ADV_CHECK(a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL,
                  "SETUP: arena create 失败");
        if (a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL) {
            t_obs = lv_ht_create(a1, ISO_CAP); /* 观察当前自动 epoch e */
            if (t_obs != NULL) {
                e_obs = lv_ht_epoch(t_obs);
            }
            /* 显式抢占「旧实现下下一个自动值」 e+1；裁定 ④ 要求计数器跳到 e+2 */
            t_exp = lv_ht_create_epoch(a2, ISO_CAP, e_obs + 1u);
            t_next = lv_ht_create(a3, ISO_CAP);
            ADV_CHECK(t_obs != NULL && t_exp != NULL && t_next != NULL,
                      "J: 三表创建必须成功（obs=%llu）", (unsigned long long)e_obs);
            if (t_obs != NULL && t_exp != NULL && t_next != NULL) {
                e_next = lv_ht_epoch(t_next);
                ADV_CHECK(lv_ht_epoch(t_exp) == e_obs + 1u,
                          "J: 显式表 epoch 应为 %llu，实际 %llu",
                          (unsigned long long)(e_obs + 1u),
                          (unsigned long long)lv_ht_epoch(t_exp));
                ADV_CHECK(e_next != e_obs + 1u,
                          "混用撞值未修：显式 epoch %llu 仍被自动分配撞上",
                          (unsigned long long)(e_obs + 1u));
                ADV_CHECK(e_next == e_obs + 2u,
                          "显式推进后自动分配应为 %llu，实际 %llu",
                          (unsigned long long)(e_obs + 2u), (unsigned long long)e_next);
                ADV_CHECK(lv_ht_insert(t_exp, KIND_READ, &h_exp) == LV_OK,
                          "J: 显式表 insert 必须成功");
                ADV_CHECK(lv_ht_insert(t_next, KIND_PERM, &h_next) == LV_OK,
                          "J: 自动表 insert 必须成功");
                ADV_CHECK(lv_ht_get(t_next, &h_exp, &ty) == E_STALE_HANDLE,
                          "J: 自动表不得接受显式表句柄（epoch 不同）");
                ADV_CHECK(lv_ht_get(t_exp, &h_next, &ty) == E_STALE_HANDLE,
                          "J: 显式表不得接受自动表句柄（epoch 不同）");
            }
            /* 显式回退到更小的旧值：不得让计数器回退；自动分配继续向前 */
            t_dup = lv_ht_create_epoch(a4, ISO_CAP, e_obs);
            ADV_CHECK(t_dup != NULL, "J: 显式重复旧值（e_obs）必须仍允许");
            t_after = lv_ht_create(a4, ISO_CAP);
            ADV_CHECK(t_after != NULL, "J: 显式旧值后自动分配必须成功");
            if (t_after != NULL) {
                ADV_CHECK(lv_ht_epoch(t_after) == e_obs + 3u,
                          "J: 显式旧值不得让计数器回退（期望 %llu，实际 %llu）",
                          (unsigned long long)(e_obs + 3u),
                          (unsigned long long)lv_ht_epoch(t_after));
            }
        }
        lv_arena_destroy(a1);
        lv_arena_destroy(a2);
        lv_arena_destroy(a3);
        lv_arena_destroy(a4);
    }

    /* ---------- K. 边界：create_epoch(UINT64_MAX) 不推进，自动分配不卡死 ---------- */
    {
        lv_arena *a1 = new_arena();
        lv_arena *a2 = new_arena();
        lv_arena *a3 = new_arena();
        lv_arena *a4 = new_arena();
        lv_arena *a5 = new_arena();
        lv_handletab *t_obs = NULL;
        lv_handletab *t_max1 = NULL;
        lv_handletab *t_auto1 = NULL;
        lv_handletab *t_max2 = NULL;
        uint64_t e_obs = 0u;
        uint64_t e_auto1 = 0u;

        ADV_CHECK(a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL && a5 != NULL,
                  "SETUP: arena create 失败");
        if (a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL && a5 != NULL) {
            t_obs = lv_ht_create(a1, ISO_CAP);
            if (t_obs != NULL) {
                e_obs = lv_ht_epoch(t_obs);
            }
            /* 失败创建不得推进：容量非法 */
            ADV_CHECK(lv_ht_create_epoch(a2, 0u, 900000u) == NULL,
                      "K: cap=0 显式创建必须 NULL");
            t_max1 = lv_ht_create_epoch(a3, ISO_CAP, UINT64_MAX);
            t_auto1 = lv_ht_create(a4, ISO_CAP);
            t_max2 = lv_ht_create_epoch(a5, ISO_CAP, UINT64_MAX);
            ADV_CHECK(t_max1 != NULL && lv_ht_epoch(t_max1) == UINT64_MAX,
                      "K: create_epoch(UINT64_MAX) 必须成功且 epoch=MAX");
            ADV_CHECK(t_max2 != NULL, "K: 重复 create_epoch(UINT64_MAX) 必须允许");
            ADV_CHECK(t_auto1 != NULL, "K: MAX 显式后自动分配不得卡死");
            if (t_auto1 != NULL) {
                e_auto1 = lv_ht_epoch(t_auto1);
                ADV_CHECK(e_auto1 == e_obs + 1u,
                          "K: MAX 不得推进计数器（失败显式也不得推进）：期望 %llu，实际 %llu",
                          (unsigned long long)(e_obs + 1u), (unsigned long long)e_auto1);
                ADV_CHECK(e_auto1 != UINT64_MAX, "K: 自动分配不得拿到 UINT64_MAX");
            }
        }
        lv_arena_destroy(a1);
        lv_arena_destroy(a2);
        lv_arena_destroy(a3);
        lv_arena_destroy(a4);
        lv_arena_destroy(a5);
    }

    /* ---------- L. 显式重复仍允许：create_epoch(7) 两次成功且互相接受（同池两视图） ---------- */
    {
        lv_arena *a1 = new_arena();
        lv_arena *a2 = new_arena();
        lv_arena *a3 = new_arena();
        lv_arena *a4 = new_arena();
        lv_arena *a5 = new_arena();
        lv_handletab *t_obs = NULL;
        lv_handletab *t7a = NULL;
        lv_handletab *t7b = NULL;
        lv_handletab *t_after = NULL;
        lv_handle h7a;
        lv_handle h7b;
        uint64_t e_obs = 0u;
        uint32_t ty = 0u;

        ADV_CHECK(a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL && a5 != NULL,
                  "SETUP: arena create 失败");
        if (a1 != NULL && a2 != NULL && a3 != NULL && a4 != NULL && a5 != NULL) {
            t_obs = lv_ht_create(a1, ISO_CAP);
            if (t_obs != NULL) {
                e_obs = lv_ht_epoch(t_obs);
            }
            t7a = lv_ht_create_epoch(a2, ISO_CAP, 7u);
            t7b = lv_ht_create_epoch(a3, ISO_CAP, 7u);
            ADV_CHECK(t7a != NULL && t7b != NULL,
                      "L: 显式重复 create_epoch(7) 必须都成功（不得把唯一性修成禁止重复）");
            if (t7a != NULL && t7b != NULL) {
                ADV_CHECK(lv_ht_epoch(t7a) == 7u && lv_ht_epoch(t7b) == 7u,
                          "L: 两表 epoch 必须都是 7");
                ADV_CHECK(lv_ht_insert(t7a, KIND_READ, &h7a) == LV_OK, "L: t7a insert 必须成功");
                ADV_CHECK(lv_ht_insert(t7b, KIND_PERM, &h7b) == LV_OK, "L: t7b insert 必须成功");
                ADV_CHECK(lv_ht_get(t7b, &h7a, &ty) == LV_OK,
                          "L: 同 epoch 两视图必须互相接受（不得被唯一性误伤）");
                ADV_CHECK(lv_ht_get(t7a, &h7b, &ty) == LV_OK,
                          "L: 同 epoch 两视图必须互相接受（反向）");
            }
            /* 7 远低于当前计数器：不得让计数器回退；自动分配继续向前 */
            t_after = lv_ht_create(a4, ISO_CAP);
            ADV_CHECK(t_after != NULL, "L: 显式 7 后自动分配必须成功");
            if (t_after != NULL) {
                ADV_CHECK(lv_ht_epoch(t_after) == e_obs + 1u,
                          "L: 显式低值不得让计数器回退（期望 %llu，实际 %llu）",
                          (unsigned long long)(e_obs + 1u),
                          (unsigned long long)lv_ht_epoch(t_after));
            }
        }
        lv_arena_destroy(a1);
        lv_arena_destroy(a2);
        lv_arena_destroy(a3);
        lv_arena_destroy(a4);
        lv_arena_destroy(a5);
    }

    /* ---------- N. 残留风险探针（NOTE only）：bump_epoch 设置的未来 epoch 会否被自动分配撞上 ----------
     * 裁定 ④ 只规定「create_epoch 成功后推进计数器」；bump_epoch 同属显式设置 epoch，
     * 但不推进计数器。本段构造「bump 到未来自动值」并观察后续自动分配是否撞上。
     * 不硬判缺陷：口径需 lead 裁定（若 bump 也应推进，则本段应转为硬断言；若维持，
     * 则需在契约里登记「bump 的值不得落入自动分配未来区间」的调用方义务）。
     */
    {
        lv_arena *a_obs = new_arena();
        lv_arena *a_b = new_arena();
        lv_arena *a_auto[4];
        lv_handletab *t_obs = NULL;
        lv_handletab *t_b = NULL;
        lv_handletab *t_auto[4];
        lv_handle h_b;
        lv_handle h_hit;
        uint64_t e_bump = 0u;
        size_t i;
        int hit_index = -1;
        int saw_collision = 0;
        uint32_t ty = 0u;

        for (i = 0u; i < 4u; ++i) {
            a_auto[i] = new_arena();
            t_auto[i] = NULL;
        }
        ADV_CHECK(a_obs != NULL && a_b != NULL
                  && a_auto[0] != NULL && a_auto[1] != NULL
                  && a_auto[2] != NULL && a_auto[3] != NULL,
                  "SETUP: arena create 失败");
        if (a_obs != NULL && a_b != NULL
            && a_auto[0] != NULL && a_auto[1] != NULL
            && a_auto[2] != NULL && a_auto[3] != NULL) {
            t_obs = lv_ht_create(a_obs, ISO_CAP);
            if (t_obs != NULL) {
                e_bump = lv_ht_epoch(t_obs) + 5u; /* 瞄准「若干次自动分配之后」的未来值 */
            }
            t_b = lv_ht_create(a_b, ISO_CAP);
            ADV_CHECK(t_obs != NULL && t_b != NULL, "N: 观察表与 bump 表创建必须成功");
            if (t_obs != NULL && t_b != NULL) {
                ADV_CHECK(lv_ht_bump_epoch(t_b, e_bump) == LV_OK,
                          "N: bump 到未来 epoch 必须成功");
                for (i = 0u; i < 4u; ++i) {
                    t_auto[i] = lv_ht_create(a_auto[i], ISO_CAP);
                    ADV_CHECK(t_auto[i] != NULL, "N: 第 %zu 张自动表创建必须成功", i);
                }
                for (i = 0u; i < 4u; ++i) {
                    if (t_auto[i] != NULL && lv_ht_epoch(t_auto[i]) == e_bump) {
                        hit_index = (int)i;
                    }
                }
                if (hit_index >= 0) {
                    ADV_CHECK(lv_ht_insert(t_b, KIND_READ, &h_b) == LV_OK,
                              "N: bump 表 insert 必须成功");
                    ADV_CHECK(lv_ht_insert(t_auto[(size_t)hit_index], KIND_PERM, &h_hit) == LV_OK,
                              "N: 撞值自动表 insert 必须成功");
                    saw_collision = (lv_ht_get(t_b, &h_hit, &ty) == LV_OK);
                    (void)printf("NOTE: bump_epoch 设置未来 epoch %llu 后，被自动分配撞上"
                                 "（第 %d 张自动表）；跨表 get -> %d（%s）——裁定 ④ 未覆盖 bump 路径\n",
                                 (unsigned long long)e_bump, hit_index,
                                 (int)lv_ht_get(t_b, &h_hit, &ty),
                                 saw_collision ? "接受/别名化" : "拒绝");
                } else {
                    (void)printf("NOTE: bump_epoch 设置未来 epoch %llu 后，自动分配未撞上"
                                 "（若 bump 已推进计数器，则本条风险已闭合）\n",
                                 (unsigned long long)e_bump);
                }
            }
        }
        for (i = 0u; i < 4u; ++i) {
            if (a_auto[i] != NULL) {
                lv_arena_destroy(a_auto[i]);
            }
        }
        if (a_obs != NULL) { lv_arena_destroy(a_obs); }
        if (a_b != NULL) { lv_arena_destroy(a_b); }
    }

    /* ---------- M. 边界收尾（必须最后）：显式 MAX-1 推进到顶 -> 自动显式拒绝且不回绕 ---------- */
    {
        lv_arena *a1 = new_arena();
        lv_arena *a2 = new_arena();
        lv_arena *a3 = new_arena();
        lv_handletab *t_top;

        ADV_CHECK(a1 != NULL && a2 != NULL && a3 != NULL, "SETUP: arena create 失败");
        if (a1 != NULL && a2 != NULL && a3 != NULL) {
            t_top = lv_ht_create_epoch(a1, ISO_CAP, UINT64_MAX - 1u);
            ADV_CHECK(t_top != NULL, "M: create_epoch(UINT64_MAX-1) 必须成功");
            if (t_top != NULL) {
                ADV_CHECK(lv_ht_epoch(t_top) == UINT64_MAX - 1u,
                          "M: 显式 MAX-1 的 epoch 必须正确");
            }
            ADV_CHECK(lv_ht_create(a2, ISO_CAP) == NULL,
                      "M: 显式 MAX-1 后自动配额耗尽，必须显式拒绝（不得回绕）");
            ADV_CHECK(lv_ht_create(a2, ISO_CAP) == NULL,
                      "M: 配额耗尽必须持续拒绝（不得回绕）");
            {
                lv_handletab *t_ex = lv_ht_create_epoch(a3, ISO_CAP, UINT64_MAX);

                ADV_CHECK(t_ex != NULL,
                          "M: 自动配额耗尽后显式 create_epoch(UINT64_MAX) 仍必须允许");
                if (t_ex != NULL) {
                    ADV_CHECK(lv_ht_epoch(t_ex) == UINT64_MAX,
                              "M: 显式 MAX 表的 epoch 必须为 UINT64_MAX");
                }
            }
        }
        lv_arena_destroy(a1);
        lv_arena_destroy(a2);
        lv_arena_destroy(a3);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: epoch 隔离找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 跨表 epoch 隔离（含 0/UINT64_MAX/高位值/同值与 bump 隔离）未找到反例\n");
    return EXIT_SUCCESS;
}
