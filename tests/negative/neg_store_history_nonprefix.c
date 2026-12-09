/* neg_store_history_nonprefix.c -- 必须失败的违规样例（规格 §10.2 / §14.6 I-S1）
 *
 * 被禁止的行为：**历史被改写成非前缀**（旧段的可读提交序列不再是原序列的前缀）。
 * §10.2：回滚 = 新提交，不是检出旧提交；历史永不改写。
 * 判据（B10 派单表）：任何操作后旧段的可读提交序列是原序列的**前缀**。
 *
 * 本负例模拟「历史被外部改成非前缀」的六种最小形态，并要求 open/读取显式拒绝：
 *   1. 中间提交被换成另一条链的合法记录（parent 链断）；
 *   2. 中间提交槽被放进首提交（记录 seq 与文件名不符）；
 *   3. 两个提交互换（seq 与 parent 同时错位）；
 *   4. 中间提交被截断成前缀（不是尾部，不得当作撕裂尾部丢弃）；
 *   5. 归档段最后一个提交被改写（锚点 id 与丢尾后的 last_id 不符）；
 *   6. 首提交保持一致、中间提交被换成合法记录（其后继 parent 断链）。
 * 全部拒绝 -> exit 1；任一被接受 -> exit 0。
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

static void seed_object(lv_store_mem_io *m, const char *name, const uint8_t *buf,
                        size_t len)
{
    if (lv_store_io_mem_seed(m, name, buf, len) != LV_OK) {
        note("负例构造失败：写对象失败");
    }
}

/* 期望：打开必须失败（E_INTERNAL 或任何非 LV_OK） */
static void expect_open_rejected(lv_arena *a, lv_store_mem_io *m,
                                 const char *what)
{
    lv_store *s = NULL;
    lv_err    e = lv_store_open(a, lv_store_io_mem_face(m), &s);

    if (e == LV_OK && s != NULL) {
        note(what);
    }
    if (e != LV_OK && s != NULL) {
        note("open 失败却回填了 store 指针");
    }
}

/* 造一个 3 提交的库 */
static lv_store_mem_io *make_three(lv_arena *a, bool different_middle,
                                   lv_store_mem_io **out_alt)
{
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s = NULL;
    lv_store_commit  c;

    if (m == NULL) {
        return NULL;
    }
    if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
        note("负例构造失败：库打不开");
        return NULL;
    }
    {
        const char *mid = different_middle ? "B1" : "A1";
        const char *tail = different_middle ? "B2" : "A2";

        (void)lv_store_append(s, (const uint8_t *)"A0", 2u, &c);
        (void)lv_store_append(s, (const uint8_t *)mid, 2u, &c);
        (void)lv_store_append(s, (const uint8_t *)tail, 2u, &c);
    }
    if (out_alt != NULL) {
        *out_alt = m;
    }
    return m;
}

/* 由源库复制 3 个提交到新的内存 IO（用于构造各种篡改） */
static lv_store_mem_io *clone_three(lv_arena *a, lv_store_mem_io *src)
{
    lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
    char             name[64];
    uint32_t         i;

    if (dst == NULL) {
        return NULL;
    }
    for (i = 0u; i < 3u; ++i) {
        (void)snprintf(name, sizeof name, "segments/repo/%08u", i);
        copy_object(src, dst, name);
    }
    return dst;
}

int main(void)
{
    lv_arena        *a = lv_arena_create(16u * 1024u * 1024u);
    lv_store_mem_io *src;
    lv_store_mem_io *other;
    lv_store_mem_io *dst;
    lv_store        *s;

    if (a == NULL) {
        return 1;
    }
    src = make_three(a, false, NULL);
    if (src == NULL) {
        return 1;
    }

    /* 对照组：健康库必须能打开（拒绝不是恒失败） */
    s = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(src), &s) != LV_OK || s == NULL) {
        note("健康库被打不开（过拒）");
    } else if (lv_store_segment_commits(s, 0u) != 3u) {
        note("健康库提交数异常");
    }

    /* 1：中间提交被换成另一条链的合法记录（parent 链断） */
    other = make_three(a, true, NULL);
    dst = clone_three(a, src);
    if (other != NULL && dst != NULL) {
        copy_object(other, dst, "segments/repo/00000001");
        expect_open_rejected(a, dst, "中间提交被换成另一条链的合法记录未被检出（parent 链断）");
    }

    /* 2：中间提交槽被放进首提交（记录 seq 与文件名不符） */
    dst = clone_three(a, src);
    if (dst != NULL) {
        uint8_t b0[512];
        size_t  l0 = 0u;

        if (object_bytes(src, "segments/repo/00000000", b0, sizeof b0, &l0)) {
            seed_object(dst, "segments/repo/00000001", b0, l0);
            expect_open_rejected(a, dst, "提交槽与记录 seq 不符未被检出");
        }
    }

    /* 3：两个提交互换（seq 与 parent 同时错位） */
    dst = clone_three(a, src);
    if (dst != NULL) {
        uint8_t b1[512];
        uint8_t b2[512];
        size_t  l1 = 0u;
        size_t  l2 = 0u;

        if (object_bytes(src, "segments/repo/00000001", b1, sizeof b1, &l1)
            && object_bytes(src, "segments/repo/00000002", b2, sizeof b2, &l2)) {
            seed_object(dst, "segments/repo/00000002", b1, l1);
            seed_object(dst, "segments/repo/00000001", b2, l2);
            expect_open_rejected(a, dst, "提交互换（非前缀）未被检出");
        }
    }

    /* 4：中间提交被截断成前缀（不是尾部） */
    dst = clone_three(a, src);
    if (dst != NULL) {
        uint8_t b1[512];
        size_t  l1 = 0u;

        if (object_bytes(src, "segments/repo/00000001", b1, sizeof b1, &l1)) {
            seed_object(dst, "segments/repo/00000001", b1, l1 / 2u);
            expect_open_rejected(a, dst, "中间提交被截断（非尾部撕裂）未被检出");
        }
    }

    /* 5：归档段最后一个提交被改写（锚点 id 与丢尾后 last_id 不符） */
    {
        lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *base = NULL;
        lv_store_commit  c0;
        lv_store_commit  c1;
        uint8_t          rec[512];
        size_t           rlen = 0u;

        if (m == NULL) {
            return 1;
        }
        if (lv_store_open(a, lv_store_io_mem_face(m), &base) != LV_OK
            || base == NULL) {
            note("负例构造失败：库打不开");
            return 1;
        }
        (void)lv_store_append(base, (const uint8_t *)"X0", 2u, &c0);
        (void)lv_store_append(base, (const uint8_t *)"X1", 2u, &c1);
        if (lv_store_archive(base, "s1") != LV_OK) {
            note("负例构造失败：归档失败");
        } else if (object_bytes(m, "segments/repo/00000001", rec, sizeof rec,
                                &rlen)) {
            rec[34] = (uint8_t)(rec[34] ^ 0xFFu); /* 改载荷字节 */
            seed_object(m, "segments/repo/00000001", rec, rlen);
            expect_open_rejected(a, m, "归档段最后一个提交被改写未被检出（锚点 id 失配）");
        }
    }

    /* 6：首提交一致、中间提交被换成合法记录（其后继 parent 断链） */
    other = make_three(a, true, NULL);
    dst = clone_three(a, src);
    if (other != NULL && dst != NULL) {
        copy_object(other, dst, "segments/repo/00000002"); /* B 的提交 2 */
        expect_open_rejected(a, dst, "后继 parent 断链（合法记录被换入）未被检出");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_history_nonprefix: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: non-prefix history shapes all rejected; sample fails as expected.\n");
    return 1;
}
