/* adv_handover_snapshot_tamper.c -- B5-v 证伪攻击：I-E 的快照完整性
 *
 * 被攻击主张（handover.c I-E 实现注释 / report-B5a P4）：
 *   「abort ... 再以『当前字节 vs 快照字节』逐字节 + 摘要双重比对；
 *     不一致返回 E_INTERNAL，绝不把失败报成成功。」
 *   「快照：字节 + FNV-1a 64 摘要 + 序列化版本 + 摘要版本」
 *   统一前置约定（handover.h 末尾，F1 修复后新增）：闭集外的内部状态 ->
 *   每个修改入口返回 E_INTERNAL 且不改变对象任何字节。
 *
 * 主张者：h-handover（B5-a 实现包）。
 *
 * 攻击方向：I-E 声称 abort 后状态与开始前一致，而「开始前」由快照承载。
 *   本用例直接篡改快照各分量（规范字节 / 摘要 / 序列化版本 / 快照长度 /
 *   当前状态面），检查 abort 是否**检测**到不可比对并返回 E_INTERNAL，
 *   而不是静默返回 LV_OK（假回滚成功）；并检查 abort 不得「顺手修正」快照。
 *
 * 白盒说明（裁决后更新，2026-12-09 第 2 轮）：
 *   直接 include 实现源文件（替代会随实现漂移的结构体镜像）。
 *   字段漂移 -> 编译错误，而不是运行到 SKIP。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/handover.h"

/* 白盒：纳入被证伪的实现源文件，获得 struct lv_ho 的私有字段（漂移即编译错误） */
#include "../../src/meta/handover.c"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void canon_write(unsigned char out[12], uint32_t old_s, uint32_t new_s,
                        uint32_t old_alive)
{
    uint32_t v[3];
    size_t   i;
    size_t   j;

    v[0] = old_s;
    v[1] = new_s;
    v[2] = old_alive;
    for (i = 0u; i < 3u; ++i) {
        for (j = 0u; j < 4u; ++j) {
            out[i * 4u + j] = (unsigned char)((v[i] >> (8u * j)) & 0xFFu);
        }
    }
}

static lv_ho *new_ho(lv_arena *a)
{
    lv_ho *h = NULL;

    if (lv_ho_begin(a, "slot.adv.snap", HO_SERIALIZABLE, &h) != LV_OK) {
        return NULL;
    }
    return h;
}

/* 每种篡改独立建对象：abort 是单向的，失败后无法在同一对象上重试 */
static void case_tamper(const char *what, int kind)
{
    lv_arena     *a = lv_arena_create(8192u);
    lv_ho        *h;
    unsigned char begin_state[12] = {0};
    unsigned char begin_snap[12] = {0};
    unsigned char after_state[12] = {0};
    unsigned char after_snap[12] = {0};
    unsigned char tampered_snap[12] = {0};
    int           precheck_hit;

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
    (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
    (void)lv_ho_snapshot_bytes(h, begin_snap, sizeof begin_snap);

    /* 3/4/5 属于「快照头字段」——ho_internals_ok 的闭集自检覆盖它们；
       0/1/2/6/7 需要执行逆/验证阶段才能发现。 */
    precheck_hit = (kind == 3 || kind == 4 || kind == 5);

    switch (kind) {
    case 0: h->snap[0] ^= 0xFFu; break;              /* 快照字节被改 */
    case 1: h->snap[11] ^= 0x01u; break;             /* 快照末字节被改 */
    case 2: h->snap_digest ^= 1ull; break;           /* 摘要被改 */
    case 3: h->snap_ser_version = (uint16_t)(h->ser_version + 1u); break;
    case 4: h->snap_digest_version = (uint16_t)(h->digest_version + 1u); break;
    case 5: h->snap_len = 11u; break;
    case 6: h->old_serving = 0u; h->new_serving = 1u; break; /* 当前状态面被改 */
    case 7: h->old_alive = 0u; break;                /* 当前状态面被改 */
    default: break;
    }
    (void)lv_ho_snapshot_bytes(h, tampered_snap, sizeof tampered_snap);

    {
        lv_err e = lv_ho_abort(h);

        ADV_CHECK(e == E_INTERNAL,
                  "%s：abort 返回 %s，应为 E_INTERNAL（快照不可比对 / 内部状态损坏，"
                  "绝不把失败报成成功）",
                  what, lv_err_name(e));
    }

    /* 前置自检命中时：abort 必须在动任何字节之前拒绝（handover.h 统一前置约定） */
    if (precheck_hit) {
        ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE_INIT,
                  "%s：闭集自检命中时 abort 仍改动了相位（应先拒绝且不碰对象）", what);
    }

    /* abort 不得「顺手修正」快照：篡改后的快照字节必须原样保留 */
    (void)lv_ho_snapshot_bytes(h, after_snap, sizeof after_snap);
    ADV_CHECK(memcmp(after_snap, tampered_snap, 12u) == 0,
              "%s：abort 改写了快照字节（从当前状态回写快照会让 I-E 比对恒真）", what);

    /* I-E 的实质：状态面必须被恢复/保持为开始前字节，而不是被 abort 清成别的值。
     * 对 kind 6/7（当前状态面本身被篡改）无法要求「恢复」，只要求状态仍如实可观测。 */
    (void)lv_ho_state_bytes(h, after_state, sizeof after_state);
    if (kind != 6 && kind != 7) {
        ADV_CHECK(memcmp(after_state, begin_state, 12u) == 0,
                  "%s：abort 失败后状态面被改动（I-E 开始前字节不保）", what);
    }

    /* 边界观察（不计反例）：快照内容/状态面被改属于「非快照头损坏」，
       自检不覆盖，abort 会先执行逆/改相位再被验证拒绝；这里只记录实际相位。 */
    (void)printf("NOTE: %s -> abort=E_INTERNAL, 之后 phase=%s（快照头自检%s）\n",
                 what, lv_ho_phase_name(lv_ho_phase_of(h)),
                 precheck_hit ? "命中，未动对象" : "不覆盖该字节");

    lv_arena_destroy(a);
}

int main(void)
{
    /* ---------- 八种快照/状态面篡改：abort 必须检测，不得静默成功 ---------- */
    case_tamper("快照首字节被篡改", 0);
    case_tamper("快照末字节被篡改", 1);
    case_tamper("快照摘要被篡改", 2);
    case_tamper("快照序列化版本被篡改", 3);
    case_tamper("快照摘要算法版本被篡改", 4);
    case_tamper("快照长度被篡改", 5);
    case_tamper("当前服务者状态被篡改（快照未变）", 6);
    case_tamper("当前 old_alive 被篡改（快照未变）", 7);

    /* ---------- 对照：未篡改对象 abort 必须成功（否则上面的判据无意义） ---------- */
    {
        lv_arena     *a = lv_arena_create(8192u);
        lv_ho        *h;
        unsigned char begin_state[12] = {0};
        unsigned char after_state[12] = {0};

        if (a != NULL && (h = new_ho(a)) != NULL) {
            (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
            ADV_CHECK(lv_ho_abort(h) == LV_OK, "未篡改对象 abort 被拒（对照失败）");
            ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED,
                      "未篡改对象 abort 后相位不是 ABORTED");
            (void)lv_ho_state_bytes(h, after_state, sizeof after_state);
            ADV_CHECK(memcmp(after_state, begin_state, 12u) == 0,
                      "未篡改对象 abort 后规范字节不等于开始前（I-E 违反）");
            lv_arena_destroy(a);
        } else {
            if (a != NULL) { lv_arena_destroy(a); }
            (void)fprintf(stderr, "SETUP FAILED: control object\n");
            g_bad++;
        }
    }

    /* ---------- 边界（记录观测，不作为反例）：快照与当前状态被「一致地」伪造 ----------
     * 把当前状态面与快照字节改成同一伪造值并重算摘要 —— 无密钥的完整性校验
     * 无法把这种篡改与「真实的开始前状态」区分开。本层不声称抗不可否认性，
     * 主张只要求「不一致必须被检测」，因此这里只打印观测结果，不判红。 */
    {
        lv_arena *a = lv_arena_create(8192u);

        if (a != NULL) {
            lv_ho *h = new_ho(a);

            if (h != NULL) {
                unsigned char forged[12] = {0};
                uint64_t      d = 14695981039346656037ULL; /* FNV-1a 64 offset */
                size_t        i;
                lv_err        e;

                h->old_serving = 0u;
                h->new_serving = 1u;
                canon_write(forged, 0u, 1u, 1u); /* old_alive 仍为 1 */
                for (i = 0u; i < 12u; ++i) {
                    d ^= (uint64_t)forged[i];
                    d *= 1099511628211ULL;
                }
                (void)memcpy(h->snap, forged, 12u);
                h->snap_digest = d;
                e = lv_ho_abort(h);
                (void)printf("NOTE: 快照与状态被一致伪造（摘要重算）后 abort -> %s（无密钥"
                             "完整性校验的固有边界，不作为反例）\n",
                             lv_err_name(e));
            }
            lv_arena_destroy(a);
        }
    }

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: I-E 快照完整性找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: I-E 快照篡改检测未找到反例\n");
    return EXIT_SUCCESS;
}
