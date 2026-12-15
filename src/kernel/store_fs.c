/* Linux object store. Root is a trusted, stable, private directory. Each
 * operation walks descendants by fd, without following symbolic links.
 * Encoding is shared with previous snapshots. Only mutable records replace.
 * E_INTERNAL after publication means uncertain durability: re-read to
 * reconcile. Configure fault injection only while idle: stages1 before
 * staging,2 before publish,3 after publish,4 leave an unpublished temporary
 * inode. */
#define _XOPEN_SOURCE 700
#include "kernel/store_fs.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------------ 常量 */

#define FS_PATH_MAX 1024u /* 单条路径缓冲上限（含 NUL） */
#define FS_ROOT_MAX 512u  /* root 绝对路径上限（含 NUL） */
#define FS_NAME_MAX 512u /* 对象名上限（含 NUL）；超长显式拒绝 */
#define FS_COMP_SAFE_MAX 200u /* 字面量组件长度上限 */
#define FS_COMP_BUF 256u      /* 编码/解码组件缓冲 */
#define FS_MAX_DEPTH 8u /* list 递归深度上限（对象名最多 3 层） */

struct lv_store_fs_io {
  lv_arena *arena;
  lv_store_io face;
  char root[FS_ROOT_MAX]; /* 绝对路径、'/' 分隔、无尾部分隔符 */
  _Atomic uint32_t write_calls;
  _Atomic uint32_t read_calls;
  _Atomic uint32_t list_calls;
  uint32_t fail_write_call;  /* 1 起；0 = 不注入 */
  uint32_t fail_write_stage; /* 1..4，见文件头 §4 */
  uint32_t fail_read_call;
  uint32_t fail_list_call;
  _Atomic uint32_t tmp_seq;
};

/* ------------------------------------------------------------------ 名字编解码
 */

static bool fs_is_lower_alnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/* Windows 保留设备名（大小写不敏感；含扩展名的形式也保留，如 CON.txt）。
 * 比较 '.' 之前的部分。 */
static bool fs_reserved_device(const char *s, size_t n) {
  size_t base = 0u;

  while (base < n && s[base] != '.') {
    ++base;
  }
  if (base == 3u && (memcmp(s, "con", 3u) == 0 || memcmp(s, "prn", 3u) == 0 ||
                     memcmp(s, "aux", 3u) == 0 || memcmp(s, "nul", 3u) == 0)) {
    return true;
  }
  if (base == 4u) {
    const char *tail = s + 3u;

    if ((memcmp(s, "com", 3u) == 0 || memcmp(s, "lpt", 3u) == 0) &&
        (*tail >= '1' && *tail <= '9')) {
      return true;
    }
  }
  return false;
}

/* 字面量形态判定（见文件头 §1）。 */
static bool fs_comp_safe(const char *s, size_t n) {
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

/* 编码：字面量原样；否则 '~' + 每字节两位小写十六进制。返回 false = 缓冲不足。
 */
static bool fs_comp_encode(const char *s, size_t n, char *out, size_t cap,
                           size_t *out_len) {
  static const char hexdig[] = "0123456789abcdef";
  size_t i;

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

static bool fs_hex_val(char c, unsigned *v) {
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
static bool fs_comp_decode(const char *s, char *out, size_t cap,
                           size_t *out_len) {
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
 * < FS_PATH_MAX。失败 E_INTERNAL（显式拒绝，不改名/不截断）。 */
static lv_err fs_path_from_name(const lv_store_fs_io *f, const char *name,
                                char *out, size_t cap) {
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

  unsigned depth = 0;
  while (off < name_len) {
    if (depth++ > FS_MAX_DEPTH)
      return E_INTERNAL;
    size_t comp_len = 0u;
    size_t enc_len = 0u;
    char comp[FS_COMP_BUF];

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
  return LV_OK;
}
uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f) {
  return (f == NULL) ? 0u : f->write_calls;
}

uint32_t lv_store_io_fs_read_calls(const lv_store_fs_io *f) {
  return (f == NULL) ? 0u : f->read_calls;
}

uint32_t lv_store_io_fs_list_calls(const lv_store_fs_io *f) {
  return (f == NULL) ? 0u : f->list_calls;
}

void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call,
                                  uint32_t stage) {
  if (f != NULL) {
    f->fail_write_call = call;
    f->fail_write_stage = stage;
  }
}

void lv_store_io_fs_fail_read_at(lv_store_fs_io *f, uint32_t call) {
  if (f != NULL) {
    f->fail_read_call = call;
  }
}

void lv_store_io_fs_fail_list_at(lv_store_fs_io *f, uint32_t call) {
  if (f != NULL) {
    f->fail_list_call = call;
  }
}

void lv_store_io_fs_clear_faults(lv_store_fs_io *f) {
  if (f != NULL) {
    f->fail_write_call = 0u;
    f->fail_write_stage = 0u;
    f->fail_read_call = 0u;
    f->fail_list_call = 0u;
  }
}

const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f) {
  return (f == NULL) ? NULL : &f->face;
}

const char *lv_store_io_fs_root(const lv_store_fs_io *f) {
  return (f == NULL) ? NULL : f->root;
}

#define DIR_FLAGS (O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | O_RDONLY)

static lv_err parent(lv_store_fs_io *f, const char *name, bool create,
                     char *path, char **leaf, int *out) {
  if (fs_path_from_name(f, name, path, FS_PATH_MAX) != LV_OK)
    return E_INTERNAL;
  int dir = open(f->root, DIR_FLAGS);
  if (dir < 0)
    return E_INTERNAL;
  char *p = path + strlen(f->root) + 1, *slash;
  while ((slash = strchr(p, '/'))) {
    *slash = 0;
    if (create) {
      if (mkdirat(dir, p, 0700) < 0 && errno != EEXIST) {
        close(dir);
        return E_INTERNAL;
      }
      if (fsync(dir) < 0) {
        close(dir);
        return E_INTERNAL;
      }
    }
    int next = openat(dir, p, DIR_FLAGS);
    int err = errno;
    close(dir);
    if (next < 0)
      return !create && err == ENOENT ? E_STALE_HANDLE : E_INTERNAL;
    dir = next;
    p = slash + 1;
  }
  *out = dir;
  *leaf = p;
  return LV_OK;
}

static bool transfer(int fd, uint8_t *dst, const uint8_t *src, size_t len) {
  for (size_t n = 0; n < len;) {
    ssize_t k = dst ? read(fd, dst + n, len - n) : write(fd, src + n, len - n);
    if (k < 0 && errno == EINTR)
      continue;
    if (k <= 0)
      return false;
    n += (size_t)k;
  }
  return true;
}

static lv_err fs_read(void *io, const char *name, uint8_t *buf, size_t cap,
                      size_t *len) {
  lv_store_fs_io *f = io;
  if (!f || !len)
    return E_INTERNAL;
  *len = 0;
  if (++f->read_calls == f->fail_read_call && f->fail_read_call)
    return E_INTERNAL;
  int d;
  char path[FS_PATH_MAX], *leaf;
  lv_err e = parent(f, name, false, path, &leaf, &d);
  if (e != LV_OK)
    return e;
  int fd = openat(d, leaf, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  int err = errno;
  close(d);
  if (fd < 0)
    return err == ENOENT ? E_STALE_HANDLE : E_INTERNAL;
  struct stat st;
  if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
      (uintmax_t)st.st_size > SIZE_MAX)
    e = E_INTERNAL;
  else {
    *len = (size_t)st.st_size;
    if (buf && cap) {
      if (cap < *len)
        e = E_ARENA_FULL;
      else if (!transfer(fd, buf, NULL, *len))
        e = E_INTERNAL;
    }
  }
  close(fd);
  return e;
}

static bool same(int d, const char *leaf, const uint8_t *data, size_t len) {
  int fd = openat(d, leaf, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0)
    return false;
  struct stat st;
  bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
            (uintmax_t)st.st_size == len;
  uint8_t buf[4096];
  for (size_t n = 0; ok && n < len;) {
    size_t count = len - n < sizeof buf ? len - n : sizeof buf;
    ok = transfer(fd, buf, NULL, count) && memcmp(data + n, buf, count) == 0;
    n += count;
  }
  close(fd);
  return ok;
}

static lv_err publish(void *io, const char *name, const uint8_t *buf,
                      size_t len, bool exclusive) {
  lv_store_fs_io *f = io;
  if (!f || !name || (len && !buf))
    return E_INTERNAL;
  unsigned stage =
      (++f->write_calls == f->fail_write_call) ? f->fail_write_stage : 0;
  int d, fd = -1;
  char path[FS_PATH_MAX], *leaf, tmp[80];
  if (stage == 1 || parent(f, name, true, path, &leaf, &d) != LV_OK)
    return E_INTERNAL;
  for (unsigned i = 0; i < 128; ++i) {
    snprintf(tmp, sizeof tmp, ".lvtmp.%ld.%u", (long)getpid(), ++f->tmp_seq);
    fd = openat(d, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST)
      break;
  }
  if (fd < 0) {
    close(d);
    return E_INTERNAL;
  }
  bool ok = transfer(fd, NULL, buf, len) && fsync(fd) == 0;
  if (close(fd) < 0 || stage == 2 || stage == 4)
    ok = false;
  bool immutable = exclusive || !strncmp(name, "outbox/", 7) ||
                   !strncmp(name, "segments/", 9) ||
                   !strncmp(name, "types-snapshot/", 15);
  if (ok && immutable)
    ok = linkat(d, tmp, d, leaf, 0) == 0 ||
         (!exclusive && errno == EEXIST && same(d, leaf, buf, len));
  else if (ok)
    ok = renameat(d, tmp, d, leaf) == 0;
  if (stage != 4 && (immutable || !ok) && unlinkat(d, tmp, 0) < 0)
    ok = false;
  if (fsync(d) < 0)
    ok = false;
  close(d);
  return ok && stage != 3 ? LV_OK : E_INTERNAL;
}

static lv_err fs_write(void *io, const char *name, const uint8_t *buf,
                       size_t len) {
  return publish(io, name, buf, len, false);
}
lv_err lv_store_io_fs_claim(lv_store_fs_io *f, const char *name,
                            const uint8_t *buf, size_t len) {
  if (!name || strncmp(name, "outbox/", 7))
    return E_OUT_OF_SCOPE;
  return publish(f, name, buf, len, true);
}

/* Takes ownership of fd. Skip noncanonical external names, including staging
 * files. */
static lv_err walk(int fd, const char *base, unsigned depth, const char *prefix,
                   lv_store_list_cb cb, void *ctx, uint32_t *temps) {
  if (fd < 0)
    return E_INTERNAL;
  DIR *dir = fdopendir(fd);
  if (!dir) {
    close(fd);
    return E_INTERNAL;
  }
  lv_err rc = LV_OK;
  while (rc == LV_OK) {
    errno = 0;
    struct dirent *ent = readdir(dir);
    if (!ent) {
      if (errno)
        rc = E_INTERNAL;
      break;
    }
    const char *s = ent->d_name;
    if (!strncmp(s, ".lvtmp.", 7)) {
      if (temps)
        ++*temps;
      continue;
    }
    char comp[FS_COMP_BUF], encoded[FS_COMP_BUF], name[FS_NAME_MAX];
    size_t n, k;
    if (!fs_comp_decode(s, comp, sizeof comp, &n) || !n || !strcmp(comp, ".") ||
        !strcmp(comp, "..") ||
        !fs_comp_encode(comp, n, encoded, sizeof encoded, &k) ||
        k > FS_COMP_SAFE_MAX || strcmp(s, encoded))
      continue;
    int size =
        snprintf(name, sizeof name, "%s%s%s", base, *base ? "/" : "", comp);
    if (size < 0 || (size_t)size >= sizeof name) {
      rc = E_INTERNAL;
      break;
    }
    struct stat st;
    if (fstatat(fd, s, &st, AT_SYMLINK_NOFOLLOW) < 0) {
      rc = E_INTERNAL;
      break;
    }
    if (S_ISDIR(st.st_mode) && depth < FS_MAX_DEPTH)
      rc = walk(openat(fd, s, DIR_FLAGS), name, depth + 1, prefix, cb, ctx,
                temps);
    else if (S_ISREG(st.st_mode) && cb &&
             !strncmp(name, prefix, strlen(prefix)))
      rc = cb(ctx, name, st.st_size);
  }
  closedir(dir);
  return rc;
}

static lv_err fs_list(void *io, const char *prefix, lv_store_list_cb cb,
                      void *ctx) {
  lv_store_fs_io *f = io;
  if (!f || !cb)
    return E_INTERNAL;
  if (++f->list_calls == f->fail_list_call && f->fail_list_call)
    return E_INTERNAL;
  return walk(open(f->root, DIR_FLAGS), "", 0, prefix ? prefix : "", cb, ctx,
              NULL);
}
uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f) {
  uint32_t n = 0;
  if (f && walk(open(f->root, DIR_FLAGS), "", 0, "", NULL, NULL, &n) != LV_OK)
    return UINT32_MAX;
  return n;
}

lv_err lv_store_io_fs_open(lv_arena *a, const char *root,
                           lv_store_fs_io **out) {
  if (out)
    *out = NULL;
  if (!a || !root || !*root || !out)
    return E_INTERNAL;
  char path[PATH_MAX];
  if (!realpath(root, path))
    return errno == ENOENT ? E_STALE_HANDLE : E_INTERNAL;
  if (strlen(path) >= FS_ROOT_MAX)
    return E_INTERNAL;
  int d = open(path, DIR_FLAGS);
  if (d < 0)
    return errno == ENOTDIR ? E_STALE_HANDLE : E_INTERNAL;
  close(d);
  lv_store_fs_io *f = lv_arena_alloc(a, sizeof *f, _Alignof(lv_store_fs_io));
  if (!f)
    return E_ARENA_FULL;
  memset(f, 0, sizeof *f);
  memcpy(f->root, path, strlen(path) + 1);
  f->arena = a;
  f->face = (lv_store_io){
      .read = fs_read, .write = fs_write, .list = fs_list, .self = f};
  *out = f;
  return LV_OK;
}
