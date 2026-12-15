/* tests/unit/test_store_fs.c -- B11 任务 A：lv_store_io 的真实文件系统绑定单元测试
 *
 * 判据来源：spec §9.3（原子文件替换「要么旧要么新」）/ §10.7（不完整条目丢弃）/
 *           I-S1（历史永不改写）在真实磁盘上的前提；派单表：
 * read 契约 / write 原子替换 / list 前缀枚举 / POSIX renameat。
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）。
 *
 * 覆盖（src/kernel/store_fs.c 的公开面，声明见该文件头部；测试以 extern 引用）：
 *   lv_store_io_fs_open / _face / _root / 三个统计 + 故障注入（stage 1/2/3/4）+
 *   lv_store_io_fs_tmp_files。
 *
 * 分组：
 *   A. 打开与路径安全：root 校验、对象名映射的非法形态显式拒绝。
 *   B. read 契约：缺对象 / 只查长度 / 容量不足（*out_len 给所需）/ 空对象 / 故障。
 *   C. write 原子性：覆盖替换、失败三阶段（写前 / 提交前 / 提交后报错）+ 崩溃残留。
 *   D. list 契约：前缀过滤、长度、回调中止码、.lvtmp 永不枚举、外部条目跳过。
 *   E. 名字编码：实例 id 的 Windows 非法字符 / 保留名 / 大写 -> 转义后仍可往返。
 *   F. 与存储逻辑层的集成：append / archive / I-S1 旧段字节 / 重开 / 锚点链 /
 *      快照 / 实例注册表 / 缓存重建校验 全部跑在真实文件系统上。
 *   G. IO 失败注入下的逻辑层行为：append / archive / cache_build 半途失败不谎报，
 * open读失败上抛；损坏尾部不能借追加改写。
 * 测试使用 /tmp 下独占目录，仅清理本进程创建的内容。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"
#include "kernel/sync.h"

#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>

/* ------------------------------------------------------------------ 被测公开面
 * 声明见 src/kernel/store_fs.c 头部（本包写区没有新头；与 handover 内部诊断面
 * 同法以 extern 引用，不是 ABI 面）。
 */
typedef struct lv_store_fs_io lv_store_fs_io;

extern lv_err lv_store_io_fs_open(lv_arena *a, const char *root,
                                  lv_store_fs_io **out);
extern const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f);
extern const char *lv_store_io_fs_root(const lv_store_fs_io *f);
extern uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f);
extern uint32_t lv_store_io_fs_read_calls(const lv_store_fs_io *f);
extern uint32_t lv_store_io_fs_list_calls(const lv_store_fs_io *f);
extern void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call,
                                         uint32_t stage);
extern void lv_store_io_fs_fail_read_at(lv_store_fs_io *f, uint32_t call);
extern void lv_store_io_fs_fail_list_at(lv_store_fs_io *f, uint32_t call);
extern void lv_store_io_fs_clear_faults(lv_store_fs_io *f);
extern uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f);

/* ------------------------------------------------------------------ 记账 */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK(cond)                                                             \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                       \
    } while (0)

#define CHECK_ERR(expr, want)                                                   \
    do {                                                                        \
        lv_err got_ = (expr);                                                   \
        ++g_checks;                                                             \
        if (got_ != (want)) {                                                   \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: %s -> %s, want %s\n", __FILE__,  \
                          __LINE__, #expr, lv_err_name(got_),                   \
                          lv_err_name(want));                                   \
        }                                                                       \
    } while (0)

#define CHECK_U32(actual, expected)                                             \
    do {                                                                        \
        uint32_t a_ = (uint32_t)(actual);                                       \
        uint32_t x_ = (uint32_t)(expected);                                     \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: %s = %u, want %u\n", __FILE__,   \
                          __LINE__, #actual, (unsigned)a_, (unsigned)x_);       \
        }                                                                       \
    } while (0)

#define CHECK_SIZE(actual, expected)                                            \
    do {                                                                        \
        size_t a_ = (size_t)(actual);                                           \
        size_t x_ = (size_t)(expected);                                         \
        ++g_checks;                                                             \
        if (a_ != x_) {                                                         \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: %s = %zu, want %zu\n", __FILE__, \
                          __LINE__, #actual, a_, x_);                           \
        }                                                                       \
    } while (0)

#define CHECK_STR(actual, expected)                                             \
    do {                                                                        \
        const char *a_ = (actual);                                              \
        const char *x_ = (expected);                                            \
        ++g_checks;                                                             \
        if (a_ == NULL || x_ == NULL || strcmp(a_, x_) != 0) {                  \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: %s = \"%s\", want \"%s\"\n",     \
                          __FILE__, __LINE__, #actual,                          \
                          (a_ == NULL) ? "(null)" : a_,                         \
                          (x_ == NULL) ? "(null)" : x_);                        \
        }                                                                       \
    } while (0)

#define CHECK_MEM(actual, expected, len)                                        \
    do {                                                                        \
        size_t n_ = (size_t)(len);                                              \
        ++g_checks;                                                             \
        if (memcmp((actual), (expected), n_) != 0) {                            \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL %s:%d: bytes differ (%zu)\n", __FILE__, \
                          __LINE__, n_);                                        \
        }                                                                       \
    } while (0)

/* ------------------------------------------------------------------ 临时目录 */

#define BASE_DIR  "/tmp"
#define ARENA_BYTES (16u * 1024u * 1024u)

static char g_base[512]; /* /tmp/fsio_<pid> */

static bool fs_mkdir_one(const char *path)
{
    if (mkdir(path,0700) == 0) {
        return true;
    }
    return errno == EEXIST;
}

static bool fs_path_join(char *out, size_t cap, const char *a, const char *b)
{
    int n = snprintf(out, cap, "%s/%s", a, b);

    return n > 0 && (size_t)n < cap;
}

static bool fs_file_exists(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0;
}

static bool fs_read_file(const char *path, uint8_t *buf, size_t cap, size_t *out_len)
{
    FILE   *fp = fopen(path, "rb");
    size_t  got;

    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (fp == NULL) {
        return false;
    }
    got = fread(buf, 1u, cap, fp);
    if (!feof(fp)) {
        (void)fclose(fp);
        return false;
    }
    (void)fclose(fp);
    if (out_len != NULL) {
        *out_len = got;
    }
    return true;
}

static bool fs_write_file_direct(const char *path, const uint8_t *buf, size_t len)
{
    FILE *fp = fopen(path, "wb");

    if (fp == NULL) {
        return false;
    }
    if (len > 0u && fwrite(buf, 1u, len, fp) != len) {
        (void)fclose(fp);
        return false;
    }
    return fclose(fp) == 0;
}

static void fs_remove_tree(const char *path)
{
    DIR           *d = opendir(path);
    struct dirent *ent;

    if (d == NULL) {
        (void)remove(path);
        return;
    }
    while ((ent = readdir(d)) != NULL) {
        char        child[1024];
        struct stat st;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        if (!fs_path_join(child, sizeof child, path, ent->d_name)) {
            continue;
        }
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            fs_remove_tree(child);
        } else {
            (void)remove(child);
        }
    }
    (void)closedir(d);
    (void)rmdir(path);
}

/* 每个用例一个干净 root；返回 false = 目录建不出来。 */
static bool fs_mk_root(char *root, size_t cap, const char *name)
{
    if (!fs_path_join(root, cap, g_base, name)) {
        return false;
    }
    fs_remove_tree(root);
    return fs_mkdir_one(root);
}

static bool open_io(lv_arena *a, const char *root, lv_store_fs_io **out)
{
    lv_err e = lv_store_io_fs_open(a, root, out);

    CHECK_ERR(e, LV_OK);
    CHECK(*out != NULL);
    if (*out != NULL) {
        CHECK(lv_store_io_fs_face(*out) != NULL);
    }
    return e == LV_OK && *out != NULL;
}

/* list 回调收集器 */
#define LIST_MAX 32u
typedef struct {
    char     names[LIST_MAX][160];
    size_t   lens[LIST_MAX];
    uint32_t n;
    uint32_t abort_at; /* >0：收集到第 abort_at 项时返回 E_INTERNAL */
} list_rec;

static lv_err list_cb(void *ctx, const char *name, size_t len)
{
    list_rec *r = (list_rec *)ctx;

    if (r->abort_at != 0u && r->n + 1u >= r->abort_at) {
        return E_INTERNAL; /* 回调中止：list 必须原样返回该码 */
    }
    if (r->n < LIST_MAX) {
        (void)snprintf(r->names[r->n], sizeof r->names[r->n], "%s", name);
        r->lens[r->n] = len;
        r->n += 1u;
    }
    return LV_OK;
}

static bool list_has(const list_rec *r, const char *name, size_t *len_out)
{
    uint32_t i;

    for (i = 0u; i < r->n; ++i) {
        if (strcmp(r->names[i], name) == 0) {
            if (len_out != NULL) {
                *len_out = r->lens[i];
            }
            return true;
        }
    }
    return false;
}

/* ================================================================
 * A. 打开与路径安全
 * ================================================================ */

static void test_open_and_path_safety(void)
{
    lv_arena        *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io  *f = NULL;
    char             root[512];
    char             file_root[512];
    static const char *const bad_names[] = {
        "", "/abs/path", "a/", "a//b", "a/./b", "a/../b", "..", "."
    };
    uint32_t         i;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "open"));
    CHECK_ERR(lv_store_io_fs_open(NULL, root, &f), E_INTERNAL);
    CHECK_ERR(lv_store_io_fs_open(a, NULL, &f), E_INTERNAL);
    CHECK_ERR(lv_store_io_fs_open(a, "", &f), E_INTERNAL);
    CHECK_ERR(lv_store_io_fs_open(a, root, NULL), E_INTERNAL);
    CHECK_ERR(lv_store_io_fs_open(a, "/tmp/no-such-root-b11", &f), E_STALE_HANDLE);

    /* root 是普通文件（不是目录）-> E_STALE_HANDLE */
    CHECK(fs_path_join(file_root, sizeof file_root, root, "file"));
    CHECK(fs_write_file_direct(file_root, (const uint8_t *)"x", 1u));
    CHECK_ERR(lv_store_io_fs_open(a, file_root, &f), E_STALE_HANDLE);

    CHECK(open_io(a, root, &f));
    if (f == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK(lv_store_io_fs_root(f) != NULL);
    if (lv_store_io_fs_root(f) != NULL) {
        CHECK(strstr(lv_store_io_fs_root(f), "fsio_") != NULL);
    }
    /* 非法的对象名必须在触盘之前被显式拒绝 */
    for (i = 0u; i < (uint32_t)(sizeof bad_names / sizeof bad_names[0]); ++i) {
        CHECK_ERR(lv_store_io_fs_face(f)->write(f, bad_names[i],
                                                (const uint8_t *)"x", 1u),
                  E_INTERNAL);
    }
    {
        char long_comp[600];
        char name[640];

        (void)memset(long_comp, 'a', sizeof long_comp);
        long_comp[sizeof long_comp - 1u] = '\0';
        (void)snprintf(name, sizeof name, "segments/%s", long_comp);
        CHECK_ERR(lv_store_io_fs_face(f)->write(f, name, (const uint8_t *)"x", 1u),
                  E_INTERNAL);
        (void)memset(name, 'a', sizeof name);
        name[sizeof name - 1u] = '\0';
        CHECK_ERR(lv_store_io_fs_face(f)->write(f, name, (const uint8_t *)"x", 1u),
                  E_INTERNAL);
    }
    /* 读不存在的对象 */
    {
        uint8_t buf[8];
        size_t  n = 99u;

        CHECK_ERR(lv_store_io_fs_face(f)->read(f, "instances/nobody", buf,
                                               sizeof buf, &n),
                  E_STALE_HANDLE);
        CHECK_SIZE(n, 0u);
    }
    lv_arena_destroy(a);
}

/* ================================================================
 * B. read 契约
 * ================================================================ */

static void test_read_contract(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    static const uint8_t data[] = "hello world";
    uint8_t         buf[64];
    size_t          n = 0u;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "read"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    CHECK(io != NULL);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_ERR(io->write(f, "obj/alpha", data, sizeof data - 1u), LV_OK);

    /* 只查长度：buf == NULL / cap == 0 都合法 */
    n = 0u;
    CHECK_ERR(io->read(f, "obj/alpha", NULL, 0u, &n), LV_OK);
    CHECK_SIZE(n, sizeof data - 1u);
    n = 0u;
    CHECK_ERR(io->read(f, "obj/alpha", buf, 0u, &n), LV_OK);
    CHECK_SIZE(n, sizeof data - 1u);

    /* 容量不足：不写 buf，*out_len 给所需长度 */
    (void)memset(buf, 0xEE, sizeof buf);
    n = 0u;
    CHECK_ERR(io->read(f, "obj/alpha", buf, 5u, &n), E_ARENA_FULL);
    CHECK_SIZE(n, sizeof data - 1u);
    CHECK(buf[0] == 0xEEu);

    /* 恰好容量 / 更大容量 */
    n = 0u;
    CHECK_ERR(io->read(f, "obj/alpha", buf, sizeof data - 1u, &n), LV_OK);
    CHECK_SIZE(n, sizeof data - 1u);
    CHECK_MEM(buf, data, sizeof data - 1u);
    n = 0u;
    CHECK_ERR(io->read(f, "obj/alpha", buf, sizeof buf, &n), LV_OK);
    CHECK_MEM(buf, data, sizeof data - 1u);

    /* 空对象（len == 0）：存在但长度为 0，不是「不存在」 */
    CHECK_ERR(io->write(f, "obj/empty", NULL, 0u), LV_OK);
    n = 99u;
    CHECK_ERR(io->read(f, "obj/empty", NULL, 0u, &n), LV_OK);
    CHECK_SIZE(n, 0u);
    n = 99u;
    CHECK_ERR(io->read(f, "obj/empty", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, 0u);

    /* 读故障注入：错误上抛，*out_len 不可依赖 */
    {
        uint32_t calls = lv_store_io_fs_read_calls(f);

        lv_store_io_fs_fail_read_at(f, calls + 1u);
        CHECK_ERR(io->read(f, "obj/alpha", buf, sizeof buf, &n), E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
    }
    CHECK_ERR(io->read(f, NULL, buf, sizeof buf, &n), E_INTERNAL);
    CHECK_ERR(io->read(f, "obj/alpha", buf, sizeof buf, NULL), E_INTERNAL);

    lv_arena_destroy(a);
}

/* ================================================================
 * C. write 原子性
 * ================================================================ */

static void test_write_atomic_replace(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    const uint8_t   v1[] = "version-one";
    const uint8_t   v2[] = "version-two-longer";
    uint8_t         buf[64];
    size_t          n = 0u;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "atomic"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_ERR(io->write(f, "instances/plugin.alpha", v1, sizeof v1 - 1u), LV_OK);
    n = 0u;
    CHECK_ERR(io->read(f, "instances/plugin.alpha", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, sizeof v1 - 1u);
    CHECK_MEM(buf, v1, sizeof v1 - 1u);
    /* 字节确实落在磁盘上的那个路径（不是内存里的第二份副本） */
    {
        char    disk[768];
        uint8_t dbuf[64];
        size_t  dn = 0u;

        CHECK(fs_path_join(disk, sizeof disk, root, "instances/plugin.alpha"));
        CHECK(fs_read_file(disk, dbuf, sizeof dbuf, &dn));
        CHECK_SIZE(dn, sizeof v1 - 1u);
        CHECK_MEM(dbuf, v1, sizeof v1 - 1u);
    }

 /* renameat publishes mutable records atomically. */
    CHECK_ERR(io->write(f, "instances/plugin.alpha", v2, sizeof v2 - 1u), LV_OK);
    n = 0u;
    CHECK_ERR(io->read(f, "instances/plugin.alpha", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, sizeof v2 - 1u);
    CHECK_MEM(buf, v2, sizeof v2 - 1u);
    CHECK_U32(lv_store_io_fs_tmp_files(f), 0u); /* 成功路径不留临时文件 */

    /* 写空对象也是合法替换 */
    CHECK_ERR(io->write(f, "instances/plugin.alpha", NULL, 0u), LV_OK);
    n = 99u;
    CHECK_ERR(io->read(f, "instances/plugin.alpha", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, 0u);

    lv_arena_destroy(a);
}

static void test_write_failure_atomicity(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    const uint8_t   oldv[] = "OLD-OLD-OLD";
    const uint8_t   newv[] = "NEW-NEW-NEW-NEW";
    uint8_t         buf[64];
    size_t          n = 0u;
    uint32_t        stage;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "atomic-fail"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }

    /* stage 1（写临时文件之前）与 stage 2（临时文件写完、提交之前）：
     * 目标对象保持旧值，且不留下可被采信的半成品。 */
    for (stage = 1u; stage <= 2u; ++stage) {
        uint32_t calls;

        CHECK_ERR(io->write(f, "instances/target", oldv, sizeof oldv - 1u), LV_OK);
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, stage);
        CHECK_ERR(io->write(f, "instances/target", newv, sizeof newv - 1u),
                  E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        n = 0u;
        CHECK_ERR(io->read(f, "instances/target", buf, sizeof buf, &n), LV_OK);
        CHECK_SIZE(n, sizeof oldv - 1u);
        CHECK_MEM(buf, oldv, sizeof oldv - 1u);
        CHECK_U32(lv_store_io_fs_tmp_files(f), 0u);
    }

    /* 新对象在 stage 1/2 失败后必须「不存在」，而不是变成空对象 */
    {
        uint32_t calls;

        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, 2u);
        CHECK_ERR(io->write(f, "instances/fresh", newv, sizeof newv - 1u),
                  E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        n = 99u;
        CHECK_ERR(io->read(f, "instances/fresh", buf, sizeof buf, &n),
                  E_STALE_HANDLE);
        CHECK_SIZE(n, 0u);
    }

    /* stage 3：提交完成之后才报错 —— 「结果未知」：返回错误但对象已是新内容。
     * IO 契约允许这一形态；调用方拿到的唯一确定信息是错误码。 */
    {
        uint32_t calls;

        CHECK_ERR(io->write(f, "instances/target", oldv, sizeof oldv - 1u), LV_OK);
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, 3u);
        CHECK_ERR(io->write(f, "instances/target", newv, sizeof newv - 1u),
                  E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        n = 0u;
        CHECK_ERR(io->read(f, "instances/target", buf, sizeof buf, &n), LV_OK);
        CHECK_SIZE(n, sizeof newv - 1u);
        CHECK_MEM(buf, newv, sizeof newv - 1u);
    }

    /* stage 4：模拟「临时文件已写、未提交」时崩溃 —— 目标保持旧值，
     * 临时残渣留在 同目录 .lvtmp.*（不是对象，永不进 list）。 */
    {
        uint32_t calls;

        CHECK_ERR(io->write(f, "instances/target", oldv, sizeof oldv - 1u), LV_OK);
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, 4u);
        CHECK_ERR(io->write(f, "instances/target", newv, sizeof newv - 1u),
                  E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        n = 0u;
        CHECK_ERR(io->read(f, "instances/target", buf, sizeof buf, &n), LV_OK);
        CHECK_SIZE(n, sizeof oldv - 1u);
        CHECK_MEM(buf, oldv, sizeof oldv - 1u);
        CHECK_U32(lv_store_io_fs_tmp_files(f), 1u);

        /* 残渣不得进入对象空间：list 结果里没有 .lvtmp / tmp 文件 */
        {
            list_rec rec;

            (void)memset(&rec, 0, sizeof rec);
            CHECK_ERR(io->list(f, NULL, list_cb, &rec), LV_OK);
            {
                uint32_t i;

                for (i = 0u; i < rec.n; ++i) {
                    CHECK(strstr(rec.names[i], ".lvtmp") == NULL);
                    CHECK(strstr(rec.names[i], ".tmp") == NULL);
                }
            }
        }
        /* 下一次正常写仍然成功（新的临时文件；残渣不参与提交） */
        CHECK_ERR(io->write(f, "instances/target", newv, sizeof newv - 1u), LV_OK);
        n = 0u;
        CHECK_ERR(io->read(f, "instances/target", buf, sizeof buf, &n), LV_OK);
        CHECK_SIZE(n, sizeof newv - 1u);
    }

    lv_arena_destroy(a);
}

/* ================================================================
 * D. list 契约
 * ================================================================ */

static void test_list_contract(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    char            foreign[768];
    const lv_store_io *io;
    list_rec        rec;
    uint32_t        i;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "list"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_ERR(io->write(f, "segments/repo/00000000", (const uint8_t *)"a", 1u), LV_OK);
    CHECK_ERR(io->write(f, "segments/repo/00000001", (const uint8_t *)"bb", 2u), LV_OK);
    CHECK_ERR(io->write(f, "segments/s1/00000000", (const uint8_t *)"ccc", 3u), LV_OK);
    CHECK_ERR(io->write(f, "instances/plugin.alpha", (const uint8_t *)"dddd", 4u), LV_OK);
    CHECK_ERR(io->write(f, "cache/plugin.alpha", (const uint8_t *)"eeeee", 5u), LV_OK);
    CHECK_ERR(io->write(f, "types-snapshot/0123456789abcdef",
                        (const uint8_t *)"ffffff", 6u),
              LV_OK);

    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, NULL, list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, 6u);
    {
        static const char *const all[] = {
            "segments/repo/00000000", "segments/repo/00000001",
            "segments/s1/00000000", "instances/plugin.alpha",
            "cache/plugin.alpha", "types-snapshot/0123456789abcdef"
        };

        for (i = 0u; i < (uint32_t)(sizeof all / sizeof all[0]); ++i) {
            CHECK(list_has(&rec, all[i], NULL));
        }
    }
    /* 每个对象的长度必须等于写入长度 */
    {
        size_t len = 0u;

        CHECK(list_has(&rec, "segments/repo/00000000", &len));
        CHECK_SIZE(len, 1u);
        CHECK(list_has(&rec, "segments/repo/00000001", &len));
        CHECK_SIZE(len, 2u);
        CHECK(list_has(&rec, "segments/s1/00000000", &len));
        CHECK_SIZE(len, 3u);
        CHECK(list_has(&rec, "instances/plugin.alpha", &len));
        CHECK_SIZE(len, 4u);
        CHECK(list_has(&rec, "cache/plugin.alpha", &len));
        CHECK_SIZE(len, 5u);
    }

    /* 前缀过滤：只返回以 prefix 开头的对象 */
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, "segments/", list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, 3u);
    for (i = 0u; i < rec.n; ++i) {
        CHECK(strncmp(rec.names[i], "segments/", 9u) == 0);
    }
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, "segments/repo/", list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, 2u);
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, "instances/", list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, 1u);
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, "no-such-prefix", list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, 0u);

    /* 回调返回值即 list 的返回值（枚举必须中止） */
    (void)memset(&rec, 0, sizeof rec);
    rec.abort_at = 2u;
    CHECK_ERR(io->list(f, NULL, list_cb, &rec), E_INTERNAL);
    CHECK_ERR(io->list(f, NULL, NULL, &rec), E_INTERNAL);

    /* 外部条目：可解码的安全字面量会被当作对象（篡改可见），不可解码的被跳过。
     * 这里放一个不可解码的名字（大写开头，不属于本绑定的名字映射）。 */
    {
        char inst_dir[768];

        CHECK(fs_path_join(inst_dir, sizeof inst_dir, root, "instances"));
        CHECK(fs_mkdir_one(inst_dir));
        CHECK(fs_path_join(foreign, sizeof foreign, inst_dir, "Uppercase"));
        CHECK(fs_write_file_direct(foreign, (const uint8_t *)"zz", 2u));
        (void)memset(&rec, 0, sizeof rec);
        CHECK_ERR(io->list(f, "instances/", list_cb, &rec), LV_OK);
        CHECK_U32(rec.n, 1u); /* 只有 plugin.alpha；Uppercase 不是对象 */
        CHECK(list_has(&rec, "instances/plugin.alpha", NULL));
    }

    /* list 故障注入 */
    {
        uint32_t calls = lv_store_io_fs_list_calls(f);

        lv_store_io_fs_fail_list_at(f, calls + 1u);
        CHECK_ERR(io->list(f, NULL, list_cb, &rec), E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
    }

    lv_arena_destroy(a);
}

/* ================================================================
 * E. 名字编码（Windows 非法字符 / 保留名 / 大写的往返）
 * ================================================================ */

static void test_name_encoding_roundtrip(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    static const char *const names[] = {
        "instances/plugin.alpha",
        "instances/Plugin:X",   /* 大写 + Windows 非法字符 ':' */
        "instances/A b",        /* 空格 */
        "instances/CON",        /* Windows 保留设备名（大写；首字符非小写已转义） */
        "instances/con",        /* Windows 保留设备名（全小写：只能靠保留名规则转义） */
        "cache/nul",            /* 同上：NUL 设备名 */
        "instances/x%y",        /* 转义前缀字符本身 */
        "cache/plugin.alpha"
    };
    uint8_t         buf[32];
    size_t          n = 0u;
    uint32_t        i;
    list_rec        rec;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "names"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    for (i = 0u; i < (uint32_t)(sizeof names / sizeof names[0]); ++i) {
        size_t len = strlen(names[i]);

        CHECK_ERR(io->write(f, names[i], (const uint8_t *)names[i], len), LV_OK);
        n = 0u;
        CHECK_ERR(io->read(f, names[i], buf, sizeof buf, &n), LV_OK);
        CHECK_SIZE(n, len);
        CHECK_MEM(buf, names[i], len);
    }
    /* list 必须逐字还原原始对象名（编码可逆） */
    (void)memset(&rec, 0, sizeof rec);
    CHECK_ERR(io->list(f, NULL, list_cb, &rec), LV_OK);
    CHECK_U32(rec.n, (uint32_t)(sizeof names / sizeof names[0]));
    for (i = 0u; i < (uint32_t)(sizeof names / sizeof names[0]); ++i) {
        CHECK(list_has(&rec, names[i], NULL));
    }
    /* 绑定层不做「静默改名」：同一逻辑名的字节级内容必须一致 */
    n = 0u;
    CHECK_ERR(io->read(f, "instances/Plugin:X", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, strlen("instances/Plugin:X"));

    lv_arena_destroy(a);
}


/* ================================================================
 * C2. 并发读的原子性：覆盖写期间读者只能看到「旧对象或新对象」
 *
 * §9.3 原子文件替换的**可观察面**：读者要么读到完整的旧内容，要么读到完整的
 * 新内容；绝不可能读到「半个文件 / 截断到 0 的中间态」。这是 tmp+rename
 * 实现与「截断后原地写」实现的可区分判据（后者会漏出中间态）。
 * 对象长度保持恒定（旧/新同长），避免读者把「stat 与 open 之间的替换」
 * 误判成撕裂。
 * ================================================================ */

#define RACE_LEN 8192u
#define RACE_WRITES 300u

static uint8_t g_race_a[RACE_LEN];
static uint8_t g_race_b[RACE_LEN];

typedef struct {
    lv_store_fs_io    *f;
    const lv_store_io *io;
    lv_atomic_u32     *stop;
    lv_atomic_u32     *bad;
    lv_atomic_u32     *reads;
    lv_atomic_u32     *stale;
    lv_atomic_u32     *bad_io;
    lv_atomic_u32     *bad_len;
    lv_atomic_u32     *bad_mixed;
    const uint8_t     *want_a;
    const uint8_t     *want_b;
} race_arg;

static void *race_reader(void *v)
{
    race_arg *a = (race_arg *)v;
    uint8_t   buf[RACE_LEN];
    uint32_t  i;

    for (i = 0u; i < 5000000u; ++i) {
        size_t n = 0u;
        lv_err e;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        e = a->io->read(a->f, "instances/race", buf, sizeof buf, &n);
        if (e == E_STALE_HANDLE) {
 /* A missing object is a failure even during replacement. */
            (void)lv_a32_add(a->stale, 1u);
            continue;
        }
        if (e == E_INTERNAL) {
 /* POSIX replacement must not fail a concurrent open. */
            (void)lv_a32_add(a->bad_io, 1u);
            continue;
        }
        if (e != LV_OK || n != (size_t)RACE_LEN) {
            (void)lv_a32_add(a->bad_len, 1u);
            continue;
        }
        if (memcmp(buf, a->want_a, RACE_LEN) != 0
            && memcmp(buf, a->want_b, RACE_LEN) != 0) {
            (void)lv_a32_add(a->bad_mixed, 1u); /* 读到混合/撕裂内容 */
            continue;
        }
        (void)lv_a32_add(a->reads, 1u);
    }
    return NULL;
}

static void test_atomic_replace_under_concurrent_reads(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    pthread_t       th[2];
    race_arg        ra[2];
    lv_atomic_u32   stop;
    lv_atomic_u32   bad;
    lv_atomic_u32   reads;
    lv_atomic_u32   stale;
    lv_atomic_u32   bad_io;
    lv_atomic_u32   bad_len;
    lv_atomic_u32   bad_mixed;
    uint32_t        made = 0u;
    uint32_t        i;
    lv_err          e;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    (void)memset(g_race_a, 'A', sizeof g_race_a);
    (void)memset(g_race_b, 'B', sizeof g_race_b);
    CHECK(fs_mk_root(root, sizeof root, "race"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    e = io->write(f, "instances/race", g_race_a, RACE_LEN);
    CHECK_ERR(e, LV_OK);
    if (e != LV_OK) {
        lv_arena_destroy(a);
        return;
    }
    lv_a32_init(&stop, 0u);
    lv_a32_init(&bad, 0u);
    lv_a32_init(&reads, 0u);
    lv_a32_init(&stale, 0u);
    lv_a32_init(&bad_io, 0u);
    lv_a32_init(&bad_len, 0u);
    lv_a32_init(&bad_mixed, 0u);
    for (i = 0u; i < 2u; ++i) {
        ra[i].f = f;
        ra[i].io = io;
        ra[i].stop = &stop;
        ra[i].bad = &bad;
        ra[i].reads = &reads;
        ra[i].stale = &stale;
        ra[i].bad_io = &bad_io;
        ra[i].bad_len = &bad_len;
        ra[i].bad_mixed = &bad_mixed;
        ra[i].want_a = g_race_a;
        ra[i].want_b = g_race_b;
        if (pthread_create(&th[i], NULL, race_reader, &ra[i]) == 0) {
            made += 1u;
        }
    }
    CHECK_U32(made, 2u);
    for (i = 0u; i < RACE_WRITES; ++i) {
        const uint8_t *src = ((i % 2u) == 0u) ? g_race_b : g_race_a;

        e = io->write(f, "instances/race", src, RACE_LEN);
        if (e != LV_OK) {
            CHECK_ERR(e, LV_OK);
            break;
        }
    }
    lv_a32_store(&stop, 1u);
    for (i = 0u; i < made; ++i) {
      (void)pthread_join(th[i], NULL);
    }
    /* 读者只允许读到完整的旧/新内容：撕裂计数必须为 0；读者不能一次都没跑 */
    CHECK(lv_a32_load(&reads) > 0u);
    CHECK_U32(lv_a32_load(&bad), 0u);
    CHECK_U32(lv_a32_load(&stale), 0u);
    CHECK_U32(lv_a32_load(&bad_io), 0u);
    CHECK_U32(lv_a32_load(&bad_len), 0u);
    CHECK_U32(lv_a32_load(&bad_mixed), 0u);
    (void)fprintf(stderr, "race: reads=%u transient_open_fail=%u\n",
                  (unsigned)lv_a32_load(&reads),
                  (unsigned)(lv_a32_load(&stale) + lv_a32_load(&bad_io)));
    lv_arena_destroy(a);
}


/* ================================================================
 * C3. 原子替换对「已打开的读者句柄」的语义
 *
 * 先用 POSIX open 直接打开目标（模拟一个在替换之前就已打开的读者），
 * 再经绑定覆盖写。原子替换的语义要求：**该句柄继续读到完整的旧对象**，
 * 而新的 open 读到完整的新对象 —— 这也区分「替换文件对象」与「就地截断重写」：
 * 后者会让旧句柄读到新内容/半文件。测试对绑定是黑盒的（只通过公开 IO 面写），
 * 只是读者句柄由测试自己持有。
 * ================================================================ */

static void test_replace_preserves_open_handles(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    char            disk[768];
    const lv_store_io *io;
    uint8_t         oldv[64];
    uint8_t         newv[64];
    uint8_t         buf[64];
    size_t          n = 0u;
    int h;

    CHECK(a != NULL);
    if (a == NULL) {
        return;
    }
    (void)memset(oldv, 'O', sizeof oldv);
    (void)memset(newv, 'N', sizeof newv);
    CHECK(fs_mk_root(root, sizeof root, "pin"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return;
    }
    CHECK_ERR(io->write(f, "instances/pin", oldv, sizeof oldv), LV_OK);
    CHECK(fs_path_join(disk, sizeof disk, root, "instances/pin"));
    h = open(disk, O_RDONLY);
    CHECK(h >= 0);
    if (h < 0) {
      lv_arena_destroy(a);
      return;
    }
    /* 覆盖写（新对象内容不同） */
    CHECK_ERR(io->write(f, "instances/pin", newv, sizeof newv), LV_OK);
    /* 已打开的句柄仍指向旧文件对象：完整旧内容 */
    {
      struct stat sz;
      CHECK(fstat(h, &sz) == 0 && sz.st_size == 64);
      CHECK(read(h, buf, sizeof buf) == 64);
      CHECK_MEM(buf, oldv, sizeof oldv);
    }
    (void)close(h);
    /* 新的 open 看到完整新内容 */
    n = 0u;
    CHECK_ERR(io->read(f, "instances/pin", buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, sizeof newv);
    CHECK_MEM(buf, newv, sizeof newv);
    lv_arena_destroy(a);
}

/* ================================================================
 * F. 与存储逻辑层的集成（真实文件系统上的 I-S1 / I-S3 / I-S4）
 * ================================================================ */

static lv_store *open_store_on(lv_arena *a, lv_store_fs_io *f)
{
    lv_store *s = NULL;
    lv_err    e = lv_store_open(a, lv_store_io_fs_face(f), &s);

    CHECK_ERR(e, LV_OK);
    CHECK(s != NULL);
    return s;
}

static void check_commit_payload(lv_store *s, const lv_store_commit *c,
                                 const char *want)
{
    uint8_t buf[128];
    size_t  n = 0u;

    CHECK_ERR(lv_store_commit_payload(s, c, buf, sizeof buf, &n), LV_OK);
    CHECK_SIZE(n, strlen(want));
    if (n == strlen(want)) {
        CHECK_MEM(buf, want, n);
    }
}

static void test_store_roundtrip(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_arena       *a2 = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    lv_store       *s = NULL;
    lv_store       *s2 = NULL;
    lv_store_commit c0;
    lv_store_commit c1;
    lv_store_commit c2;
    lv_store_commit c3;
    lv_store_commit c4;
    uint8_t         seg_before[256];
    uint8_t         seg_after[256];
    size_t          seg_len = 0u;
    char            bytes_name[128];
    uint32_t        i;

    CHECK(a != NULL && a2 != NULL);
    if (a == NULL || a2 == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "store"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    s = open_store_on(a, f);
    if (s == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    CHECK_STR(lv_store_active_segment(s), "repo");
    CHECK_U32(lv_store_segment_count(s), 0u);

    CHECK_ERR(lv_store_append(s, (const uint8_t *)"alpha", 5u, &c0), LV_OK);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"beta", 4u, &c1), LV_OK);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"gamma", 5u, &c2), LV_OK);
    CHECK_U32(lv_store_segment_commits(s, 0u), 3u);
    check_commit_payload(s, &c1, "beta");

    /* 归档：写新段首提交（锚点）一次 write；旧段一个字节都不碰 */
    CHECK_ERR(lv_store_archive(s, "s1"), LV_OK);
    CHECK_STR(lv_store_active_segment(s), "s1");
    CHECK_U32(lv_store_segment_count(s), 2u);
    CHECK_STR(lv_store_segment_name(s, 0u), "repo");
    CHECK_STR(lv_store_segment_name(s, 1u), "s1");
    CHECK(lv_store_segment_anchor(s, 1u) != NULL);
    CHECK(strncmp(lv_store_segment_anchor(s, 1u), "Continues-From: repo#", 21u)
          == 0);
    CHECK_U32(lv_store_segment_user_commits(s, 1u), 0u);

    CHECK_ERR(lv_store_append(s, (const uint8_t *)"delta", 5u, &c3), LV_OK);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"epsilon", 7u, &c4), LV_OK);
    CHECK_U32(lv_store_segment_commits(s, 1u), 3u); /* 锚点 + 2 用户提交 */
    CHECK_U32(lv_store_segment_user_commits(s, 1u), 2u);

    /* I-S1 的真实磁盘面：归档后旧段的每个对象字节不变 */
    for (i = 0u; i < 3u; ++i) {
        (void)snprintf(bytes_name, sizeof bytes_name,
                       "segments/repo/%08u", (unsigned)i);
        CHECK_ERR(io->read(f, bytes_name, seg_before, sizeof seg_before, &seg_len),
                  LV_OK);
        CHECK(seg_len > 0u);
    }
    (void)snprintf(bytes_name, sizeof bytes_name, "segments/repo/%08u", 0u);
    CHECK_ERR(io->read(f, bytes_name, seg_before, sizeof seg_before, &seg_len),
              LV_OK);
    {
        size_t before_len = seg_len;

        CHECK_ERR(lv_store_append(s, (const uint8_t *)"zeta", 4u, &c4), LV_OK);
        CHECK_ERR(io->read(f, bytes_name, seg_after, sizeof seg_after, &seg_len),
                  LV_OK);
        CHECK_SIZE(seg_len, before_len);
        CHECK_MEM(seg_after, seg_before, before_len);
    }

    /* 快照平面 / 实例注册表 / 缓存平面都落在真实目录里 */
    {
        lv_arena          *scratch = lv_arena_create(4u * 1024u * 1024u);
        const char        *keys[] = {"fs.read", "fs.write"};
        uint64_t           masks[] = {0x1u, 0x2u};
        lv_store_snap_layer layer;
        char               hash[LV_STORE_HASH_CHARS];
        lv_store_instance  inst;
        lv_store_registry *reg;
        lv_store_cache_diff diff;

        CHECK(scratch != NULL);
        if (scratch != NULL) {
            layer.name = "base";
            layer.keys = keys;
            layer.masks = masks;
            layer.n_entries = 2u;
            CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, &layer, 1u, hash),
                      LV_OK);
            CHECK_SIZE(strlen(hash), 16u);
            (void)memset(&inst, 0, sizeof inst);
            (void)snprintf(inst.id, sizeof inst.id, "plugin.alpha");
            inst.type_id = 0x11u;
            inst.type_version = 1u;
            (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
            CHECK_ERR(lv_store_instance_put(s, &inst), LV_OK);
            reg = lv_store_registry_create(a2, 4u);
            CHECK(reg != NULL);
            if (reg != NULL) {
                CHECK_ERR(lv_store_registry_load(s, reg), LV_OK);
                CHECK_U32(lv_store_registry_count(reg), 1u);
                (void)lv_arena_reset(scratch);
                CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.alpha"),
                          LV_OK);
                (void)lv_arena_reset(scratch);
                (void)memset(&diff, 0, sizeof diff);
                CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.alpha",
                                                &diff),
                          LV_OK);
                CHECK_SIZE(diff.first_diff, (size_t)SIZE_MAX);
                CHECK_SIZE(diff.cache_len, diff.rebuilt_len);
            }
            lv_arena_destroy(scratch);
        }
    }

    /* 重开（新 arena / 同一 IO 面）：历史可读、id 序列一致 */
    s2 = open_store_on(a2, f);
    if (s2 != NULL) {
        lv_store_commit t;

        CHECK_U32(lv_store_segment_count(s2), 2u);
        CHECK_U32(lv_store_segment_commits(s2, 0u), 3u);
        CHECK_U32(lv_store_segment_user_commits(s2, 1u), 3u);
        CHECK_ERR(lv_store_segment_commit(s2, 0u, 0u, &t), LV_OK);
        CHECK(t.id == c0.id);
        CHECK_ERR(lv_store_segment_commit(s2, 0u, 1u, &t), LV_OK);
        CHECK(t.id == c1.id);
        CHECK_ERR(lv_store_segment_commit(s2, 1u, 1u, &t), LV_OK);
        CHECK(t.id == c3.id);
        check_commit_payload(s2, &t, "delta");
    }
    lv_store_close(s);
    lv_store_close(s2);

    /* 撕裂尾部：直接写一个无效的「最后对象」，重开必须把它当未完成提交丢弃 */
    {
        lv_store *s3;
        uint32_t  maxseq = 3u; /* s1: 0=anchor, 1..3=delta/epsilon/zeta */

        (void)snprintf(bytes_name, sizeof bytes_name, "segments/s1/%08u",
                       (unsigned)maxseq);
        /* Legitimate publication cannot replace a historical object. */
        CHECK_ERR(io->write(f, bytes_name, (const uint8_t *)"torn", 4u),
                  E_INTERNAL);
        s3 = open_store_on(a2, f);
        if (s3 != NULL) {
          CHECK_U32(lv_store_segment_commits(s3, 1u), 4u);
          CHECK_ERR(lv_store_append(s3, (const uint8_t *)"eta", 3u, &c4),
                    LV_OK);
          CHECK_U32(lv_store_segment_user_commits(s3, 1u), 4u);
          CHECK_U32(lv_store_segment_commits(s3, 1u), 5u);
          lv_store_close(s3);
          /* Simulate media damage OUTSIDE the immutable publication interface.
           */
          char damaged[768];
          CHECK(fs_path_join(damaged, sizeof damaged, root,
                             "segments/s1/00000004"));
          CHECK(fs_write_file_direct(damaged, (const uint8_t *)"torn", 4u));
          s3 = open_store_on(a2, f);
          if (s3 != NULL) {
            CHECK_U32(lv_store_segment_commits(s3, 1u), 4u);
            CHECK_ERR(lv_store_append(s3, (const uint8_t *)"retry", 5u, &c4),
                      E_INTERNAL);
            CHECK_U32(lv_store_segment_commits(s3, 1u), 4u);
            lv_store_close(s3);
          }
        }
    }

    lv_arena_destroy(a);
    lv_arena_destroy(a2);
}

/* ================================================================
 * G. IO 失败注入下的逻辑层行为
 * ================================================================ */

static void test_store_io_failure_semantics(void)
{
    lv_arena       *a = lv_arena_create(ARENA_BYTES);
    lv_arena       *a2 = lv_arena_create(ARENA_BYTES);
    lv_store_fs_io *f = NULL;
    char            root[512];
    const lv_store_io *io;
    lv_store       *s = NULL;
    lv_store_commit c0;
    lv_store_commit c1;
    lv_store_commit tmp;
    uint32_t        writes;
    uint32_t        reads;
    uint32_t        lists;

    CHECK(a != NULL && a2 != NULL);
    if (a == NULL || a2 == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    CHECK(fs_mk_root(root, sizeof root, "iofail"));
    if (!open_io(a, root, &f)) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        lv_arena_destroy(a2);
        return;
    }

    /* open 是只读的：不调用 write */
    writes = lv_store_io_fs_write_calls(f);
    s = open_store_on(a, f);
    CHECK_U32(lv_store_io_fs_write_calls(f), writes);

    CHECK_ERR(lv_store_append(s, (const uint8_t *)"one", 3u, &c0), LV_OK);
    CHECK_ERR(lv_store_append(s, (const uint8_t *)"two", 3u, &c1), LV_OK);

    /* append 半途失败（stage 2：临时文件已写、提交之前）：错误上抛、
     * 内存视图不变、重开后历史仍是 2 条（且旧提交 id 不变）。 */
    {
        lv_store *s2;

        writes = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, writes + 1u, 2u);
        CHECK_ERR(lv_store_append(s, (const uint8_t *)"three", 5u, &tmp),
                  E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        CHECK_U32(lv_store_segment_commits(s, 0u), 2u);
        s2 = open_store_on(a2, f);
        if (s2 != NULL) {
            lv_store_commit t;

            CHECK_U32(lv_store_segment_commits(s2, 0u), 2u);
            CHECK_ERR(lv_store_segment_commit(s2, 0u, 0u, &t), LV_OK);
            CHECK(t.id == c0.id);
            CHECK_ERR(lv_store_segment_commit(s2, 0u, 1u, &t), LV_OK);
            CHECK(t.id == c1.id);
            lv_store_close(s2);
        }
    }

    /* archive 半途失败：不推进段数、旧段不受损 */
    {
        lv_store *s2;

        writes = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, writes + 1u, 2u);
        CHECK_ERR(lv_store_archive(s, "s1"), E_INTERNAL);
        lv_store_io_fs_clear_faults(f);
        CHECK_U32(lv_store_segment_count(s), 1u);
        s2 = open_store_on(a2, f);
        if (s2 != NULL) {
            CHECK_U32(lv_store_segment_count(s2), 1u);
            CHECK_U32(lv_store_segment_commits(s2, 0u), 2u);
            lv_store_close(s2);
        }
    }

    /* open 读失败：错误上抛，不静默当成空库 */
    {
        reads = lv_store_io_fs_read_calls(f);
        lv_store_io_fs_fail_read_at(f, reads + 1u);
        {
            lv_store *bad = NULL;

            CHECK_ERR(lv_store_open(a2, io, &bad), E_INTERNAL);
            CHECK(bad == NULL);
        }
        lv_store_io_fs_clear_faults(f);
    }

 /* The last record is valid. A failed read must not discard it as torn. */
 lv_store_io_fs_fail_read_at(f,lv_store_io_fs_read_calls(f)+4u);
 lv_store *unreadable=NULL;
 CHECK_ERR(lv_store_open(a2,io,&unreadable),E_INTERNAL);
 CHECK(unreadable==NULL);
 lv_store_io_fs_clear_faults(f);
    /* list 失败：open 必须上抛（空库与「读不到」不是一回事） */
    {
        lists = lv_store_io_fs_list_calls(f);
        lv_store_io_fs_fail_list_at(f, lists + 1u);
        {
            lv_store *bad = NULL;

            CHECK_ERR(lv_store_open(a2, io, &bad), E_INTERNAL);
            CHECK(bad == NULL);
        }
        lv_store_io_fs_clear_faults(f);
    }

    /* 缓存构建半途失败：错误上抛；缺缓存对象 -> verify 判 E_STALE_HANDLE */
    {
        lv_arena          *scratch = lv_arena_create(4u * 1024u * 1024u);
        const char        *keys[] = {"fs.read"};
        uint64_t           masks[] = {0x1u};
        lv_store_snap_layer layer;
        char               hash[LV_STORE_HASH_CHARS];
        lv_store_instance  inst;
        lv_store_registry *reg;
        lv_store_cache_diff diff;

        CHECK(scratch != NULL);
        if (scratch != NULL) {
            layer.name = "base";
            layer.keys = keys;
            layer.masks = masks;
            layer.n_entries = 1u;
            CHECK_ERR(lv_store_snapshot_put_layers(s, scratch, &layer, 1u, hash),
                      LV_OK);
            (void)memset(&inst, 0, sizeof inst);
            (void)snprintf(inst.id, sizeof inst.id, "plugin.beta");
            inst.type_id = 0x22u;
            inst.type_version = 3u;
            (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
            CHECK_ERR(lv_store_instance_put(s, &inst), LV_OK);
            reg = lv_store_registry_create(a, 4u);
            CHECK(reg != NULL);
            if (reg != NULL) {
                CHECK_ERR(lv_store_registry_load(s, reg), LV_OK);
                (void)lv_arena_reset(scratch);
                writes = lv_store_io_fs_write_calls(f);
                lv_store_io_fs_fail_write_at(f, writes + 1u, 2u);
                CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.beta"),
                          E_INTERNAL);
                lv_store_io_fs_clear_faults(f);
                (void)lv_arena_reset(scratch);
                (void)memset(&diff, 0, sizeof diff);
                CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.beta",
                                                &diff),
                          E_STALE_HANDLE);
                (void)lv_arena_reset(scratch);
                CHECK_ERR(lv_store_cache_build(s, scratch, reg, "plugin.beta"),
                          LV_OK);
                (void)lv_arena_reset(scratch);
                CHECK_ERR(lv_store_cache_verify(s, scratch, reg, "plugin.beta",
                                                &diff),
                          LV_OK);
            }
            lv_arena_destroy(scratch);
        }
    }

    lv_store_close(s);
    lv_arena_destroy(a);
    lv_arena_destroy(a2);
}

/* ================================================================
 * main
 * ================================================================ */

int main(void)
{
    int n;

    n = snprintf(g_base, sizeof g_base, "%s/fsio_%ld", BASE_DIR, (long)getpid());
    if (n <= 0 || (size_t)n >= sizeof g_base) {
        (void)fprintf(stderr, "cannot build temp dir path\n");
        return 1;
    }
    if (mkdir(g_base,0700) !=0) {
        (void)fprintf(stderr, "cannot create temp dir %s\n", g_base);
        return 1;
    }

    test_open_and_path_safety();
    test_read_contract();
    test_write_atomic_replace();
    test_write_failure_atomicity();
    test_list_contract();
    test_name_encoding_roundtrip();
    test_replace_preserves_open_handles();
    test_atomic_replace_under_concurrent_reads();
    test_store_roundtrip();
    test_store_io_failure_semantics();

    fs_remove_tree(g_base); /* 不许污染仓库（仅清理独占目录） */
    CHECK(!fs_file_exists(g_base));

    (void)printf("unit test_store_fs: %u checks, %u failed\n", g_checks,
                 g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
