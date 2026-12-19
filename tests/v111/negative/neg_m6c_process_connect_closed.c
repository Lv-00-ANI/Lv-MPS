/* LVMPS-NEG: reason=NOT_READY exit=30 side_effect=0 */
/* Negative: connecting to a socket path with no listener is an explicit
 * NOT_READY refusal, never a silent success. */
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/fixed_point.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint64_t self_start(void)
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

int main(void)
{
    lv_xproc_config cfg;
    lv_xproc_channel *ch = NULL;
    lv_diag d;
    char path[128];
    lv_err err;
    memset(&cfg, 0, sizeof(cfg));
    memset(&d, 0, sizeof(d));
    (void)snprintf(path, sizeof(path), "/var/tmp/lv-mps-m6c-neg-%ld.sock", (long)getpid());
    (void)unlink(path);
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.socket_path = path;
    cfg.local.struct_size = (uint32_t)sizeof(cfg.local);
    cfg.local.role = (uint32_t)LV_PROCESS_ROLE_WORKER;
    cfg.local.issuance_domain = 0x12u;
    cfg.local.boot_generation = lvmps_boot_generation();
    cfg.local.pid = (int64_t)getpid();
    cfg.local.start_time = self_start();
    cfg.max_payload = 256u;
    cfg.max_frames = 4u;
    cfg.backlog = 1u;
    err = lvmps_xproc_connect(&cfg, &ch, &d);
    if (err == LV_E_NOT_READY && ch == NULL && d.reason == LV_REASON_NOT_READY) {
        printf("LVMPS-NEG-RESULT exit=30 reason=NOT_READY side_effect=0\n");
        return 30;
    }
    printf("unexpected: err=%u ch=%p\n", err, (void *)ch);
    return 1;
}
