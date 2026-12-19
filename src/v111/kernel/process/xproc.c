/* lv-MPS v1.11 implementation: cross-process transport supply
 * (lvmps_xproc_*, M6c process.h).
 *
 * Real Unix-domain SOCK_SEQPACKET channels with an explicit little-endian
 * LVMPS-XF wire codec and SCM_RIGHTS descriptor passing. C struct layout is
 * never the wire format and no pointer is transferred. Sender identity on the
 * receive side is derived from SO_PEERCRED (/proc/<pid>/stat start identity)
 * plus the per-runtime peer registration written by listen/connect - never
 * from a claim in the payload. LV_OK from send means accepted by the
 * transport, not executed.
 *
 * Peer registration files live next to the socket path
 * (<socket>.peer.<pid>.<starttime>). The directory is the operator-provided
 * runtime directory; it must not be writable by unrelated principals.
 *
 * ASCII-only. C17 / Linux.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "internal/process/process_internal.h"

#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define XP_COMPONENT "lvmps.kernel.xproc"
#define XP_COMPONENT_VERSION 1u

#define XP_HDR_BASE 160u
#define XP_FD_META_BYTES 64u
#define XP_FD_META_OFF 160u
#define XP_HDR_BYTES (XP_HDR_BASE + LVMPS_XPROC_MAX_FDS * XP_FD_META_BYTES)
#define XP_REG_BYTES 88u
#define XP_REG_MAGIC "LVMPS-PR"
#define XP_REG_VERSION 1u
#define XP_PATH_BUF 320u

struct lv_xproc_channel {
    int fd;
    int listening;
    int connected;
    pthread_mutex_t lock;
    lv_process_identity local;
    lv_process_identity peer;
    int have_peer;
    char socket_path[LVMPS_XPROC_PATH_MAX + 1u];
    uint32_t max_payload;
    uint32_t max_frames;
    uint64_t next_message_id;
    uint8_t *rxbuf;
    size_t rxcap;
    lv_channel_frame rxframe;
    int rx_valid;
};

static lv_err xp_fail(lv_diag *diag, lv_err status, lv_reason reason,
                      const char *detail)
{
    if (diag != NULL) {
        diag->status = status;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = 0u;
        diag->component_version = XP_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = XP_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return status;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void wr64(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static uint64_t xp_fnv_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

#define XP_FNV_OFFSET UINT64_C(14695981039346656037)

static bool xp_identity_ok(const lv_process_identity *id)
{
    if (id == NULL) {
        return false;
    }
    if (id->struct_size != (uint32_t)sizeof(*id)) {
        return false;
    }
    if (id->role < (uint32_t)LV_PROCESS_ROLE_STAGE0 ||
        id->role > (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER) {
        return false;
    }
    if (id->issuance_domain == 0u || id->boot_generation == 0u ||
        id->pid <= 0 || id->start_time == 0u) {
        return false;
    }
    if (id->flags != 0u || id->reserved != 0u) {
        return false;
    }
    return true;
}

static bool xp_proc_start_time(int64_t pid, uint64_t *out)
{
    char path[64];
    char buf[2048];
    FILE *f;
    size_t n;
    char *rp;
    char *p;
    int field;
    unsigned long long v;
    if (pid <= 0 || out == NULL) {
        return false;
    }
    (void)snprintf(path, sizeof(path), "/proc/%lld/stat", (long long)pid);
    f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    (void)fclose(f);
    if (n == 0u) {
        return false;
    }
    buf[n] = '\0';
    rp = strrchr(buf, ')');
    if (rp == NULL || rp[1] != ' ') {
        return false;
    }
    p = rp + 2;
    for (field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (p == NULL) {
            return false;
        }
        ++p;
    }
    v = strtoull(p, NULL, 10);
    if (v == 0u) {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

static void xp_reg_path(const char *socket_path, int64_t pid, uint64_t start_time,
                        char *out, size_t cap)
{
    (void)snprintf(out, cap, "%s.peer.%lld.%llu", socket_path, (long long)pid,
                   (unsigned long long)start_time);
}

static unsigned g_xp_tmp_seq;

static bool xp_register_peer(const char *socket_path, const lv_process_identity *id)
{
    uint8_t buf[XP_REG_BYTES];
    char path[XP_PATH_BUF];
    char tmp[XP_PATH_BUF + 48];
    int fd;
    ssize_t w;
    if (!xp_identity_ok(id) || socket_path == NULL || socket_path[0] == '\0') {
        return false;
    }
    memset(buf, 0, sizeof(buf));
    memcpy(buf, XP_REG_MAGIC, 8u);
    wr32(buf + 8, XP_REG_VERSION);
    wr32(buf + 12, id->role);
    wr64(buf + 16, id->issuance_domain);
    wr64(buf + 24, id->boot_generation);
    wr64(buf + 32, (uint64_t)id->pid);
    wr64(buf + 40, id->start_time);
    wr64(buf + 48, id->control_generation);
    wr64(buf + 56, id->instance_generation);
    wr32(buf + 64, id->flags);
    wr32(buf + 68, id->evidence.kind);
    wr32(buf + 72, id->evidence.version);
    wr64(buf + 76, id->evidence.digest);
    wr32(buf + 84, id->reserved);
    xp_reg_path(socket_path, id->pid, id->start_time, path, sizeof(path));
    /* Publish the complete record atomically: the final path only appears via
     * rename, so a concurrent accept never observes a partial registration. */
    {
        unsigned seq = __atomic_fetch_add(&g_xp_tmp_seq, 1u, __ATOMIC_RELAXED);
        (void)snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%u", path, (long)getpid(), seq);
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    w = write(fd, buf, sizeof(buf));
    if (w != (ssize_t)sizeof(buf) || close(fd) != 0) {
        (void)unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    return true;
}

/* Internal helper (internal/process/process_internal.h): publish this
 * process's transport identity record for the runtime socket path. Used by
 * listen/connect/accept and by the deterministic peer-registration race test. */
int lvmps_xproc_register_identity(const char *socket_path,
                                  const lv_process_identity *id)
{
    return xp_register_peer(socket_path, id) ? 1 : 0;
}

static bool xp_lookup_peer(const char *socket_path, int64_t pid,
                           uint64_t start_time, lv_process_identity *out)
{
    uint8_t buf[XP_REG_BYTES];
    char path[XP_PATH_BUF];
    int fd;
    ssize_t n;
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    xp_reg_path(socket_path, pid, start_time, path, sizeof(path));
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    n = read(fd, buf, sizeof(buf));
    (void)close(fd);
    if (n != (ssize_t)sizeof(buf)) {
        return false;
    }
    if (memcmp(buf, XP_REG_MAGIC, 8u) != 0 || rd32(buf + 8) != XP_REG_VERSION) {
        return false;
    }
    id.role = rd32(buf + 12);
    id.issuance_domain = rd64(buf + 16);
    id.boot_generation = rd64(buf + 24);
    id.pid = (int64_t)rd64(buf + 32);
    id.start_time = rd64(buf + 40);
    id.control_generation = rd64(buf + 48);
    id.instance_generation = rd64(buf + 56);
    id.flags = rd32(buf + 64);
    id.evidence.kind = rd32(buf + 68);
    id.evidence.version = rd32(buf + 72);
    id.evidence.digest = rd64(buf + 76);
    id.reserved = rd32(buf + 84);
    if (!xp_identity_ok(&id)) {
        return false;
    }
    if (id.pid != pid || id.start_time != start_time) {
        return false;
    }
    *out = id;
    return true;
}

static bool xp_resolve_peer(const char *socket_path, int64_t pid,
                            lv_process_identity *out)
{
    uint64_t st = 0u;
    lv_process_identity id;
    if (!xp_proc_start_time(pid, &st)) {
        return false;
    }
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    if (!xp_lookup_peer(socket_path, pid, st, &id)) {
        return false;
    }
    *out = id;
    return true;
}

/* Fallback for a peer that exited right after connect(): its /proc start
 * identity is gone, but the registration record (which contains pid and
 * start_time) remains. Accept only a single unambiguous valid record for
 * this pid; multiple/stale candidates fail closed. */
static bool xp_lookup_peer_by_pid(const char *socket_path, int64_t pid,
                                  lv_process_identity *out)
{
    char prefix[XP_PATH_BUF + 48];
    char dir[XP_PATH_BUF];
    char *slash;
    DIR *d;
    struct dirent *de;
    size_t plen;
    lv_process_identity found;
    int count = 0;
    if (socket_path == NULL || out == NULL) {
        return false;
    }
    (void)snprintf(prefix, sizeof(prefix), "%s.peer.%lld.", socket_path,
                   (long long)pid);
    plen = strlen(prefix);
    (void)snprintf(dir, sizeof(dir), "%s", socket_path);
    slash = strrchr(dir, '/');
    if (slash == NULL) {
        (void)snprintf(dir, sizeof(dir), ".");
    } else if (slash == dir) {
        dir[1] = '\0';
    } else {
        *slash = '\0';
    }
    d = opendir(dir);
    if (d == NULL) {
        return false;
    }
    memset(&found, 0, sizeof(found));
    while ((de = readdir(d)) != NULL) {
        const char *suf;
        char *endp = NULL;
        unsigned long long st;
        lv_process_identity cand;
        if (strncmp(de->d_name, prefix, plen) != 0) {
            continue;
        }
        suf = de->d_name + plen;
        if (*suf < '0' || *suf > '9') {
            continue;
        }
        st = strtoull(suf, &endp, 10);
        if (endp == NULL || *endp != '\0' || st == 0u) {
            continue;
        }
        memset(&cand, 0, sizeof(cand));
        if (xp_lookup_peer(socket_path, pid, (uint64_t)st, &cand)) {
            found = cand;
            count += 1;
        }
    }
    (void)closedir(d);
    if (count != 1) {
        return false;
    }
    *out = found;
    return true;
}

static bool xp_config_ok(const lv_xproc_config *cfg)
{
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u) {
        return false;
    }
    if (cfg->socket_path == NULL || cfg->socket_path[0] == '\0') {
        return false;
    }
    if (strnlen(cfg->socket_path, LVMPS_XPROC_PATH_MAX + 1u) >
        LVMPS_XPROC_PATH_MAX) {
        return false;
    }
    if (!xp_identity_ok(&cfg->local)) {
        return false;
    }
    if (cfg->max_payload == 0u || cfg->max_payload > LVMPS_XPROC_MAX_PAYLOAD) {
        return false;
    }
    if (cfg->max_frames == 0u || cfg->reserved != 0u) {
        return false;
    }
    return true;
}

static lv_xproc_channel *xp_channel_new(const lv_xproc_config *cfg, int fd,
                                        int listening)
{
    lv_xproc_channel *ch = (lv_xproc_channel *)calloc(1u, sizeof(*ch));
    if (ch == NULL) {
        return NULL;
    }
    ch->fd = fd;
    ch->listening = listening;
    ch->local = cfg->local;
    (void)snprintf(ch->socket_path, sizeof(ch->socket_path), "%s",
                   cfg->socket_path);
    ch->max_payload = cfg->max_payload;
    ch->max_frames = cfg->max_frames;
    ch->next_message_id = 1u;
    ch->rxcap = (size_t)XP_HDR_BYTES + (size_t)cfg->max_payload;
    ch->rxbuf = (uint8_t *)malloc(ch->rxcap);
    if (ch->rxbuf == NULL) {
        free(ch);
        return NULL;
    }
    (void)pthread_mutex_init(&ch->lock, NULL);
    return ch;
}

lv_err lvmps_xproc_listen(const lv_xproc_config *cfg, lv_xproc_channel **out,
                          lv_diag *diag)
{
    struct sockaddr_un sa;
    lv_xproc_channel *ch;
    int fd;
    if (out == NULL) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    *out = NULL;
    if (!xp_config_ok(cfg) || cfg->backlog == 0u) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    if (strlen(cfg->socket_path) >= sizeof(sa.sun_path)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    (void)snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", cfg->socket_path);
    (void)unlink(cfg->socket_path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        (void)close(fd);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    if (listen(fd, (int)cfg->backlog) != 0) {
        (void)close(fd);
        (void)unlink(cfg->socket_path);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    ch = xp_channel_new(cfg, fd, 1);
    if (ch == NULL) {
        (void)close(fd);
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_CAPACITY);
    }
    if (!xp_register_peer(cfg->socket_path, &cfg->local)) {
        (void)close(fd);
        (void)unlink(cfg->socket_path);
        free(ch->rxbuf);
        free(ch);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    *out = ch;
    return LV_OK;
}

lv_err lvmps_xproc_connect(const lv_xproc_config *cfg, lv_xproc_channel **out,
                           lv_diag *diag)
{
    struct sockaddr_un sa;
    lv_xproc_channel *ch;
    int fd;
    int rc;
    if (out == NULL) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    *out = NULL;
    if (!xp_config_ok(cfg)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    if (strlen(cfg->socket_path) >= sizeof(sa.sun_path)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    (void)snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", cfg->socket_path);
    do {
        rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        (void)close(fd);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_CLOSED);
    }
    ch = xp_channel_new(cfg, fd, 0);
    if (ch == NULL) {
        (void)close(fd);
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_CAPACITY);
    }
    ch->connected = 1;
    /* Resolve the peer before registering this process's own identity: in a
     * same-process pair both peers share pid/start_time, so registering first
     * would overwrite the listener's registration the client is resolving. */
    {
        struct ucred cred;
        socklen_t clen = (socklen_t)sizeof(cred);
        memset(&cred, 0, sizeof(cred));
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 ||
            clen != (socklen_t)sizeof(cred) ||
            !xp_resolve_peer(cfg->socket_path, (int64_t)cred.pid, &ch->peer)) {
            (void)close(fd);
            free(ch->rxbuf);
            free(ch);
            return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           LVMPS_XPROC_DETAIL_PEER);
        }
        ch->have_peer = 1;
    }
    if (!xp_register_peer(cfg->socket_path, &cfg->local)) {
        (void)close(fd);
        free(ch->rxbuf);
        free(ch);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    *out = ch;
    return LV_OK;
}

lv_err lvmps_xproc_accept(lv_xproc_channel *listener,
                          lv_xproc_channel **out_peer,
                          lv_process_identity *out_peer_identity,
                          lv_diag *diag)
{
    int fd;
    lv_xproc_channel *ch;
    lv_xproc_config cfg;
    struct ucred cred;
    socklen_t clen;
    lv_process_identity peer;
    if (listener == NULL || out_peer == NULL || out_peer_identity == NULL ||
        listener->listening == 0) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    *out_peer = NULL;
    memset(out_peer_identity, 0, sizeof(*out_peer_identity));
    do {
        fd = accept4(listener->fd, NULL, NULL, SOCK_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return xp_fail(diag, errno == EAGAIN || errno == EWOULDBLOCK
                                   ? LV_E_NOT_READY : LV_E_NOT_READY,
                       LV_REASON_NOT_READY, LVMPS_XPROC_DETAIL_IO);
    }
    memset(&cred, 0, sizeof(cred));
    clen = (socklen_t)sizeof(cred);
    memset(&peer, 0, sizeof(peer));
    peer.struct_size = (uint32_t)sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 ||
        clen != (socklen_t)sizeof(cred)) {
        (void)close(fd);
        return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_XPROC_DETAIL_PEER);
    }
    {
        /* The kernel can hand a queued connection to accept() before the
         * connecting thread returns from connect() and publishes its peer
         * registration. Wait (bounded) for that registration instead of
         * misclassifying a real peer as unknown; only a peer that never
         * registers is rejected with xproc.peer. */
        uint64_t st = 0u;
        uint32_t waited_us = 0u;
        int resolved = 0;
        const uint32_t limit_us = 2000000u;
        if (xp_proc_start_time((int64_t)cred.pid, &st)) {
            for (;;) {
                if (xp_lookup_peer(listener->socket_path, (int64_t)cred.pid, st,
                                   &peer)) {
                    resolved = 1;
                    break;
                }
                if (waited_us >= limit_us) {
                    break;
                }
                {
                    struct timespec ts;
                    ts.tv_sec = 0;
                    ts.tv_nsec = 2000000L;
                    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
                    }
                }
                waited_us += 2000u;
            }
        }
        if (!resolved) {
            resolved = xp_lookup_peer_by_pid(listener->socket_path,
                                             (int64_t)cred.pid, &peer) ? 1 : 0;
        }
        if (!resolved) {
            (void)close(fd);
            return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                           LVMPS_XPROC_DETAIL_PEER);
        }
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.socket_path = listener->socket_path;
    cfg.local = listener->local;
    cfg.max_payload = listener->max_payload;
    cfg.max_frames = listener->max_frames;
    ch = xp_channel_new(&cfg, fd, 0);
    if (ch == NULL) {
        (void)close(fd);
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_CAPACITY);
    }
    ch->connected = 1;
    ch->peer = peer;
    ch->have_peer = 1;
    (void)xp_register_peer(ch->socket_path, &ch->local);
    *out_peer = ch;
    *out_peer_identity = peer;
    return LV_OK;
}

lv_err lvmps_xproc_local_identity(const lv_xproc_channel *channel,
                                  lv_process_identity *out)
{
    if (channel == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    *out = channel->local;
    return LV_OK;
}

static lv_err xp_encode_header(const lv_xproc_channel *ch,
                               const lv_channel_frame *frame,
                               const lv_xproc_fd_grant *fds, uint32_t fd_count,
                               uint64_t message_id, uint8_t *hdr)
{
    uint32_t i;
    uint64_t h;
    memset(hdr, 0, XP_HDR_BYTES);
    memcpy(hdr, LVMPS_XPROC_WIRE_MAGIC, 8u);
    wr32(hdr + 8, LVMPS_XPROC_WIRE_VERSION);
    wr32(hdr + 12, frame->codec_version);
    wr32(hdr + 16, frame->kind);
    wr32(hdr + 20, frame->flags);
    wr64(hdr + 24, message_id);
    wr64(hdr + 32, frame->reply_to);
    wr64(hdr + 40, frame->op.issuance_domain);
    wr64(hdr + 48, frame->op.boot_generation);
    wr64(hdr + 56, frame->op.sequence);
    wr64(hdr + 64, frame->target.realm);
    wr64(hdr + 72, frame->target.instance);
    wr64(hdr + 80, frame->target.generation);
    wr64(hdr + 88, frame->target_generation);
    wr64(hdr + 96, frame->auth_ref);
    wr64(hdr + 104, frame->deadline.ns);
    wr64(hdr + 112, frame->deadline.boot_generation);
    wr64(hdr + 120, ch->local.issuance_domain);
    wr64(hdr + 128, ch->local.boot_generation);
    wr32(hdr + 136, frame->payload_kind);
    wr32(hdr + 140, fd_count);
    wr32(hdr + 144, (uint32_t)frame->payload.len);
    wr32(hdr + 148, 0u);
    for (i = 0u; i < fd_count; ++i) {
        uint8_t *m = hdr + XP_FD_META_OFF + i * XP_FD_META_BYTES;
        wr32(m + 0, fds[i].kind);
        wr32(m + 4, fds[i].flags);
        wr64(m + 8, fds[i].expected_id);
        wr64(m + 16, fds[i].expected_generation);
        wr32(m + 24, fds[i].has_digest);
        wr32(m + 28, 0u);
        memcpy(m + 32, fds[i].digest.bytes, LVMPS_DIGEST_BYTES);
    }
    h = xp_fnv_update(XP_FNV_OFFSET, hdr, 152u);
    h = xp_fnv_update(h, frame->payload.ptr, frame->payload.len);
    wr64(hdr + 152, h);
    return LV_OK;
}

lv_err lvmps_xproc_send(lv_xproc_channel *channel,
                        const lv_channel_frame *frame,
                        const lv_xproc_fd_grant *fds, uint32_t fd_count,
                        uint64_t *out_message_id, lv_diag *diag)
{
    uint8_t *hdr = NULL;
    struct iovec iov[2];
    struct msghdr msg;
    struct cmsghdr *cm;
    uint8_t cbuf[CMSG_SPACE(sizeof(int) * LVMPS_XPROC_MAX_FDS)];
    uint32_t i;
    uint64_t message_id;
    ssize_t n;
    lv_err err;
    if (channel == NULL || frame == NULL || out_message_id == NULL ||
        (fd_count > 0u && fds == NULL)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    if (channel->listening != 0 || channel->connected == 0) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_CLOSED);
    }
    if (frame->frame_version != LVMPS_CHANNEL_FRAME_VERSION ||
        frame->flags > 0xFFFFu) {
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_XPROC_DETAIL_VERSION);
    }
    if (frame->codec_version != LVMPS_CODEC_VERSION) {
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_XPROC_DETAIL_CODEC);
    }
    if (frame->sender_issuance_domain != 0u &&
        frame->sender_issuance_domain != channel->local.issuance_domain) {
        return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_XPROC_DETAIL_SENDER_MISMATCH);
    }
    if (frame->sender_boot_generation != 0u &&
        frame->sender_boot_generation != channel->local.boot_generation) {
        return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_XPROC_DETAIL_SENDER_MISMATCH);
    }
    if (!lvmps_cell_id_valid(frame->target) || frame->target_generation == 0u ||
        !lvmps_op_id_valid(frame->op)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    if (frame->deadline.boot_generation != channel->local.boot_generation) {
        return xp_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       LVMPS_XPROC_DETAIL_DEADLINE);
    }
    {
        lv_mono_time now;
        if (lvmps_clock_mono(&now) != LV_OK) {
            return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_XPROC_DETAIL_IO);
        }
        if (now.boot_generation != frame->deadline.boot_generation ||
            now.ns >= frame->deadline.ns) {
            return xp_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           LVMPS_XPROC_DETAIL_DEADLINE);
        }
    }
    if (frame->payload.len > (size_t)channel->max_payload ||
        frame->payload.len > (size_t)LVMPS_XPROC_MAX_PAYLOAD ||
        (frame->payload.len > 0u && frame->payload.ptr == NULL)) {
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_XPROC_DETAIL_PAYLOAD);
    }
    if (fd_count > LVMPS_XPROC_MAX_FDS) {
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_FD_CAPACITY);
    }
    for (i = 0u; i < fd_count; ++i) {
        if (fds[i].struct_size != (uint32_t)sizeof(fds[i]) || fds[i].fd < 0 ||
            fds[i].kind < (uint32_t)LV_FD_GRANT_CONTROL_ENDPOINT ||
            fds[i].kind > (uint32_t)LV_FD_GRANT_OTHER || fds[i].flags != 0u ||
            fds[i].has_digest > 1u) {
            return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_XPROC_DETAIL_ARGS);
        }
    }
    if (frame->payload.len > SIZE_MAX - XP_HDR_BYTES) {
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_XPROC_DETAIL_PAYLOAD);
    }
    hdr = (uint8_t *)calloc(1u, XP_HDR_BYTES);
    if (hdr == NULL) {
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_CAPACITY);
    }
    message_id = channel->next_message_id;
    err = xp_encode_header(channel, frame, fds, fd_count, message_id, hdr);
    if (err != LV_OK) {
        free(hdr);
        return err;
    }
    memset(&msg, 0, sizeof(msg));
    iov[0].iov_base = hdr;
    iov[0].iov_len = XP_HDR_BYTES;
    iov[1].iov_base = (void *)frame->payload.ptr;
    iov[1].iov_len = frame->payload.len;
    msg.msg_iov = iov;
    msg.msg_iovlen = frame->payload.len > 0u ? 2u : 1u;
    if (fd_count > 0u) {
        memset(cbuf, 0, sizeof(cbuf));
        msg.msg_control = cbuf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * fd_count);
        cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * fd_count);
        memcpy(CMSG_DATA(cm), &fds[0].fd, sizeof(int));
        for (i = 1u; i < fd_count; ++i) {
            memcpy((uint8_t *)CMSG_DATA(cm) + sizeof(int) * i, &fds[i].fd,
                   sizeof(int));
        }
    }
    do {
        n = sendmsg(channel->fd, &msg, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        free(hdr);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       errno == EPIPE || errno == ECONNRESET || errno == ENOTCONN
                           ? LVMPS_XPROC_DETAIL_CLOSED
                           : LVMPS_XPROC_DETAIL_IO);
    }
    free(hdr);
    if ((size_t)n != (size_t)XP_HDR_BYTES + frame->payload.len) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    channel->next_message_id = message_id + 1u;
    *out_message_id = message_id;
    return LV_OK;
}

static void xp_close_fds(int *fds, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (fds[i] >= 0) {
            (void)close(fds[i]);
        }
    }
}

lv_err lvmps_xproc_receive(lv_xproc_channel *channel,
                           const lv_channel_frame **out_frame,
                           lv_xproc_fd_grant *out_fds, uint32_t fd_cap,
                           uint32_t *out_fd_count,
                           lv_process_identity *out_sender,
                           lv_diag *diag)
{
    struct msghdr msg;
    struct iovec iov;
    struct cmsghdr *cm;
    uint8_t cbuf[CMSG_SPACE(sizeof(int) * (LVMPS_XPROC_MAX_FDS + 8u))];
    int got[LVMPS_XPROC_MAX_FDS + 8u];
    uint32_t gotn = 0u;
    ssize_t n;
    uint32_t payload_len;
    uint32_t fd_count;
    uint32_t i;
    uint64_t h;
    lv_channel_frame *f;
    if (channel == NULL || out_frame == NULL || out_sender == NULL ||
        (out_fds == NULL && fd_cap > 0u)) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    *out_frame = NULL;
    if (out_fd_count != NULL) {
        *out_fd_count = 0u;
    }
    if (channel->listening != 0 || channel->connected == 0) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_CLOSED);
    }
    memset(&msg, 0, sizeof(msg));
    iov.iov_base = channel->rxbuf;
    iov.iov_len = channel->rxcap;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1u;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);
    do {
        n = recvmsg(channel->fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    } while (n < 0 && errno == EINTR);
    for (cm = CMSG_FIRSTHDR(&msg); cm != NULL; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            size_t bytes = cm->cmsg_len - CMSG_LEN(0);
            uint32_t cnt = (uint32_t)(bytes / sizeof(int));
            uint32_t j;
            const int *rf = (const int *)(void *)CMSG_DATA(cm);
            for (j = 0u; j < cnt; ++j) {
                if (gotn < (uint32_t)(sizeof(got) / sizeof(got[0]))) {
                    got[gotn++] = rf[j];
                } else {
                    (void)close(rf[j]);
                }
            }
        }
    }
    if (n < 0) {
        xp_close_fds(got, gotn);
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, NULL);
        }
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_CLOSED);
    }
    if (n == 0) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_CLOSED);
    }
    if ((msg.msg_flags & MSG_TRUNC) != 0 || (size_t)n < XP_HDR_BASE) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_XPROC_DETAIL_MALFORMED);
    }
    if (memcmp(channel->rxbuf, LVMPS_XPROC_WIRE_MAGIC, 8u) != 0) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_XPROC_DETAIL_WIRE);
    }
    if (rd32(channel->rxbuf + 8) != LVMPS_XPROC_WIRE_VERSION) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_XPROC_DETAIL_VERSION);
    }
    if (rd32(channel->rxbuf + 12) != LVMPS_CODEC_VERSION) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_XPROC_DETAIL_CODEC);
    }
    fd_count = rd32(channel->rxbuf + 140);
    payload_len = rd32(channel->rxbuf + 144);
    if (fd_count > LVMPS_XPROC_MAX_FDS ||
        (size_t)n != (size_t)XP_HDR_BYTES + (size_t)payload_len ||
        payload_len > channel->max_payload) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       payload_len > channel->max_payload
                           ? LVMPS_XPROC_DETAIL_PAYLOAD
                           : LVMPS_XPROC_DETAIL_MALFORMED);
    }
    {
        uint64_t stored = rd64(channel->rxbuf + 152);
        uint8_t saved[8];
        memcpy(saved, channel->rxbuf + 152, 8u);
        memset(channel->rxbuf + 152, 0, 8u);
        h = xp_fnv_update(XP_FNV_OFFSET, channel->rxbuf, 152u);
        h = xp_fnv_update(h, channel->rxbuf + XP_HDR_BYTES, payload_len);
        memcpy(channel->rxbuf + 152, saved, 8u);
        if (h != stored) {
            xp_close_fds(got, gotn);
            return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_XPROC_DETAIL_MALFORMED);
        }
    }
    if (fd_count != gotn) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_XPROC_DETAIL_FD);
    }
    if (fd_count > fd_cap) {
        xp_close_fds(got, gotn);
        if (out_fds != NULL) {
            for (i = 0u; i < fd_cap; ++i) {
                out_fds[i].fd = -1;
            }
        }
        return xp_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_XPROC_DETAIL_FD_CAPACITY);
    }
    if (!channel->have_peer) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_XPROC_DETAIL_PEER);
    }
    if (rd64(channel->rxbuf + 120) != channel->peer.issuance_domain ||
        rd64(channel->rxbuf + 128) != channel->peer.boot_generation) {
        xp_close_fds(got, gotn);
        return xp_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                       LVMPS_XPROC_DETAIL_SENDER_MISMATCH);
    }
    {
        lv_mono_time now;
        uint64_t d_ns = rd64(channel->rxbuf + 104);
        uint64_t d_boot = rd64(channel->rxbuf + 112);
        if (d_boot != channel->local.boot_generation || d_ns == 0u) {
            xp_close_fds(got, gotn);
            return xp_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           LVMPS_XPROC_DETAIL_DEADLINE);
        }
        if (lvmps_clock_mono(&now) != LV_OK) {
            xp_close_fds(got, gotn);
            return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_XPROC_DETAIL_IO);
        }
        if (now.boot_generation != d_boot || now.ns >= d_ns) {
            xp_close_fds(got, gotn);
            return xp_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           LVMPS_XPROC_DETAIL_DEADLINE);
        }
    }
    f = &channel->rxframe;
    memset(f, 0, sizeof(*f));
    f->frame_version = (uint32_t)LVMPS_CHANNEL_FRAME_VERSION;
    f->codec_version = rd32(channel->rxbuf + 12);
    f->kind = rd32(channel->rxbuf + 16);
    f->flags = rd32(channel->rxbuf + 20);
    f->message_id = rd64(channel->rxbuf + 24);
    f->reply_to = rd64(channel->rxbuf + 32);
    f->op.issuance_domain = rd64(channel->rxbuf + 40);
    f->op.boot_generation = rd64(channel->rxbuf + 48);
    f->op.sequence = rd64(channel->rxbuf + 56);
    f->target.realm = rd64(channel->rxbuf + 64);
    f->target.instance = rd64(channel->rxbuf + 72);
    f->target.generation = rd64(channel->rxbuf + 80);
    f->target_generation = rd64(channel->rxbuf + 88);
    f->auth_ref = rd64(channel->rxbuf + 96);
    f->deadline.ns = rd64(channel->rxbuf + 104);
    f->deadline.boot_generation = rd64(channel->rxbuf + 112);
    f->sender_issuance_domain = rd64(channel->rxbuf + 120);
    f->sender_boot_generation = rd64(channel->rxbuf + 128);
    f->payload_kind = rd32(channel->rxbuf + 136);
    f->payload.ptr = channel->rxbuf + XP_HDR_BYTES;
    f->payload.len = payload_len;
    for (i = 0u; i < fd_count; ++i) {
        const uint8_t *m = channel->rxbuf + XP_FD_META_OFF + i * XP_FD_META_BYTES;
        memset(&out_fds[i], 0, sizeof(out_fds[i]));
        out_fds[i].struct_size = (uint32_t)sizeof(out_fds[i]);
        out_fds[i].kind = rd32(m + 0);
        out_fds[i].flags = rd32(m + 4);
        out_fds[i].expected_id = rd64(m + 8);
        out_fds[i].expected_generation = rd64(m + 16);
        out_fds[i].has_digest = rd32(m + 24);
        out_fds[i].digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
        memcpy(out_fds[i].digest.bytes, m + 32, LVMPS_DIGEST_BYTES);
        out_fds[i].fd = got[i];
    }
    if (out_fd_count != NULL) {
        *out_fd_count = fd_count;
    }
    *out_frame = f;
    *out_sender = channel->peer;
    channel->rx_valid = 1;
    return LV_OK;
}

lv_err lvmps_xproc_pending(const lv_xproc_channel *channel, uint32_t *out_count,
                           lv_diag *diag)
{
    struct pollfd pfd;
    int rc;
    if (channel == NULL || out_count == NULL || channel->listening != 0) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    *out_count = 0u;
    pfd.fd = channel->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    do {
        rc = poll(&pfd, 1, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        return xp_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_XPROC_DETAIL_IO);
    }
    if (rc > 0 && (pfd.revents & POLLIN) != 0) {
        *out_count = 1u;
    }
    return LV_OK;
}

lv_err lvmps_xproc_close(lv_xproc_channel *channel, lv_diag *diag)
{
    if (channel == NULL) {
        return xp_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_XPROC_DETAIL_ARGS);
    }
    if (channel->fd >= 0) {
        (void)close(channel->fd);
        channel->fd = -1;
    }
    (void)pthread_mutex_destroy(&channel->lock);
    free(channel->rxbuf);
    free(channel);
    return LV_OK;
}
