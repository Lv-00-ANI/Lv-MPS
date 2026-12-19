/* M6c-P02 independent probe: cross-process Unix socket transport,
 * LVMPS-XF frames, SCM_RIGHTS descriptor grants, transport-derived sender
 * identity, deadline/sender/oversize/fd-capacity rejects, fork real peer (O4). */
#include "m6cv_common.h"
#include "m6cv_model.h"

#include <lvmps/common.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/process.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static lv_process_identity ident(uint32_t role, uint64_t dom)
{
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    id.role = role;
    id.issuance_domain = dom;
    id.boot_generation = lvmps_boot_generation();
    id.pid = (int64_t)getpid();
    id.start_time = m6cv_self_start_time();
    return id;
}

static void base_frame(lv_channel_frame *f, uint64_t seq, const char *payload)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    memset(f, 0, sizeof(*f));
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
    f->deadline.ns = now.ns + UINT64_C(5000000000);
    f->deadline.boot_generation = lvmps_boot_generation();
    f->payload_kind = LV_VALUE_BYTES;
    f->payload.ptr = (const uint8_t *)payload;
    f->payload.len = strlen(payload);
}

static void set_cfg(lv_xproc_config *c, const char *path, lv_process_identity id)
{
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->socket_path = path;
    c->local = id;
    c->max_payload = 4096u;
    c->max_frames = 8u;
    c->backlog = 8u;
}

int main(void)
{
    char path[160];
    lv_xproc_config lc, cc;
    lv_xproc_channel *listener = NULL, *client = NULL, *server = NULL;
    lv_process_identity ida = ident((uint32_t)LV_PROCESS_ROLE_STAGE0, 0xA1u);
    lv_process_identity idb = ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0xB2u);
    lv_process_identity peer, sender;
    lv_channel_frame f, f2;
    const lv_channel_frame *rf = NULL;
    lv_xproc_fd_grant gr, out_fds[4];
    uint32_t fdn = 0u, cnt = 0u;
    uint64_t mid = 0u;
    lv_diag d;
    lv_err err;
    int pfd[2] = {-1, -1};
    struct stat st1, st2;
    pid_t child;
    int status = 0;
    int syncp[2] = {-1, -1};

    m6cv_probe = "M6c-P02";
    m6cv_case("P02.C00", "independent model self-check", m6cv_self_check(), "vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();
    m6cv_case("P02.C01", "process start_time identity is readable from /proc (non-zero, not a bare pid)",
              ida.start_time != 0u && ida.pid > 0 && ida.issuance_domain == 0xA1u,
              "start_time != 0", "pid=%lld start_time=%llu", (long long)ida.pid, (unsigned long long)ida.start_time);

    (void)snprintf(path, sizeof(path), "/var/tmp/m6cv-xproc-%ld.sock", (long)getpid());
    (void)unlink(path);
    set_cfg(&lc, path, ida);
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_listen(&lc, &listener, &d);
    m6cv_case("P02.T01", "listen creates a Unix-domain channel", err == LV_OK && listener != NULL,
              "LV_OK + non-NULL listener", "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
    set_cfg(&cc, path, idb);
    cc.backlog = 1u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_connect(&cc, &client, &d);
    m6cv_case("P02.T02", "connect succeeds against the listener", err == LV_OK && client != NULL,
              "LV_OK + non-NULL client", "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
    memset(&peer, 0, sizeof(peer));
    memset(&d, 0, sizeof(d));
    err = listener != NULL ? lvmps_xproc_accept(listener, &server, &peer, &d) : LV_E_NOT_READY;
    m6cv_case("P02.T03", "accept derives peer identity from OS credentials + registration (pid, domain, start_time, boot_generation)",
              err == LV_OK && server != NULL && peer.pid == (int64_t)getpid() &&
              peer.issuance_domain == idb.issuance_domain && peer.start_time == idb.start_time &&
              peer.boot_generation == idb.boot_generation,
              "peer pid/domain/start_time/boot_generation equal client identity",
              "err=%s pid=%lld domain=0x%llx start=%llu", lvmps_err_name(err), (long long)peer.pid,
              (unsigned long long)peer.issuance_domain, (unsigned long long)peer.start_time);
    if (listener == NULL || client == NULL || server == NULL) return m6cv_finish();

    if (pipe(pfd) != 0) return 2;
    if (write(pfd[1], "abc", 3u) != 3) return 2;
    base_frame(&f, 1u, "hello");
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    gr.kind = (uint32_t)LV_FD_GRANT_OTHER;
    gr.fd = pfd[0];
    gr.expected_id = 123u;
    gr.expected_generation = 5u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_send(client, &f, &gr, 1u, &mid, &d);
    m6cv_case("P02.T04", "send frame with SCM_RIGHTS descriptor returns a nonzero message id (accepted by transport only)",
              err == LV_OK && mid != 0u, "LV_OK, mid != 0", "err=%s mid=%llu detail=%s", lvmps_err_name(err),
              (unsigned long long)mid, d.detail ? d.detail : "(null)");
    memset(&cnt, 0, sizeof(cnt));
    err = lvmps_xproc_pending(server, &cnt, &d);
    m6cv_case("P02.T05", "receiver pending observes the queued frame (>=1)", err == LV_OK && cnt >= 1u,
              "LV_OK, count >= 1", "err=%s count=%u", lvmps_err_name(err), cnt);
    memset(out_fds, 0, sizeof(out_fds));
    memset(&sender, 0, sizeof(sender));
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_receive(server, &rf, out_fds, 4u, &fdn, &sender, &d);
    m6cv_case("P02.T06", "receive returns frame + exactly one fd + transport sender identity",
              err == LV_OK && rf != NULL && fdn == 1u && sender.issuance_domain == idb.issuance_domain &&
              sender.pid == (int64_t)getpid() && sender.start_time == idb.start_time,
              "LV_OK, fdn=1, sender==client identity",
              "err=%s fdn=%u sender.domain=0x%llx detail=%s", lvmps_err_name(err), fdn,
              (unsigned long long)sender.issuance_domain, d.detail ? d.detail : "(null)");
    m6cv_case("P02.T07", "frame fields and payload round-trip over the versioned wire codec",
              rf != NULL && rf->kind == 7u && rf->flags == 0x5u && rf->op.sequence == 1u &&
              rf->target.instance == 4u && rf->target.generation == 5u &&
              rf->target_generation == 9u && rf->auth_ref == 77u && rf->payload.len == 5u &&
              rf->payload.ptr != NULL && memcmp(rf->payload.ptr, "hello", 5u) == 0,
              "kind=7 flags=5 seq=1 target(4,5) gen=9 auth=77 payload=hello",
              "len=%zu", rf != NULL ? rf->payload.len : (size_t)0);
    {
        int inode_ok = 0, read_ok = 0;
        char rb[8];
        ssize_t rn;
        if (fdn == 1u && out_fds[0].fd >= 0) {
            if (fstat(out_fds[0].fd, &st1) == 0 && fstat(pfd[0], &st2) == 0)
                inode_ok = (st1.st_ino == st2.st_ino && st1.st_dev == st2.st_dev);
            rn = read(out_fds[0].fd, rb, sizeof(rb));
            read_ok = (rn == 3 && memcmp(rb, "abc", 3u) == 0);
            if (out_fds[0].fd >= 0) close(out_fds[0].fd);
        }
        m6cv_case("P02.T08", "received fd is the same underlying descriptor (dev/ino) and its bytes are readable",
                  fdn == 1u && inode_ok && read_ok, "same dev/ino and read returns abc",
                  "fdn=%u inode_ok=%d read_ok=%d", fdn, inode_ok, read_ok);
        m6cv_case("P02.T09", "fd grant metadata round-trips (kind/expected_id/expected_generation)",
                  fdn == 1u && out_fds[0].kind == (uint32_t)LV_FD_GRANT_OTHER &&
                  out_fds[0].expected_id == 123u && out_fds[0].expected_generation == 5u,
                  "kind=OTHER id=123 gen=5",
                  "kind=%u id=%llu gen=%llu", fdn == 1u ? out_fds[0].kind : 0u,
                  (unsigned long long)(fdn == 1u ? out_fds[0].expected_id : 0u),
                  (unsigned long long)(fdn == 1u ? out_fds[0].expected_generation : 0u));
    }
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_receive(server, &rf, out_fds, 4u, &fdn, &sender, &d);
    m6cv_case("P02.T10", "empty receive returns LV_E_NOT_READY (no frame fabricated)", err == LV_E_NOT_READY,
              "LV_E_NOT_READY", "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");

    /* reply direction: server -> client; zero sender fields are filled by transport */
    base_frame(&f2, 2u, "world");
    f2.sender_issuance_domain = 0u;
    f2.sender_boot_generation = 0u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_send(server, &f2, NULL, 0u, &mid, &d);
    {
        const lv_channel_frame *r2 = NULL;
        uint32_t fdn2 = 0u;
        lv_process_identity s2;
        memset(&s2, 0, sizeof(s2));
        int e2 = err == LV_OK ? (int)lvmps_xproc_receive(client, &r2, out_fds, 4u, &fdn2, &s2, &d) : -1;
        m6cv_case("P02.T11", "reply direction: server->client frame received with transport-filled sender identity",
                  e2 == (int)LV_OK && r2 != NULL && fdn2 == 0u && r2->payload.len == 5u &&
                  memcmp(r2->payload.ptr, "world", 5u) == 0 && s2.issuance_domain == ida.issuance_domain,
                  "LV_OK, 0 fds, payload=world, sender domain==listener identity",
                  "send=%s recv=%s fdn=%u sender.domain=0x%llx", lvmps_err_name(err),
                  lvmps_err_name((lv_err)e2), fdn2, (unsigned long long)s2.issuance_domain);
    }

    /* expired deadline -> rejected, nothing queued */
    base_frame(&f, 3u, "late");
    f.deadline.ns = 1u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    m6cv_case("P02.T12", "expired deadline is rejected at send with LEASE_EXPIRED + xproc.deadline",
              err == LV_E_LEASE_EXPIRED && d.detail != NULL && strcmp(d.detail, "xproc.deadline") == 0,
              "LV_E_LEASE_EXPIRED / xproc.deadline", "err=%s detail=%s", lvmps_err_name(err),
              d.detail ? d.detail : "(null)");
    /* forged sender claim -> rejected */
    base_frame(&f, 4u, "claim");
    f.sender_issuance_domain = 0xDEADu;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    m6cv_case("P02.T13", "caller-supplied sender domain different from local identity -> OUT_OF_SCOPE + xproc.sender_mismatch",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL && strcmp(d.detail, "xproc.sender_mismatch") == 0,
              "LV_E_OUT_OF_SCOPE / xproc.sender_mismatch", "err=%s detail=%s", lvmps_err_name(err),
              d.detail ? d.detail : "(null)");
    /* oversize payload -> rejected before queueing */
    base_frame(&f, 5u, "big");
    f.payload.len = 5000u;
    memset(&d, 0, sizeof(d));
    err = lvmps_xproc_send(client, &f, NULL, 0u, &mid, &d);
    m6cv_case("P02.T14", "payload beyond max_payload is rejected with TYPE_MISMATCH + xproc.payload",
              err == LV_E_TYPE_MISMATCH && d.detail != NULL && strcmp(d.detail, "xproc.payload") == 0,
              "LV_E_TYPE_MISMATCH / xproc.payload", "err=%s detail=%s", lvmps_err_name(err),
              d.detail ? d.detail : "(null)");
    memset(&cnt, 0, sizeof(cnt));
    (void)lvmps_xproc_pending(server, &cnt, &d);
    m6cv_case("P02.T15", "rejected sends enqueue nothing (receiver pending == 0)", cnt == 0u,
              "pending count == 0 after three rejected sends", "count=%u", cnt);

    /* two fds, receive capacity 1 -> explicit failure, all received fds closed, nothing truncated */
    {
        lv_xproc_fd_grant two[2];
        int q[2] = {-1, -1};
        if (pipe(q) != 0) return 2;
        memset(two, 0, sizeof(two));
        two[0].struct_size = (uint32_t)sizeof(two[0]);
        two[0].kind = (uint32_t)LV_FD_GRANT_OTHER;
        two[0].fd = q[0];
        two[1].struct_size = (uint32_t)sizeof(two[1]);
        two[1].kind = (uint32_t)LV_FD_GRANT_OTHER;
        two[1].fd = q[1];
        base_frame(&f, 6u, "two");
        memset(&d, 0, sizeof(d));
        err = lvmps_xproc_send(client, &f, two, 2u, &mid, &d);
        m6cv_case("P02.T16", "send with two descriptors succeeds", err == LV_OK, "LV_OK",
                  "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
        memset(out_fds, 0, sizeof(out_fds));
        out_fds[0].fd = -1; out_fds[1].fd = -1;
        memset(&d, 0, sizeof(d));
        err = lvmps_xproc_receive(server, &rf, out_fds, 1u, &fdn, &sender, &d);
        {
            int closed0 = (out_fds[0].fd < 0) || (fstat(out_fds[0].fd, &st1) != 0);
            m6cv_case("P02.T17", "fd_cap too small -> explicit failure (ARENA_FULL / xproc.fd_capacity), no silent truncation",
                      err == LV_E_ARENA_FULL && d.detail != NULL && strcmp(d.detail, "xproc.fd_capacity") == 0,
                      "LV_E_ARENA_FULL / xproc.fd_capacity", "err=%s detail=%s", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)");
            m6cv_case("P02.T18", "all received descriptors are closed on fd_cap failure (no fd leak)",
                      closed0, "out_fds[0].fd closed or fstat fails", "fd=%d closed=%d", (int)out_fds[0].fd, closed0);
        }
        close(q[0]);
        close(q[1]);
    }

    /* real fork()-ed peer with its own OS credentials.
     * No ordering is imposed between the child's connect/register and the
     * parent's accept: accept must wait for a peer registration that is
     * published after connect() returns (V-M6c-01 regression: before the
     * fix this yielded accept -> xproc.peer, send -> xproc.closed). */
    if (pipe(syncp) != 0) return 2;
    child = fork();
    if (child == 0) {
        lv_xproc_config c2;
        lv_xproc_channel *cc2 = NULL;
        lv_channel_frame cf;
        lv_process_identity cid = ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0xCCu);
        uint64_t cmid = 0u;
        lv_diag cd;
        memset(&cd, 0, sizeof(cd));
        set_cfg(&c2, path, cid);
        c2.backlog = 1u;
        if (lvmps_xproc_connect(&c2, &cc2, &cd) != LV_OK) _exit(3);
        close(syncp[0]); close(syncp[1]);
        base_frame(&cf, 7u, "from-child");
        cf.sender_issuance_domain = 0u;
        cf.sender_boot_generation = 0u;
        if (lvmps_xproc_send(cc2, &cf, NULL, 0u, &cmid, &cd) != LV_OK) _exit(4);
        (void)lvmps_xproc_close(cc2, &cd);
        _exit(0);
    }
    m6cv_case("P02.T19", "fork created a real child process", child > 0, "child pid > 0", "child=%lld", (long long)child);
    if (child > 0) {
        lv_xproc_channel *cpeer = NULL;
        close(syncp[0]); close(syncp[1]);
        lv_process_identity cpeer_id;
        memset(&cpeer_id, 0, sizeof(cpeer_id));
        memset(&d, 0, sizeof(d));
        err = lvmps_xproc_accept(listener, &cpeer, &cpeer_id, &d);
        m6cv_case("P02.T20", "accept of forked child yields child pid, registered domain and non-zero OS start_time",
                  err == LV_OK && cpeer != NULL && cpeer_id.pid == (int64_t)child &&
                  cpeer_id.issuance_domain == 0xCCu && cpeer_id.start_time != 0u,
                  "peer pid==child, domain=0xCC, start_time!=0",
                  "err=%s pid=%lld domain=0x%llx start=%llu", lvmps_err_name(err), (long long)cpeer_id.pid,
                  (unsigned long long)cpeer_id.issuance_domain, (unsigned long long)cpeer_id.start_time);
        if (cpeer != NULL) {
            const lv_channel_frame *r3 = NULL;
            uint32_t fdn3 = 0u;
            lv_process_identity s3;
            memset(&s3, 0, sizeof(s3));
            memset(out_fds, 0, sizeof(out_fds));
            memset(&d, 0, sizeof(d));
            err = lvmps_xproc_receive(cpeer, &r3, out_fds, 4u, &fdn3, &s3, &d);
            m6cv_case("P02.T21", "frame from forked child carries child transport-derived sender and exact payload",
                      err == LV_OK && r3 != NULL && r3->payload.len == 10u &&
                      memcmp(r3->payload.ptr, "from-child", 10u) == 0 &&
                      s3.pid == (int64_t)child && s3.issuance_domain == 0xCCu,
                      "LV_OK, payload=from-child, sender pid==child domain=0xCC",
                      "err=%s len=%zu sender.pid=%lld", lvmps_err_name(err), r3 != NULL ? r3->payload.len : (size_t)0,
                      (long long)s3.pid);
            (void)lvmps_xproc_close(cpeer, &d);
        }
        (void)waitpid(child, &status, 0);
        m6cv_case("P02.T22", "forked child completed its send and exited normally", WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  "exit status 0", "status=0x%x", (unsigned)status);
    }

    m6cv_case("P02.T23", "closing client channel succeeds", lvmps_xproc_close(client, &d) == LV_OK, "LV_OK", "close");
    m6cv_case("P02.T24", "closing server channel succeeds", lvmps_xproc_close(server, &d) == LV_OK, "LV_OK", "close");
    m6cv_case("P02.T25", "closing listener succeeds", lvmps_xproc_close(listener, &d) == LV_OK, "LV_OK", "close");
    close(pfd[0]); close(pfd[1]);
    (void)unlink(path);
    return m6cv_finish();
}