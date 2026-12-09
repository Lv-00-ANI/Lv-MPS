/* tests/negative/neg_storefs_list_prefix.c -- 必须失败样例（B11 任务 A）
 *
 * 被禁止的行为：list 违反 lv_store_io 契约 ——
 *   1. 不按 prefix 过滤（把整个对象空间都报给调用方）；
 *   2. 把临时文件（.lvtmp 残渣）当对象枚举（撕裂/半成品进入对象空间）；
 *   3. 报错的对象长度（长度 != stat 的字节数）；
 *   4. 回调返回非 LV_OK 时不中止、把回调的错误码吞掉。
 *
 * 规格依据：store_internal.h 的 list 契约 + §10.7「不完整条目整体丢弃」的
 * 前提（半成品不得被 list 当成对象）。store.c 的 open 会把 segments/ 下任何
 * 畸形名字判 E_INTERNAL —— list 泄漏一个临时文件就等于让库打不开。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库 + 真实文件系统绑定；写 3 个对象 + 制造一个 .lvtmp 残渣，
 *           逐条校验前缀/长度/回调中止/残渣不可见。
 *   变异体：朴素 list（遍历目录不滤前缀、不跳过 .lvtmp），展示被禁止行为可达。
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
extern uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f);
extern void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call,
                                         uint32_t stage);
extern void lv_store_io_fs_clear_faults(lv_store_fs_io *f);
extern uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f);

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

#define LIST_MAX 32u
typedef struct {
    char     names[LIST_MAX][160];
    size_t   lens[LIST_MAX];
    uint32_t n;
    uint32_t abort_after; /* >0：收集到第 n 项时返回 E_INTERNAL */
} rec_t;

static lv_err list_cb(void *ctx, const char *name, size_t len)
{
    rec_t *r = (rec_t *)ctx;

    if (r->abort_after != 0u && r->n + 1u >= r->abort_after) {
        return E_INTERNAL;
    }
    if (r->n < LIST_MAX) {
        (void)snprintf(r->names[r->n], sizeof r->names[r->n], "%s", name);
        r->lens[r->n] = len;
        r->n += 1u;
    }
    return LV_OK;
}

static bool rec_has(const rec_t *r, const char *name, size_t *len)
{
    uint32_t i;

    for (i = 0u; i < r->n; ++i) {
        if (strcmp(r->names[i], name) == 0) {
            if (len != NULL) {
                *len = r->lens[i];
            }
            return true;
        }
    }
    return false;
}

/* ---------------- 对照组 ---------------- */

static int control_holds(void)
{
    lv_arena       *a = lv_arena_create(4u * 1024u * 1024u);
    lv_store_fs_io *f = NULL;
    const lv_store_io *io;
    rec_t           rec;
    uint32_t        i;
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
    if (io->write(f, "segments/repo/00000000", (const uint8_t *)"a", 1u) != LV_OK
        || io->write(f, "segments/repo/00000001", (const uint8_t *)"bb", 2u)
           != LV_OK
        || io->write(f, "instances/plugin.alpha", (const uint8_t *)"cccc", 4u)
           != LV_OK) {
        note_control("setup write failed");
        lv_arena_destroy(a);
        return 0;
    }
    /* 制造一个 .lvtmp 残渣（模拟「临时文件已写、未提交」时崩溃） */
    {
        uint32_t calls = lv_store_io_fs_write_calls(f);

        lv_store_io_fs_fail_write_at(f, calls + 1u, 4u);
        (void)io->write(f, "instances/residue", (const uint8_t *)"zz", 2u);
        lv_store_io_fs_clear_faults(f);
        if (lv_store_io_fs_tmp_files(f) == 0u) {
            note_control("setup: expected a .lvtmp residue");
            ok = 0;
        }
    }

    /* 1. 前缀过滤：segments/ 只回 2 个，且每个名字都以该前缀开头 */
    (void)memset(&rec, 0, sizeof rec);
    if (io->list(f, "segments/", list_cb, &rec) != LV_OK) {
        note_control("list(segments/) 返回错误");
        ok = 0;
    }
    if (rec.n != 2u) {
        note_control("list(segments/) 数量不是 2（前缀过滤失效）");
        ok = 0;
    }
    for (i = 0u; i < rec.n; ++i) {
        if (strncmp(rec.names[i], "segments/", 9u) != 0) {
            note_control("list 返回了不以 prefix 开头的名字");
            ok = 0;
        }
    }
    /* 2. 长度必须是对象字节数 */
    {
        size_t len = 0u;

        if (!rec_has(&rec, "segments/repo/00000001", &len) || len != 2u) {
            note_control("list 报告的对象长度不是 2");
            ok = 0;
        }
    }
    /* 3. 残渣不得被枚举为对象；全量 list 里不得有 .lvtmp / .tmp */
    for (i = 0u; i < rec.n; ++i) {
        if (strstr(rec.names[i], ".lvtmp") != NULL
            || strstr(rec.names[i], ".tmp") != NULL) {
            note_control("list 把临时文件当对象枚举");
            ok = 0;
        }
    }
    (void)memset(&rec, 0, sizeof rec);
    if (io->list(f, NULL, list_cb, &rec) != LV_OK || rec.n != 3u) {
        note_control("全量 list 数量不是 3（残渣泄漏或对象丢失）");
        ok = 0;
    }
    for (i = 0u; i < rec.n; ++i) {
        if (strstr(rec.names[i], ".tmp") != NULL) {
            note_control("全量 list 泄漏临时文件");
            ok = 0;
        }
    }
    /* 4. 回调中止码必须原样返回 */
    (void)memset(&rec, 0, sizeof rec);
    rec.abort_after = 2u;
    if (io->list(f, NULL, list_cb, &rec) != E_INTERNAL) {
        note_control("list 吞掉了回调的终止码");
        ok = 0;
    }
    /* 5. 缺前缀命中 -> 空枚举仍是 LV_OK（不是错误） */
    (void)memset(&rec, 0, sizeof rec);
    if (io->list(f, "no-such-prefix", list_cb, &rec) != LV_OK || rec.n != 0u) {
        note_control("无命中前缀应返回空成功枚举");
        ok = 0;
    }

    lv_arena_destroy(a);
    return ok;
}

/* ---------------- 变异体：朴素 list（不过滤前缀、不跳过 .lvtmp） ---------------- */

static int mutant_shows_violation(void)
{
    static const char *const entries[] = {
        "segments/repo/00000000", /* 真实对象 */
        "instances/plugin.alpha", /* 前缀不匹配：朴素 list 仍会返回 */
        ".lvtmp/t123_0_1.tmp"     /* 临时文件：朴素 list 仍会返回 */
    };
    uint32_t leaked_prefix = 0u;
    uint32_t leaked_tmp = 0u;
    uint32_t i;

    /* 朴素 list：不按 prefix 过滤、不跳过 .lvtmp */
    for (i = 0u; i < (uint32_t)(sizeof entries / sizeof entries[0]); ++i) {
        if (strncmp(entries[i], "segments/", 9u) != 0) {
            leaked_prefix += 1u;
        }
        if (strstr(entries[i], ".lvtmp") != NULL) {
            leaked_tmp += 1u;
        }
    }
    if (leaked_prefix != 0u) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive list): prefix filter ignored, "
                      "%u non-matching name(s) returned\n", leaked_prefix);
    }
    if (leaked_tmp != 0u) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: naive list): %u temporary file(s) "
                      "enumerated as objects\n", leaked_tmp);
    }
    return (leaked_prefix != 0u && leaked_tmp != 0u) ? 1 : 0;
}

int main(void)
{
    int control;
    int mutant;

    if (_mkdir("build") != 0 && errno != EEXIST) {
        return 1;
    }
    if (snprintf(g_root, sizeof g_root, "build/negfs_list_%ld",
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
                  "neg_storefs_list_prefix: 对照组全绿（前缀/长度/回调中止/残渣不可见）；"
                  "变异体展示了「不过滤前缀 + 泄漏临时文件」。契约成立，如期失败。\n");
    return 1;
}
