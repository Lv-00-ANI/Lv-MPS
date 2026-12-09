/* neg_store_archived_rewrite.c -- 必须失败的违规样例（规格 §10.2 / §10.3 / I-S1）
 *
 * 被禁止的行为：**段归档后旧段被改写**（内容、对象数、可读提交序列任一变化）。
 * §10.2：回滚 = 新提交，不是检出旧提交；历史永不改写。
 * 判据（B10 派单表 1）：任何操作后旧段的可读提交序列是原序列的**前缀**。
 *
 * 违规主张（任一成立即违规）：
 *   1. 归档后 segments/<旧段名下>/ 的对象集合（名字/字节/数量）发生变化；
 *   2. 新段继续追加后旧段对象集合变化；
 *   3. 旧段可读提交 id 序列不再是归档前序列的前缀；
 *   4. 重新打开后旧段内容与归档前不一致；
 *   5. 归档的写次数 != 1（多于 1 次 = 归档路径在写旧段或复制旧段）。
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

#define OBJ_MAX 64u
#define OBJ_BYTES 512u

typedef struct {
    lv_store_mem_io *m;
    uint32_t         n;
    char             names[OBJ_MAX][96];
    uint8_t          data[OBJ_MAX][OBJ_BYTES];
    size_t           len[OBJ_MAX];
} seg_set;

static lv_err take_cb(void *ctx, const char *name, size_t len)
{
    seg_set        *s = (seg_set *)ctx;
    const uint8_t  *p;
    size_t          got = 0u;

    if (s->n >= OBJ_MAX || len > OBJ_BYTES) {
        note("负例自身缓冲不足（对象集超出）");
        return E_INTERNAL;
    }
    p = lv_store_io_mem_peek(s->m, name, &got);
    if (p == NULL && got != 0u) {
        note("list 列出了不存在的对象");
        return E_INTERNAL;
    }
    (void)memcpy(s->names[s->n], name, strlen(name) + 1u);
    if (got > 0u) {
        (void)memcpy(s->data[s->n], p, got);
    }
    s->len[s->n] = got;
    s->n += 1u;
    return LV_OK;
}

static void take_set(lv_store_mem_io *m, const char *prefix, seg_set *s)
{
    const lv_store_io *f = lv_store_io_mem_face(m);

    (void)memset(s, 0, sizeof *s);
    s->m = m;
    (void)f->list(f->self, prefix, take_cb, s);
}

static uint32_t count_objects(lv_store_mem_io *m, const char *prefix)
{
    seg_set s;

    take_set(m, prefix, &s);
    return s.n;
}

/* 旧段对象集合必须逐字节不变（数量、名字、内容三项） */
static void check_set_unchanged(const seg_set *before, lv_store_mem_io *m,
                                const char *prefix)
{
    uint32_t i;
    uint32_t now = count_objects(m, prefix);

    if (now != before->n) {
        note("旧段对象数量变化（归档后旧段被增加/删除对象）");
    }
    for (i = 0u; i < before->n; ++i) {
        size_t         len = 0u;
        const uint8_t *p = lv_store_io_mem_peek(m, before->names[i], &len);

        if (p == NULL) {
            note("旧段对象消失（归档后旧段被改写）");
            continue;
        }
        if (len != before->len[i]) {
            note("旧段对象长度变化（归档后旧段被改写）");
            continue;
        }
        if (len > 0u && memcmp(p, before->data[i], len) != 0) {
            note("旧段对象字节变化（归档后旧段被改写）");
        }
    }
}

int main(void)
{
    lv_arena        *a = lv_arena_create(8u * 1024u * 1024u);
    lv_store_mem_io *m;
    lv_store        *s;
    lv_store        *reopened;
    lv_store_commit  c[4];
    uint64_t         ids[4];
    seg_set          before;
    char             txt[16];
    uint32_t         i;
    uint32_t         writes;

    if (a == NULL) {
        return 1;
    }
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    if (m == NULL) {
        return 1;
    }
    s = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
        note("健康的新库打不开");
        return 1;
    }
    for (i = 0u; i < 4u; ++i) {
        (void)snprintf(txt, sizeof txt, "p%u", i);
        if (lv_store_append(s, (const uint8_t *)txt, strlen(txt), &c[i]) != LV_OK) {
            note("合法 append 返回错误");
            return 1;
        }
        ids[i] = c[i].id;
    }
    take_set(m, "segments/repo/", &before);

    /* 归档：只允许一次 write（写新段首提交），不得碰旧段 */
    writes = lv_store_io_mem_write_calls(m);
    if (lv_store_archive(s, "s1") != LV_OK) {
        note("合法 archive 返回错误");
        return 1;
    }
    if (lv_store_io_mem_write_calls(m) != writes + 1u) {
        note("归档写次数 != 1（归档路径可能改写了旧段/复制了旧段）");
    }
    check_set_unchanged(&before, m, "segments/repo/");

    /* 新段继续追加：旧段仍必须逐字节不变 */
    writes = lv_store_io_mem_write_calls(m);
    if (lv_store_append(s, (const uint8_t *)"q0", 2u, &c[0]) != LV_OK
        || lv_store_append(s, (const uint8_t *)"q1", 2u, &c[0]) != LV_OK) {
        note("新段追加返回错误");
    }
    if (lv_store_io_mem_write_calls(m) > writes + 2u) {
        note("追加写次数多于提交数（存在对旧段的额外写）");
    }
    check_set_unchanged(&before, m, "segments/repo/");

    /* 可读提交序列是前缀：旧段 4 个提交的 id 与归档前逐一相等 */
    if (lv_store_segment_commits(s, 0u) != 4u) {
        note("旧段可读提交数变化（历史被截断或增长）");
    }
    for (i = 0u; i < 4u; ++i) {
        lv_store_commit tmp;

        if (lv_store_segment_commit(s, 0u, i, &tmp) != LV_OK) {
            note("旧段提交不可读（归档后旧段被破坏）");
            continue;
        }
        if (tmp.id != ids[i]) {
            note("旧段可读提交序列不是原序列的前缀（提交标识变化）");
        }
    }

    /* 重新打开：旧段内容与归档前一致，仍可按名字找到 */
    reopened = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(m), &reopened) != LV_OK
        || reopened == NULL) {
        note("归档后的库打不开");
        return 1;
    }
    check_set_unchanged(&before, m, "segments/repo/");
    {
        uint32_t seg = 0u;

        if (lv_store_find_segment(reopened, "repo", &seg) != LV_OK) {
            note("重新打开后旧段名不可寻（段被移动/删除）");
        } else if (lv_store_segment_commits(reopened, seg) != 4u) {
            note("重新打开后旧段提交数变化");
        } else {
            for (i = 0u; i < 4u; ++i) {
                lv_store_commit tmp;

                if (lv_store_segment_commit(reopened, seg, i, &tmp) != LV_OK
                    || tmp.id != ids[i]) {
                    note("重新打开后旧段可读序列与原序列不符");
                }
            }
        }
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_archived_rewrite: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: archived segment bytes/sequence unchanged; sample fails as expected.\n");
    return 1;
}
