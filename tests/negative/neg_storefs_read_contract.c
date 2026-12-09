/* tests/negative/neg_storefs_read_contract.c -- 必须失败样例（B11 任务 A）
 *
 * 被禁止的行为：read 违反 lv_store_io 契约 ——
 *   1. 对象不存在却返回 LV_OK（把「不存在」和「空对象」混为一谈）；
 *   2. 调用方缓冲不足时不报 E_ARENA_FULL、不给所需长度，而是静默截断/越界写；
 *   3. 长度与对象实际字节数不符（或把空对象读成不存在）。
 *
 * 规格依据：B10 的 lv_store_io 契约（store_internal.h 的 read 注释）+ §10.7
 * （不完整条目丢弃的前提是「读不到 = 缺失」可分辨）。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库 + 真实文件系统绑定，逐条校验上述三条契约。
 *   变异体：朴素 read —— 缺对象返回 LV_OK(0)；容量不足时截断后返回 LV_OK；
 *           展示被禁止的行为确实可达。
 *
 * 判据：exit 1 = 对照组成立且变异体展示违规（如期失败）；exit 0 = 任一段不如期。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"

#include <direct.h>
#include <dirent.h>
#include <errno.h>
#include <process.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

typedef struct lv_store_fs_io lv_store_fs_io;

extern lv_err lv_store_io_fs_open(lv_arena *a, const char *root,
                                  lv_store_fs_io **out);
extern const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f);

static int g_control_broken;

static void note_control(const char *what)
{
    ++g_control_broken;
    (void)fprintf(stderr, "CONTRACT BROKEN: %s\n", what);
}

static char g_root[512];

static void remove_tree(const char *path)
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
        int         n;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        n = snprintf(child, sizeof child, "%s/%s", path, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof child) {
            continue;
        }
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            remove_tree(child);
        } else {
            (void)remove(child);
        }
    }
    (void)closedir(d);
    (void)_rmdir(path);
}

/* ---------------- 对照组 ---------------- */

static const uint8_t DATA[] = "0123456789";

static int control_holds(void)
{
    lv_arena       *a = lv_arena_create(4u * 1024u * 1024u);
    lv_store_fs_io *f = NULL;
    const lv_store_io *io;
    uint8_t         buf[32];
    size_t          n = 0u;
    int             ok = 1;

    if (a == NULL) {
        return 0;
    }
    if (lv_store_io_fs_open(a, g_root, &f) != LV_OK || f == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: fs open\n");
        lv_arena_destroy(a);
        return 0;
    }
    io = lv_store_io_fs_face(f);
    if (io == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    if (io->write(f, "instances/obj", DATA, sizeof DATA - 1u) != LV_OK) {
        note_control("setup write failed");
        lv_arena_destroy(a);
        return 0;
    }

    /* 1. 不存在 != 空对象 */
    n = 123u;
    if (io->read(f, "instances/nope", buf, sizeof buf, &n) != E_STALE_HANDLE) {
        note_control("缺对象未返回 E_STALE_HANDLE（把不存在读成别的）");
        ok = 0;
    }
    if (n != 0u) {
        note_control("缺对象时 *out_len 非 0");
        ok = 0;
    }
    if (io->write(f, "instances/empty", NULL, 0u) != LV_OK) {
        note_control("setup empty write failed");
        lv_arena_destroy(a);
        return 0;
    }
    n = 123u;
    if (io->read(f, "instances/empty", buf, sizeof buf, &n) != LV_OK || n != 0u) {
        note_control("空对象被读成缺失（或长度非 0）");
        ok = 0;
    }

    /* 2. 只查长度 */
    n = 0u;
    if (io->read(f, "instances/obj", NULL, 0u, &n) != LV_OK
        || n != sizeof DATA - 1u) {
        note_control("只查长度路径不正确");
        ok = 0;
    }

    /* 3. 容量不足：E_ARENA_FULL + 所需长度 + 不写缓冲 */
    (void)memset(buf, 0xEE, sizeof buf);
    n = 1u;
    if (io->read(f, "instances/obj", buf, 5u, &n) != E_ARENA_FULL) {
        note_control("容量不足未返回 E_ARENA_FULL");
        ok = 0;
    }
    if (n != sizeof DATA - 1u) {
        note_control("容量不足时 *out_len 未给出所需长度");
        ok = 0;
    }
    if (buf[0] != 0xEEu || buf[5] != 0xEEu) {
        note_control("容量不足时仍写了调用方缓冲");
        ok = 0;
    }

    /* 4. 容量足够：逐字节相等 */
    n = 0u;
    if (io->read(f, "instances/obj", buf, sizeof buf, &n) != LV_OK
        || n != sizeof DATA - 1u || memcmp(buf, DATA, n) != 0) {
        note_control("容量足够时内容/长度不符");
        ok = 0;
    }

    lv_arena_destroy(a);
    return ok;
}

/* ---------------- 变异体：朴素 read ---------------- */

/* 朴素的「顺手读」：找不到文件就当空内容成功；容量不足就截断后报成功。 */
static int naive_read(const char *path, uint8_t *buf, size_t cap, size_t *out_len)
{
    FILE   *fp = fopen(path, "rb");
    size_t  got;

    if (fp == NULL) {
        *out_len = 0u;
        return 0; /* LV_OK：把「不存在」当成「空对象」 */
    }
    got = fread(buf, 1u, cap, fp);
    (void)fclose(fp);
    *out_len = got; /* 若 got == cap 且对象更长，调用方永远不知道 */
    return 0;
}

static int mutant_shows_violation(void)
{
    char     path_missing[768];
    char     path_obj[768];
    uint8_t  buf[5];
    size_t   n = 0u;
    int      missing_hits = 0;
    int      short_hits = 0;

    if (snprintf(path_missing, sizeof path_missing, "%s/instances/nope", g_root) <= 0
        || snprintf(path_obj, sizeof path_obj, "%s/instances/obj", g_root) <= 0) {
        return 0;
    }
    if (naive_read(path_missing, buf, sizeof buf, &n) == 0 && n == 0u) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive read): missing object reported "
                      "as LV_OK + len 0 (missing == empty)\n");
        missing_hits = 1;
    }
    if (naive_read(path_obj, buf, sizeof buf, &n) == 0
        && n == sizeof buf && sizeof DATA - 1u > sizeof buf) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive read): short buffer truncated to "
                      "%zu bytes and reported as LV_OK (object is %zu bytes)\n",
                      n, sizeof DATA - 1u);
        short_hits = 1;
    }
    return (missing_hits == 1 && short_hits == 1) ? 1 : 0;
}

int main(void)
{
    int control;
    int mutant;

    if (_mkdir("build") != 0 && errno != EEXIST) {
        return 1;
    }
    if (snprintf(g_root, sizeof g_root, "build/negfs_read_%ld",
                 (long)_getpid()) <= 0) {
        return 1;
    }
    remove_tree(g_root);
    if (_mkdir(g_root) != 0) {
        return 1;
    }

    control = control_holds();
    mutant = mutant_shows_violation();
    remove_tree(g_root);

    if (control != 1) {
        (void)fprintf(stderr, "VIOLATION FOUND by control group\n");
        return 0;
    }
    if (mutant != 1) {
        (void)fprintf(stderr, "SAMPLE LOST DISCRIMINATING POWER\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "neg_storefs_read_contract: 对照组全绿（缺对象/容量不足/长度语义）；"
                  "变异体展示了「缺失当空对象 + 截断谎报成功」。契约成立，如期失败。\n");
    return 1;
}
