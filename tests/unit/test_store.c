/* tests/unit/test_store.c -- B10 存储逻辑层单元测试（规格 §10 / I-S1 / I-S3 / I-S4）
 *
 * 覆盖（src/kernel/store_internal.h 声明的全部函数）：
 *   IO 抽象：lv_store_io 契约 + 内存参考绑定 + 故障注入（read/write/list）
 *   版本库：open / append / archive / 段与提交访问器 / 锚点格式与解析
 *   快照：snapshot_put / snapshot_put_layers / snapshot_get（content_hash 链）
 *   注册表：registry_create / add / find / count / at / load + instance_put / get
 *   缓存：cache_rebuild / build / verify / inspect（规范字节等价 + 差异定位）
 *   三平面：lv_store_plane_name / rollback
 *
 * 判据组织（一条判据一组测试）：
 *   A. I-S1 历史永不改写：旧段字节快照前后一致；可读提交序列是前缀；
 *      全量扫描检出中间篡改（parent/seq/id/crc 任一不符 -> E_INTERNAL）。
 *   B. I-S3 锚点链：归档产生新段 + 首提交锚点格式正确 + 回溯能到达根；
 *      断链/缺锚点/双根/双末端/锚点 id 不符全部判 E_INTERNAL。
 *   C. I-S4 缓存重建等价：重建 = 快照 + 注册表（不读 cache）；规范字节逐字节相等；
 *      不等时 E_INTERNAL + 首个差异偏移；content_hash 链先于比对校验。
 *   D. 三平面边界：缓存只能由前两者重算（实例不在注册表 / 快照被改写 -> 拒绝）。
 *   E. IO 失败：半途失败不谎报成功；撕裂尾部被丢弃并可原地重试；
 *      完整落盘后报错 = 「结果未知」（下一个 open 可见），不隐瞒。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                          #cond);                                            \
        }                                                                    \
    } while (0)

#define CHECK_ERR(expr, want)                                                \
    do {                                                                     \
        lv_err got_ = (expr);                                                \
        g_checks++;                                                          \
        if (got_ != (want)) {                                                \
            g_failures++;                                                    \
            (void)fprintf(stderr, "FAIL %s:%d: %s -> %s, want %s\n",          \
                          __FILE__, __LINE__, #expr, lv_err_name(got_),       \
                          lv_err_name(want));                                \
        }                                                                    \
    } while (0)

#define ARENA_BYTES (16u * 1024u * 1024u)

/* ------------------------------------------------------------------ 工具 */

static lv_store *open_store(lv_arena *a, lv_store_mem_io *m)
{
    lv_store *s = NULL;
    lv_err    e = lv_store_open(a, lv_store_io_mem_face(m), &s);

    CHECK_ERR(e, LV_OK);
    CHECK(s != NULL);
    return s;
}

static lv_store_commit append_str(lv_store *s, const char *txt)
{
    lv_store_commit c;

    (void)memset(&c, 0, sizeof c);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)txt, strlen(txt), &c), LV_OK);
    return c;
}

static void check_payload(lv_store *s, const lv_store_commit *c, const char *want)
{
    uint8_t buf[512];
    size_t  n = 0u;

    CHECK_ERR(lv_store_commit_payload(s, c, buf, sizeof buf, &n), LV_OK);
    CHECK(n == strlen(want));
    if (n == strlen(want)) {
        CHECK(memcmp(buf, want, n) == 0);
    }
}

static void commit_object_name(char *buf, size_t cap, const char *seg, uint32_t seq)
{
    (void)snprintf(buf, cap, "segments/%s/%08u", seg, seq);
}

/* 把一个对象的内容取到调用方缓冲（对象字节级留证） */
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

/* 翻转对象里一个字节（模拟外部改写/磁盘损坏），长度不变 */
static void flip_object_byte(lv_store_mem_io *m, const char *name, size_t off)
{
    uint8_t buf[8192];
    size_t  len = 0u;

    CHECK(object_bytes(m, name, buf, sizeof buf, &len));
    CHECK(off < len);
    if (off < len) {
        buf[off] = (uint8_t)(buf[off] ^ 0x5Au);
        CHECK_ERR(lv_store_io_mem_seed(m, name, buf, len), LV_OK);
    }
}

static size_t first_diff_of(const uint8_t *a, size_t alen, const uint8_t *b,
                            size_t blen)
{
    size_t n = (alen < blen) ? alen : blen;
    size_t i;

    for (i = 0u; i < n; ++i) {
        if (a[i] != b[i]) {
            return i;
        }
    }
    return (alen == blen) ? SIZE_MAX : n;
}

/* 对象集合快照（"旧段字节前后一致"的载体；只用于 segments/ 前缀） */
#define OSET_MAX_OBJECTS 320u
#define OSET_MAX_BYTES   512u

typedef struct {
    lv_store_mem_io *m;
    uint32_t         n;
    bool             overflow;
    char             names[OSET_MAX_OBJECTS][128];
    uint8_t          data[OSET_MAX_OBJECTS][OSET_MAX_BYTES];
    size_t           len[OSET_MAX_OBJECTS];
} object_set;

static lv_err object_set_cb(void *ctx, const char *name, size_t len)
{
    object_set     *o = (object_set *)ctx;
    const uint8_t  *p;
    size_t          got = 0u;

    if (o->n >= OSET_MAX_OBJECTS || len > OSET_MAX_BYTES) {
        o->overflow = true;
        return LV_OK;
    }
    p = lv_store_io_mem_peek(o->m, name, &got);
    if (p == NULL && got != 0u) {
        o->overflow = true;
        return LV_OK;
    }
    (void)memcpy(o->names[o->n], name, strlen(name) + 1u);
    if (got > 0u) {
        (void)memcpy(o->data[o->n], p, got);
    }
    o->len[o->n] = got;
    o->n += 1u;
    return LV_OK;
}

static void object_set_take(lv_store_mem_io *m, object_set *o)
{
    const lv_store_io *f = lv_store_io_mem_face(m);

    (void)memset(o, 0, sizeof *o);
    o->m = m;
    CHECK_ERR(f->list(f->self, "segments/", object_set_cb, o), LV_OK);
    CHECK(!o->overflow);
}

static void check_object_set_unchanged(const object_set *o)
{
    uint32_t i;

    for (i = 0u; i < o->n; ++i) {
        size_t         len = 0u;
        const uint8_t *p = lv_store_io_mem_peek(o->m, o->names[i], &len);

        CHECK(p != NULL);
        CHECK(len == o->len[i]);
        if (p != NULL && len == o->len[i]) {
            CHECK(memcmp(p, o->data[i], len) == 0);
        }
    }
}

static void copy_object(lv_store_mem_io *src, lv_store_mem_io *dst,
                        const char *name)
{
    size_t         len = 0u;
    const uint8_t *p = lv_store_io_mem_peek(src, name, &len);

    CHECK(p != NULL || len == 0u);
    if (p != NULL) {
        CHECK_ERR(lv_store_io_mem_seed(dst, name, p, len), LV_OK);
    }
}

/* ------------------------------------------------------------------ 1. 三平面表 */

static void test_plane_table(void)
{
    /* §10.1 的三行：名字与回滚方式逐平面可查、互不相同 */
    CHECK(strcmp(lv_store_plane_name(LV_PLANE_REPO), "REPO") == 0);
    CHECK(strcmp(lv_store_plane_name(LV_PLANE_JOURNAL), "JOURNAL") == 0);
    CHECK(strcmp(lv_store_plane_name(LV_PLANE_CACHE), "CACHE") == 0);
    CHECK(strcmp(lv_store_plane_rollback(LV_PLANE_REPO), "NEW-COMMIT") == 0);
    CHECK(strcmp(lv_store_plane_rollback(LV_PLANE_JOURNAL), "RECOVER-S9") == 0);
    CHECK(strcmp(lv_store_plane_rollback(LV_PLANE_CACHE), "RECOMPUTE") == 0);
    CHECK(strcmp(lv_store_plane_name(LV_PLANE__COUNT), "INVALID_PLANE") == 0);
    CHECK(strcmp(lv_store_plane_rollback(LV_PLANE__COUNT), "INVALID_ROLLBACK") == 0);
}

/* ------------------------------------------------------------------ 2. IO 契约 */

static void test_io_memory_contract(void)
{
    lv_arena         *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io  *m = lv_store_io_mem_create(a, 1024u * 1024u);
    const lv_store_io *f;
    uint8_t           buf[64];
    size_t            len = 0u;
    const char       *data = "hello-object";

    CHECK(a != NULL);
    CHECK(m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    f = lv_store_io_mem_face(m);
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    CHECK(f->read != NULL && f->write != NULL && f->list != NULL);
    CHECK(f->self == (void *)m);

    /* 缺对象：E_STALE_HANDLE，*out_len = 0（0 不代表空对象） */
    len = 123u;
    CHECK_ERR(f->read(f->self, "nope", buf, sizeof buf, &len), E_STALE_HANDLE);
    CHECK(len == 0u);

    /* 写 -> 查长度 -> 读 */
    CHECK_ERR(f->write(f->self, "a/one", (const uint8_t *)data, strlen(data)),
              LV_OK);
    len = 0u;
    CHECK_ERR(f->read(f->self, "a/one", NULL, 0u, &len), LV_OK);
    CHECK(len == strlen(data));
    len = 0u;
    CHECK_ERR(f->read(f->self, "a/one", buf, sizeof buf, &len), LV_OK);
    CHECK(len == strlen(data));
    CHECK(memcmp(buf, data, len) == 0);

    /* 容量不足：E_ARENA_FULL + 所需长度（绝不截断） */
    len = 0u;
    CHECK_ERR(f->read(f->self, "a/one", buf, 3u, &len), E_ARENA_FULL);
    CHECK(len == strlen(data));

    /* 覆盖写 + 空对象 */
    CHECK_ERR(f->write(f->self, "a/one", (const uint8_t *)"xy", 2u), LV_OK);
    len = 0u;
    CHECK_ERR(f->read(f->self, "a/one", buf, sizeof buf, &len), LV_OK);
    CHECK(len == 2u && buf[0] == 'x' && buf[1] == 'y');
    CHECK_ERR(f->write(f->self, "a/empty", NULL, 0u), LV_OK);
    len = 99u;
    CHECK_ERR(f->read(f->self, "a/empty", NULL, 0u, &len), LV_OK);
    CHECK(len == 0u);

    /* 读故障注入：第 N 次 read 失败，之后恢复（计数可观察） */
    lv_store_io_mem_clear_faults(m);
    lv_store_io_mem_fail_read_at(m, lv_store_io_mem_read_calls(m) + 1u);
    CHECK_ERR(f->read(f->self, "a/one", buf, sizeof buf, &len), E_INTERNAL);
    CHECK_ERR(f->read(f->self, "a/one", buf, sizeof buf, &len), LV_OK);
    lv_store_io_mem_clear_faults(m);

    /* list 故障注入 */
    lv_store_io_mem_fail_list_at(m, lv_store_io_mem_list_calls(m) + 1u);
    CHECK_ERR(f->list(f->self, "a/", object_set_cb, NULL), E_INTERNAL);
    lv_store_io_mem_clear_faults(m);

    /* 写故障注入：半途失败时对象内容 = 请求内容的前缀（可观察） */
    lv_store_io_mem_fail_write_at(m, lv_store_io_mem_write_calls(m) + 1u, 4u);
    CHECK_ERR(f->write(f->self, "a/torn", (const uint8_t *)data, strlen(data)),
              E_INTERNAL);
    len = 0u;
    CHECK_ERR(f->read(f->self, "a/torn", buf, sizeof buf, &len), LV_OK);
    CHECK(len == 4u);
    CHECK(memcmp(buf, data, 4u) == 0);
    lv_store_io_mem_clear_faults(m);

    /* 容量耗尽：显式拒绝（模拟盘满），不静默丢写 */
    {
        lv_store_mem_io *small = lv_store_io_mem_create(a, 8u);
        const lv_store_io *sf = lv_store_io_mem_face(small);

        CHECK(small != NULL);
        if (small != NULL) {
            CHECK_ERR(sf->write(sf->self, "big", (const uint8_t *)data, 20u),
                      E_ARENA_FULL);
            CHECK_ERR(sf->write(sf->self, "ok", (const uint8_t *)data, 4u), LV_OK);
        }
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 3. 打开：新库 / 参数 / 只读 */

static void test_open_validation_and_fresh(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    const lv_store_io *f;
    lv_store        *s = NULL;
    lv_store_io      bad;
    uint32_t         writes;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    f = lv_store_io_mem_face(m);
    CHECK_ERR(lv_store_open(NULL, f, &s), E_INTERNAL);
    CHECK_ERR(lv_store_open(a, NULL, &s), E_INTERNAL);
    CHECK_ERR(lv_store_open(a, f, NULL), E_INTERNAL);

    /* 回调缺失 -> E_INTERNAL（脸面不完整，不假装能持久化） */
    bad = *f;
    bad.read = NULL;
    CHECK_ERR(lv_store_open(a, &bad, &s), E_INTERNAL);
    bad = *f;
    bad.write = NULL;
    CHECK_ERR(lv_store_open(a, &bad, &s), E_INTERNAL);
    bad = *f;
    bad.list = NULL;
    CHECK_ERR(lv_store_open(a, &bad, &s), E_INTERNAL);

    /* 新库：0 段，活跃段名 = repo（§10.9），打开是只读的 */
    writes = lv_store_io_mem_write_calls(m);
    CHECK_ERR(lv_store_open(a, f, &s), LV_OK);
    CHECK(s != NULL);
    if (s != NULL) {
        CHECK(lv_store_segment_count(s) == 0u);
        CHECK(strcmp(lv_store_active_segment(s), "repo") == 0);
        CHECK(lv_store_segment_name(s, 0u) == NULL);
        CHECK(lv_store_segment_name(s, 99u) == NULL);
        CHECK(lv_store_segment_anchor(s, 0u) == NULL);
        lv_store_close(s);
    }
    CHECK(lv_store_io_mem_write_calls(m) == writes);

    /* NULL 容忍：close / 访问器 */
    lv_store_close(NULL);
    CHECK(lv_store_active_segment(NULL) == NULL);
    CHECK(lv_store_segment_count(NULL) == 0u);
    CHECK(lv_store_segment_name(NULL, 0u) == NULL);
    CHECK(lv_store_segment_commits(NULL, 0u) == 0u);
    CHECK(lv_store_segment_user_commits(NULL, 0u) == 0u);
    CHECK(lv_store_segment_anchor(NULL, 0u) == NULL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 4. 追加与读取 */

static void test_append_and_read(void)
{
    lv_arena         *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io  *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store_mem_io  *m2 = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store         *s;
    lv_store         *s2;
    lv_store_commit   c0;
    lv_store_commit   c1;
    lv_store_commit   c2;
    lv_store_commit   tmp;
    const char       *anchor = NULL;
    uint8_t           buf[8];
    size_t            len = 0u;
    lv_store_commit   again;

    CHECK(a != NULL && m != NULL && m2 != NULL);
    if (a == NULL || m == NULL || m2 == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    c0 = append_str(s, "alpha");
    c1 = append_str(s, "bravo");
    c2 = append_str(s, "charlie");

    CHECK(lv_store_segment_count(s) == 1u);
    CHECK(strcmp(lv_store_active_segment(s), "repo") == 0);
    CHECK(strcmp(lv_store_segment_name(s, 0u), "repo") == 0);
    CHECK(lv_store_segment_commits(s, 0u) == 3u);
    CHECK(lv_store_segment_user_commits(s, 0u) == 3u);
    CHECK(c0.id != c1.id && c1.id != c2.id && c0.id != c2.id);
    CHECK(c0.seq == 0u && c1.seq == 1u && c2.seq == 2u);
    CHECK(c0.seg == 0u && c1.seg == 0u && c2.seg == 0u);
    CHECK(strcmp(c0.segment, "repo") == 0);
    CHECK(lv_store_segment_anchor(s, 0u) == NULL); /* 根段没有锚点 */
    CHECK_ERR(lv_store_commit_anchor(s, &c0, &anchor), LV_OK);
    CHECK(anchor == NULL);

    /* 逐提交读回：id / seq / 载荷 / 内容自描述一致 */
    CHECK_ERR(lv_store_segment_commit(s, 0u, 0u, &tmp), LV_OK);
    CHECK(tmp.id == c0.id && tmp.seq == 0u);
    check_payload(s, &tmp, "alpha");
    CHECK_ERR(lv_store_segment_commit(s, 0u, 2u, &tmp), LV_OK);
    CHECK(tmp.id == c2.id);
    check_payload(s, &tmp, "charlie");

    /* 越界 / 坏句柄 */
    CHECK_ERR(lv_store_segment_commit(s, 0u, 3u, &tmp), E_STALE_HANDLE);
    CHECK_ERR(lv_store_segment_commit(s, 1u, 0u, &tmp), E_STALE_HANDLE);
    CHECK_ERR(lv_store_segment_commit(s, 0u, 0u, NULL), E_INTERNAL);
    tmp = c1;
    tmp.segment[0] = 'x';
    CHECK_ERR(lv_store_commit_payload(s, &tmp, buf, sizeof buf, &len),
              E_STALE_HANDLE);
    tmp = c1;
    tmp.id = c1.id ^ 1u;
    CHECK_ERR(lv_store_commit_payload(s, &tmp, buf, sizeof buf, &len),
              E_STALE_HANDLE);

    /* 载荷读取的容量语义 */
    tmp = c2;
    len = 0u;
    CHECK_ERR(lv_store_commit_payload(s, &tmp, NULL, 0u, &len), LV_OK);
    CHECK(len == 7u);
    CHECK_ERR(lv_store_commit_payload(s, &tmp, buf, 3u, &len), E_ARENA_FULL);
    CHECK(len == 7u);

    /* 入参非法不落条目 */
    CHECK_ERR(lv_store_append(s, NULL, 5u, &tmp), E_INTERNAL);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"x", 1u, NULL), E_INTERNAL);
    CHECK(lv_store_segment_commits(s, 0u) == 3u);

    /* 同一内容序列在另一个库上产生同一组 id（内容标识的确定性） */
    s2 = open_store(a, m2);
    if (s2 != NULL) {
        again = append_str(s2, "alpha");
        CHECK(again.id == c0.id);
        again = append_str(s2, "bravo");
        CHECK(again.id == c1.id);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 5. I-S1 前缀语义 */

static void test_history_prefix_and_bytes(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    object_set      *oset;
    lv_store_commit  c[6];
    uint64_t         ids[6];
    uint8_t          old0[512];
    uint8_t          old1[512];
    size_t           len0 = 0u;
    size_t           len1 = 0u;
    char             name[128];
    uint32_t         i;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    oset = (object_set *)lv_arena_alloc(a, sizeof *oset, _Alignof(object_set));
    CHECK(oset != NULL);
    if (oset == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }

    /* 前两个提交：记下 id 与对象字节 */
    c[0] = append_str(s, "c0");
    c[1] = append_str(s, "c1");
    ids[0] = c[0].id;
    ids[1] = c[1].id;
    commit_object_name(name, sizeof name, "repo", 0u);
    CHECK(object_bytes(m, name, old0, sizeof old0, &len0));
    commit_object_name(name, sizeof name, "repo", 1u);
    CHECK(object_bytes(m, name, old1, sizeof old1, &len1));

    /* 继续追加：旧对象字节一个字节都不变（只增不改） */
    c[2] = append_str(s, "c2");
    c[3] = append_str(s, "c3");
    ids[2] = c[2].id;
    ids[3] = c[3].id;
    commit_object_name(name, sizeof name, "repo", 0u);
    {
        uint8_t now[512];
        size_t  n = 0u;

        CHECK(object_bytes(m, name, now, sizeof now, &n));
        CHECK(n == len0);
        CHECK(memcmp(now, old0, len0) == 0);
    }
    commit_object_name(name, sizeof name, "repo", 1u);
    {
        uint8_t now[512];
        size_t  n = 0u;

        CHECK(object_bytes(m, name, now, sizeof now, &n));
        CHECK(n == len1);
        CHECK(memcmp(now, old1, len1) == 0);
    }

    /* 可读提交序列是前缀：0..3 的 id 与追加时返回的 id 逐一相等 */
    for (i = 0u; i < 4u; ++i) {
        lv_store_commit tmp;

        CHECK_ERR(lv_store_segment_commit(s, 0u, i, &tmp), LV_OK);
        CHECK(tmp.id == ids[i]);
    }

    /* 归档 + 后续追加：旧段对象集合逐字节不变，旧段仍可读且序列不变 */
    object_set_take(m, oset);
    CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
    check_object_set_unchanged(oset);
    append_str(s, "d0");
    append_str(s, "d1");
    check_object_set_unchanged(oset);
    CHECK(lv_store_segment_count(s) == 2u);
    CHECK(strcmp(lv_store_segment_name(s, 0u), "repo") == 0);
    CHECK(lv_store_segment_commits(s, 0u) == 4u);
    for (i = 0u; i < 4u; ++i) {
        lv_store_commit tmp;

        CHECK_ERR(lv_store_segment_commit(s, 0u, i, &tmp), LV_OK);
        CHECK(tmp.id == ids[i]);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 6. 全量扫描：篡改检出 */

static lv_store *build_three(lv_arena *a, lv_store_mem_io *m,
                             lv_store_commit *c0, lv_store_commit *c1)
{
    lv_store *s = open_store(a, m);

    if (s == NULL) {
        return NULL;
    }
    *c0 = append_str(s, "A0");
    *c1 = append_str(s, "A1");
    append_str(s, "A2");
    return s;
}

static void test_open_full_scan_tamper(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m;
    lv_store        *s;
    lv_store_commit  c0;
    lv_store_commit  c1;
    lv_store        *reopened;
    char             name[128];

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }

    /* 对照组：未篡改的库能打开 */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = build_three(a, m, &c0, &c1);
    CHECK(s != NULL);
    reopened = open_store(a, m);
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        CHECK(lv_store_segment_commits(reopened, 0u) == 3u);
    }

    /* 中间提交被改写（载荷字节翻转）-> E_INTERNAL（不是静默截断） */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = build_three(a, m, &c0, &c1);
    commit_object_name(name, sizeof name, "repo", 1u);
    flip_object_byte(m, name, 34u); /* payload 区一个字节 */
    CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(m), &reopened), E_INTERNAL);
    CHECK(reopened == NULL);

    /* 中间提交被换成另一个库的合法记录：父链不符 -> E_INTERNAL */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    (void)build_three(a, m, &c0, &c1); /* 库 A：A0/A1/A2 */
    /* 库 B 的提交 1 内容不同（B0/B1/B2），用它覆盖 A 的提交 1 */
    {
        lv_store_mem_io *m3 = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *sb = open_store(a, m3);

        if (sb != NULL) {
            (void)append_str(sb, "B0");
            (void)append_str(sb, "B1");
            (void)append_str(sb, "B2");
            copy_object(m3, m, "segments/repo/00000001"); /* 用 B 的提交 1 覆盖 A 的 */
        }
    }
    CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(m), &reopened), E_INTERNAL);

    /* 提交被换位（记录 seq 与文件名不符）-> E_INTERNAL */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = build_three(a, m, &c0, &c1);
    CHECK(s != NULL);
    {
        uint8_t b1[512];
        uint8_t b2[512];
        size_t  l1 = 0u;
        size_t  l2 = 0u;

        CHECK(object_bytes(m, "segments/repo/00000001", b1, sizeof b1, &l1));
        CHECK(object_bytes(m, "segments/repo/00000002", b2, sizeof b2, &l2));
        CHECK_ERR(lv_store_io_mem_seed(m, "segments/repo/00000002", b1, l1), LV_OK);
        CHECK_ERR(lv_store_io_mem_seed(m, "segments/repo/00000001", b2, l2), LV_OK);
    }
    CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(m), &reopened), E_INTERNAL);

    /* 中间提交被截断成前缀（不是尾部，不得当作撕裂尾部丢弃）-> E_INTERNAL */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = build_three(a, m, &c0, &c1);
    {
        uint8_t b1[512];
        size_t  l1 = 0u;

        CHECK(object_bytes(m, "segments/repo/00000001", b1, sizeof b1, &l1));
        CHECK(l1 > 20u);
        CHECK_ERR(lv_store_io_mem_seed(m, "segments/repo/00000001", b1, 20u),
                  LV_OK);
    }
    CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(m), &reopened), E_INTERNAL);

    /* 尾部提交对象无效 = 撕裂尾部：丢弃后旧序列仍是前缀（§10.7） */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = build_three(a, m, &c0, &c1);
    commit_object_name(name, sizeof name, "repo", 2u);
    flip_object_byte(m, name, 34u);
    reopened = open_store(a, m);
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        lv_store_commit tmp;

        CHECK(lv_store_segment_commits(reopened, 0u) == 2u);
        CHECK_ERR(lv_store_segment_commit(reopened, 0u, 0u, &tmp), LV_OK);
        CHECK(tmp.id == c0.id);
        CHECK_ERR(lv_store_segment_commit(reopened, 0u, 1u, &tmp), LV_OK);
        CHECK(tmp.id == c1.id);
        /* 撕裂序号可原地重写：追加到 seq 2 */
        CHECK_ERR(lv_store_append(reopened, (const uint8_t *)"A2", 2u, &tmp),
                  LV_OK);
        CHECK(tmp.seq == 2u);
    }

    /* 归档段的最后一个提交被改写：锚点 id 与丢尾后的 last_id 不符 -> E_INTERNAL */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    s = open_store(a, m);
    if (s != NULL) {
        (void)append_str(s, "X0");
        (void)append_str(s, "X1");
        CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
        flip_object_byte(m, "segments/repo/00000001", 34u);
    }
    CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(m), &reopened), E_INTERNAL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 7. 归档与锚点 */

static void test_archive_anchor_semantics(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    lv_store_commit  c0;
    lv_store_commit  c1;
    lv_store_commit  tmp;
    const char      *anchor;
    char             seg[LV_STORE_SEG_NAME_CAP];
    char             want[LV_STORE_ANCHOR_MAX + 1u];
    uint64_t         id = 0u;
    uint32_t         writes;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }

    /* 空库归档：没有可继续的历史 -> E_NOT_READY */
    CHECK_ERR(lv_store_archive(s, "s1"), E_NOT_READY);

    c0 = append_str(s, "one");
    c1 = append_str(s, "two");

    /* 归档名非法/重名/保留名的显式拒绝 */
    CHECK_ERR(lv_store_archive(s, NULL), E_INTERNAL);
    CHECK_ERR(lv_store_archive(s, ""), E_INTERNAL);
    CHECK_ERR(lv_store_archive(s, "S1"), E_INTERNAL);
    CHECK_ERR(lv_store_archive(s, "a.b"), E_INTERNAL);
    CHECK_ERR(lv_store_archive(s, "repo"), E_TYPE_MISMATCH);
    CHECK_ERR(lv_store_archive(s, "abcdefghijabcdefghijabcdefghijabc"),
              E_INTERNAL); /* 33 字符 */

    writes = lv_store_io_mem_write_calls(m);
    CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
    CHECK(lv_store_io_mem_write_calls(m) == writes + 1u); /* 一次 write 即提交点 */
    CHECK(lv_store_segment_count(s) == 2u);
    CHECK(strcmp(lv_store_active_segment(s), "s1") == 0);
    CHECK(strcmp(lv_store_segment_name(s, 0u), "repo") == 0);
    CHECK(strcmp(lv_store_segment_name(s, 1u), "s1") == 0);
    CHECK(lv_store_segment_commits(s, 0u) == 2u);
    CHECK(lv_store_segment_commits(s, 1u) == 1u);       /* 锚点提交 */
    CHECK(lv_store_segment_user_commits(s, 1u) == 0u);

    /* 锚点格式逐字：Continues-From: repo#<16 位小写 hex> */
    anchor = lv_store_segment_anchor(s, 1u);
    CHECK(anchor != NULL);
    if (anchor != NULL) {
        (void)snprintf(want, sizeof want, "Continues-From: repo#%016llx",
                       (unsigned long long)c1.id);
        CHECK(strcmp(anchor, want) == 0);
        CHECK_ERR(lv_store_anchor_validate(anchor), LV_OK);
        CHECK_ERR(lv_store_anchor_parse(anchor, seg, &id), LV_OK);
        CHECK(strcmp(seg, "repo") == 0);
        CHECK(id == c1.id);
    }
    CHECK(lv_store_segment_anchor(s, 0u) == NULL);

    /* 只有锚点提交的段没有可归档的新历史 -> E_NOT_READY */
    CHECK_ERR(lv_store_archive(s, "s2"), E_NOT_READY);
    CHECK_ERR(lv_store_archive(s, "s2b"), E_NOT_READY);

    /* 首提交携带锚点；非首提交没有锚点 */
    CHECK_ERR(lv_store_segment_commit(s, 1u, 0u, &tmp), LV_OK);
    anchor = NULL;
    CHECK_ERR(lv_store_commit_anchor(s, &tmp, &anchor), LV_OK);
    CHECK(anchor != NULL);
    {
        size_t empty_len = 123u;

        CHECK_ERR(lv_store_commit_payload(s, &tmp, NULL, 0u, &empty_len), LV_OK);
        CHECK(empty_len == 0u); /* 锚点提交载荷为空 */
    }
    tmp = c1;
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"three", 5u, &tmp), LV_OK);
    CHECK(tmp.seq == 1u);
    CHECK(lv_store_segment_commits(s, 1u) == 2u);
    CHECK(lv_store_segment_user_commits(s, 1u) == 1u);
    anchor = (const char *)"sentinel";
    CHECK_ERR(lv_store_commit_anchor(s, &tmp, &anchor), LV_OK);
    CHECK(anchor == NULL);

    /* 重名归档 -> E_TYPE_MISMATCH（段名是身份，不覆盖已存在的段） */
    CHECK_ERR(lv_store_archive(s, "s1"), E_TYPE_MISMATCH);
    c0 = append_str(s, "more");
    CHECK_ERR(lv_store_archive(s, "s2"), LV_OK);
    CHECK(lv_store_segment_count(s) == 3u);
    anchor = lv_store_segment_anchor(s, 2u);
    CHECK(anchor != NULL);
    if (anchor != NULL) {
        (void)snprintf(want, sizeof want, "Continues-From: s1#%016llx",
                       (unsigned long long)c0.id);
        CHECK(strcmp(anchor, want) == 0);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 8. 旧段字节前后一致 */

static void test_archive_old_bytes_unchanged(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    object_set      *oset;
    uint64_t         ids[5];
    uint32_t         i;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    oset = (object_set *)lv_arena_alloc(a, sizeof *oset, _Alignof(object_set));
    CHECK(oset != NULL);
    if (oset == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    for (i = 0u; i < 5u; ++i) {
        char txt[16];

        (void)snprintf(txt, sizeof txt, "p%u", i);
        ids[i] = append_str(s, txt).id;
    }
    object_set_take(m, oset);

    CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
    /* 归档只新增一个对象：旧段对象（segments/repo/ 下全部对象）字节与数量都不变 */
    check_object_set_unchanged(oset);
    {
        const uint8_t *p = lv_store_io_mem_peek(m, "segments/s1/00000000", NULL);

        CHECK(p != NULL); /* 新段首提交对象确实存在 */
    }

    /* 新段继续追加，旧段字节仍不变，旧段可读序列仍与归档前一致 */
    append_str(s, "q0");
    append_str(s, "q1");
    check_object_set_unchanged(oset);
    for (i = 0u; i < 5u; ++i) {
        lv_store_commit tmp;

        CHECK_ERR(lv_store_segment_commit(s, 0u, i, &tmp), LV_OK);
        CHECK(tmp.id == ids[i]);
    }
    CHECK(lv_store_segment_commits(s, 0u) == 5u); /* 归档后旧段不再增长 */

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 9. 锚点链回溯 */

static void test_chain_walk(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    uint32_t         seg;
    uint32_t         hops = 0u;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    /* 四段链：repo -> s1 -> s2 -> s3 */
    append_str(s, "a0");
    append_str(s, "a1");
    CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
    append_str(s, "b0");
    append_str(s, "b1");
    CHECK_ERR(lv_store_archive(s, "s2"), LV_OK);
    append_str(s, "c0");
    CHECK_ERR(lv_store_archive(s, "s3"), LV_OK);
    append_str(s, "d0");

    CHECK(lv_store_segment_count(s) == 4u);
    CHECK(strcmp(lv_store_active_segment(s), "s3") == 0);
    CHECK_ERR(lv_store_find_segment(s, "s3", &seg), LV_OK);
    CHECK(seg == 3u);
    CHECK_ERR(lv_store_find_segment(s, "repo", &seg), LV_OK);
    CHECK(seg == 0u);
    CHECK_ERR(lv_store_find_segment(s, "nope", &seg), E_STALE_HANDLE);

    /* 从最新段沿锚点回溯到最旧段：每一步的前驱段号恰为 cur-1，
     * 且锚点里的提交标识 == 前驱段最后一个提交的 id。 */
    CHECK_ERR(lv_store_find_segment(s, lv_store_active_segment(s), &seg), LV_OK);
    while (seg > 0u) {
        const char      *anchor = lv_store_segment_anchor(s, seg);
        char             pred[LV_STORE_SEG_NAME_CAP];
        uint64_t         pred_id = 0u;
        uint32_t         pred_seg = 0u;
        lv_store_commit  last;
        uint32_t         last_seq;

        CHECK(anchor != NULL);
        if (anchor == NULL) {
            break;
        }
        CHECK_ERR(lv_store_anchor_parse(anchor, pred, &pred_id), LV_OK);
        CHECK_ERR(lv_store_find_segment(s, pred, &pred_seg), LV_OK);
        CHECK(pred_seg == seg - 1u);
        last_seq = lv_store_segment_commits(s, pred_seg) - 1u;
        CHECK_ERR(lv_store_segment_commit(s, pred_seg, last_seq, &last), LV_OK);
        CHECK(last.id == pred_id);
        hops += 1u;
        seg = pred_seg;
    }
    CHECK(seg == 0u);
    CHECK(hops == 3u);
    CHECK(lv_store_segment_anchor(s, 0u) == NULL); /* 链终于根段 */

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 10. 断链检出 */

static void test_open_chain_errors(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *src;
    lv_store        *base;
    lv_store        *bad;
    lv_store        *ok;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    /* 源库：repo(2 提交) -> s1(锚点) -> s2(锚点) */
    src = lv_store_io_mem_create(a, 1024u * 1024u);
    base = open_store(a, src);
    if (base == NULL) {
        return;
    }
    (void)append_str(base, "r0");
    (void)append_str(base, "r1");
    CHECK_ERR(lv_store_archive(base, "s1"), LV_OK);
    (void)append_str(base, "u0");
    CHECK_ERR(lv_store_archive(base, "s2"), LV_OK);

    /* 对照组：完整复制 -> 打开成功 */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src, dst, "segments/s1/00000000");
        copy_object(src, dst, "segments/s1/00000001");
        copy_object(src, dst, "segments/s2/00000000");
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &ok), LV_OK);
        CHECK(ok != NULL);
    }

    /* (a) 锚点指向的前驱段缺失 -> E_INTERNAL（断链） */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);

        copy_object(src, dst, "segments/s1/00000000"); /* 只留 s1，repo 不在 */
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
        CHECK(bad == NULL);
    }

    /* (b) 非根段首提交被换成根记录（锚点缺失）-> 两个根 -> E_INTERNAL */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src, dst, "segments/s1/00000000");
        copy_object(src, dst, "segments/s1/00000001");
        copy_object(src, dst, "segments/s2/00000000");
        /* 用 repo 的根记录覆盖 s1 的首提交：s1 变成第二个根 */
        {
            size_t         len = 0u;
            uint8_t        root_rec[512];
            const uint8_t *p = lv_store_io_mem_peek(src,
                                                    "segments/repo/00000000",
                                                    &len);

            CHECK(p != NULL && len <= sizeof root_rec);
            (void)memcpy(root_rec, p, len);
            CHECK_ERR(lv_store_io_mem_seed(dst, "segments/s1/00000000",
                                           root_rec, len), LV_OK);
        }
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
    }

    /* (c) 第二个末端（伪造一段也锚到 repo）-> E_INTERNAL */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        size_t         len = 0u;
        uint8_t        a1[512];
        const uint8_t *p;

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src, dst, "segments/s1/00000000");
        copy_object(src, dst, "segments/s1/00000001");
        copy_object(src, dst, "segments/s2/00000000");
        p = lv_store_io_mem_peek(src, "segments/s1/00000000", &len);
        CHECK(p != NULL && len <= sizeof a1);
        (void)memcpy(a1, p, len);
        CHECK_ERR(lv_store_io_mem_seed(dst, "segments/sx/00000000", a1, len),
                  LV_OK); /* sx 也锚到 repo：repo 被引用两次，出现两个末端 */
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
    }

    /* (d) 锚点提交标识与前驱最后提交不符 -> E_INTERNAL */
    {
        lv_store_mem_io *src2 = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *other = open_store(a, src2);

        if (other != NULL) {
            (void)append_str(other, "other0");
            (void)append_str(other, "other1");
            CHECK_ERR(lv_store_archive(other, "s1"), LV_OK);
        }
        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        copy_object(src2, dst, "segments/s1/00000000"); /* 锚点是 src2 的 id */
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
    }

    /* (e) 序号有洞 -> E_INTERNAL（对象名连续才可能是前缀） */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        size_t            len = 0u;
        const uint8_t    *p = lv_store_io_mem_peek(src, "segments/repo/00000001",
                                                   &len);

        copy_object(src, dst, "segments/repo/00000000");
        CHECK(p != NULL && len > 0u);
        /* 把提交 1 放到序号 2 下：1 缺位 -> 洞 */
        CHECK_ERR(lv_store_io_mem_seed(dst, "segments/repo/00000002", p, len),
                  LV_OK);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
    }

    /* (f) 畸形对象名 -> E_INTERNAL（不把不认识的名字当空段） */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);
        uint8_t         junk[8] = {0u};

        CHECK_ERR(lv_store_io_mem_seed(dst, "segments/repo/abc", junk,
                                       sizeof junk), LV_OK);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
        lv_store_mem_io *dst2 = lv_store_io_mem_create(a, 1024u * 1024u);

        CHECK_ERR(lv_store_io_mem_seed(dst2, "segments/Bad/00000000", junk,
                                       sizeof junk), LV_OK);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst2), &bad),
                  E_INTERNAL);
    }

    /* (g) list / read 故障：open 原样上抛，不把 IO 故障当空库 */
    {
        lv_store_mem_io *dst = lv_store_io_mem_create(a, 1024u * 1024u);

        copy_object(src, dst, "segments/repo/00000000");
        copy_object(src, dst, "segments/repo/00000001");
        lv_store_io_mem_fail_list_at(dst, 1u);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
        lv_store_io_mem_clear_faults(dst);
        lv_store_io_mem_fail_read_at(dst, 1u);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &bad), E_INTERNAL);
        lv_store_io_mem_clear_faults(dst);
        CHECK_ERR(lv_store_open(a, lv_store_io_mem_face(dst), &ok), LV_OK);
        CHECK(ok != NULL);
        CHECK(lv_store_segment_commits(ok, 0u) == 2u);
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 11. 撕裂尾部与重试 */

static void test_torn_tail_and_retry(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    lv_store        *reopened;
    lv_store_commit  c0;
    lv_store_commit  c1;
    lv_store_commit  tmp;
    uint32_t         writes;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    c0 = append_str(s, "one");
    c1 = append_str(s, "two");
    (void)c0;
    (void)c1;

    /* 半途失败（只落 12 字节）：append 返回错误，内存视图不推进 */
    writes = lv_store_io_mem_write_calls(m);
    lv_store_io_mem_fail_write_at(m, writes + 1u, 12u);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"three", 5u, &tmp),
              E_INTERNAL);
    CHECK(lv_store_segment_commits(s, 0u) == 2u);
    {
        size_t len = 0u;

        CHECK(lv_store_io_mem_peek(m, "segments/repo/00000002", &len) != NULL);
        CHECK(len == 12u); /* 撕裂尾部确实落盘了（注入有效） */
    }
    lv_store_io_mem_clear_faults(m);

    /* 重新打开：撕裂尾部被丢弃，可读序列仍是原序列的前缀 */
    reopened = open_store(a, m);
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        CHECK(lv_store_segment_commits(reopened, 0u) == 2u);
        /* 同一 seq 可原地重试成功 */
        CHECK_ERR(lv_store_append(reopened, (const uint8_t *)"three", 5u, &tmp),
                  LV_OK);
        CHECK(tmp.seq == 2u);
        CHECK(lv_store_segment_commits(reopened, 0u) == 3u);
    }

    /* 再次打开：3 个提交可读，内容正确 */
    reopened = open_store(a, m);
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        CHECK(lv_store_segment_commits(reopened, 0u) == 3u);
        CHECK_ERR(lv_store_segment_commit(reopened, 0u, 2u, &tmp), LV_OK);
        check_payload(reopened, &tmp, "three");
    }

    /* 「整段已落盘后才报错」：错误码照样上抛（不谎报成功），
     * 但下一个 open 能看到这个提交 —— 这是 IO 契约允许的「结果未知」。 */
    {
        lv_store_mem_io *m2 = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *s2 = open_store(a, m2);

        if (s2 != NULL) {
            (void)append_str(s2, "one");
            (void)append_str(s2, "two");
            writes = lv_store_io_mem_write_calls(m2);
            lv_store_io_mem_fail_write_at(m2, writes + 1u, 1024u);
            CHECK_ERR(lv_store_append(s2, (const uint8_t *)"three", 5u, &tmp),
                      E_INTERNAL);
            CHECK(lv_store_segment_commits(s2, 0u) == 2u); /* 内存视图不推进 */
            lv_store_io_mem_clear_faults(m2);
            reopened = open_store(a, m2);
            CHECK(reopened != NULL);
            if (reopened != NULL) {
                CHECK(lv_store_segment_commits(reopened, 0u) == 3u);
                CHECK_ERR(lv_store_segment_commit(reopened, 0u, 2u, &tmp),
                          LV_OK);
                check_payload(reopened, &tmp, "three");
            }
        }
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 12. 归档写的失败语义 */

static void test_archive_write_failure(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    lv_store        *reopened;
    uint32_t         writes;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    (void)append_str(s, "r0");
    (void)append_str(s, "r1");

    /* 半途失败：archive 返回错误、活跃段不变、旧链完好 */
    writes = lv_store_io_mem_write_calls(m);
    lv_store_io_mem_fail_write_at(m, writes + 1u, 10u);
    CHECK_ERR(lv_store_archive(s, "s1"), E_INTERNAL);
    CHECK(lv_store_segment_count(s) == 1u);
    CHECK(strcmp(lv_store_active_segment(s), "repo") == 0);
    lv_store_io_mem_clear_faults(m);

    /* 重开：无效的新段对象被当作「未完成归档」忽略，链仍只有 repo */
    reopened = open_store(a, m);
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        CHECK(lv_store_segment_count(reopened) == 1u);
        CHECK(strcmp(lv_store_active_segment(reopened), "repo") == 0);
        /* 同名可重试：重试成功后才进入链 */
        CHECK_ERR(lv_store_archive(reopened, "s1"), LV_OK);
        CHECK(lv_store_segment_count(reopened) == 2u);
        CHECK(lv_store_segment_anchor(reopened, 1u) != NULL);
    }

    /* 「整段已落盘后才报错」：错误仍上抛；重开时归档其实已生效 */
    {
        lv_store_mem_io *m2 = lv_store_io_mem_create(a, 1024u * 1024u);
        lv_store        *s2 = open_store(a, m2);

        if (s2 != NULL) {
            (void)append_str(s2, "r0");
            writes = lv_store_io_mem_write_calls(m2);
            lv_store_io_mem_fail_write_at(m2, writes + 1u, 1024u);
            CHECK_ERR(lv_store_archive(s2, "s1"), E_INTERNAL);
            CHECK(lv_store_segment_count(s2) == 1u);
            lv_store_io_mem_clear_faults(m2);
            reopened = open_store(a, m2);
            CHECK(reopened != NULL);
            if (reopened != NULL) {
                CHECK(lv_store_segment_count(reopened) == 2u); /* 归档已落盘 */
            }
        }
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 13. 段数容量 */

static void test_segment_capacity(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    uint32_t         i;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    (void)append_str(s, "root");
    for (i = 1u; i <= 63u; ++i) {
        char nm[16];

        (void)snprintf(nm, sizeof nm, "s%u", i);
        (void)append_str(s, "x");
        CHECK_ERR(lv_store_archive(s, nm), LV_OK);
    }
    CHECK(lv_store_segment_count(s) == 64u); /* 上限 = 64 段 */
    CHECK_ERR(lv_store_archive(s, "s64"), E_ARENA_FULL);

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 14. 锚点格式 */

static void test_anchor_format(void)
{
    static const char *bad[] = {
        NULL,
        "",
        "Continues-From",
        "Continues-From: repo",
        "Continues-From: repo#",
        "Continues-From: repo#0123456789abcde",    /* 15 位 */
        "Continues-From: repo#0123456789abcdef0",  /* 17 位 */
        "Continues-From: repo#0123456789ABCDEF",   /* 大写 hex */
        "Continues-From: Repo#0123456789abcdef",   /* 大写段名 */
        "Continues-From: re.po#0123456789abcdef",  /* 非法段名字符 */
        "continues-from: repo#0123456789abcdef",   /* 前缀大小写 */
        "Continues-From:  repo#0123456789abcdef",  /* 双空格 */
        "Continues-From: repo#0123456789abcdefX",  /* 尾随垃圾 */
        "Continues-From: repo##0123456789abcdef",  /* 双 # */
        "Continues-From: #0123456789abcdef",       /* 缺段名 */
        "Continues-From: repo# 123456789abcdef"    /* # 后空格 */
    };
    char     seg[LV_STORE_SEG_NAME_CAP];
    uint64_t id = 0u;
    uint32_t i;

    CHECK_ERR(lv_store_anchor_validate("Continues-From: repo#0123456789abcdef"),
              LV_OK);
    CHECK_ERR(lv_store_anchor_validate("Continues-From: s1#0000000000000000"),
              LV_OK);
    CHECK_ERR(lv_store_anchor_parse("Continues-From: repo#0123456789abcdef",
                                    seg, &id), LV_OK);
    CHECK(strcmp(seg, "repo") == 0);
    CHECK(id == 0x0123456789abcdefULL);
    CHECK_ERR(lv_store_anchor_parse(NULL, seg, &id), E_INTERNAL);
    CHECK_ERR(lv_store_anchor_parse("Continues-From: repo#0123456789abcdef",
                                    NULL, &id), E_INTERNAL);

    for (i = 0u; i < (uint32_t)(sizeof bad / sizeof bad[0]); ++i) {
        CHECK_ERR(lv_store_anchor_validate(bad[i]), E_INTERNAL);
    }

    /* 解析失败不写输出（失败不产半成品） */
    seg[0] = 'x';
    id = 1u;
    CHECK_ERR(lv_store_anchor_parse("bad", seg, &id), E_INTERNAL);
    CHECK(seg[0] == 'x');
    CHECK(id == 1u);
}

/* ------------------------------------------------------------------ 15. 类型快照平面 */

static void test_snapshot_plane(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_arena        *scratch = lv_arena_create(1024u * 1024u);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    const char      *k1[] = {"fs.read", "fs.write"};
    uint64_t         v1[] = {0x3u, 0x2u};
    const char      *k2[] = {"net.open"};
    uint64_t         v2[] = {0x1u};
    lv_store_snap_layer L1;
    lv_store_snap_layer L2;
    char             hash1[LV_STORE_HASH_CHARS];
    char             hash2[LV_STORE_HASH_CHARS];
    char             hash3[LV_STORE_HASH_CHARS];
    uint8_t          bytes[1024];
    size_t           len = 0u;

    CHECK(a != NULL && scratch != NULL && m != NULL);
    if (a == NULL || scratch == NULL || m == NULL) {
        return;
    }
    L1.name = "base";
    L1.keys = k1;
    L1.masks = v1;
    L1.n_entries = 2u;
    L2.name = "override";
    L2.keys = k2;
    L2.masks = v2;
    L2.n_entries = 1u;

    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, &L1, 1u, hash1), LV_OK);
    CHECK(strlen(hash1) == 16u);
    CHECK(lv_store_anchor_validate("Continues-From: x#0000000000000000") == LV_OK);
    /* 同输入幂等：同一内容地址 */
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, &L1, 1u, hash2), LV_OK);
    CHECK(strcmp(hash1, hash2) == 0);
    /* 内容寻址：把读回的字节原样写回，落到同一地址 */
    (void)lv_arena_reset(scratch);
    len = 0u;
    CHECK_ERR(lv_store_snapshot_get(s, hash1, NULL, 0u, &len), LV_OK);
    CHECK(len > 0u && len <= sizeof bytes);
    CHECK_ERR(lv_store_snapshot_get(s, hash1, bytes, sizeof bytes, &len), LV_OK);
    CHECK_ERR(lv_store_snapshot_put(s, bytes, len, hash3), LV_OK);
    CHECK(strcmp(hash1, hash3) == 0);
    /* 再写同内容幂等 */
    CHECK_ERR(lv_store_snapshot_put(s, bytes, len, NULL), LV_OK);

    /* 缺快照 / 非法地址 */
    CHECK_ERR(lv_store_snapshot_get(s, "0000000000000000", bytes, sizeof bytes,
                                    &len), E_STALE_HANDLE);
    CHECK_ERR(lv_store_snapshot_get(s, "XYZ", bytes, sizeof bytes, &len),
              E_INTERNAL);
    CHECK_ERR(lv_store_snapshot_get(s, NULL, bytes, sizeof bytes, &len),
              E_INTERNAL);
    CHECK_ERR(lv_store_snapshot_get(s, hash1, bytes, sizeof bytes, NULL),
              E_INTERNAL);

    /* 编码期校验（不产生非规范快照） */
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, NULL, 1u, NULL),
              E_INTERNAL);
    {   /* 两层快照：层序 = 优先级，编码后可由重建侧规范化 */
        lv_store_snap_layer two[2];
        char               h4[LV_STORE_HASH_CHARS];

        two[0] = L1;
        two[1] = L2;
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, two, 2u, h4), LV_OK);
        CHECK(strlen(h4) == 16u);
        CHECK(strcmp(h4, hash1) != 0);
    }
    L1.name = NULL;
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, &L1, 1u, hash2),
              E_INTERNAL);
    L1.name = "base";

    /* 空快照（0 层）是合法输入：空约束集是可重算的规范形态 */
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, NULL, 0u, hash2), LV_OK);
    len = 0u;
    CHECK_ERR(lv_store_snapshot_get(s, hash2, NULL, 0u, &len), LV_OK);
    CHECK(len > 0u);

    /* 快照对象被改写：内容哈希链断 -> snapshot_get 拒绝 */
    {
        {
            char     nm[64];
            uint8_t  copy[1024];
            size_t   got = 0u;

            (void)snprintf(nm, sizeof nm, "types-snapshot/%s", hash1);
            CHECK(object_bytes(m, nm, copy, sizeof copy, &got));
            if (got > 5u) {
                copy[5] = (uint8_t)(copy[5] ^ 0xFFu);
                CHECK_ERR(lv_store_io_mem_seed(m, nm, copy, got), LV_OK);
                CHECK_ERR(lv_store_snapshot_get(s, hash1, bytes, sizeof bytes,
                                                &len), E_INTERNAL);
            }
        }
    }

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 16. 实例注册表 */

static void test_instance_registry(void)
{
    lv_arena          *a = lv_arena_create(ARENA_BYTES);
    lv_store_mem_io   *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store          *s;
    lv_store_registry *r;
    lv_store_registry *r2;
    lv_store_registry *loaded;
    lv_store_instance  inst;
    lv_store_instance  got;
    uint32_t           writes;

    CHECK(a != NULL && m != NULL);
    if (a == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    (void)memset(&inst, 0, sizeof inst);
    (void)snprintf(inst.id, sizeof inst.id, "plugin.alpha");
    inst.type_id = 0x1234u;
    inst.type_version = 3u;
    (void)snprintf(inst.snapshot_hash, sizeof inst.snapshot_hash,
                   "0123456789abcdef");

    r = lv_store_registry_create(a, 4u);
    CHECK(r != NULL);
    if (r == NULL) {
        return;
    }
    CHECK_ERR(lv_store_registry_add(r, &inst), LV_OK);
    CHECK(lv_store_registry_count(r) == 1u);
    CHECK_ERR(lv_store_registry_find(r, "plugin.alpha", &got), LV_OK);
    CHECK(got.type_id == 0x1234u && got.type_version == 3u);
    CHECK(lv_store_registry_at(r, 0u) != NULL);
    CHECK(lv_store_registry_at(r, 1u) == NULL);
    CHECK(lv_store_registry_count(NULL) == 0u);
    CHECK(lv_store_registry_at(NULL, 0u) == NULL);

    /* 身份冲突 / 非法字段 / 容量 */
    CHECK_ERR(lv_store_registry_add(r, &inst), E_TYPE_MISMATCH);
    CHECK_ERR(lv_store_registry_add(r, NULL), E_INTERNAL);
    {
        lv_store_instance bad = inst;

        (void)snprintf(bad.id, sizeof bad.id, "plugin/beta");
        CHECK_ERR(lv_store_registry_add(r, &bad), E_INTERNAL);
        bad = inst;
        bad.type_id = 0u;
        (void)snprintf(bad.id, sizeof bad.id, "plugin.beta");
        CHECK_ERR(lv_store_registry_add(r, &bad), E_TYPE_MISMATCH);
        bad = inst;
        (void)snprintf(bad.id, sizeof bad.id, "plugin.beta");
        (void)snprintf(bad.snapshot_hash, sizeof bad.snapshot_hash,
                       "0123456789ABCDEF");
        CHECK_ERR(lv_store_registry_add(r, &bad), E_INTERNAL);
    }
    r2 = lv_store_registry_create(a, 1u);
    CHECK(r2 != NULL);
    if (r2 != NULL) {
        CHECK_ERR(lv_store_registry_add(r2, &inst), LV_OK);
        {
            lv_store_instance second = inst;

            (void)snprintf(second.id, sizeof second.id, "plugin.beta");
            CHECK_ERR(lv_store_registry_add(r2, &second), E_ARENA_FULL);
        }
    }
    CHECK(lv_store_registry_create(NULL, 2u) == NULL);
    CHECK(lv_store_registry_create(a, 0u) == NULL);

    /* instances/ 平面：写读往返 / 覆盖（注册表是运行时状态的下沉） */
    writes = lv_store_io_mem_write_calls(m);
    CHECK_ERR(lv_store_instance_put(s, &inst), LV_OK);
    CHECK(lv_store_io_mem_write_calls(m) == writes + 1u);
    CHECK_ERR(lv_store_instance_get(s, "plugin.alpha", &got), LV_OK);
    CHECK(got.type_id == inst.type_id && got.type_version == inst.type_version);
    CHECK(strcmp(got.snapshot_hash, inst.snapshot_hash) == 0);
    CHECK(strcmp(got.id, "plugin.alpha") == 0);
    CHECK_ERR(lv_store_instance_get(s, "plugin.none", &got), E_STALE_HANDLE);
    {
        lv_store_instance bad = inst;
        uint32_t         w0 = lv_store_io_mem_write_calls(m);

        (void)snprintf(bad.id, sizeof bad.id, "bad/id");
        CHECK_ERR(lv_store_instance_put(s, &bad), E_INTERNAL);
        bad = inst;
        (void)snprintf(bad.id, sizeof bad.id, "plugin.gamma");
        bad.type_id = 0u;
        CHECK_ERR(lv_store_instance_put(s, &bad), E_TYPE_MISMATCH);
        CHECK(lv_store_io_mem_write_calls(m) == w0); /* 非法输入不落对象 */
    }

    /* 从 instances/ 平面重建注册表（按 id 升序，迭代确定） */
    {
        lv_store_instance second = inst;

        (void)snprintf(second.id, sizeof second.id, "plugin.zzz");
        second.type_version = 7u;
        CHECK_ERR(lv_store_instance_put(s, &second), LV_OK);
    }
    loaded = lv_store_registry_create(a, 8u);
    CHECK(loaded != NULL);
    if (loaded != NULL) {
        CHECK_ERR(lv_store_registry_load(s, loaded), LV_OK);
        CHECK(lv_store_registry_count(loaded) == 2u);
        CHECK(strcmp(lv_store_registry_at(loaded, 0u)->id, "plugin.alpha") == 0);
        CHECK(strcmp(lv_store_registry_at(loaded, 1u)->id, "plugin.zzz") == 0);
        CHECK_ERR(lv_store_registry_find(loaded, "plugin.zzz", &got), LV_OK);
        CHECK(got.type_version == 7u);
        /* 重复装入 -> 身份冲突（加载不是覆盖） */
        CHECK_ERR(lv_store_registry_load(s, loaded), E_TYPE_MISMATCH);
    }

    /* 畸形实例对象：读取/加载都显式 E_INTERNAL */
    {
        uint8_t junk[32];

        (void)memset(junk, 0x41, sizeof junk);
        CHECK_ERR(lv_store_io_mem_seed(m, "instances/plugin.bad", junk,
                                       sizeof junk), LV_OK);
        CHECK_ERR(lv_store_instance_get(s, "plugin.bad", &got), E_INTERNAL);
        loaded = lv_store_registry_create(a, 8u);
        CHECK(loaded != NULL);
        if (loaded != NULL) {
            CHECK_ERR(lv_store_registry_load(s, loaded), E_INTERNAL);
        }
    }

    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 17. 缓存重建与校验 */

static uint64_t test_hash_parse(const char *h)
{
    uint64_t v = 0u;
    uint32_t i;

    for (i = 0u; i < 16u; ++i) {
        char c = h[i];
        uint64_t nib = (uint64_t)((c <= '9') ? (int)(c - '0') : (int)(c - 'a' + 10));

        v = (v << 4u) | nib;
    }
    return v;
}

static bool cache_object_bytes(lv_store_mem_io *m, const char *id, uint8_t *buf,
                               size_t cap, size_t *out_len)
{
    char name[128];

    (void)snprintf(name, sizeof name, "cache/%s", id);
    return object_bytes(m, name, buf, cap, out_len);
}

static void seed_cache_object(lv_store_mem_io *m, const char *id,
                              const uint8_t *buf, size_t len)
{
    char name[128];

    (void)snprintf(name, sizeof name, "cache/%s", id);
    CHECK_ERR(lv_store_io_mem_seed(m, name, buf, len), LV_OK);
}

/* 建一个实例：把层序列写成快照，再把内容地址登记进注册表 */
static void add_snapshot_instance(lv_store *s, lv_arena *scratch,
                                  lv_store_registry *reg, const char *id,
                                  uint64_t type_id, uint32_t version,
                                  const lv_store_snap_layer *layers,
                                  uint32_t n_layers,
                                  lv_store_instance *out_inst)
{
    lv_store_instance inst;
    char              hash[LV_STORE_HASH_CHARS];

    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, layers, n_layers, hash),
              LV_OK);
    (void)memset(&inst, 0, sizeof inst);
    (void)snprintf(inst.id, sizeof inst.id, "%s", id);
    inst.type_id = type_id;
    inst.type_version = version;
    (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
    CHECK_ERR(lv_store_registry_add(reg, &inst), LV_OK);
    if (out_inst != NULL) {
        *out_inst = inst;
    }
}

static void test_cache_build_verify(void)
{
    lv_arena           *a = lv_arena_create(ARENA_BYTES);
    lv_arena           *scratch = lv_arena_create(4u * 1024u * 1024u);
    lv_store_mem_io    *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store           *s;
    lv_store_registry  *reg;
    lv_store_registry  *reg_empty;
    lv_store_instance   inst;
    lv_store_cache_diff diff;
    lv_store_cache_meta meta;
    const char         *k1[] = {"fs.read", "fs.write"};
    uint64_t            v1[] = {0x3u, 0x2u};
    const char         *k2[] = {"fs.read"};
    uint64_t            v2[] = {0x1u};
    lv_store_snap_layer layers[2];
    uint8_t             cache[1024];
    uint8_t             rebuilt[1024];
    size_t              cache_len = 0u;
    size_t              rebuilt_len = 0u;
    uint32_t            writes;

    CHECK(a != NULL && scratch != NULL && m != NULL);
    if (a == NULL || scratch == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    layers[0].name = "base";
    layers[0].keys = k1;
    layers[0].masks = v1;
    layers[0].n_entries = 2u;
    layers[1].name = "override";
    layers[1].keys = k2;
    layers[1].masks = v2;
    layers[1].n_entries = 1u;

    reg = lv_store_registry_create(a, 8u);
    CHECK(reg != NULL);
    if (reg == NULL) {
        return;
    }
    add_snapshot_instance(s, scratch, reg, "plugin.alpha", 0x1234u, 3u,
                          layers, 2u, &inst);

    /* 缓存不存在：校验给 E_STALE_HANDLE（不是「通过」） */
    (void)memset(&diff, 0xAA, sizeof diff);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              E_STALE_HANDLE);
    CHECK(diff.first_diff == SIZE_MAX);

    /* 建缓存：一次 write；头部五字段 + created_by 齐全 */
    writes = lv_store_io_mem_write_calls(m);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.alpha"), LV_OK);
    CHECK(lv_store_io_mem_write_calls(m) == writes + 1u);
    CHECK(cache_object_bytes(m, "plugin.alpha", cache, sizeof cache, &cache_len));
    CHECK_ERR(lv_store_cache_inspect(cache, cache_len, &meta), LV_OK);
    CHECK(meta.type_id == 0x1234u);
    CHECK(meta.type_version == 3u);
    CHECK(meta.content_hash == test_hash_parse(inst.snapshot_hash));
    CHECK(strcmp(meta.created_by, "lv-mps.store.B10.v1") == 0);
    CHECK(meta.body_len > 0u);

    /* 校验通过：规范字节等价、无差异 */
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0xAA, sizeof diff);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              LV_OK);
    CHECK(diff.first_diff == SIZE_MAX);
    CHECK(diff.cache_len == cache_len);
    CHECK(diff.rebuilt_len == cache_len);

    /* 重建结果与磁盘缓存逐字节相同（I-S4 的「规范字节等价」） */
    (void)lv_arena_reset(scratch);
    rebuilt_len = 0u;
    CHECK_ERR(lv_store_cache_rebuild(s, scratch, reg, "plugin.alpha", NULL, 0u,
                                     &rebuilt_len), LV_OK);
    CHECK(rebuilt_len == cache_len);
    (void)lv_arena_reset(scratch);
    CHECK(rebuilt_len <= sizeof rebuilt);
    CHECK_ERR(lv_store_cache_rebuild(s, scratch, reg, "plugin.alpha", rebuilt,
                                     sizeof rebuilt, &rebuilt_len), LV_OK);
    CHECK(rebuilt_len == cache_len);
    CHECK(memcmp(rebuilt, cache, cache_len) == 0);
    {
        lv_store_cache_meta meta2;

        CHECK_ERR(lv_store_cache_inspect(rebuilt, rebuilt_len, &meta2), LV_OK);
        CHECK(meta2.body_len == meta.body_len);
    }

    /* 校验是只读的：不写 cache/ 平面 */
    writes = lv_store_io_mem_write_calls(m);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              LV_OK);
    CHECK(lv_store_io_mem_write_calls(m) == writes);

    /* 实例不在注册表：缓存不得被采信（缓存是实例的一部分，§6.8） */
    reg_empty = lv_store_registry_create(a, 4u);
    CHECK(reg_empty != NULL);
    if (reg_empty != NULL) {
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg_empty, "plugin.alpha",
                                        &diff), E_STALE_HANDLE);
        CHECK_ERR(lv_store_cache_build(s, scratch, reg_empty, "plugin.alpha"),
                  E_STALE_HANDLE);
        rebuilt_len = 0u;
        CHECK_ERR(lv_store_cache_rebuild(s, scratch, reg_empty, "plugin.alpha",
                                         NULL, 0u, &rebuilt_len),
                  E_STALE_HANDLE);
    }

    /* 参数校验：非法实例 id / NULL 注册表 */
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "", &diff), E_INTERNAL);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg, NULL), E_INTERNAL);
    CHECK_ERR(lv_store_cache_verify(s, scratch, NULL, "plugin.alpha", &diff),
              E_INTERNAL);
    CHECK_ERR(lv_store_cache_build(NULL, scratch, reg, "plugin.alpha"),
              E_INTERNAL);
    CHECK_ERR(lv_store_cache_rebuild(s, scratch, reg, "plugin.alpha", NULL, 0u,
                                     NULL), E_INTERNAL);

    /* 空快照（0 层）实例：空约束集也能重建/校验（规范形态明确） */
    (void)lv_arena_reset(scratch);
    add_snapshot_instance(s, scratch, reg, "plugin.empty", 0x99u, 1u, NULL, 0u,
                          &inst);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.empty"), LV_OK);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.empty", &diff),
              LV_OK);
    CHECK(cache_object_bytes(m, "plugin.empty", cache, sizeof cache, &cache_len));
    CHECK_ERR(lv_store_cache_inspect(cache, cache_len, &meta), LV_OK);
    CHECK(meta.body_len == 9u); /* "LVCS1" + count(0) */

    /* 缓存对象被截断（写半途）-> 校验判不完整（E_INTERNAL），不静默接受 */
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.empty", &diff),
              LV_OK);
    seed_cache_object(m, "plugin.empty", cache, cache_len - 1u);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.empty", &diff),
              E_INTERNAL);
    CHECK(diff.first_diff == cache_len - 1u);

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 18. 重建不等：差异可定位 */

static void test_cache_mismatch_first_diff(void)
{
    lv_arena           *a = lv_arena_create(ARENA_BYTES);
    lv_arena           *scratch = lv_arena_create(4u * 1024u * 1024u);
    lv_store_mem_io    *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store           *s;
    lv_store_registry  *reg1;
    lv_store_registry  *reg2;
    lv_store_registry  *reg3;
    lv_store_instance   inst;
    lv_store_cache_diff diff;
    const char         *k1[] = {"fs.read", "fs.write"};
    uint64_t            v1[] = {0x3u, 0x2u};
    const char         *k2[] = {"fs.read"};
    uint64_t            v2[] = {0x1u};
    lv_store_snap_layer one[1];
    lv_store_snap_layer two[2];
    uint8_t             c1[1024];
    uint8_t             rebuilt[1024];
    uint8_t             now[1024];
    size_t              c1_len = 0u;
    size_t              now_len = 0u;
    size_t              rebuilt_len = 0u;
    size_t              expect_diff;
    size_t              off;

    CHECK(a != NULL && scratch != NULL && m != NULL);
    if (a == NULL || scratch == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    one[0].name = "base";
    one[0].keys = k1;
    one[0].masks = v1;
    one[0].n_entries = 2u;
    two[0] = one[0];
    two[1].name = "override";
    two[1].keys = k2;
    two[1].masks = v2;
    two[1].n_entries = 1u;

    reg1 = lv_store_registry_create(a, 4u);
    reg2 = lv_store_registry_create(a, 4u);
    reg3 = lv_store_registry_create(a, 4u);
    CHECK(reg1 != NULL && reg2 != NULL && reg3 != NULL);
    if (reg1 == NULL || reg2 == NULL || reg3 == NULL) {
        return;
    }

    /* reg1 指向快照 S1（base）；缓存 C1 */
    add_snapshot_instance(s, scratch, reg1, "plugin.alpha", 0x1234u, 3u, one, 1u,
                          &inst);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg1, "plugin.alpha"), LV_OK);
    CHECK(cache_object_bytes(m, "plugin.alpha", c1, sizeof c1, &c1_len));

    /* reg2 指向快照 S2（base + override），同实例 id/type/version：
     * 用规则路径 build 出一个**自洽**缓存 C2（模拟「崩溃前缓存含未持久化输入」） */
    add_snapshot_instance(s, scratch, reg2, "plugin.alpha", 0x1234u, 3u, two, 2u,
                          NULL);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg2, "plugin.alpha"), LV_OK);
    CHECK(cache_object_bytes(m, "plugin.alpha", now, sizeof now, &now_len));
    CHECK(now_len != c1_len); /* 两份缓存不同：S2 多一层 */

    /* 重建不受 cache/ 影响：用 reg1 重建仍得到 C1 的字节 */
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_rebuild(s, scratch, reg1, "plugin.alpha", rebuilt,
                                     sizeof rebuilt, &rebuilt_len), LV_OK);
    CHECK(rebuilt_len == c1_len);
    CHECK(memcmp(rebuilt, c1, c1_len) == 0);

    /* 校验：磁盘缓存（C2）与重建（C1）不等 -> E_INTERNAL + 首个差异偏移 */
    expect_diff = first_diff_of(now, now_len, c1, c1_len);
    CHECK(expect_diff != SIZE_MAX);
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0, sizeof diff);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
              E_INTERNAL);
    CHECK(diff.first_diff == expect_diff);
    CHECK(diff.cache_len == now_len);
    CHECK(diff.rebuilt_len == c1_len);

    /* 正文摘要被篡改（自洽性检查先拦住）：差异定位在头部摘要字段（偏移 25） */
    {
        uint8_t bad[1024];
        size_t  bad_len = c1_len;

        (void)memcpy(bad, c1, c1_len);
        bad[25] = (uint8_t)(bad[25] ^ 0xFFu);
        seed_cache_object(m, "plugin.alpha", bad, bad_len);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
                  E_INTERNAL);
        CHECK(diff.first_diff == 25u);
    }

    /* 版本绑定字段被改写：差异定位在 type_version（偏移 13） */
    {
        uint8_t bad[1024];
        size_t  bad_len = c1_len;

        (void)memcpy(bad, c1, c1_len);
        bad[13] = (uint8_t)(bad[13] ^ 0x01u);
        seed_cache_object(m, "plugin.alpha", bad, bad_len);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
                  E_INTERNAL);
        CHECK(diff.first_diff == 13u);
    }

    /* 正文被改写：差异精确定位到被改的偏移 */
    {
        uint8_t bad[1024];
        size_t  bad_len = c1_len;

        (void)memcpy(bad, c1, c1_len);
        bad[bad_len - 1u] = (uint8_t)(bad[bad_len - 1u] ^ 0x10u);
        seed_cache_object(m, "plugin.alpha", bad, bad_len);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
                  E_INTERNAL);
        CHECK(diff.first_diff == bad_len - 1u);
    }

    /* 缓存被截断：差异 = 短的那份长度 */
    seed_cache_object(m, "plugin.alpha", c1, c1_len - 1u);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
              E_INTERNAL);
    CHECK(diff.first_diff == c1_len - 1u);

    /* 头部 magic 被改写：差异定位到 0 */
    {
        uint8_t bad[1024];

        (void)memcpy(bad, c1, c1_len);
        bad[0] = (uint8_t)(bad[0] ^ 0xFFu);
        seed_cache_object(m, "plugin.alpha", bad, c1_len);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
                  E_INTERNAL);
        CHECK(diff.first_diff == 0u);
    }

    /* 恢复成 C1 后重新通过（失败路径不污染缓存） */
    seed_cache_object(m, "plugin.alpha", c1, c1_len);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
              LV_OK);

    /* 注册表说版本 4、缓存是版本 3：版本绑定不符 -> E_INTERNAL（差异在 13） */
    {
        lv_store_instance inst3 = inst;

        inst3.type_version = 4u;
        CHECK_ERR(lv_store_registry_add(reg3, &inst3), LV_OK);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg3, "plugin.alpha", &diff),
                  E_INTERNAL);
        CHECK(diff.first_diff == 13u);
    }

    /* 差异偏移的边界：相等时必须报告 SIZE_MAX（区分「无差异」与「第 0 字节差异」） */
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0, sizeof diff);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff),
              LV_OK);
    CHECK(diff.first_diff == SIZE_MAX);
    off = diff.first_diff;
    CHECK(off != 0u);

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 19. 缓存不是事实来源 */

static void test_cache_not_fact_source(void)
{
    lv_arena           *a = lv_arena_create(ARENA_BYTES);
    lv_arena           *scratch = lv_arena_create(4u * 1024u * 1024u);
    lv_store_mem_io    *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store           *s;
    lv_store_registry  *reg;
    lv_store_registry  *reg_bad;
    lv_store_instance   inst;
    lv_store_cache_diff diff;
    lv_store_cache_meta meta;
    const char         *k1[] = {"fs.read"};
    uint64_t            v1[] = {0x2u};
    lv_store_snap_layer one[1];
    uint8_t             cache[1024];
    uint8_t             snap[1024];
    uint8_t             snap_copy[1024];
    size_t              cache_len = 0u;
    size_t              snap_len = 0u;
    char                snap_name[64];

    CHECK(a != NULL && scratch != NULL && m != NULL);
    if (a == NULL || scratch == NULL || m == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    one[0].name = "base";
    one[0].keys = k1;
    one[0].masks = v1;
    one[0].n_entries = 1u;
    reg = lv_store_registry_create(a, 4u);
    CHECK(reg != NULL);
    if (reg == NULL) {
        return;
    }
    add_snapshot_instance(s, scratch, reg, "plugin.alpha", 0x1234u, 3u, one, 1u,
                          &inst);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.alpha"), LV_OK);
    CHECK(cache_object_bytes(m, "plugin.alpha", cache, sizeof cache, &cache_len));

    /* 快照被改写（同名字下换了内容）：content_hash 链断 -> 拒绝。
     * 注意此时磁盘缓存本身仍是「自洽」的（摘要自洽、结构合法）：
     * 一个直接信任 cache 平面缓存文件的实现会接受它 —— 本层必须拒绝。 */
    (void)snprintf(snap_name, sizeof snap_name, "types-snapshot/%s",
                   inst.snapshot_hash);
    CHECK(object_bytes(m, snap_name, snap, sizeof snap, &snap_len));
    (void)memcpy(snap_copy, snap, snap_len);
    snap[5] = (uint8_t)(snap[5] ^ 0xFFu);
    CHECK_ERR(lv_store_io_mem_seed(m, snap_name, snap, snap_len), LV_OK);

    CHECK_ERR(lv_store_cache_inspect(cache, cache_len, &meta), LV_OK); /* 自洽 */
    CHECK_ERR(lv_store_snapshot_get(s, inst.snapshot_hash, snap, sizeof snap,
                                    &snap_len), E_INTERNAL);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              E_INTERNAL);
    /* 恢复快照后可再次校验（拒绝不是永久态） */
    CHECK_ERR(lv_store_io_mem_seed(m, snap_name, snap_copy, snap_len), LV_OK);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              LV_OK);

    /* 实例不在注册表：缓存不得被采信（§6.8「实例不在则删除」的判据侧） */
    {
        lv_store_registry *empty = lv_store_registry_create(a, 2u);

        CHECK(empty != NULL);
        if (empty != NULL) {
            (void)lv_arena_reset(scratch);
            CHECK_ERR(lv_store_cache_verify(s, scratch, empty, "plugin.alpha",
                                            &diff), E_STALE_HANDLE);
        }
    }

    /* 注册表指向不存在的快照（内容地址悬空）：链断 -> E_STALE_HANDLE，
     * 既有缓存不得被当作可用结果。 */
    reg_bad = lv_store_registry_create(a, 2u);
    CHECK(reg_bad != NULL);
    if (reg_bad != NULL) {
        lv_store_instance dangling = inst;

        (void)snprintf(dangling.snapshot_hash, sizeof dangling.snapshot_hash,
                       "0000000000000000");
        CHECK_ERR(lv_store_registry_add(reg_bad, &dangling), LV_OK);
        (void)lv_arena_reset(scratch);
        CHECK_ERR(lv_store_cache_verify(s, scratch, reg_bad, "plugin.alpha",
                                        &diff), E_STALE_HANDLE);
        CHECK_ERR(lv_store_cache_build(s, scratch, reg_bad, "plugin.alpha"),
                  E_STALE_HANDLE);
    }

    /* 读故障：校验原样上抛 IO 错误（不把「读不到」混成「不一致」） */
    (void)lv_arena_reset(scratch);
    lv_store_io_mem_fail_read_at(m, lv_store_io_mem_read_calls(m) + 1u);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              E_INTERNAL);
    lv_store_io_mem_clear_faults(m);
    (void)lv_arena_reset(scratch);
    CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff),
              LV_OK);

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 20. 上限 / 拒绝 */

static void test_limit_rejections(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_arena        *scratch = lv_arena_create(1024u * 1024u);
    lv_store_mem_io *m = lv_store_io_mem_create(a, 1024u * 1024u);
    lv_store        *s;
    lv_store_commit  tmp;
    char             hash[LV_STORE_HASH_CHARS];

    CHECK(a != NULL && m != NULL && scratch != NULL);
    if (a == NULL || m == NULL || scratch == NULL) {
        return;
    }
    s = open_store(a, m);
    if (s == NULL) {
        return;
    }
    /* 载荷上限：显式 E_ARENA_FULL，不静默截断（长度检查先于读取） */
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"x",
                              (size_t)LV_STORE_MAX_PAYLOAD + 1u, &tmp),
              E_ARENA_FULL);
    /* 快照上限同理 */
    CHECK_ERR(lv_store_snapshot_put(s, (const uint8_t *)"x",
                                    (size_t)LV_STORE_MAX_SNAPSHOT + 1u, NULL),
              E_ARENA_FULL);
    CHECK_ERR(lv_store_snapshot_put(s, NULL, 1u, NULL), E_INTERNAL);
    CHECK_ERR(lv_store_snapshot_put(s, (const uint8_t *)"x", 0u, NULL),
              E_INTERNAL);
    CHECK_ERR(lv_store_snapshot_put(NULL, (const uint8_t *)"x", 1u, NULL),
              E_INTERNAL);
    /* 空载荷提交是合法提交（锚点提交就是这么构造的） */
    CHECK_ERR(lv_store_append(s, NULL, 0u, &tmp), LV_OK);
    CHECK(tmp.seq == 0u);
    CHECK_ERR(lv_store_snapshot_get(s, NULL, NULL, 0u, NULL), E_INTERNAL);
    CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, NULL, 0u, hash), LV_OK);
    CHECK(strlen(hash) == 16u);

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    test_plane_table();
    test_io_memory_contract();
    test_open_validation_and_fresh();
    test_append_and_read();
    test_history_prefix_and_bytes();
    test_open_full_scan_tamper();
    test_archive_anchor_semantics();
    test_archive_old_bytes_unchanged();
    test_chain_walk();
    test_open_chain_errors();
    test_torn_tail_and_retry();
    test_archive_write_failure();
    test_segment_capacity();
    test_anchor_format();
    test_snapshot_plane();
    test_instance_registry();
    test_cache_build_verify();
    test_cache_mismatch_first_diff();
    test_cache_not_fact_source();
    test_limit_rejections();

    (void)printf("test_store: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}


