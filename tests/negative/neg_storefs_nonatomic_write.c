/* tests/negative/neg_storefs_nonatomic_write.c -- 必须失败样例（B11 任务 A）
 *
 * 被禁止的行为：**非原子写**。write 中途失败时把目标对象改坏（截断后写一半、
 * 留下半个文件、或把旧内容覆盖成与请求无关的字节）。
 *
 * 规格依据：§9.3 原子文件替换「要么旧要么新」；§10.7 不完整条目整体丢弃；
 * I-S1「历史永不改写」在真实文件系统上的前提（B11 派单：write 必须原子）。
 *
 * 样例结构 = 对照组 + 变异体（只写恒假断言会永远绿；两段结构使实现退化时
 * 对照组转红，样例失去判别力）：
 *   对照组：真库 + 真实文件系统绑定。对已有对象注入 stage 1/2/4 失败后，
 *           目标对象必须**逐字节保持旧值**；对新对象失败后必须是「不存在」，
 *           而不是空对象/半文件；成功覆盖必须整体替换。
 *   变异体：朴素的「先截断再逐块写」写入器。在写到一半时按失败返回，展示目标
 *           对象被破坏（旧值丢失、长度既不是旧也不是新）——「被禁止的行为」
 *           确实可达。
 *
 * 判据（与项目 tests/negative 约定一致）：
 *   exit 1 = 对照组契约成立，且变异体展示了违规（样例如期失败，make 判 OK）
 *   exit 0 = 任一段不如期（实现退化或样例失去判别力，make 判红）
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

static int g_control_broken;

static void note_control(const char *what)
{
    ++g_control_broken;
    (void)fprintf(stderr, "CONTRACT BROKEN: %s\n", what);
}

/* ---------------- 临时目录（只允许 build/ 下，跑完清理） ---------------- */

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

/* 直接读磁盘文件（变异体与「字节级留证」用） */
static bool read_disk(const char *path, uint8_t *buf, size_t cap, size_t *out_len)
{
    FILE   *fp = fopen(path, "rb");
    size_t  got;

    *out_len = 0u;
    if (fp == NULL) {
        return false;
    }
    got = fread(buf, 1u, cap, fp);
    if (!feof(fp)) {
        (void)fclose(fp);
        return false;
    }
    (void)fclose(fp);
    *out_len = got;
    return true;
}

/* ---------------- 对照组：真库 + 真实文件系统绑定 ---------------- */

static const uint8_t OLD[] = "OLD-OLD-OLD";
static const uint8_t NEW[] = "NEW-NEW-NEW-NEW";

static int control_holds(void)
{
    lv_arena       *a = lv_arena_create(4u * 1024u * 1024u);
    lv_store_fs_io *f = NULL;
    const lv_store_io *io;
    uint8_t         buf[64];
    size_t          n = 0u;
    uint32_t        stage;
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

    for (stage = 1u; stage <= 2u; ++stage) {
        uint32_t calls;

        if (io->write(f, "instances/target", OLD, sizeof OLD - 1u) != LV_OK) {
            (void)fprintf(stderr, "SETUP FAILED: seed write\n");
            ok = 0;
            break;
        }
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, stage);
        (void)io->write(f, "instances/target", NEW, sizeof NEW - 1u);
        lv_store_io_fs_clear_faults(f);
        n = 0u;
        if (io->read(f, "instances/target", buf, sizeof buf, &n) != LV_OK
            || n != sizeof OLD - 1u || memcmp(buf, OLD, n) != 0) {
            note_control("失败写入改坏了旧对象（或旧值不可读）");
            ok = 0;
        }
        /* 新对象失败后必须是「不存在」，不能是空对象/半文件 */
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, stage);
        (void)io->write(f, "instances/fresh", NEW, sizeof NEW - 1u);
        lv_store_io_fs_clear_faults(f);
        n = 99u;
        if (io->read(f, "instances/fresh", buf, sizeof buf, &n) != E_STALE_HANDLE) {
            note_control("新对象半途失败后不是「不存在」（留下半个文件）");
            ok = 0;
        }
    }

    /* stage 4（模拟崩溃：临时文件已写、未提交）：目标仍是旧值 */
    {
        uint32_t calls;

        (void)io->write(f, "instances/target", OLD, sizeof OLD - 1u);
        calls = lv_store_io_fs_write_calls(f);
        lv_store_io_fs_fail_write_at(f, calls + 1u, 4u);
        (void)io->write(f, "instances/target", NEW, sizeof NEW - 1u);
        lv_store_io_fs_clear_faults(f);
        n = 0u;
        if (io->read(f, "instances/target", buf, sizeof buf, &n) != LV_OK
            || n != sizeof OLD - 1u || memcmp(buf, OLD, n) != 0) {
            note_control("崩溃残留改坏了旧对象（原子替换不成立）");
            ok = 0;
        }
    }
    lv_arena_destroy(a);
    return ok;
}

/* ---------------- 变异体：先截断再写一半（非原子） ---------------- */

static int mutant_shows_violation(void)
{
    char    path[768];
    uint8_t oldv[64];
    size_t  n = 0u;
    FILE   *fp;
    int     shown = 0;

    if (snprintf(path, sizeof path, "%s/instances/mutant", g_root) <= 0) {
        return 0;
    }
    /* 旧值先落盘 */
    fp = fopen(path, "wb");
    if (fp == NULL) {
        return 0;
    }
    (void)fwrite(OLD, 1u, sizeof OLD - 1u, fp);
    (void)fclose(fp);

    /* 非原子写：先截断到 0（旧值此刻已经没了），再写一半，然后报告失败 */
    fp = fopen(path, "wb");
    if (fp == NULL) {
        return 0;
    }
    (void)fwrite(NEW, 1u, sizeof NEW / 2u, fp);
    (void)fclose(fp); /* 模拟「写到一半就出错返回」 */

    if (read_disk(path, oldv, sizeof oldv, &n)) {
        size_t n_old = sizeof OLD - 1u;
        size_t n_new = sizeof NEW - 1u;

        if (n != n_old || memcmp(oldv, OLD, n_old) != 0) {
            if (n != n_new) {
                (void)fprintf(stderr,
                              "VIOLATION DEMO (mutant: truncate-then-write): "
                              "target left as torn half-file (%zu bytes, neither "
                              "old %zu nor new %zu)\n", n, n_old, n_new);
                shown = 1;
            }
        }
    }
    return shown;
}

int main(void)
{
    int control;
    int mutant;

    if (_mkdir("build") != 0 && errno != EEXIST) {
        return 1;
    }
    if (snprintf(g_root, sizeof g_root, "build/negfs_nonatomic_%ld",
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
                  "neg_storefs_nonatomic_write: 对照组全绿（失败写入保持旧值/不存在）；"
                  "变异体展示了非原子写的截断破坏。契约成立，本样例如期失败。\n");
    return 1;
}
