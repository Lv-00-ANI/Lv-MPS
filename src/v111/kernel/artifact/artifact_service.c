/* lv-MPS v1.11 artifact service: ops table, provider open/close and exported
 * symbol lvmps_artifact_ops_v1.
 *
 * lvmps_artifact_ops_v1() returns a template whose ctx is NULL; real callers
 * use lvmps_artifact_provider_open(root_path, 0, &ops, &diag) which returns an
 * ops table bound to the area root (call ops->put(ops->ctx, ...) etc.) and
 * lvmps_artifact_provider_close(ops) exactly once (NULL is a no-op).
 */
#include <lvmps/kernel/artifact.h>

#include "../../internal/artifact/artifact_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const lv_artifact_ops g_artifact_base_ops = {
    .api_version = LVMPS_ARTIFACT_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_artifact_ops),
    .ctx = NULL,
    .put = lvmps_artifact_put,
    .verify = lvmps_artifact_verify,
    .locate = lvmps_artifact_locate,
    .verify_image_artifacts = lvmps_artifact_verify_image_artifacts,
    .encode_release_manifest = lvmps_artifact_encode_release_manifest,
    .verify_release = lvmps_artifact_verify_release,
    .check_reproducible = lvmps_artifact_check_reproducible,
    .publish_release = lvmps_artifact_publish_release
};

const lv_artifact_ops *lvmps_artifact_ops_v1(void)
{
    return &g_artifact_base_ops;
}

static lv_err parse_fault_env(const char *value, uint32_t *out_mask, lv_diag *diag)
{
    uint32_t mask = 0u;
    const char *p = value;

    while (p != NULL && *p != '\0') {
        const char *comma = strchr(p, ',');
        size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        char token[64];
        if (len > 0u && len < sizeof(token)) {
            memcpy(token, p, len);
            token[len] = '\0';
            if (strcmp(token, "fsync_file_fail") == 0) {
                mask |= LVMPS_ARTIFACT_FAULT_FSYNC_FILE;
            } else if (strcmp(token, "fsync_dir_fail") == 0) {
                mask |= LVMPS_ARTIFACT_FAULT_FSYNC_DIR;
            } else if (strcmp(token, "rename_fail") == 0) {
                mask |= LVMPS_ARTIFACT_FAULT_RENAME;
            } else if (strcmp(token, "write_fail") == 0) {
                mask |= LVMPS_ARTIFACT_FAULT_WRITE;
            } else if (strcmp(token, "enospc") == 0) {
                mask |= LVMPS_ARTIFACT_FAULT_ENOSPC;
            } else {
                return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_ARTIFACT_DETAIL_ARGS);
            }
        } else if (len != 0u) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
    *out_mask = mask;
    return LV_OK;
}

lv_err lvmps_artifact_provider_open(const char *root_path, uint32_t flags,
                                    lv_artifact_ops **out_ops, lv_diag *diag)
{
    struct lv_artifact_ctx *ctx;
    lv_artifact_ops *ops;
    struct stat st;
    uint32_t fault_mask = 0u;
    const char *fault_env;

    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (root_path == NULL || root_path[0] == '\0' || flags != 0u ||
        out_ops == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    fault_env = getenv("LVMPS_ARTIFACT_FAULT");
    if (fault_env != NULL && fault_env[0] != '\0') {
        lv_err ferr = parse_fault_env(fault_env, &fault_mask, diag);
        if (ferr != LV_OK) {
            return ferr;
        }
    }
    ctx = (struct lv_artifact_ctx *)calloc(1u, sizeof(*ctx));
    if (ctx == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    {
        pthread_mutexattr_t attr;
        int mrc;
        if (pthread_mutexattr_init(&attr) != 0) {
            free(ctx);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        (void)pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        mrc = pthread_mutex_init(&ctx->lock, &attr);
        pthread_mutexattr_destroy(&attr);
        if (mrc != 0) {
            free(ctx);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
    }
    ctx->root_path = strdup(root_path);
    ctx->fault_mask = fault_mask;
    ctx->effective_durability = LV_AT2_MULTI_FILE;
    if (ctx->root_path == NULL) {
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    /* Create the root directory (and parents) if missing. */
    {
        char tmp[4096];
        size_t len = strlen(ctx->root_path);
        size_t i;
        bool ok = len < sizeof(tmp);
        if (ok) {
            memcpy(tmp, ctx->root_path, len + 1u);
            while (len > 1u && tmp[len - 1u] == '/') {
                tmp[--len] = '\0';
            }
            for (i = 1u; i < len && ok; ++i) {
                if (tmp[i] == '/') {
                    tmp[i] = '\0';
                    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                        ok = false;
                    }
                    tmp[i] = '/';
                }
            }
            if (ok && mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                ok = false;
            }
        }
        if (!ok || stat(ctx->root_path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            free(ctx->root_path);
            pthread_mutex_destroy(&ctx->lock);
            free(ctx);
            return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_ARTIFACT_DETAIL_IO);
        }
    }
    ops = (lv_artifact_ops *)malloc(sizeof(*ops));
    if (ops == NULL) {
        free(ctx->root_path);
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    *ops = g_artifact_base_ops;
    ops->ctx = ctx;
    *out_ops = ops;
    lvmps_diag_clear(diag);
    return LV_OK;
}

void lvmps_artifact_provider_close(lv_artifact_ops *ops)
{
    struct lv_artifact_ctx *ctx;
    if (ops == NULL) {
        return;
    }
    ctx = (struct lv_artifact_ctx *)ops->ctx;
    if (ctx != NULL) {
        free(ctx->root_path);
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
    }
    free(ops);
}
