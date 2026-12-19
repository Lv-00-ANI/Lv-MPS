/* Shared helpers for loader fixture plugins (tests/v111/fixtures/loader_*.c).
 * These are real shared objects loaded by lvmps_plugin_loader_load; they use
 * only the public kernel plugin ABI. */
#ifndef LVMPS_LOADER_FIXTURE_COMMON_H
#define LVMPS_LOADER_FIXTURE_COMMON_H

#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LF_MAGIC ((void *)(uintptr_t)0x5A5A5A5AUL)

static uint64_t lf_fnv1a64(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    size_t i;
    if (s == NULL) {
        return 0;
    }
    for (i = 0u; p[i] != 0u; ++i) {
        hash ^= (uint64_t)p[i];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

static void lf_trace(const char *event)
{
    const char *path = getenv("LVMPS_TEST_TRACE");
    FILE *f;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    f = fopen(path, "a");
    if (f != NULL) {
        fprintf(f, "%s\n", event);
        fclose(f);
    }
}

static void lf_touch(const char *env_name)
{
    const char *path = getenv(env_name);
    FILE *f;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    f = fopen(path, "w");
    if (f != NULL) {
        fclose(f);
    }
}

static int lf_wait_for(const char *env_name, int timeout_ms)
{
    const char *path = getenv(env_name);
    int waited = 0;
    if (path == NULL || path[0] == '\0') {
        return 1;
    }
    while (waited < timeout_ms) {
        struct timespec ts;
        if (access(path, F_OK) == 0) {
            return 1;
        }
        ts.tv_sec = 0;
        ts.tv_nsec = 5000000L;
        (void)nanosleep(&ts, NULL);
        waited += 5;
    }
    return access(path, F_OK) == 0;
}

static void lf_trace_state(const char *prefix, void *state)
{
    char line[96];
    if (state == LF_MAGIC) {
        snprintf(line, sizeof(line), "%s:magic", prefix);
    } else {
        snprintf(line, sizeof(line), "%s:badstate", prefix);
    }
    lf_trace(line);
}

#define LF_PLUGIN(ID, VER, ABIM, ABIN, KIND, FLAGS, REQ, INITFN, FINIFN, DEPS, NDEP) \
    static lv_kernel_plugin_desc g_lf_desc; \
    static int g_lf_desc_ready; \
    const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void); \
    const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void) \
    { \
        if (!g_lf_desc_ready) { \
            memset(&g_lf_desc, 0, sizeof(g_lf_desc)); \
            g_lf_desc.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION; \
            g_lf_desc.kind = (uint32_t)(KIND); \
            g_lf_desc.version = (uint32_t)(VER); \
            g_lf_desc.flags = (uint32_t)(FLAGS); \
            g_lf_desc.plugin_id = (ID); \
            g_lf_desc.plugin_id_hash = lf_fnv1a64((ID) != NULL ? (ID) : ""); \
            g_lf_desc.abi_major = (uint32_t)(ABIM); \
            g_lf_desc.abi_minor = (uint32_t)(ABIN); \
            g_lf_desc.required_mechanisms = (uint64_t)(REQ); \
            g_lf_desc.dependencies = (DEPS); \
            g_lf_desc.dependency_count = (uint32_t)(NDEP); \
            g_lf_desc.build_id = "loader-fixture"; \
            g_lf_desc.init = (INITFN); \
            g_lf_desc.fini = (FINIFN); \
            g_lf_desc_ready = 1; \
        } \
        return &g_lf_desc; \
    }

#endif
