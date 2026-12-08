/* adv_handover_corrupt_phase.c -- B5-v 证伪攻击：闭集外相位在 abort 路径上的静默修复
 *
 * 被攻击主张（handover.c 文件头「错误码」段 + phase_of 实现注释）：
 *   「非法入参 ... / 内部状态损坏 -> E_INTERNAL」
 *   「lv_ho_phase_of ... 非法对象：返回闭集外哨兵，不冒名某个相位 / 内部状态损坏」
 *   以及三态纪律（规格 §13.0）：「能确定时必须确定」「不把失败报成成功」。
 *
 * 主张者：h-handover（B5-a 实现包）。
 *
 * 攻击方向（实现者不会构造的输入）：把 lv_ho 的 phase 字段改成闭集
 *   {0..5} 之外的值（6=HO_PHASE__COUNT 哨兵、7、99、UINT32_MAX），
 *   观察各入口对「同一类内部损坏」的处置是否一致：
 *     - 其它入口（enter/leave/old_write/note_*）走 switch default -> E_INTERNAL；
 *     - abort 的 switch **没有 default**，6 走 case HO_PHASE__COUNT -> E_INTERNAL，
 *       而 7/99/UINT32_MAX 不匹配任何 case，直接落出 switch 继续执行逆+验证，
 *       返回 LV_OK 并把 phase 改写成 ABORTED。
 *   即：同一类损坏按具体数值被区别对待，其中一种被静默「修好」并报成功。
 *
 * 正确行为：相位在闭集之外时，abort 不得返回成功；也不得把不可命名的损坏相位
 *   静默改写成一个可命名的合法相位（那会让 I-D/I-E 的损坏证据消失）。
 *   参考：同文件其它入口对非法 class / 非法 who / 损坏 serving 都选择「拒绝并暴露」。
 *
 * 白盒说明：按 src/meta/handover.c 字段序复制镜像结构注入损坏；先做布局自检，
 * 布局不符则 SKIP（exit 0）。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；本用例失败即表示上述损坏路径有缺陷。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern size_t   lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern size_t   lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap);
extern uint64_t lv_ho_snapshot_digest(const lv_ho *h);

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

#define ADV_MAGIC 0x4C564F48u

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

static int layout_ok(lv_ho *h)
{
    adv_ho_mirror *x = mirror_of(h);
    unsigned char  canon[12];
    unsigned char  snap[12];

    if (x->magic != ADV_MAGIC || x->phase != (uint32_t)HO_PHASE_INIT) {
        return 0;
    }
    if (x->old_serving != 1u || x->new_serving != 0u) {
        return 0;
    }
    if (x->snap_len != 12u || x->snap_ser_version != 1u
        || x->snap_digest_version != 1u) {
        return 0;
    }
    if (lv_ho_state_bytes(h, canon, sizeof canon) != 12u
        || lv_ho_snapshot_bytes(h, snap, sizeof snap) != 12u
        || memcmp(canon, snap, 12u) != 0) {
        return 0;
    }
    return x->snap_digest == lv_ho_snapshot_digest(h);
}

static lv_ho *new_ho(lv_arena *a)
{
    lv_ho *h = NULL;

    if (lv_ho_begin(a, "slot.adv.phase", HO_SERIALIZABLE, &h) != LV_OK) {
        return NULL;
    }
    return h;
}

/* 对一种闭集外相位值跑完整攻击。want_rejected 由调用者按类给出：
 * 6（HO_PHASE__COUNT 哨兵）与其它越界值必须得到同一处置。 */
static void attack(uint32_t bad_phase)
{
    lv_arena *a = lv_arena_create(8192u);
    lv_ho    *h;
    adv_ho_mirror *x;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        g_bad++;
        return;
    }
    h = new_ho(a);
    if (h == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: object\n");
        lv_arena_destroy(a);
        g_bad++;
        return;
    }
    x = mirror_of(h);
    x->phase = bad_phase;

    /* 观测面：拒绝为损坏相位命名（哨兵），不得冒名某个合法相位 */
    ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT,
              "phase=%u：phase_of 未返回哨兵 HO_PHASE__COUNT（冒名了某个相位）",
              (unsigned)bad_phase);

    /* 安全点：不得因「相位不对」而判 LEGAL；也不得崩溃 */
    ADV_CHECK(lv_ho_safe_point(h) != TRI_LEGAL,
              "phase=%u（闭集外）：safe_point 判了 TRI_LEGAL",
              (unsigned)bad_phase);

    /* 其它修改入口：一致拒绝（作为对照，证明「拒绝并暴露」是本实现的既定处置） */
    ADV_CHECK(lv_ho_drain(h) != LV_OK, "phase=%u：drain 被接受", (unsigned)bad_phase);
    ADV_CHECK(lv_ho_fence(h) != LV_OK, "phase=%u：fence 被接受", (unsigned)bad_phase);
    ADV_CHECK(lv_ho_commit(h) != LV_OK, "phase=%u：commit 被接受", (unsigned)bad_phase);
    ADV_CHECK(lv_ho_destroy_old(h) != LV_OK, "phase=%u：destroy_old 被接受",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_enter(h, "old") != LV_OK, "phase=%u：enter(old) 被接受",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_enter(h, "new") != LV_OK, "phase=%u：enter(new) 被接受",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_leave(h, "old") != LV_OK, "phase=%u：leave(old) 被接受",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_old_write(h) != LV_OK, "phase=%u：old_write 被接受",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_note_pending_write(h, 1u) != LV_OK,
              "phase=%u：note_pending_write 被接受", (unsigned)bad_phase);
    ADV_CHECK(lv_ho_note_background(h, 1u) != LV_OK,
              "phase=%u：note_background 被接受", (unsigned)bad_phase);

    /* 被拒入口不得改动损坏相位（不得顺手「修好」） */
    ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT,
              "phase=%u：被拒入口改写了损坏相位", (unsigned)bad_phase);

    /* 核心攻击：abort 不得对闭集外相位返回成功，也不得静默改写相位 */
    {
        lv_err e = lv_ho_abort(h);

        ADV_CHECK(e != LV_OK,
                  "phase=%u（闭集外）：abort 返回 LV_OK —— 把内部状态损坏当作"
                  "可回滚的未提交相位，静默成功（同文件其它入口此时返回 E_INTERNAL）",
                  (unsigned)bad_phase);
        ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT,
                  "phase=%u：abort 之后损坏相位被静默改写为可命名相位（损坏证据消失）",
                  (unsigned)bad_phase);
    }

    lv_arena_destroy(a);
}

int main(void)
{
    /* ---------- 布局自检 ---------- */
    {
        lv_arena *a = lv_arena_create(8192u);
        lv_ho    *h;

        if (a == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: arena\n");
            return EXIT_FAILURE;
        }
        h = new_ho(a);
        if (h == NULL || !layout_ok(h)) {
            (void)printf("SKIP: lv_ho 布局镜像与实现不一致，损坏相位用例跳过\n");
            lv_arena_destroy(a);
            return EXIT_SUCCESS;
        }
        lv_arena_destroy(a);
    }

    /* 6 = HO_PHASE__COUNT（枚举哨兵）与 7/99/UINT32_MAX 同属「闭集外相位」。
     * 若 6 被拒而其它值被接受，说明 abort 的相位 switch 漏了 default —— 
     * 同一类损坏按具体数值被区别对待。 */
    attack((uint32_t)HO_PHASE__COUNT);
    attack(7u);
    attack(99u);
    attack(0xFFFFFFFFu);

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: 闭集外相位在 abort 路径上找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 闭集外相位在 abort 路径上被一致拒绝，未找到反例\n");
    return EXIT_SUCCESS;
}
