/* M6b store unit test A: open/caps/info, object areas, durability/volatile,
 * read-only, explicit sync and fault injection (real /var/tmp filesystem). */
#include <lvmps/common.h>
#include <lvmps/kernel/store.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const lv_store_ops *lvmps_store_ops_v1(void);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char g_root[512];

static void make_root(const char *tag)
{
    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-store-%s-XXXXXX", tag);
    CHECK(mkdtemp(g_root) != NULL);
}

static void cleanup_root(void)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    if (system(cmd) != 0) {
        fprintf(stderr, "warning: cleanup failed\n");
    }
}

static lv_store *open_store(const lv_store_ops *ops, uint32_t flags,
                            uint32_t required, const char *backend, lv_diag *diag)
{
    lv_store_open_config cfg;
    lv_store *store = NULL;
    lv_err err;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.flags = flags;
    cfg.root_path = g_root;
    cfg.backend_id = backend;
    cfg.required_durability = required;
    err = ops->open(&cfg, &store, diag);
    CHECK(err == LV_OK);
    return store;
}

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_diag diag;
    lv_store *store;
    lv_store *store2;
    lv_store_caps caps;
    lv_store_info info;
    lv_store_write_result wres;
    lv_store_object_spec spec;
    lv_store_object_read rspec;
    lv_store_object_info oinfo;
    lv_bytes_out bout;
    uint8_t buf[256];
    char src_path[640];
    int i;

    CHECK(ops != NULL);
    CHECK(ops->api_version == LVMPS_STORE_API_VERSION);
    CHECK(ops->struct_size == sizeof(lv_store_ops));

    /* caps without an open handle. */
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps);
    CHECK(ops->caps(NULL, NULL, NULL, &caps, &diag) == LV_OK);
    CHECK((caps.capability_mask & LVMPS_STORE_CAPS_AT3) == LVMPS_STORE_CAPS_AT3);
    CHECK((caps.flags & LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED) != 0u);
    CHECK(caps.max_durability == LV_AT3_REPO_COMMIT);
    CHECK(ops->caps(NULL, "no-such-backend", NULL, &caps, &diag) == LV_E_NOT_READY);

    make_root("core");
    store = open_store(ops, 0u, LV_AT3_REPO_COMMIT, NULL, &diag);
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(ops->info(store, &info, &diag) == LV_OK);
    CHECK(info.effective_durability == LV_AT3_REPO_COMMIT);
    CHECK((info.flags & LV_STORE_INFO_FLAG_POWERLOSS_UNVERIFIED) != 0u);
    CHECK((info.flags & LV_STORE_INFO_FLAG_VOLATILE) == 0u);

    /* Open failures: AT4 above effective, bad args, volatile backend rules. */
    {
        lv_store_open_config cfg;
        lv_store *bad = NULL;
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = sizeof(cfg);
        cfg.root_path = g_root;
        cfg.required_durability = LV_AT4_CROSS_REPO;
        CHECK(ops->open(&cfg, &bad, &diag) == LV_E_OUT_OF_SCOPE &&
              diag.reason == LV_REASON_MISSING_COVERAGE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);
        CHECK(bad == NULL);
        cfg.required_durability = LV_AT1_ATOMIC_REPLACE;
        cfg.backend_id = "volatile";
        CHECK(ops->open(&cfg, &bad, &diag) == LV_E_OUT_OF_SCOPE &&
              diag.reason == LV_REASON_MISSING_COVERAGE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_VOLATILE_NOT_EXPLICIT) == 0);
        cfg.flags = LV_STORE_OPEN_FLAG_VOLATILE;
        cfg.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->open(&cfg, &bad, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);
        cfg.required_durability = LV_AT0_CONTEXT;
        CHECK(ops->open(&cfg, &bad, &diag) == LV_OK);
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(ops->info(bad, &info, &diag) == LV_OK);
        CHECK(info.effective_durability == LV_AT0_CONTEXT);
        CHECK((info.flags & LV_STORE_INFO_FLAG_VOLATILE) != 0u);
        CHECK(ops->close(bad, &diag) == LV_OK);
    }

    /* ---- dev object: inline publish, read, idempotent, conflict ---- */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.namespace = "tool";
    spec.name = "hello.bin";
    spec.data.ptr = (const uint8_t *)"hello store";
    spec.data.len = 11;
    spec.required_durability = LV_AT0_CONTEXT;
    memset(&wres, 0, sizeof(wres));
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED);
    CHECK(wres.achieved_durability == LV_AT1_ATOMIC_REPLACE);
    CHECK(wres.persisted == 1u);
    CHECK(wres.size == 11u);
    /* idempotent */
    memset(&wres, 0, sizeof(wres));
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 1u);
    /* different content for the same name -> conflict, never overwrite */
    {
        lv_store_object_spec s2 = spec;
        s2.data.ptr = (const uint8_t *)"different";
        s2.data.len = 9;
        CHECK(ops->publish_object(store, &s2, &wres, &diag) == LV_E_TYPE_MISMATCH &&
              diag.reason == LV_REASON_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_CONFLICT) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED || wres.outcome == 0u);
    }
    /* read back and verify digest */
    memset(&rspec, 0, sizeof(rspec));
    rspec.struct_size = sizeof(rspec);
    rspec.area = LV_STORE_AREA_ARTIFACT_DEV;
    rspec.namespace = "tool";
    rspec.name = "hello.bin";
    memset(&oinfo, 0, sizeof(oinfo));
    bout.buf = buf;
    bout.cap = sizeof(buf);
    bout.len = 0u;
    CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_OK);
    CHECK(bout.len == 11u && memcmp(buf, "hello store", 11) == 0);
    CHECK(oinfo.size == 11u && oinfo.persisted == 1u);
    CHECK(oinfo.digest.algorithm == LVMPS_DIGEST_SHA256);
    /* insufficient output buffer: no partial write, len = required */
    memset(buf, 0xAA, sizeof(buf));
    bout.buf = buf;
    bout.cap = 4u;
    bout.len = 0u;
    CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_E_ARENA_FULL &&
          bout.len == 11u && buf[0] == 0xAA);
    /* missing object */
    rspec.name = "missing.bin";
    bout.cap = sizeof(buf);
    CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_E_STALE_HANDLE &&
          diag.reason == LV_REASON_HANDLE_STALE &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_MISSING) == 0);

    /* ---- source_path ingest with expected_size check ---- */
    snprintf(src_path, sizeof(src_path), "%s/ingest.bin", g_root);
    {
        FILE *fp = fopen(src_path, "wb");
        CHECK(fp != NULL);
        fwrite("ABCDEF", 1u, 6u, fp);
        fclose(fp);
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "ingested.bin";
    spec.source_path = src_path;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    spec.expected_size = 6u;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(wres.size == 6u && wres.persisted == 1u);
    spec.name = "bad-size.bin";
    spec.expected_size = 7u;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_TYPE_MISMATCH &&
          strcmp(diag.detail, "artifact.size") == 0);
    /* source_path AND inline data together -> rejected */
    spec.name = "both.bin";
    spec.expected_size = 0u;
    spec.data.ptr = (const uint8_t *)"x";
    spec.data.len = 1u;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_INTERNAL);

    /* ---- release object ---- */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_RELEASE;
    spec.name = "rel/app.bin";
    spec.data.ptr = (const uint8_t *)"release payload";
    spec.data.len = 15;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(wres.achieved_durability == LV_AT1_ATOMIC_REPLACE && wres.persisted == 1u);
    spec.required_durability = LV_AT0_CONTEXT;
    spec.name = "rel/at0.bin";
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);

    /* ---- structure object (AT3 via git) ---- */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_STRUCTURE;
    spec.namespace = "manifests";
    spec.name = "app/manifest.txt";
    spec.data.ptr = (const uint8_t *)"manifest v1\n";
    spec.data.len = 12;
    spec.required_durability = LV_AT3_REPO_COMMIT;
    memset(&wres, 0, sizeof(wres));
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED);
    CHECK(wres.achieved_durability == LV_AT3_REPO_COMMIT && wres.persisted == 1u);
    CHECK(strlen(wres.commit.hex) == 40u);
    {
        lv_git_oid c1 = wres.commit;
        lv_git_oid c2;
        /* idempotent: same content does not create an empty commit */
        CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
        CHECK(strcmp(wres.commit.hex, c1.hex) == 0);
        /* conflict */
        spec.data.ptr = (const uint8_t *)"manifest v2\n";
        CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_CONFLICT) == 0);
        /* read at explicit revision and at head */
        memset(&rspec, 0, sizeof(rspec));
        rspec.struct_size = sizeof(rspec);
        rspec.area = LV_STORE_AREA_STRUCTURE;
        rspec.namespace = "manifests";
        rspec.name = "app/manifest.txt";
        rspec.revision = c1.hex;
        bout.buf = buf;
        bout.cap = sizeof(buf);
        CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_OK);
        CHECK(bout.len == 12u && memcmp(buf, "manifest v1\n", 12) == 0);
        CHECK(strcmp(oinfo.commit.hex, c1.hex) == 0);
        CHECK(oinfo.durability == LV_AT3_REPO_COMMIT);
        /* unknown revision is rejected, not fallen back to head */
        rspec.revision = "0000000000000000000000000000000000000000";
        CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_E_STALE_HANDLE);
        /* a new object path creates a new commit; old revision stays readable.
         * (Same-name different-content is a conflict above: structure objects
         * are immutable; history grows by new paths/commits, never overwrite.) */
        spec.name = "app/manifest2.txt";
        spec.data.ptr = (const uint8_t *)"manifest v2\n";
        spec.data.len = 12;
        CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
        c2 = wres.commit;
        CHECK(strcmp(c2.hex, c1.hex) != 0);
        rspec.name = "app/manifest.txt";
        rspec.revision = c1.hex;
        bout.cap = sizeof(buf);
        CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_OK);
        CHECK(memcmp(buf, "manifest v1\n", 12) == 0);
        rspec.revision = NULL;
        bout.cap = sizeof(buf);
        CHECK(ops->read_object(store, &rspec, &bout, &oinfo, &diag) == LV_OK);
        CHECK(strcmp(oinfo.commit.hex, c2.hex) == 0); /* head commit */
        /* reserved internal prefix is refused for user objects */
        spec.namespace = ".lvmps";
        spec.name = "evil";
        spec.data.ptr = (const uint8_t *)"x";
        spec.data.len = 1;
        CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_NAME) == 0);
    }
    /* structure object with wrong durability is rejected */
    spec.namespace = NULL;
    spec.name = "plain.txt";
    spec.data.ptr = (const uint8_t *)"plain";
    spec.data.len = 5;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);
    /* path escaping rejected */
    spec.required_durability = LV_AT3_REPO_COMMIT;
    spec.name = "../escape";
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_NAME) == 0);
    spec.name = "/abs";
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE);

    /* ---- explicit sync ---- */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "sync.bin";
    spec.data.ptr = (const uint8_t *)"sync me";
    spec.data.len = 7;
    spec.required_durability = LV_AT1_ATOMIC_REPLACE;
    CHECK(ops->publish_object(store, &spec, &wres, &diag) == LV_OK);
    CHECK(ops->sync(store, LV_STORE_AREA_ARTIFACT_DEV, NULL, "sync.bin",
                    LV_STORE_SYNC_ALL, LV_AT1_ATOMIC_REPLACE, &wres, &diag) == LV_OK);
    CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 1u);
    CHECK(ops->sync(store, LV_STORE_AREA_ARTIFACT_DEV, NULL, "nope.bin",
                    LV_STORE_SYNC_ALL, LV_AT1_ATOMIC_REPLACE, &wres, &diag) ==
          LV_E_STALE_HANDLE && strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_MISSING) == 0);
    CHECK(ops->sync(store, LV_STORE_AREA_ARTIFACT_DEV, NULL, "sync.bin",
                    LV_STORE_SYNC_ALL, LV_AT4_CROSS_REPO, &wres, &diag) ==
          LV_E_OUT_OF_SCOPE && strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);

    /* ---- read-only open ---- */
    store2 = open_store(ops, LV_STORE_OPEN_FLAG_READ_ONLY, LV_AT0_CONTEXT, NULL, &diag);
    memset(&rspec, 0, sizeof(rspec));
    rspec.struct_size = sizeof(rspec);
    rspec.area = LV_STORE_AREA_ARTIFACT_DEV;
    rspec.namespace = "tool";
    rspec.name = "hello.bin";
    bout.buf = buf;
    bout.cap = sizeof(buf);
    { lv_err re = ops->read_object(store2, &rspec, &bout, &oinfo, &diag); if (re != LV_OK) fprintf(stderr, "ro read err=%d reason=%s detail=%s\n", (int)re, lvmps_reason_name(diag.reason), diag.detail ? diag.detail : "(null)"); CHECK(re == LV_OK); }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.area = LV_STORE_AREA_ARTIFACT_DEV;
    spec.name = "ro.bin";
    spec.data.ptr = (const uint8_t *)"x";
    spec.data.len = 1;
    CHECK(ops->publish_object(store2, &spec, &wres, &diag) == LV_E_NOT_READY &&
          diag.reason == LV_REASON_NOT_READY &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_READ_ONLY) == 0);
    CHECK(ops->close(store2, &diag) == LV_OK);
    CHECK(ops->close(store, &diag) == LV_OK);

    /* ================= fault injection and volatile mode ================= */
    {
        lv_store_open_config cfg;
        lv_store *fs;
        const char *faults[] = {"fsync_file_fail", "fsync_dir_fail", "write_fail",
                                "enospc", "short_write", "rename_fail",
                                "commit_fail", "commit_unknown", NULL};
        (void)faults;
        /* invalid fault token rejects open */
        setenv("LVMPS_STORE_FAULT", "bogus_token", 1);
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = sizeof(cfg);
        cfg.root_path = g_root;
        cfg.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->open(&cfg, &fs, &diag) == LV_E_INTERNAL &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_ARGS) == 0);
        unsetenv("LVMPS_STORE_FAULT");

        /* fsync_file_fail: not published, nothing visible */
        make_root("fault");
        setenv("LVMPS_STORE_FAULT", "fsync_file_fail", 1);
        fs = open_store(ops, 0u, LV_AT1_ATOMIC_REPLACE, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = sizeof(spec);
        spec.area = LV_STORE_AREA_ARTIFACT_DEV;
        spec.name = "f1.bin";
        spec.data.ptr = (const uint8_t *)"abcdef";
        spec.data.len = 6;
        spec.required_durability = LV_AT1_ATOMIC_REPLACE;
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_SYNC_FAILED) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED && wres.persisted == 0u);
        CHECK(access("/var/tmp", F_OK) == 0);
        {
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_ARTIFACT_DEV;
            rr.name = "f1.bin";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(fs, &rr, &bout, &oinfo, &diag) == LV_E_STALE_HANDLE);
        }
        CHECK(ops->close(fs, &diag) == LV_OK);

        /* fsync_dir_fail: visible but PUBLISHED_UNSYNCED / UNKNOWN, persisted 0 */
        setenv("LVMPS_STORE_FAULT", "fsync_dir_fail", 1);
        fs = open_store(ops, 0u, LV_AT1_ATOMIC_REPLACE, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_SYNC_UNKNOWN) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_PUBLISHED_UNSYNCED && wres.persisted == 0u);
        {
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_ARTIFACT_DEV;
            rr.name = "f1.bin";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(fs, &rr, &bout, &oinfo, &diag) == LV_OK);
        }
        CHECK(ops->close(fs, &diag) == LV_OK);

        /* write_fail -> NOT_PUBLISHED / store.io */
        setenv("LVMPS_STORE_FAULT", "write_fail", 1);
        fs = open_store(ops, 0u, LV_AT1_ATOMIC_REPLACE, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        spec.name = "f2.bin";
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_NOT_READY &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_IO) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED && wres.persisted == 0u);
        CHECK(ops->close(fs, &diag) == LV_OK);

        /* enospc -> E_ARENA_FULL/CAPACITY store.no_space, nothing left */
        setenv("LVMPS_STORE_FAULT", "enospc", 1);
        fs = open_store(ops, 0u, LV_AT1_ATOMIC_REPLACE, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_ARENA_FULL &&
              diag.reason == LV_REASON_CAPACITY &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_NO_SPACE) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED && wres.persisted == 0u);
        CHECK(ops->close(fs, &diag) == LV_OK);

        /* short_write: the write loop completes correctly */
        setenv("LVMPS_STORE_FAULT", "short_write", 1);
        fs = open_store(ops, 0u, LV_AT1_ATOMIC_REPLACE, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_OK);
        CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.size == 6u);
        {
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_ARTIFACT_DEV;
            rr.name = "f2.bin";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(fs, &rr, &bout, &oinfo, &diag) == LV_OK);
            CHECK(bout.len == 6u && memcmp(buf, "abcdef", 6) == 0);
        }
        CHECK(ops->close(fs, &diag) == LV_OK);
        cleanup_root();

        /* structure commit_fail / commit_unknown */
        make_root("commitfault");
        setenv("LVMPS_STORE_FAULT", "commit_fail", 1);
        fs = open_store(ops, 0u, LV_AT3_REPO_COMMIT, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = sizeof(spec);
        spec.area = LV_STORE_AREA_STRUCTURE;
        spec.name = "one.txt";
        spec.data.ptr = (const uint8_t *)"one";
        spec.data.len = 3;
        spec.required_durability = LV_AT3_REPO_COMMIT;
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_NOT_READY &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_IO) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED && wres.persisted == 0u);
        CHECK(ops->close(fs, &diag) == LV_OK);

        setenv("LVMPS_STORE_FAULT", "commit_unknown", 1);
        fs = open_store(ops, 0u, LV_AT3_REPO_COMMIT, NULL, &diag);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(fs, &spec, &wres, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_SYNC_UNKNOWN) == 0);
        CHECK(wres.outcome == LV_STORE_OUTCOME_UNKNOWN && wres.persisted == 0u);
        CHECK(strlen(wres.commit.hex) == 40u);
        {
            /* the ref did advance: the object is readable and re-publishing the
             * same content is idempotent (no false "not published" claim) */
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_STRUCTURE;
            rr.name = "one.txt";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(fs, &rr, &bout, &oinfo, &diag) == LV_OK);
            CHECK(bout.len == 3u && memcmp(buf, "one", 3) == 0);
        }
        CHECK(ops->close(fs, &diag) == LV_OK);
        cleanup_root();
    }

    /* ---- explicit volatile open of the posix backend ---- */
    {
        lv_store_open_config cfg;
        lv_store *vs = NULL;
        make_root("volatile");
        setenv("LVMPS_STORE_FAULT", "", 1);
        unsetenv("LVMPS_STORE_FAULT");
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = sizeof(cfg);
        cfg.flags = LV_STORE_OPEN_FLAG_VOLATILE;
        cfg.root_path = g_root;
        cfg.required_durability = LV_AT0_CONTEXT;
        CHECK(ops->open(&cfg, &vs, &diag) == LV_OK);
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(ops->info(vs, &info, &diag) == LV_OK);
        CHECK(info.effective_durability == LV_AT0_CONTEXT);
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = sizeof(spec);
        spec.area = LV_STORE_AREA_ARTIFACT_DEV;
        spec.name = "v.bin";
        spec.data.ptr = (const uint8_t *)"volatile";
        spec.data.len = 8;
        spec.required_durability = LV_AT0_CONTEXT;
        memset(&wres, 0, sizeof(wres));
        CHECK(ops->publish_object(vs, &spec, &wres, &diag) == LV_OK);
        CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 0u);
        spec.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->publish_object(vs, &spec, &wres, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);
        /* visible in-context */
        {
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_ARTIFACT_DEV;
            rr.name = "v.bin";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(vs, &rr, &bout, &oinfo, &diag) == LV_OK);
            CHECK(oinfo.durability == LV_AT0_CONTEXT && oinfo.persisted == 0u);
        }
        CHECK(ops->close(vs, &diag) == LV_OK);
        /* nothing persisted: a durable open of the same root sees no artifact */
        store = open_store(ops, 0u, LV_AT0_CONTEXT, NULL, &diag);
        {
            lv_store_object_read rr;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_ARTIFACT_DEV;
            rr.name = "v.bin";
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(store, &rr, &bout, &oinfo, &diag) == LV_E_STALE_HANDLE);
        }
        CHECK(ops->close(store, &diag) == LV_OK);
        cleanup_root();
    }

    (void)i;
    printf("M6B STORE CORE: PASS\n");
    return 0;
}
