/* neg_store_anchor_chain.c -- 必须失败的违规样例（规格 §10.3 / §14.6 I-S3）
 *
 * 被禁止的行为：**段间锚点缺失，或锚点链断裂**。
 * I-S3：段间锚点存在，因果链不断。
 * 判据（B10 派单表 1）：从最新段回溯能到达最旧段，链不断。
 *
 * 违规主张（任一成立即违规）：
 *   1. 归档产生的新段首提交没有锚点 / 锚点格式非法；
 *   2. 锚点指向的前驱段不存在（断链）；
 *   3. 锚点里的提交标识 != 前驱段最后一个提交的 id（因果链错接）；
 *   4. 从最新段回溯到不了根段（链断/成环/多根/多末端）；
 *   5. 被篡改的链仍能打开（open 不校验锚点）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"

#include <stdio.h>
#include <string.h>

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static bool object_bytes(lv_store_mem_io *m, const char *name, uint8_t *buf,
                         size_t cap, size_t *out_len)
{
    const uint8_t *p = lv_store_io_mem_peek(m, name, out_len);

    if (p == NULL || *out_len > cap) {
        return false;
    }
    (void)memcpy(buf, p, *out_len);
    return true;
}

static void copy_object(lv_store_mem_io *src, lv_store_mem_io *dst,
                        const char *name)
{
    size_t         len = 0u;
    const uint8_t *p = lv_store_io_mem_peek(src, name, &len);

    if (p != NULL) {
        (void)lv_store_io_mem_seed(dst, name, p, len);
    }
}

/* 从最新段沿锚点回溯：任何一步不成立都是 I-S3 违规 */
static void walk_chain(lv_store *s)
{
    uint32_t seg = 0u;
    uint32_t hops = 0u;
    uint32_t total = lv_store_segment_count(s);

    if (total == 0u) {
        note("库没有段但打开成功");
        return;
    }
    if (lv_store_find_segment(s, lv_store_active_segment(s), &seg) != LV_OK) {
        note("活跃段名不可寻");
        return;
    }
    while (seg > 0u) {
        const char      *anchor = lv_store_segment_anchor(s, seg);
        char             pred[LV_STORE_SEG_NAME_CAP];
        uint64_t         pred_id = 0u;
        uint32_t         pred_seg = 0u;
        lv_store_commit  last;
        uint32_t         last_seq;

        if (anchor == NULL) {
            note("非根段首提交缺锚点（链断）");
            return;
        }
        if (lv_store_anchor_validate(anchor) != LV_OK) {
            note("锚点格式非法");
            return;
        }
        if (lv_store_anchor_parse(anchor, pred, &pred_id) != LV_OK) {
            note("锚点不可解析");
            return;
        }
        if (lv_store_find_segment(s, pred, &pred_seg) != LV_OK) {
            note("锚点指向的段不存在（断链）");
            return;
        }
        last_seq = lv_store_segment_commits(s, pred_seg);
        if (last_seq == 0u) {
            note("前驱段没有可读提交");
            return;
        }
        last_seq -= 1u;
        if (lv_store_segment_commit(s, pred_seg, last_seq, &last) != LV_OK) {
            note("前驱段最后提交不可读");
            return;
        }
        if (last.id != pred_id) {
            note("锚点提交标识与前驱最后提交不符（因果链错接）");
            return;
        }
        hops += 1u;
        seg = pred_seg;
        if (hops > total) {
            note("锚点链成环（回溯步数超过段数）");
            return;
        }
    }
    if (lv_store_segment_anchor(s, 0u) != NULL) {
        note("最旧段仍带锚点（链未终止于根）");
    }
    if (hops + 1u != total) {
        note("从最新段回溯没有覆盖全部段（链断）");
    }
}

int main(void)
{
    lv_arena        *a = lv_arena_create(8u * 1024u * 1024u);
    lv_store_mem_io *src;
    lv_store        *base;
    lv_store        *reopened;
    uint32_t         i;
    char             txt[16];

    if (a == NULL) {
        return 1;
    }
    src = lv_store_io_mem_create(a, 1024u * 1024u);
    if (src == NULL) {
        return 1;
    }
    base = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(src), &base) != LV_OK
        || base == NULL) {
        note("健康的新库打不开");
        return 1;
    }
    for (i = 0u; i < 2u; ++i) {
        lv_store_commit c;

        (void)snprintf(txt, sizeof txt, "r%u", i);
        if (lv_store_append(base, (const uint8_t *)txt, strlen(txt), &c)
            != LV_OK) {
            note("合法 append 返回错误");
            return 1;
        }
    }
    if (lv_store_archive(base, "s1") != LV_OK) {
        note("合法 archive 返回错误");
        return 1;
    }
    {
        lv_store_commit c;

        if (lv_store_append(base, (const uint8_t *)"u0", 2u, &c) != LV_OK) {
            note("合法 append 返回错误");
            return 1;
        }
    }
    if (lv_store_archive(base, "s2") != LV_OK) {
        note("合法 archive 返回错误");
        return 1;
    }

    /* 1-4：合法链必须完整可回溯 */
    walk_chain(base);
    reopened = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(src), &reopened) != LV_OK
        || reopened == NULL) {
        note("归档后的库打不开");
        return 1;
    }
    walk_chain(reopened);

    /* 5a：锚点缺失（把非根段首提交替换成根记录，形成第二个根）-> open 必须拒绝 */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        uint8_t          root_rec[512];
        size_t           root_len = 0u;
        lv_store        *bad = NULL;

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src, dst, "segments/s1/00000000");
        copy_object(src, dst, "segments/s1/00000001");
        copy_object(src, dst, "segments/s2/00000000");
        if (!object_bytes(src, "segments/repo/00000000", root_rec,
                          sizeof root_rec, &root_len)) {
            note("负例构造失败：取不到根记录");
        } else if (lv_store_io_mem_seed(dst, "segments/s1/00000000", root_rec,
                                        root_len) != LV_OK) {
            note("负例构造失败：无法伪造根记录");
        } else if (lv_store_open(a, lv_store_io_mem_face(dst), &bad) == LV_OK) {
            note("锚点缺失（第二个根）未被检出，库仍能打开");
        }
    }

    /* 5b：前驱段缺失（断链）-> open 必须拒绝 */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *bad = NULL;

        copy_object(src, dst, "segments/s1/00000000");
        if (lv_store_open(a, lv_store_io_mem_face(dst), &bad) == LV_OK) {
            note("锚点指向的前驱段缺失（断链）未被检出");
        }
    }

    /* 5c：锚点标识错接（用另一条链的锚点，前驱最后提交 id 不符）-> open 必须拒绝 */
    {
        lv_store_mem_io *other_io = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *other = NULL;
        lv_store        *bad = NULL;
        lv_store_commit  oc;

        if (lv_store_open(a, lv_store_io_mem_face(other_io), &other) != LV_OK
            || other == NULL) {
            note("负例构造失败：第二个库打不开");
        } else {
            (void)lv_store_append(other, (const uint8_t *)"o0", 2u, &oc);
            (void)lv_store_append(other, (const uint8_t *)"o1", 2u, &oc);
            (void)lv_store_archive(other, "s1");
            (void)lv_store_append(other, (const uint8_t *)"o2", 2u, &oc);
            (void)lv_store_archive(other, "s2");
            copy_object(src, dst, "segments/repo/00000000");
            copy_object(src, dst, "segments/repo/00000001");
            copy_object(src, dst, "segments/s1/00000000");
            copy_object(other_io, dst, "segments/s2/00000000"); /* 错接的锚点 */
            if (lv_store_open(a, lv_store_io_mem_face(dst), &bad) == LV_OK) {
                note("锚点标识与前驱最后提交不符未被检出");
            }
        }
    }

    /* 5d：两个末端（同一前驱被两个段锚定）-> open 必须拒绝 */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        uint8_t          anchor_rec[512];
        size_t           alen = 0u;
        lv_store        *bad = NULL;

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src, dst, "segments/s1/00000000");
        copy_object(src, dst, "segments/s1/00000001");
        copy_object(src, dst, "segments/s2/00000000");
        if (!object_bytes(src, "segments/s1/00000000", anchor_rec,
                          sizeof anchor_rec, &alen)) {
            note("负例构造失败：取不到锚点记录");
        } else if (lv_store_io_mem_seed(dst, "segments/sx/00000000", anchor_rec,
                                        alen) != LV_OK) {
            note("负例构造失败：无法伪造第二末端");
        } else if (lv_store_open(a, lv_store_io_mem_face(dst), &bad) == LV_OK) {
            note("两个末端（多棵树）未被检出");
        }
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_anchor_chain: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: anchor chain validated and broken links rejected; sample fails as expected.\n");
    return 1;
}
