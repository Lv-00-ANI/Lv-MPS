/* M6c xproc unit test (implementation-side): real Unix-domain
 * SOCK_SEQPACKET channels, LVMPS-XF wire codec, SCM_RIGHTS fd grant,
 * transport-derived sender identity, deadline/sender/fd-capacity rejects
 * and a real fork()-ed peer. */
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/common.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "internal/process/process_internal.h"

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

static uint64_t self_start_time(void)
{
    FILE *f = fopen("/proc/self/stat", "r");
    char buf[2048];
    size_t n;
    char *rp;
    char *p;
    int field;
    if (f == NULL) { return 0u; }
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    fclose(f);
    if (n == 0u) { return 0u; }
    buf[n] = '\0';
    rp = strrchr(buf, ')');
    if (rp == NULL) { return 0u; }
    p = rp + 2;
    for (field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (p == NULL) { return 0u; }
        ++p;
    }
    return strtoull(p, NULL, 10);
}

static lv_process_identity self_identity(uint32_t role, uint64_t dom)
{
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    id.role = role;
    id.issuance_domain = dom;
    id.boot_generation = lvmps_boot_generation();
    id.pid = (int64_t)getpid();
    id.start_time = self_start_time();
    return id;
}

static void base_frame(lv_channel_frame *f, uint64_t seq, const char *payload)
{
    lv_mono_time now;
    memset(f, 0, sizeof(*f));
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    f->frame_version = LVMPS_CHANNEL_FRAME_VERSION;
    f->codec_version = LVMPS_CODEC_VERSION;
    f->kind = 7u;
    f->flags = 0x5u;
    f->op.issuance_domain = 11u;
    f->op.boot_generation = lvmps_boot_generation();
    f->op.sequence = seq;
    f->target.realm = 3u;
    f->target.instance = 4u;
    f->target.generation = 5u;
    f->target_generation = 9u;
    f->auth_ref = 77u;
    f->deadline.ns = now.ns + 5000000000ull;
    f->deadline.boot_generation = lvmps_boot_generation();
    f->payload_kind = LV_VALUE_BYTES;
    f->payload.ptr = (const uint8_t *)payload;
    f->payload.len = strlen(payload);
}

int main(void)
{
    char path[128];
    lv_xproc_config lc;
    lv_xproc_config cc;
    lv_xproc_channel *listener = NULL;
    lv_xproc_channel *client = NULL;
    lv_xproc_channel *server = NULL;
    lv_process_identity ida = self_identity((uint32_t)LV_PROCESS_ROLE_STAGE0, 0xA1u);
    lv_process_identity idb = self_identity((uint32_t)LV_PROCESS_ROLE_WORKER, 0xB2u);
    lv_process_identity peer;
    lv_channel_frame f;
    lv_channel_frame f2;
    const lv_channel_frame *rf = NULL;
    lv_xproc_fd_grant gr;
    lv_xproc_fd_grant out_fds[4];
    uint32_t fdn = 0u;
    uint64_t mid = 0u;
    lv_diag d;
    lv_err err;
    int pfd[2];
    int i;
    uint32_t cnt = 0u;
    struct stat st1;
    struct stat st2;
    lv_process_identity sender;
    pid_t child;
    int child_status = 0;

    (void)snprintf(path, sizeof(path), "/var/tmp/lvmps-m6c-xproc-%ld.sock", (long)getpid());
    (void)unlink(path);
    memset(&lc, 0, sizeof(lc));
    lc.struct_size = (uint32_t)sizeof(lc);
    lc.socket_path = path;
    lc.local = ida;
    lc.max_payload = 4096u;
    lc.max_frames = 8u;
    lc.backlog = 8u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_listen(&lc, &listener, &d);
    CHECK("listen", err == LV_OK && listener != NULL);
    memset(&cc, 0, sizeof(cc));
    cc.struct_size = (uint32_t)sizeof(cc);
    cc.socket_path = path;
    cc.local = idb;
    cc.max_payload = 4096u;
    cc.max_frames = 8u;
    cc.backlog = 1u;
    err = lvmps_xproc_connect(&cc, &client, &d);
    CHECK("connect", err == LV_OK && client != NULL);
    err = lvmps_xproc_accept(listener, &server, &peer, &d);
    CHECK("accept resolves transport peer identity",
          err == LV_OK && server != NULL && peer.pid == (int64_t)getpid() &&
          peer.issuance_domain == idb.issuance_domain &&
          peer.start_time == idb.start_time);

    if (pipe(pfd) != 0) { return 2; }
    if (write(pfd[1], "abc", 3) != 3) { return 2; }
    base_frame(&f, 1u, "hello");
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    gr.kind = (uint32_t)LV_FD_GRANT_OTHER;
    gr.fd = pfd[0];
    gr.expected_id = 123u;
    gr.expected_generation = 5u;
    err = lvmps_xproc_send(client, &f, &gr, 1u, &mid, &d);
    CHECK("send with fd", err == LV_OK && mid != 0u);
    err = lvmps_xproc_pending(server, &cnt, &d);
    CHECK("pending sees queued frame", err == LV_OK && cnt >= 1u);
    memset(out_fds, 0, sizeof(out_fds));
    memset(&sender, 0, sizeof(sender));
    err = lvmps_xproc_receive(server, &rf, out_fds, 4u, &fdn, &sender, &d);
    CHECK("receive frame", err == LV_OK && rf != NULL && fdn == 1u);
    CHECK("frame fields round-trip",
          rf != NULL && rf->kind == 7u && rf->flags == 0x5u && rf->op.sequence == 1u &&
          rf->target.instance == 4u && rf->target_generation == 9u &&
          rf->auth_ref == 77u && rf->payload.len == 5u && rf->payload.ptr != NULL &&
          memcmp(rf->payload.ptr, "hello", 5u) == 0);
    CHECK("receiver sender is transport identity",
          sender.issuance_domain == idb.issuance_domain &&
          sender.start_time == idb.start_time);
    CHECK("fd metadata + inode match",
          fdn == 1u && out_fds[0].fd >= 0 &&
          out_fds[0].kind == (uint32_t)LV_FD_GRANT_OTHER &&
          out_fds[0].expected_id == 123u &&
          out_fds[0].expected_generation == 5u &&
          fstat(out_fds[0].fd, &st1) == 0 && fstat(pfd[0], &st2) == 0 &&
          st1.st_ino == st2.st_ino && st1.st_dev == st2.st_dev);
    {
        char rb[8];
        ssize_t rn = read(out_fds[0].fd, rb, sizeof(rb));
        CHECK("received fd is readable", rn == 3 && memcmp(rb, "abc", 3u) == 0);
    }
    close(out_fds[0].fd);
    err = lvmps_xproc_receive(server, &rf, out_fds, 4u, &fdn, &sender, &d);
    CHECK("empty receive -> NOT_READY", err == LV_E_NOT_READY);

    /* reply from server to client: sender fields zero are filled by transport */
    base_frame(&f2, 2u, "world");
    f2.sender_issuance_domain = 0u;
    f2.sender_boot_generation = 0u;
    err = lvmps_xproc_send(server, &f2, NULL, 0u, &mid, &d);
    CHECK("reply send", err == LV_OK);
    err = lvmps_xproc_receive(client, &rf, out_fds, 4u, &fdn, &sender, &d);
    if (err != LV_OK) { printf("reply recv err=%u detail=%s\n", err, d.detail != NULL ? d.detail : ""); }
    CHECK("reply receive", err == LV_OK && rf != NULL && fdn == 0u &&
          rf->payload.len == 5u && memcmp(rf->payload.ptr, "world", 5u) == 0 &&
          sender.issuance_domain == ida.issuance_domain);

    /* deadline expired -> send rejected explicitly, nothing queued */
    base_frame(&f, 3u, "late");
    f.deadline.ns = 1u;
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    CHECK("expired deadline rejected",
          err == LV_E_LEASE_EXPIRED && d.detail != NULL &&
          strcmp(d.detail, "xproc.deadline") == 0);
    base_frame(&f, 4u, "claim");
    f.sender_issuance_domain = 0xDEADu;
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    CHECK("sender claim mismatch rejected",
          err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
          strcmp(d.detail, "xproc.sender_mismatch") == 0);
    base_frame(&f, 5u, "big");
    f.payload.len = 5000u;
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    CHECK("oversize payload rejected",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "xproc.payload") == 0);

    /* two fds but receiver capacity 1: fail and close every received fd */
    {
        lv_xproc_fd_grant two[2];
        int q[2];
        if (pipe(q) != 0) { return 2; }
        memset(two, 0, sizeof(two));
        two[0].struct_size = (uint32_t)sizeof(two[0]);
        two[0].kind = (uint32_t)LV_FD_GRANT_OTHER;
        two[0].fd = q[0];
        two[1].struct_size = (uint32_t)sizeof(two[1]);
        two[1].kind = (uint32_t)LV_FD_GRANT_OTHER;
        two[1].fd = q[1];
        base_frame(&f, 6u, "two");
        err = lvmps_xproc_send(client, &f, two, 2u, &mid, &d);
        CHECK("send two fds", err == LV_OK);
        memset(out_fds, 0, sizeof(out_fds));
        err = lvmps_xproc_receive(server, &rf, out_fds, 1u, &fdn, &sender, &d);
        CHECK("fd capacity insufficient rejected",
              err == LV_E_ARENA_FULL && d.detail != NULL &&
              strcmp(d.detail, "xproc.fd_capacity") == 0);
        CHECK("overflow fds were closed",
              out_fds[0].fd < 0 || fstat(out_fds[0].fd, &st1) != 0);
        close(q[0]);
        close(q[1]);
    }

    /* real fork()-ed peer: registry + SO_PEERCRED-derived identity */
    child = fork();
    if (child == 0) {
        lv_xproc_config c2;
        lv_xproc_channel *cc2 = NULL;
        lv_channel_frame cf;
        lv_process_identity cid = self_identity((uint32_t)LV_PROCESS_ROLE_WORKER, 0xCCu);
        uint64_t cmid = 0u;
        lv_diag cd;
        memset(&c2, 0, sizeof(c2));
        c2.struct_size = (uint32_t)sizeof(c2);
        c2.socket_path = path;
        c2.local = cid;
        c2.max_payload = 4096u;
        c2.max_frames = 8u;
        c2.backlog = 1u;
        memset(&cd, 0, sizeof(cd));
        if (lvmps_xproc_connect(&c2, &cc2, &cd) != LV_OK) { _exit(3); }
        base_frame(&cf, 7u, "from-child");
        cf.sender_issuance_domain = 0u;
        cf.sender_boot_generation = 0u;
        if (lvmps_xproc_send(cc2, &cf, NULL, 0u, &cmid, &cd) != LV_OK) { _exit(4); }
        (void)lvmps_xproc_close(cc2, &cd);
        _exit(0);
    }
    CHECK("fork child created", child > 0);
    {
        lv_xproc_channel *cpeer = NULL;
        lv_process_identity cpeer_id;
        memset(&cpeer_id, 0, sizeof(cpeer_id));
        err = lvmps_xproc_accept(listener, &cpeer, &cpeer_id, &d);
        CHECK("accept child peer with its real identity",
              err == LV_OK && cpeer != NULL && cpeer_id.pid == (int64_t)child &&
              cpeer_id.issuance_domain == 0xCCu && cpeer_id.start_time != 0u);
        if (cpeer != NULL) {
            memset(&sender, 0, sizeof(sender));
            err = lvmps_xproc_receive(cpeer, &rf, out_fds, 4u, &fdn, &sender, &d);
            CHECK("receive child frame with peer-derived sender",
                  err == LV_OK && rf != NULL && rf->payload.len == 10u &&
                  memcmp(rf->payload.ptr, "from-child", 10u) == 0 &&
                  sender.pid == (int64_t)child && sender.issuance_domain == 0xCCu);
            (void)lvmps_xproc_close(cpeer, &d);
        }
    }
    (void)waitpid(child, &child_status, 0);
    CHECK("child exited normally", WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0);

    /* V-M6c-01 regression: real fork child completes a raw AF_UNIX connect,
     * then publishes its peer registration ~150 ms later. accept() must wait
     * (bounded) for the registration instead of returning xproc.peer; no
     * signal ordering is used. */
    {
        int syncp[2];
        pid_t slow;
        int cstatus = 0;
        if (pipe(syncp) != 0) { return 2; }
        slow = fork();
        if (slow == 0) {
            int sfd;
            struct sockaddr_un sa2;
            lv_process_identity cid = self_identity((uint32_t)LV_PROCESS_ROLE_WORKER, 0xEEu);
            char one;
            (void)close(syncp[1]);
            sfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
            if (sfd < 0) { _exit(5); }
            memset(&sa2, 0, sizeof(sa2));
            sa2.sun_family = AF_UNIX;
            if (strlen(path) >= sizeof(sa2.sun_path)) { _exit(5); }
            memcpy(sa2.sun_path, path, strlen(path) + 1u);
            if (connect(sfd, (struct sockaddr *)&sa2, sizeof(sa2)) != 0) { _exit(6); }
            {
                struct timespec ts2;
                ts2.tv_sec = 0;
                ts2.tv_nsec = 150000000L;
                (void)nanosleep(&ts2, NULL);
            }
            if (lvmps_xproc_register_identity(path, &cid) != 1) { _exit(7); }
            { ssize_t rn = read(syncp[0], &one, 1); (void)rn; }
            _exit(0);
        }
        (void)close(syncp[0]);
        {
            lv_xproc_channel *slow_peer = NULL;
            lv_process_identity slow_id;
            memset(&slow_id, 0, sizeof(slow_id));
            err = lvmps_xproc_accept(listener, &slow_peer, &slow_id, &d);
            if (err != LV_OK) { printf("delayed-registration accept err=%u detail=%s\n", err, d.detail != NULL ? d.detail : ""); }
            CHECK("accept waits for delayed real-peer registration (no xproc.peer)",
                  err == LV_OK && slow_peer != NULL && slow_id.pid == (int64_t)slow &&
                  slow_id.issuance_domain == 0xEEu);
            if (slow_peer != NULL) { (void)lvmps_xproc_close(slow_peer, &d); }
        }
        (void)close(syncp[1]);
        (void)waitpid(slow, &cstatus, 0);
        CHECK("delayed-registration child exited normally",
              WIFEXITED(cstatus) && WEXITSTATUS(cstatus) == 0);
    }

    /* Stress: repeated real fork -> xproc_connect -> xproc_accept without
     * any signal ordering; the child stays alive (blocked on a pipe) until
     * accept returns. */
    for (i = 0; i < 8; ++i) {
        int syncp[2];
        pid_t wpid;
        int wstatus = 0;
        if (pipe(syncp) != 0) { return 2; }
        wpid = fork();
        if (wpid == 0) {
            lv_xproc_config c3;
            lv_xproc_channel *cc3 = NULL;
            char one;
            lv_process_identity cid = self_identity((uint32_t)LV_PROCESS_ROLE_WORKER, 0xE0u + (uint64_t)i);
            (void)close(syncp[1]);
            memset(&c3, 0, sizeof(c3));
            c3.struct_size = (uint32_t)sizeof(c3);
            c3.socket_path = path;
            c3.local = cid;
            c3.max_payload = 4096u;
            c3.max_frames = 8u;
            c3.backlog = 1u;
            if (lvmps_xproc_connect(&c3, &cc3, &d) != LV_OK) { _exit(8); }
            { ssize_t rn = read(syncp[0], &one, 1); (void)rn; }
            (void)lvmps_xproc_close(cc3, &d);
            _exit(0);
        }
        (void)close(syncp[0]);
        {
            lv_xproc_channel *wp = NULL;
            lv_process_identity wid;
            memset(&wid, 0, sizeof(wid));
            err = lvmps_xproc_accept(listener, &wp, &wid, &d);
            CHECK("fork/connect/accept stress: accept resolves real peer",
                  err == LV_OK && wp != NULL && wid.pid == (int64_t)wpid &&
                  wid.issuance_domain == 0xE0u + (uint64_t)i);
            if (wp != NULL) { (void)lvmps_xproc_close(wp, &d); }
        }
        (void)close(syncp[1]);
        (void)waitpid(wpid, &wstatus, 0);
        CHECK("stress child exited normally", WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0);
    }

    CHECK("close client", lvmps_xproc_close(client, &d) == LV_OK);
    CHECK("close server", lvmps_xproc_close(server, &d) == LV_OK);
    CHECK("close listener", lvmps_xproc_close(listener, &d) == LV_OK);
    close(pfd[0]);
    close(pfd[1]);
    (void)unlink(path);
    for (i = 0; i < 2; ++i) {
        char rp[256];
        (void)snprintf(rp, sizeof(rp), "%s.peer.%ld.%llu", path, (long)getpid(),
                       (unsigned long long)ida.start_time);
        (void)unlink(rp);
    }
    printf("[m6c_xproc] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}