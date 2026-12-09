/* src/kernel/store_fs.c -- B11 任务 A：lv_store_io 的**真实文件系统**绑定
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 定位（B10 报告「未完成 1」）：存储逻辑层（src/kernel/store.c）全部持久化都
 * 经过 lv_store_io 的 read / write / list 三个回调；内存绑定是参考实现 + 故障
 * 注入器。本文件是同一张脸的**真实文件系统**实现 —— I-S1（历史永不改写）/
 * I-S3（锚点链）/ I-S4（缓存重建）在真实磁盘上成立的前提。
 *
 * ---------------------------------------------------------------------------
 * 1. 对象名 -> 路径的映射
 * ---------------------------------------------------------------------------
 * 对象名（如 "segments/repo/00000000"、"types-snapshot/<16hex>"）按 '/' 切成
 * 组件，逐组件编码后拼成 root 下的相对路径。
 *
 * 组件编码（可逆、文件系统安全；Windows 文件名限制 + 大小写不敏感都要挡）：
 *   - **字面量**：组件满足 1..200 字节、首字符小写字母或数字、其余
 *     [a-z0-9._-]、不以 '.' 结尾、且不是 Windows 保留设备名（CON/PRN/AUX/NUL/
 *     COM1..9/LPT1..9）时原样写盘。常见对象（repo / 00000000 / 16 位 hex /
 *     plugin.alpha）都是字面量，磁盘上可读。
 *   - **转义形式**：否则写 '~' + 每字节两位小写十六进制。例：实例 id
 *     "Plugin:A" -> "~506c7567696e3a41"。
 *   字面量集合与转义形式首字符不相交（字面量首字符 [a-z0-9]，转义以 '~'
 *   开头），大小写不敏感文件系统上也不会互撞；解码是单射。
 *   - 解码失败的目录项视为**外部条目**，不进入对象空间（list 不报、read 读不到）。
 *   - 为什么必须编码：实例 id 只受「1..63、无 '/'、可打印」约束（G21 口径），
 *     其中 ':' '?' '*' 等 Windows 非法字符与保留名都可能出现；直接拼路径会在
 *     某些实例 id 上把对象空间弄坏。编码让「逻辑层接受的 id」与「绑定能存的
 *     文件」一一对应，不做静默改名。
 *   - 限制：单个组件编码后 <= 200 字节、完整路径 < 260 字节（Windows ANSI
 *     MAX_PATH）。超出显式 E_INTERNAL（不截断、不改名）。本项目的对象名上限
 *     （段名 31 / 实例 id 63 / hex 16）远低于该限制。
 *
 * ---------------------------------------------------------------------------
 * 2. write 的原子性（本文件的核心；§9.3「原子文件替换」/ I-S1 的前提）
 * ---------------------------------------------------------------------------
 * 算法：写 root/.lvtmp/t<pid>_<nonce>_<seq>.tmp（同卷） -> fflush ->
 *       _commit（FlushFileBuffers）-> fclose -> **原子替换**：
 *         目标不存在 -> MoveFileExA(tmp, target, MOVEFILE_WRITE_THROUGH)
 *         目标已存在 -> ReplaceFileA(target, tmp, NULL, REPLACEFILE_WRITE_THROUGH)
 *
 * ---- Windows「覆盖已存在文件」的三次实测（本工具链：MSYS2 mingw-w64 GCC
 *      16.1.0 + msvcrt；探针在 %TEMP%/b11probe，输出见 report-B11.md §A.3）----
 *  m1  rename(2) 在目标已存在时失败：
 *        rename(a.txt, b.txt) over existing: rc=-1 errno=17 (File exists)
 *      => 不能用 rename 做覆盖写。
 *  m2  MoveFileExA(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) 在
 *      「目标正被读者打开（读者已请求 FILE_SHARE_DELETE）」时失败：
 *        MoveFileEx fail err=5  (ERROR_ACCESS_DENIED)
 *      => 覆盖写不能用 MoveFileExA；它只在目标无人打开时成立。
 *  m3  ReplaceFileA(target, tmp, NULL, REPLACEFILE_WRITE_THROUGH, NULL, NULL)
 *      在相同的「目标被读者打开」场景下成功；目标不存在时返回
 *      ERROR_FILE_NOT_FOUND(2)：
 *        ReplaceFileA reader-open: ok=1 err=0
 *        ReplaceFileA missing target: ok=0 err=2
 *      => 覆盖写用 ReplaceFileA；新建对象用 MoveFileExA（无 replace）。
 *
 * 读者侧（§3）用 CreateFileA + FILE_SHARE_READ|WRITE|DELETE 打开对象，
 * 因此：(a) 读者不阻塞原子替换；(b) 目标被打开期间 ReplaceFileA 仍成功。
 * m2 说明「读者与写者能否共存」不是细节：换成 fopen 默认共享方式时，
 * 覆盖写会被并发读者打成 ERROR_ACCESS_DENIED —— 那是可用性缺陷，不是原子性
 * 缺陷，但同样会让「要么旧要么新」在并发下不可达。
 *
 * 失败语义（比 lv_store_io 契约的最低要求更强）：
 *   - 提交（ReplaceFileA / MoveFileExA）之前的任何失败：目标对象**原样保留**
 *     （旧对象仍在，新对象则不存在），临时文件被删除；绝不留半个目标文件。
 *   - 若进程在「临时文件已写、未提交」时崩溃：目标对象仍是旧值，临时文件
 *     残留在 .lvtmp/ —— 它不在对象空间里（list 永不枚举、名字不可解码）。
 *   - 提交之后不再有会失败的步骤；不存在「替换成功却报错」的路径
 *     （故 B10 的「结果未知」形态在真实绑定下不出现 —— 但契约上仍允许，
 *       store 层的处理不变）。
 *   - 注意：本绑定**不是**崩溃事务。ReplaceFileA/MoveFileExA 提供的是命名空间
 *     级替换 + WRITE_THROUGH 刷盘，跨「目录项 + 数据」的掉电原子性依赖
 *     OS/文件系统；这是真实文件系统绑定能声明的最强边界（报告 §B 破坏情况 1）。
 *
 * ---------------------------------------------------------------------------
 * 3. read / list
 * ---------------------------------------------------------------------------
 *   read：CreateFileA（共享 READ|WRITE|DELETE）拿 handle -> GetFileSizeEx 拿长度；
 *         buf==NULL 或 cap==0 只回长度；cap < 长度 -> E_ARENA_FULL 且 *out_len
 *         给所需；文件不存在 -> E_STALE_HANDLE + *out_len=0；其他 IO 故障 ->
 *         E_INTERNAL。长度与内容取自同一 handle，没有 stat -> open 的 TOCTOU。
 *   list：从 root 递归遍历（深度上限 8），跳过 root/.lvtmp；每个文件名组件解码
 *         后与 rel 前缀拼回对象名，按 prefix 前缀匹配后回调（name 以 NUL 结尾，
 *         长度为 stat 的字节数）。顺序未定义（lv_store_io 契约允许；store 的
 *         registry_load 自行排序）。**不做目录级剪枝**：每次 list 是 O(对象数)
 *         的全树遍历（报告的降级说明）。
 *
 * ---------------------------------------------------------------------------
 * 4. 测试面（故障注入；声明放在本文件顶部）
 * ---------------------------------------------------------------------------
 * 本包的写区只有本 .c 与测试文件（没有新头），因此公开面沿 B1 先例写在文件
 * 顶部、测试以 extern 声明引用（与 handover 的内部诊断面同法，不是 ABI 面）。
 * 故障注入与内存绑定同口径：第 call 次 write 在 stage 处失败，返回 E_INTERNAL：
 *   stage 1 = 写临时文件之前（目标完全没被触碰）
 *   stage 2 = 临时文件写完、提交之前（目标仍是旧对象/不存在；临时文件被清理）
 *   stage 3 = 提交完成之后才报错（「结果未知」：对象已是新内容）
 *   stage 4 = 写临时文件后模拟崩溃（不提交、不清理：检验 .lvtmp 残渣不进对象空间）
 *
 * ---------------------------------------------------------------------------
 * 5. 错误码（只用 lv_mps.h 既有闭集；§14.7「未发射的码不加」）
 * ---------------------------------------------------------------------------
 *   E_STALE_HANDLE  对象文件不存在（read）；
 *   E_ARENA_FULL    read 的调用方缓冲不足（*out_len 给所需长度）；
 *   E_INTERNAL      非法入参 / 名字不可映射 / 路径超限之外的一切 IO 故障
 *                   （CreateFile/ReadFile/fopen/fwrite/fflush/_commit/
 *                    ReplaceFileA/MoveFileExA 失败）。
 *   未发射：E_NOT_READY / E_TYPE_MISMATCH（本绑定不做业务语义判定，语义属逻辑层）。
 *
 * 零 malloc：控制块与统计全部来自 create 的 arena；写/读/list 只用定长栈缓冲。
 */
#include "kernel/store_internal.h"

#include <windows.h>   /* ReplaceFileA / MoveFileExA / CreateFileA：原子替换原语 */
#include <direct.h>    /* _mkdir */
#include <dirent.h>    /* opendir/readdir：mingw-w64 提供 */
#include <errno.h>
#include <io.h>        /* _commit */
#include <process.h>   /* _getpid */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>    /* _fullpath */
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

/* ------------------------------------------------------------------ 公开面声明
 *
 * 见文件头 §4：本包没有新头，公开面声明在此，测试以 extern 引用。
 * （store 逻辑层只通过 store_internal.h 的 lv_store_io 三个回调使用它。）
 */
typedef struct lv_store_fs_io lv_store_fs_io;

lv_err lv_store_io_fs_open(lv_arena *a, const char *root, lv_store_fs_io **out);
const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f);
const char *lv_store_io_fs_root(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_read_calls(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_list_calls(const lv_store_fs_io *f);
void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call, uint32_t stage);
void lv_store_io_fs_fail_read_at(lv_store_fs_io *f, uint32_t call);
void lv_store_io_fs_fail_list_at(lv_store_fs_io *f, uint32_t call);
void lv_store_io_fs_clear_faults(lv_store_fs_io *f);
uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f);

/* ------------------------------------------------------------------ 常量 */

#define FS_PATH_MAX       1024u  /* 单条路径缓冲上限（含 NUL） */
#define FS_ROOT_MAX       512u   /* root 绝对路径上限（含 NUL） */
#define FS_NAME_MAX       512u   /* 对象名上限（含 NUL）；超长显式拒绝 */
#define FS_COMP_SAFE_MAX  200u   /* 字面量组件长度上限 */
#define FS_COMP_BUF       256u   /* 编码/解码组件缓冲 */
#define FS_WIN_PATH_MAX   260u   /* Windows ANSI MAX_PATH（不含 \\?\ 扩展） */
#define FS_MAX_DEPTH      8u     /* list 递归深度上限（对象名最多 3 层） */
#define FS_TMP_DIR        ".lvtmp"
#define FS_TMP_TAG        "t"

struct lv_store_fs_io {
    lv_arena    *arena;
    lv_store_io  face;
    char         root[FS_ROOT_MAX]; /* 绝对路径、'/' 分隔、无尾部分隔符 */
    uint32_t     write_calls;
    uint32_t     read_calls;
    uint32_t     list_calls;
    uint32_t     fail_write_call;   /* 1 起；0 = 不注入 */
    uint32_t     fail_write_stage;  /* 1..4，见文件头 §4 */
    uint32_t     fail_read_call;
    uint32_t     fail_list_call;
    uint32_t     tmp_seq;
};

/* ------------------------------------------------------------------ 名字编解码 */

static bool fs_is_lower_alnum(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/* Windows 保留设备名（大小写不敏感；含扩展名的形式也保留，如 CON.txt）。
 * 比较 '.' 之前的部分。 */
static bool fs_reserved_device(const char *s, size_t n)
{
    size_t base = 0u;

    while (base < n && s[base] != '.') {
        ++base;
    }
    if (base == 3u && (memcmp(s, "con", 3u) == 0 || memcmp(s, "prn", 3u) == 0
                       || memcmp(s, "aux", 3u) == 0 || memcmp(s, "nul", 3u) == 0)) {
        return true;
    }
    if (base == 4u) {
        const char *tail = s + 3u;

        if ((memcmp(s, "com", 3u) == 0 || memcmp(s, "lpt", 3u) == 0)
            && (*tail >= '1' && *tail <= '9')) {
            return true;
        }
    }
    return false;
}

/* 字面量形态判定（见文件头 §1）。 */
static bool fs_comp_safe(const char *s, size_t n)
{
    size_t i;

    if (n == 0u || n > (size_t)FS_COMP_SAFE_MAX) {
        return false;
    }
    if (!fs_is_lower_alnum(s[0])) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        char c = s[i];

        if (!fs_is_lower_alnum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    if (s[n - 1u] == '.') {
        return false; /* Windows 会剥掉尾部 '.'，会与无点名字互撞 */
    }
    if (fs_reserved_device(s, n)) {
        return false;
    }
    return true;
}

/* 编码：字面量原样；否则 '~' + 每字节两位小写十六进制。返回 false = 缓冲不足。 */
static bool fs_comp_encode(const char *s, size_t n, char *out, size_t cap,
                           size_t *out_len)
{
    static const char hexdig[] = "0123456789abcdef";
    size_t           i;

    if (fs_comp_safe(s, n)) {
        if (n + 1u > cap) {
            return false;
        }
        (void)memcpy(out, s, n);
        out[n] = '\0';
        *out_len = n;
        return true;
    }
    if (1u + 2u * n + 1u > cap) {
        return false;
    }
    out[0] = '~';
    for (i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];

        out[1u + 2u * i] = hexdig[c >> 4u];
        out[2u + 2u * i] = hexdig[c & 0x0Fu];
    }
    out[1u + 2u * n] = '\0';
    *out_len = 1u + 2u * n;
    return true;
}

static bool fs_hex_val(char c, unsigned *v)
{
    if (c >= '0' && c <= '9') {
        *v = (unsigned)(c - '0');
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        *v = (unsigned)(c - 'a') + 10u;
        return true;
    }
    return false;
}

/* 解码：字面量或 '~hex'；其他形态（外部条目）返回 false。解码出 '/' 或 NUL 也
 * 返回 false（那会破坏对象名的分隔语义）。 */
static bool fs_comp_decode(const char *s, char *out, size_t cap, size_t *out_len)
{
    size_t n = strlen(s);
    size_t i;

    if (n == 0u) {
        return false;
    }
    if (s[0] != '~') {
        if (!fs_comp_safe(s, n) || n + 1u > cap) {
            return false;
        }
        (void)memcpy(out, s, n);
        out[n] = '\0';
        *out_len = n;
        return true;
    }
    if ((n - 1u) % 2u != 0u) {
        return false;
    }
    if ((n - 1u) / 2u + 1u > cap) {
        return false;
    }
    for (i = 0u; i < (n - 1u) / 2u; ++i) {
        unsigned hi = 0u;
        unsigned lo = 0u;

        if (!fs_hex_val(s[1u + 2u * i], &hi) || !fs_hex_val(s[2u + 2u * i], &lo)) {
            return false;
        }
        {
            unsigned char c = (unsigned char)((hi << 4u) | lo);

            if (c == 0u || c == (unsigned char)'/') {
                return false;
            }
            out[i] = (char)c;
        }
    }
    out[(n - 1u) / 2u] = '\0';
    *out_len = (n - 1u) / 2u;
    return true;
}

/* ------------------------------------------------------------------ 路径 */

/* 对象名 -> 绝对路径。校验：非空、长度 < FS_NAME_MAX、不以 '/' 开头/结尾、
 * 无空组件、无 "."/".." 组件；每组件编码后 <= FS_COMP_SAFE_MAX；路径总长
 * < FS_WIN_PATH_MAX。失败 E_INTERNAL（显式拒绝，不改名/不截断）。 */
static lv_err fs_path_from_name(const lv_store_fs_io *f, const char *name,
                                char *out, size_t cap)
{
    size_t name_len;
    size_t off = 0u;
    size_t olen = 0u;

    if (f == NULL || name == NULL || out == NULL) {
        return E_INTERNAL;
    }
    name_len = strlen(name);
    if (name_len == 0u || name_len + 1u > (size_t)FS_NAME_MAX) {
        return E_INTERNAL;
    }
    if (name[0] == '/' || name[name_len - 1u] == '/') {
        return E_INTERNAL;
    }
    olen = strlen(f->root);
    if (olen + 2u > cap) {
        return E_INTERNAL;
    }
    (void)memcpy(out, f->root, olen);
    out[olen++] = '/';

    while (off < name_len) {
        size_t comp_len = 0u;
        size_t enc_len = 0u;
        char   comp[FS_COMP_BUF];

        while (off + comp_len < name_len && name[off + comp_len] != '/') {
            ++comp_len;
        }
        if (comp_len == 0u || comp_len >= (size_t)FS_COMP_BUF) {
            return E_INTERNAL;
        }
        (void)memcpy(comp, name + off, comp_len);
        comp[comp_len] = '\0';
        if (strcmp(comp, ".") == 0 || strcmp(comp, "..") == 0) {
            return E_INTERNAL;
        }
        if (!fs_comp_encode(comp, comp_len, out + olen, cap - olen, &enc_len)) {
            return E_INTERNAL;
        }
        if (enc_len > (size_t)FS_COMP_SAFE_MAX) {
            return E_INTERNAL; /* 组件过长：路径组件上限（保守 200） */
        }
        olen += enc_len;
        off += comp_len;
        if (off < name_len) {
            if (olen + 2u > cap) {
                return E_INTERNAL;
            }
            out[olen++] = '/';
            off += 1u; /* 跳过 '/' */
        }
    }
    if (olen + 1u > cap) {
        return E_INTERNAL;
    }
    out[olen] = '\0';
    if (olen + 1u > (size_t)FS_WIN_PATH_MAX) {
        return E_INTERNAL; /* 路径超限：Windows ANSI API 的显式边界 */
    }
    return LV_OK;
}

/* 在 root 之下按路径逐级建目录（包括 path 自身）。路径必为绝对且以 root 开头。 */
static bool fs_mkdir_below(const char *root, char *path)
{
    size_t rlen = strlen(root);
    char  *p;

    if (rlen == 0u || strlen(path) <= rlen || path[rlen] != '/') {
        return false;
    }
    for (p = path + rlen + 1u; *p != '\0'; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (_mkdir(path) != 0 && errno != EEXIST) {
                *p = '/';
                return false;
            }
            *p = '/';
        }
    }
    if (_mkdir(path) != 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

/* 目标对象的父目录建好（不建文件本身）。 */
static bool fs_mkdir_parent(const char *root, char *path)
{
    char *slash = strrchr(path, '/');

    if (slash == NULL || slash <= path + strlen(root)) {
        return true; /* 目标直接在 root 下：无需建子目录 */
    }
    *slash = '\0';
    {
        bool ok = fs_mkdir_below(root, path);

        *slash = '/';
        return ok;
    }
}

static bool fs_stat(const char *path, struct stat *st)
{
    return stat(path, st) == 0;
}

/* ------------------------------------------------------------------ read */

static lv_err fs_read(void *io, const char *name, uint8_t *buf, size_t cap,
                      size_t *out_len)
{
    lv_store_fs_io *f = (lv_store_fs_io *)io;
    char            path[FS_PATH_MAX];
    lv_err          e;
    size_t          len;
    HANDLE          h;
    LARGE_INTEGER   size;
    size_t          off = 0u;

    if (f == NULL || name == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    *out_len = 0u;
    f->read_calls += 1u;
    if (f->fail_read_call != 0u && f->read_calls == f->fail_read_call) {
        return E_INTERNAL; /* 故障注入（与内存绑定同口径） */
    }
    e = fs_path_from_name(f, name, path, sizeof path);
    if (e != LV_OK) {
        return e;
    }
    /* 用 CreateFileA 而不是 fopen/stat：
     *   1. 共享方式包含 FILE_SHARE_DELETE —— 读者打开对象时**不许**阻塞
     *      MoveFileEx 的原子替换（否则「旧或新」对并发读者不可达，见报告 §A.4）；
     *   2. 长度从同一个 handle 读（GetFileSizeEx），消除 stat -> open 的 TOCTOU：
     *      读者只会拿到「打开那一刻」的完整对象。
     * 两个性质合起来是 §9.3 原子替换的可观察面。 */
    h = CreateFileA(path, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();

        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return E_STALE_HANDLE; /* 对象不存在；*out_len = 0（0 不代表空对象） */
        }
        return E_INTERNAL; /* 权限/目录/设备等：畸形对象空间 */
    }
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) {
        (void)CloseHandle(h);
        return E_INTERNAL;
    }
    len = (size_t)size.QuadPart;
    *out_len = len;
    if (buf == NULL || cap == 0u) {
        (void)CloseHandle(h);
        return LV_OK; /* 只查长度 */
    }
    if (cap < len) {
        (void)CloseHandle(h);
        return E_ARENA_FULL; /* *out_len 已给出所需长度 */
    }
    while (off < len) {
        DWORD  want = (DWORD)((len - off > 0x7FFFFFFFu) ? 0x7FFFFFFFu : (len - off));
        DWORD  got = 0u;

        if (!ReadFile(h, buf + off, want, &got, NULL) || got == 0u) {
            (void)CloseHandle(h);
            return E_INTERNAL;
        }
        off += (size_t)got;
    }
    (void)CloseHandle(h);
    return LV_OK;
}

/* ------------------------------------------------------------------ write */

static bool fs_write_all(FILE *fp, const uint8_t *buf, size_t len)
{
    size_t off = 0u;

    while (off < len) {
        size_t n = fwrite(buf + off, 1u, len - off, fp);

        if (n == 0u) {
            return false;
        }
        off += n;
    }
    return true;
}

/* 临时文件路径：root/.lvtmp/t<pid>_<nonce>_<seq>.tmp。nonce = 本 io 对象的地址
 * 低 32 位（同进程内不同 io 对象不互撞）；seq 每次 write +1。 */
static lv_err fs_tmp_path(lv_store_fs_io *f, char *out, size_t cap)
{
    int n;

    f->tmp_seq += 1u;
    n = snprintf(out, cap, "%s/%s/%s%ld_%lx_%lu.tmp", f->root, FS_TMP_DIR,
                 FS_TMP_TAG, (long)_getpid(),
                 (unsigned long)((uintptr_t)f & 0xFFFFFFFFu),
                 (unsigned long)f->tmp_seq);
    if (n < 0 || (size_t)n >= cap) {
        return E_INTERNAL;
    }
    if ((size_t)n + 1u > (size_t)FS_WIN_PATH_MAX) {
        return E_INTERNAL;
    }
    return LV_OK;
}

/* 一次完整的「临时文件 -> 原子替换」提交。
 * 返回 LV_OK（已提交）或 E_INTERNAL（未提交，目标对象保持原值）。
 * fault_stage（仅测试注入）：0 = 正常；1 = 写 tmp 前失败；2 = tmp 写完、提交前
 * 失败（清理 tmp）；4 = tmp 写完模拟崩溃（保留 tmp，不提交）。stage 3 由调用
 * 方在提交成功后处理（结果未知）。 */
static lv_err fs_write_impl(lv_store_fs_io *f, const char *name, const uint8_t *buf,
                            size_t len, uint32_t fault_stage)
{
    char    path[FS_PATH_MAX];
    char    tmp[FS_PATH_MAX];
    lv_err  e;
    FILE   *fp;
    bool    ok;

    if (f == NULL || name == NULL || (len > 0u && buf == NULL)) {
        return E_INTERNAL;
    }
    e = fs_path_from_name(f, name, path, sizeof path);
    if (e != LV_OK) {
        return e;
    }
    e = fs_tmp_path(f, tmp, sizeof tmp);
    if (e != LV_OK) {
        return e;
    }
    /* 目标对象的父目录 + 临时目录都要存在。 */
    {
        char dir[FS_PATH_MAX];

        (void)memcpy(dir, tmp, strlen(tmp) + 1u);
        if (!fs_mkdir_parent(f->root, dir)) {
            return E_INTERNAL;
        }
    }
    if (!fs_mkdir_parent(f->root, path)) {
        return E_INTERNAL;
    }
    if (fault_stage == 1u) {
        return E_INTERNAL; /* 注入：写临时文件之前失败（目标从未被触碰） */
    }

    fp = fopen(tmp, "wb");
    if (fp == NULL) {
        return E_INTERNAL;
    }
    ok = fs_write_all(fp, buf, len);
    if (ok) {
        ok = (fflush(fp) == 0);
    }
    if (ok) {
        /* FlushFileBuffers：把「临时文件的数据」在提交前推到磁盘。
         * Windows 没有目录 fsync；目录项持久性由 MoveFileEx 的
         * WRITE_THROUGH 尽力保证（报告 §B「破坏情况」第 1 条登记边界）。 */
        ok = (_commit(_fileno(fp)) == 0);
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        (void)remove(tmp);
        return E_INTERNAL;
    }
    if (fault_stage == 2u) {
        (void)remove(tmp);
        return E_INTERNAL; /* 注入：临时文件已完整写出，但提交前失败 */
    }
    if (fault_stage == 4u) {
        return E_INTERNAL; /* 注入：模拟崩溃 —— 保留 tmp，不提交 */
    }

    /* 原子替换分两条路径（实测见文件头 §2）：
     *   目标存在   -> ReplaceFileA（Windows 的原子替换 API）。目标被读者以
     *                FILE_SHARE_DELETE 打开时仍可替换；MoveFileExA(REPLACE_
     *                EXISTING) 在同场景实测返回 ERROR_ACCESS_DENIED(5)，
     *                故不能用它做「有读者时的覆盖写」。
     *   目标不存在 -> MoveFileExA(无 replace) 直接把临时文件改名为目标。
     * 两个 API 都要求同卷（临时目录在 root/.lvtmp 下，天然同卷）。
     * 极窄竞态（ReplaceFile 报目标不存在、随后改名又撞上目标刚被创建）重试
     * 一次替换；单写者假设下不可达，但重试让实现不依赖该假设。 */
    {
        uint32_t attempt;

        for (attempt = 0u; attempt < 2u; ++attempt) {
            DWORD last;

            if (ReplaceFileA(path, tmp, NULL, REPLACEFILE_WRITE_THROUGH, NULL,
                             NULL)) {
                return LV_OK;
            }
            last = GetLastError();
            if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) {
                if (MoveFileExA(tmp, path, MOVEFILE_WRITE_THROUGH)) {
                    return LV_OK;
                }
                last = GetLastError();
                if (last == ERROR_ALREADY_EXISTS) {
                    continue; /* 目标刚被创建：重试替换路径 */
                }
            }
            break;
        }
        (void)remove(tmp); /* 清理临时文件；目标对象保持原值 */
        return E_INTERNAL;
    }
}

static lv_err fs_write(void *io, const char *name, const uint8_t *buf, size_t len)
{
    lv_store_fs_io *f = (lv_store_fs_io *)io;
    uint32_t        stage = 0u;
    lv_err          e;

    if (f == NULL || name == NULL || (len > 0u && buf == NULL)) {
        return E_INTERNAL;
    }
    f->write_calls += 1u;
    if (f->fail_write_call != 0u && f->write_calls == f->fail_write_call) {
        stage = f->fail_write_stage;
    }
    e = fs_write_impl(f, name, buf, len, stage);
    if (e == LV_OK && stage == 3u) {
        /* 结果未知：对象已经是新内容，但调用方看到失败（IO 契约允许的形态）。 */
        return E_INTERNAL;
    }
    return e;
}

/* ------------------------------------------------------------------ list */

typedef struct {
    const lv_store_fs_io *f;
    const char           *prefix;
    size_t                prefix_len;
    lv_store_list_cb      cb;
    void                 *ctx;
} fs_list_ctx;

static char fs_path_sep(void)
{
    return '/';
}

static bool fs_join(char *dst, size_t cap, const char *dir, const char *leaf)
{
    size_t dl = strlen(dir);
    size_t ll = strlen(leaf);

    if (dl + 1u + ll + 1u > cap) {
        return false;
    }
    (void)memcpy(dst, dir, dl);
    dst[dl] = fs_path_sep();
    (void)memcpy(dst + dl + 1u, leaf, ll + 1u);
    return true;
}

static bool fs_rel_join(char *dst, size_t cap, const char *rel, const char *leaf)
{
    size_t rl = strlen(rel);
    size_t ll = strlen(leaf);

    if (rl == 0u) {
        if (ll + 1u > cap) {
            return false;
        }
        (void)memcpy(dst, leaf, ll + 1u);
        return true;
    }
    if (rl + 1u + ll + 1u > cap) {
        return false;
    }
    (void)memcpy(dst, rel, rl);
    dst[rl] = '/';
    (void)memcpy(dst + rl + 1u, leaf, ll + 1u);
    return true;
}

/* 递归遍历。rel 是已解码的父级对象名（''=root）；abs 是绝对目录路径。
 * 返回 lv_err：LV_OK / 回调的终止码 / E_INTERNAL（路径不可表示）。 */
static lv_err fs_list_dir(fs_list_ctx *c, const char *abs, const char *rel,
                          uint32_t depth)
{
    DIR           *d;
    struct dirent *ent;
    lv_err         rc = LV_OK;

    d = opendir(abs);
    if (d == NULL) {
        return E_INTERNAL;
    }
    while ((ent = readdir(d)) != NULL) {
        char        child_abs[FS_PATH_MAX];
        char        comp[FS_COMP_BUF];
        char        child_rel[FS_NAME_MAX];
        struct stat st;
        size_t      comp_len = 0u;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        if (!fs_join(child_abs, sizeof child_abs, abs, ent->d_name)) {
            continue; /* 深路径/长名：不是可表示对象，跳过（不静默改名） */
        }
        if (!fs_stat(child_abs, &st)) {
            continue;
        }
        if (depth == 0u && S_ISDIR(st.st_mode) && strcmp(ent->d_name, FS_TMP_DIR) == 0) {
            continue; /* 临时区永远不是对象空间 */
        }
        if (!fs_comp_decode(ent->d_name, comp, sizeof comp, &comp_len)) {
            continue; /* 外部条目：不属于对象空间 */
        }
        if (!fs_rel_join(child_rel, sizeof child_rel, rel, comp)) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (depth >= (uint32_t)FS_MAX_DEPTH) {
                continue;
            }
            rc = fs_list_dir(c, child_abs, child_rel, depth + 1u);
            if (rc != LV_OK) {
                (void)closedir(d);
                return rc;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (c->prefix_len == 0u
                || strncmp(child_rel, c->prefix, c->prefix_len) == 0) {
                rc = c->cb(c->ctx, child_rel, (size_t)st.st_size);
                if (rc != LV_OK) {
                    (void)closedir(d);
                    return rc; /* 回调要求终止：原样作为 list 的返回码 */
                }
            }
        }
        /* 其他类型（符号链接/设备）：不属于对象空间，跳过 */
    }
    (void)closedir(d);
    return LV_OK;
}

static lv_err fs_list(void *io, const char *prefix, lv_store_list_cb cb, void *ctx)
{
    lv_store_fs_io *f = (lv_store_fs_io *)io;
    fs_list_ctx     c;

    if (f == NULL || cb == NULL) {
        return E_INTERNAL;
    }
    f->list_calls += 1u;
    if (f->fail_list_call != 0u && f->list_calls == f->fail_list_call) {
        return E_INTERNAL;
    }
    c.f            = f;
    c.prefix       = (prefix == NULL) ? "" : prefix;
    c.prefix_len   = strlen(c.prefix);
    c.cb           = cb;
    c.ctx          = ctx;
    return fs_list_dir(&c, f->root, "", 0u);
}

/* ------------------------------------------------------------------ 统计/注入 */

uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f)
{
    return (f == NULL) ? 0u : f->write_calls;
}

uint32_t lv_store_io_fs_read_calls(const lv_store_fs_io *f)
{
    return (f == NULL) ? 0u : f->read_calls;
}

uint32_t lv_store_io_fs_list_calls(const lv_store_fs_io *f)
{
    return (f == NULL) ? 0u : f->list_calls;
}

void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call, uint32_t stage)
{
    if (f != NULL) {
        f->fail_write_call = call;
        f->fail_write_stage = stage;
    }
}

void lv_store_io_fs_fail_read_at(lv_store_fs_io *f, uint32_t call)
{
    if (f != NULL) {
        f->fail_read_call = call;
    }
}

void lv_store_io_fs_fail_list_at(lv_store_fs_io *f, uint32_t call)
{
    if (f != NULL) {
        f->fail_list_call = call;
    }
}

void lv_store_io_fs_clear_faults(lv_store_fs_io *f)
{
    if (f != NULL) {
        f->fail_write_call = 0u;
        f->fail_write_stage = 0u;
        f->fail_read_call = 0u;
        f->fail_list_call = 0u;
    }
}

uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f)
{
    char          dir[FS_PATH_MAX];
    DIR          *d;
    struct dirent *ent;
    uint32_t      n = 0u;
    int           w;

    if (f == NULL) {
        return 0u;
    }
    w = snprintf(dir, sizeof dir, "%s/%s", f->root, FS_TMP_DIR);
    if (w < 0 || (size_t)w >= sizeof dir) {
        return 0u;
    }
    d = opendir(dir);
    if (d == NULL) {
        return 0u;
    }
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            n += 1u;
        }
    }
    (void)closedir(d);
    return n;
}

/* ------------------------------------------------------------------ 打开 */

const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f)
{
    return (f == NULL) ? NULL : &f->face;
}

const char *lv_store_io_fs_root(const lv_store_fs_io *f)
{
    return (f == NULL) ? NULL : f->root;
}

lv_err lv_store_io_fs_open(lv_arena *a, const char *root, lv_store_fs_io **out)
{
    lv_store_fs_io *f;
    char            abs[FS_PATH_MAX];
    struct stat     st;
    size_t          i;
    size_t          n;

    if (out != NULL) {
        *out = NULL;
    }
    if (a == NULL || root == NULL || out == NULL || root[0] == '\0') {
        return E_INTERNAL;
    }
    if (_fullpath(abs, root, sizeof abs) == NULL) {
        return E_INTERNAL;
    }
    for (i = 0u; abs[i] != '\0'; ++i) {
        if (abs[i] == '\\') {
            abs[i] = '/';
        }
    }
    n = strlen(abs);
    while (n > 1u && abs[n - 1u] == '/') {
        abs[n - 1u] = '\0';
        n -= 1u;
    }
    if (n + 1u > (size_t)FS_WIN_PATH_MAX) {
        return E_INTERNAL; /* 根路径过长：Windows ANSI API 边界 */
    }
    if (!fs_stat(abs, &st) || !S_ISDIR(st.st_mode)) {
        return E_STALE_HANDLE; /* 对象空间（root）不存在 / 不是目录 */
    }

    f = (lv_store_fs_io *)lv_arena_alloc(a, sizeof *f, _Alignof(struct lv_store_fs_io));
    if (f == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(f, 0, sizeof *f);
    (void)memcpy(f->root, abs, n + 1u);
    f->arena = a;
    f->face.read = fs_read;
    f->face.write = fs_write;
    f->face.list = fs_list;
    f->face.self = f;
    *out = f;
    return LV_OK;
}
