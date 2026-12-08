/* adv_handover_serving_corrupt.c -- B5-v 证伪攻击：I-D 的「serving 不夹逼」契约
 *
 * 被攻击主张（handover.h 观测面注释 / report-B5a F4）：
 *   「服务者计数。I-D 要求合法对象恰好为 1（不是「0 或 1」）。
 *     实现契约：损坏时如实返回实际值、不做夹逼 ——
 *     夹逼会让 I-D 的违反者看起来合法，等于让检查失效。
 *     因此返回值 0 或 2 都是 I-D 被违反的证据，调用方应当报警而不是修正。」
 *
 * 主张者：h-handover（B5-a 实现包）；裁定 F4（协调者）。
 *
 * 攻击方向（实现者自己不会构造的输入）：
 *   直接构造内部状态被破坏的对象（old_serving/new_serving 两标志被改成 2/3/0），
 *   检查：观测面是否如实返回而不是被夹逼成 1；安全点是否暴露 I-D 已破坏；
 *         其它 API 是否「静默修正」损坏值（把 2 改成 1）而不是拒绝。
 *
 * 白盒说明：lv_ho 在 handover.h 中是不透明类型。本用例按 src/meta/handover.c
 * 的字段序复制一份镜像结构以便注入损坏（只改测试进程内对象，不改实现）。
 * 先做布局一致性自检；若实现布局变化，本用例打印 SKIP 并以 0 退出（不产生假失败）。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* handover.c 的非 static 内部诊断面（B1 先例：测试以 extern 使用） */
extern size_t   lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern size_t   lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern uint64_t lv_ho_snapshot_digest(const lv_ho *h);

/* 与 src/meta/handover.c 的 struct lv_ho 字段序一致（仅供损坏注入） */
typedef struct {
    uint32_t      magic;
    uint16_t      ser_version;
    uint16_t      digest_version;
    lv_arena     *arena;
    char          slot[64];
    uint32_t      cls;
    uint32_t      phase;
    uint32_t      old_serving;
    uint32_t      new_serving;
    uint32_t      old_alive;
    uint32_t      new_alive;
    uint32_t      old_inflight;
    uint32_t      new_inflight;
    uint32_t      pending_writes;
    uint32_t      background_tasks;
    uint32_t      inv_valid;
    uint32_t      inv_old_serving;
    uint32_t      inv_new_serving;
    uint32_t      snap_len;
    uint16_t      snap_ser_version;
    uint16_t      snap_digest_version;
    uint64_t      snap_digest;
    unsigned char snap[12];
} adv_ho_mirror;

#define ADV_MAGIC 0x4C564F48u /* "LVOH" */

static int g_bad;

#define ADV_CHECK(cond, ...)                                                  \
    do {                                                                      \
        if (!(cond)) {                                                        \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__,         \
                          __LINE__);                                          \
            (void)fprintf(stderr, __VA_ARGS__);                               \
            (void)fputc('\n', stderr);                                        \
            g_bad++;                                                          \
        }                                                                     \
    } while (0)

static adv_ho_mirror *mirror_of(lv_ho *h)
{
    return (adv_ho_mirror *)(void *)h;
}

/* 布局自检：只读镜像字段，与公开/诊断观测面交叉核对 */
static int layout_ok(lv_ho *h)
{
    adv_ho_mirror *x = mirror_of(h);
    unsigned char  canon[12];
    unsigned char  snap[12];

    if (x->magic != ADV_MAGIC) {
        return 0;
    }
    if (x->phase != (uint32_t)HO_PHASE_INIT) {
        return 0;
    }
    if (x->ser_version != 1u || x->digest_version != 1u) {
        return 0;
    }
    if (x->old_serving != 1u || x->new_serving != 0u) {
        return 0;
    }
    if (x->old_alive != 1u || x->new_alive != 1u) {
        return 0;
    }
    if (x->snap_len != 12u || x->snap_ser_version != 1u
        || x->snap_digest_version != 1u) {
        return 0;
    }
    if (lv_ho_state_bytes(h, canon, sizeof canon) != 12u) {
        return 0;
    }
    if (lv_ho_snapshot_bytes(h, snap, sizeof snap) != 12u) {
        return 0;
    }
    if (memcmp(canon, snap, 12u) != 0) {
        return 0;
    }
    if (x->snap_digest != lv_ho_snapshot_digest(h)) {
        return 0;
    }
    return 1;
}

static lv_arena *new_arena(void)
{
    return lv_arena_create(8192u);
}

static lv_ho *new_ho(lv_arena *a)
{
    lv_ho *h = NULL;

    if (lv_ho_begin(a, "slot.adv.serving", HO_SERIALIZABLE, &h) != LV_OK) {
        return NULL;
    }
    return h;
}

int main(void)
{
    /* ---------- 布局自检：不匹配则跳过（避免布局变化造成假失败） ---------- */
    {
        lv_arena *a = new_arena();
        lv_ho    *h;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena\n");
            return EXIT_FAILURE;
        }
        h = new_ho(a);
        if (h == NULL || !layout_ok(h)) {
            (void)printf("SKIP: lv_ho 布局镜像与实现不一致，损坏注入用例跳过\n");
            lv_arena_destroy(a);
            return EXIT_SUCCESS;
        }
        lv_arena_destroy(a);
    }

    /* ---------- 1. serving == 2：观测如实返回 2，不被夹逼成 1 ---------- */
    {
        lv_arena *a = new_arena();
        lv_ho    *h = new_ho(a);
        adv_ho_mirror *x = mirror_of(h);

        if (a == NULL || h == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: object\n");
            if (a != NULL) { lv_arena_destroy(a); }
            return EXIT_FAILURE;
        }
        if (lv_ho_drain(h) != LV_OK || lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
            (void)fprintf(stderr, "SETUP FAILED: DRAINED\n");
            lv_arena_destroy(a);
            return EXIT_FAILURE;
        }
        x->old_serving = 1u;
        x->new_serving = 1u;

        /* 观测面：连续读取必须都是 2（既不是 1（夹逼），也不是会被读一次就「修好」） */
        ADV_CHECK(lv_ho_serving(h) == 2u,
                  "损坏对象 old=1,new=1 时 serving()=%u，应为实际值 2（不夹逼契约）",
                  (unsigned)lv_ho_serving(h));
        ADV_CHECK(lv_ho_serving(h) == 2u, "serving() 第二次读取被改变（观测面有副作用）");
        ADV_CHECK(lv_ho_serving(h) == 2u, "serving() 第三次读取被改变");

        /* 安全点必须暴露 I-D 已破坏（不得判 LEGAL） */
        ADV_CHECK(lv_ho_safe_point(h) == TRI_PROBLEM,
                  "serving==2 时 safe_point=%d，应为 TRI_PROBLEM（明确违反 I-D）",
                  (int)lv_ho_safe_point(h));

        /* 各入口不得「静默修正」为 1：失败后损坏值必须仍可见 */
        ADV_CHECK(lv_ho_fence(h) != LV_OK, "serving==2 时 fence 被接受");
        ADV_CHECK(lv_ho_serving(h) == 2u, "fence 被拒后 serving 被改成 %u（静默修正）",
                  (unsigned)lv_ho_serving(h));
        ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED, "fence 被拒后相位被改动");

        ADV_CHECK(lv_ho_commit(h) != LV_OK, "serving==2 时 commit 被接受");
        ADV_CHECK(lv_ho_serving(h) == 2u, "commit 被拒后 serving 被修正");

        ADV_CHECK(lv_ho_enter(h, "old") != LV_OK, "serving==2 时 enter(old) 被接受");
        ADV_CHECK(lv_ho_enter(h, "new") != LV_OK, "serving==2 时 enter(new) 被接受");
        ADV_CHECK(lv_ho_leave(h, "old") != LV_OK, "serving==2 时 leave(old) 被接受");
        ADV_CHECK(lv_ho_leave(h, "new") != LV_OK, "serving==2 时 leave(new) 被接受");
        ADV_CHECK(lv_ho_serving(h) == 2u, "enter/leave 被拒后 serving 被修正");

        ADV_CHECK(lv_ho_old_write(h) != LV_OK, "DRAINED + serving==2 时 old_write 被接受");
        ADV_CHECK(lv_ho_note_pending_write(h, 1u) != LV_OK,
                  "DRAINED + serving==2 时 note_pending_write 被接受");
        ADV_CHECK(lv_ho_note_background(h, 1u) != LV_OK,
                  "DRAINED + serving==2 时 note_background 被接受");
        ADV_CHECK(lv_ho_serving(h) == 2u, "写记账/写路径后 serving 被修正");

        /* abort：损坏状态不满足 I-E 快照，必须报错（不得返回成功并「吞掉」违反） */
        {
            lv_err e = lv_ho_abort(h);

            ADV_CHECK(e != LV_OK,
                      "serving==2（I-D 已破坏）时 abort 返回 LV_OK（把失败报成成功）");
            ADV_CHECK(lv_ho_serving(h) == 2u,
                      "abort 之后 serving=%u（损坏值被静默修正）",
                      (unsigned)lv_ho_serving(h));
        }
        lv_arena_destroy(a);
    }

    /* ---------- 2. serving == 0：同样如实返回 0（0 也是 I-D 违反证据） ---------- */
    {
        lv_arena *a = new_arena();
        lv_ho    *h = new_ho(a);
        adv_ho_mirror *x = mirror_of(h);

        if (a == NULL || h == NULL) {
            if (a != NULL) { lv_arena_destroy(a); }
            (void)fprintf(stderr, "SETUP FAILED: object\n");
            return EXIT_FAILURE;
        }
        x->old_serving = 0u;
        x->new_serving = 0u;

        ADV_CHECK(lv_ho_serving(h) == 0u,
                  "损坏对象 old=0,new=0 时 serving()=%u，应为实际值 0（不夹逼）",
                  (unsigned)lv_ho_serving(h));
        ADV_CHECK(lv_ho_safe_point(h) == TRI_PROBLEM,
                  "serving==0 时 safe_point=%d，应为 TRI_PROBLEM",
                  (int)lv_ho_safe_point(h));
        ADV_CHECK(lv_ho_drain(h) != LV_OK, "serving==0 时 drain 被接受（未察觉 I-D 破坏）");
        ADV_CHECK(lv_ho_enter(h, "old") != LV_OK, "serving==0 时 enter(old) 被接受");
        ADV_CHECK(lv_ho_serving(h) == 0u, "拒绝路径把 serving 修正成 %u",
                  (unsigned)lv_ho_serving(h));
        lv_arena_destroy(a);
    }

    /* ---------- 3. serving == 3：不夹逼到 1（任意损坏值如实暴露） ---------- */
    {
        lv_arena *a = new_arena();
        lv_ho    *h = new_ho(a);
        adv_ho_mirror *x = mirror_of(h);

        if (a == NULL || h == NULL) {
            if (a != NULL) { lv_arena_destroy(a); }
            (void)fprintf(stderr, "SETUP FAILED: object\n");
            return EXIT_FAILURE;
        }
        x->old_serving = 2u;
        x->new_serving = 1u;
        ADV_CHECK(lv_ho_serving(h) == 3u,
                  "损坏对象 old=2,new=1 时 serving()=%u，应为 3（不夹逼）",
                  (unsigned)lv_ho_serving(h));
        ADV_CHECK(lv_ho_safe_point(h) == TRI_PROBLEM,
                  "serving==3 时 safe_point 未判 PROBLEM");

        /* 只读观测反复调用不得改变损坏值（观测面不修正状态） */
        {
            unsigned i;

            for (i = 0u; i < 5u; ++i) {
                (void)lv_ho_serving(h);
                (void)lv_ho_phase_of(h);
                (void)lv_ho_safe_point(h);
                (void)lv_ho_inflight(h);
            }
        }
        ADV_CHECK(lv_ho_serving(h) == 3u, "只读观测多次调用后 serving 被改变");
        lv_arena_destroy(a);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: serving 不夹逼契约找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: serving 不夹逼/不静默修正契约未找到反例\n");
    return EXIT_SUCCESS;
}
