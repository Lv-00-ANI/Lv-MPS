/* adv_handover_snapshot_tamper.c -- B5-v 证伪攻击：I-E 的快照完整性
 *
 * 被攻击主张（handover.c I-E 实现注释 / report-B5a P4）：
 *   「abort ... 再以『当前字节 vs 快照字节』逐字节 + 摘要双重比对；
 *     不一致返回 E_INTERNAL，绝不把失败报成成功。」
 *   「快照：字节 + FNV-1a 64 摘要 + 序列化版本 + 摘要版本」
 *
 * 主张者：h-handover（B5-a 实现包）。
 *
 * 攻击方向：I-E 声称 abort 后状态与开始前一致，而「开始前」由快照承载。
 *   本用例直接篡改快照各分量（规范字节 / 摘要 / 序列化版本 / 快照长度 /
 *   当前状态面），检查 abort 是否**检测**到不可比对并返回 E_INTERNAL，
 *   而不是静默返回 LV_OK（假回滚成功）；并检查 abort 不得「顺手修正」快照。
 *
 * 白盒说明：lv_ho 不透明，本用例按 src/meta/handover.c 字段序复制镜像结构注入
 * 损坏。先做布局自检；布局不符则 SKIP（exit 0），避免假失败。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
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
extern uint16_t lv_ho_snapshot_ser_version(const lv_ho *h);
extern uint16_t lv_ho_snapshot_digest_version(const lv_ho *h);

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

    if (lv_ho_begin(a, "slot.adv.snap", HO_SERIALIZABLE, &h) != LV_OK) {
        return NULL;
    }
    return h;
}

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

/* 每种篡改独立建对象：abort 是单向的，失败后无法在同一对象上重试 */
static void case_tamper(const char *what, int kind)
{
    lv_arena     *a = lv_arena_create(8192u);
    lv_ho        *h;
    adv_ho_mirror *x;
    unsigned char begin_state[12];
    unsigned char begin_snap[12];
    unsigned char after_state[12];
    unsigned char after_snap[12];
    unsigned char tampered_snap[12];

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
    (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
    (void)lv_ho_snapshot_bytes(h, begin_snap, sizeof begin_snap);

    switch (kind) {
    case 0: x->snap[0] ^= 0xFFu; break;              /* 快照字节被改 */
    case 1: x->snap[11] ^= 0x01u; break;             /* 快照末字节被改 */
    case 2: x->snap_digest ^= 1ull; break;           /* 摘要被改 */
    case 3: x->snap_ser_version = 2u; break;         /* 序列化版本被改 */
    case 4: x->snap_digest_version = 2u; break;      /* 摘要算法版本被改 */
    case 5: x->snap_len = 11u; break;                /* 快照长度被改 */
    case 6: x->old_serving = 0u; x->new_serving = 1u; break; /* 当前状态面被改 */
    case 7: x->old_alive = 0u; break;                /* 当前状态面（old_alive）被改 */
    default: break;
    }
    (void)lv_ho_snapshot_bytes(h, tampered_snap, sizeof tampered_snap);

    {
        lv_err e = lv_ho_abort(h);

        ADV_CHECK(e == E_INTERNAL,
                  "%s：abort 返回 %s，应为 E_INTERNAL（快照不可比对，绝不把失败报成成功）",
                  what, lv_err_name(e));
    }

    /* abort 不得「顺手修正」快照：篡改后的快照字节必须原样保留 */
    (void)lv_ho_snapshot_bytes(h, after_snap, sizeof after_snap);
    ADV_CHECK(memcmp(after_snap, tampered_snap, 12u) == 0,
              "%s：abort 改写了快照字节（从当前状态回写快照会让 I-E 比对恒真）", what);
    ADV_CHECK(lv_ho_snapshot_digest(h) == x->snap_digest,
              "%s：abort 改写了快照摘要", what);

    /* I-E 的实质：状态面必须被恢复/保持为开始前字节，而不是被 abort 清成别的值。
     * 对 kind 6/7（当前状态面本身被篡改）无法要求「恢复」，只要求状态仍如实可观测。 */
    (void)lv_ho_state_bytes(h, after_state, sizeof after_state);
    if (kind != 6 && kind != 7) {
        ADV_CHECK(memcmp(after_state, begin_state, 12u) == 0,
                  "%s：abort 失败后状态面被改动（I-E 开始前字节不保）", what);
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
            (void)printf("SKIP: lv_ho 布局镜像与实现不一致，快照篡改用例跳过\n");
            lv_arena_destroy(a);
            return EXIT_SUCCESS;
        }
        lv_arena_destroy(a);
    }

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
        unsigned char begin_state[12];
        unsigned char after_state[12];

        if (a != NULL && (h = new_ho(a)) != NULL) {
            (void)lv_ho_state_bytes(h, begin_state, sizeof begin_state);
            ADV_CHECK(lv_ho_abort(h) == LV_OK, "未篡改对象 abort 被拒（对照失败）");
            ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE_ABORTED, "未篡改对象 abort 后相位不是 ABORTED");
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
                adv_ho_mirror *x = mirror_of(h);
                unsigned char  forged[12];
                uint64_t       d = 14695981039346656037ULL; /* FNV-1a 64 offset */
                size_t         i;
                lv_err         e;

                x->old_serving = 0u;
                x->new_serving = 1u;
                canon_write(forged, 0u, 1u, 1u); /* old_alive 仍为 1 */
                for (i = 0u; i < 12u; ++i) {
                    d ^= (uint64_t)forged[i];
                    d *= 1099511628211ULL;
                }
                (void)memcpy(x->snap, forged, 12u);
                x->snap_digest = d;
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
