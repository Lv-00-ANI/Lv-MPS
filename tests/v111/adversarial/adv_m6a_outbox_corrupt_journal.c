/* M6a outbox adversarial: a corrupted outbox journal record (checksum flipped
 * in a real /var/tmp segment) makes open() fail closed; the outbox never loads
 * or silently drops a tampered durable record. */
#include "unit/m6a_outbox_test_util.h"

#include <dirent.h>

static int find_outbox_journal(const char *root, char *out, size_t cap)
{
    char jdir[512];
    DIR *d;
    struct dirent *e;
    (void)snprintf(jdir, sizeof(jdir), "%s/journal", root);
    d = opendir(jdir);
    if (d == NULL) {
        return 0;
    }
    while ((e = readdir(d)) != NULL) {
        char wdir[1024];
        DIR *d2;
        struct dirent *e2;
        if (e->d_name[0] != 'w') {
            continue;
        }
        if (strncmp(e->d_name, "w4f17", 5u) != 0) {
            continue;
        }
        (void)snprintf(wdir, sizeof(wdir), "%s/%s", jdir, e->d_name);
        d2 = opendir(wdir);
        if (d2 == NULL) {
            continue;
        }
        while ((e2 = readdir(d2)) != NULL) {
            if (strstr(e2->d_name, ".log") != NULL) {
                size_t wa = strlen(wdir);
                size_t nb = strlen(e2->d_name);
                if (wa + nb + 2u <= cap) {
                    memcpy(out, wdir, wa);
                    out[wa] = '/';
                    memcpy(out + wa + 1u, e2->d_name, nb + 1u);
                    closedir(d2);
                    closedir(d);
                    return 1;
                }
            }
        }
        closedir(d2);
    }
    closedir(d);
    return 0;
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    lv_outbox_record rec;
    char path[1024];
    lv_err err;
    int ok = 0;

    if (!m6ao_start(&e, "advcorrupt")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.advcorrupt", 1u);
    if (m6ao_register(&e, &a, 1, NULL) == LV_OK &&
        m6ao_submit(&e, &a, 900u, &rec) == LV_OK) {
        ok = 1;
    }
    m6ao_check(R, "submit before journal tamper", ok == 1, "setup failed");
    m6ao_close_outbox(&e);
    m6ao_close_faults(&e);
    m6ao_close_store(&e);
    m6ao_check(R, "find real outbox journal segment",
               find_outbox_journal(e.root, path, sizeof(path)) != 0,
               "journal not found under %s", e.root);
    if (find_outbox_journal(e.root, path, sizeof(path)) != 0) {
        /* flip the last byte of the frame -> stored FNV checksum mismatch */
        FILE *f = fopen(path, "r+b");
        if (f != NULL) {
            if (fseek(f, -1L, SEEK_END) == 0) {
                int c = fgetc(f);
                if (c != EOF && fseek(f, -1L, SEEK_END) == 0) {
                    (void)fputc(c ^ 0xff, f);
                    (void)fflush(f);
                }
            }
            (void)fclose(f);
        }
    }
    err = m6ao_store_open(&e);
    m6ao_check(R, "reopen store after tamper", err == LV_OK, "err=%u",
               (unsigned)err);
    if (err == LV_OK) {
        (void)m6ao_open_faults(&e);
        e.ob = NULL;
        err = m6ao_open_outbox(&e);
        m6ao_check(R, "corrupted journal makes outbox open fail closed",
                   err == LV_E_TYPE_MISMATCH && e.ob == NULL,
                   "open err=%u ob=%p", (unsigned)err, (void *)e.ob);
    }
    /* restore a healthy store state for cleanup by removing the root */
    m6ao_close_outbox(&e);
    m6ao_close_faults(&e);
    m6ao_close_store(&e);
    m6ao_stop(&e);
    return m6ao_finish(R, "adv-m6a-outbox-corrupt-journal");
}
