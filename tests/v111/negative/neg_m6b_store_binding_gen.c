/* LVMPS-NEG: reason=E_CONSTRAINT_CHANGED exit=1 side_effect=0 */
/* A lower binding generation never rolls back or re-activates an earlier
 * record; the current generation stays in place. */
#include <lvmps/common.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/binding.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_root[512];
static void make_root(const char *tag)
{
    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-neg-%s-XXXXXX", tag);
    if (mkdtemp(g_root) == NULL) { fprintf(stderr, "mkdtemp failed\n"); exit(3); }
}
static void cleanup_root(void)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    if (system(cmd) != 0) { fprintf(stderr, "warning: cleanup failed\n"); }
}

extern const lv_store_ops *lvmps_store_ops_v1(void);

static lv_binding_record make_rec(uint64_t gen)
{
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = sizeof(r);
    r.kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.key.scope = LV_BINDING_SCOPE_DOMAIN;
    r.key.realm = 5u;
    r.key.domain = 6u;
    r.record_generation = gen;
    r.u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r.u.disposal.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r.u.disposal.issuer_id_hash = 0x99u;
    return r;
}

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    lv_store *st = NULL;
    lv_diag diag;
    lv_binding_record b1 = make_rec(1u);
    lv_binding_record b2 = make_rec(2u);
    lv_store_write_result wres;
    lv_binding_key key;
    lv_binding_state state;
    lv_binding_record cur;
    lv_err err;

    make_root("bgen");
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.root_path = g_root;
    cfg.required_durability = LV_AT3_REPO_COMMIT;
    if (ops->open(&cfg, &st, &diag) != LV_OK) { cleanup_root(); return 3; }
    if (ops->put_binding(st, &b1, LV_AT3_REPO_COMMIT, &wres, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    if (ops->put_binding(st, &b2, LV_AT3_REPO_COMMIT, &wres, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    err = ops->put_binding(st, &b1, LV_AT3_REPO_COMMIT, &wres, &diag);
    if (err != LV_E_CONSTRAINT_CHANGED || diag.reason != LV_REASON_BINDING_STALE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_GENERATION) != 0 ||
        wres.outcome != LV_STORE_OUTCOME_NOT_PUBLISHED) {
        ops->close(st, &diag);
        cleanup_root();
        return 3;
    }
    memset(&key, 0, sizeof(key));
    key.scope = LV_BINDING_SCOPE_DOMAIN;
    key.realm = 5u;
    key.domain = 6u;
    memset(&cur, 0, sizeof(cur));
    if (ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL, NULL,
                         &state, &cur, &diag) != LV_OK ||
        cur.record_generation != 2u || state != LV_BINDING_STATE_ACTIVE) {
        ops->close(st, &diag);
        cleanup_root();
        return 3;
    }
    ops->close(st, &diag);
    cleanup_root();
    printf("LVMPS-NEG-RESULT exit=1 reason=E_CONSTRAINT_CHANGED side_effect=0\n");
    return 1;
}
