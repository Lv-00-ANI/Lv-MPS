/* lv-MPS v1.11 internal: host-side instance-scoped kernel service bindings. */
#include "internal/protocol/service_registry.h"

#include <pthread.h>
#include <string.h>

typedef struct host_svc_entry {
    uint32_t used;
    uint32_t kind;
    const void *ops;
    uint64_t boot_generation;
    const lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
} host_svc_entry;

static pthread_mutex_t g_svc_lock = PTHREAD_MUTEX_INITIALIZER;
static host_svc_entry g_svc_entries[LVMPS_HOST_SERVICE_MAX];

static uint64_t svc_boot_generation(void)
{
    lv_mono_time now;

    memset(&now, 0, sizeof(now));
    if (lvmps_clock_mono(&now) != LV_OK) {
        return 0u;
    }
    return now.boot_generation;
}

lv_err lvmps_host_service_register(uint32_t kind, const void *ops,
                                   const lv_arena *arena,
                                   lv_cell_core *cells, lv_gate *gate)
{
    uint32_t i;
    uint32_t free_idx = LVMPS_HOST_SERVICE_MAX;
    uint64_t boot;
    lv_err err = LV_OK;

    if (ops == NULL || kind < (uint32_t)LV_HOST_SVC_PROTOCOL_SYSTEM ||
        kind > (uint32_t)LV_HOST_SVC_ASSEMBLY || cells == NULL) {
        return LV_E_INTERNAL;
    }
    boot = svc_boot_generation();
    if (boot == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&g_svc_lock) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < LVMPS_HOST_SERVICE_MAX; ++i) {
        if (g_svc_entries[i].used != 0u) {
            if (g_svc_entries[i].kind == kind &&
                g_svc_entries[i].ops == ops) {
                g_svc_entries[i].boot_generation = boot;
                g_svc_entries[i].arena = arena;
                g_svc_entries[i].cells = cells;
                g_svc_entries[i].gate = gate;
                pthread_mutex_unlock(&g_svc_lock);
                return LV_OK;
            }
        } else if (free_idx == LVMPS_HOST_SERVICE_MAX) {
            free_idx = i;
        }
    }
    if (free_idx == LVMPS_HOST_SERVICE_MAX) {
        err = LV_E_POOL_FULL;
    } else {
        g_svc_entries[free_idx].used = 1u;
        g_svc_entries[free_idx].kind = kind;
        g_svc_entries[free_idx].ops = ops;
        g_svc_entries[free_idx].boot_generation = boot;
        g_svc_entries[free_idx].arena = arena;
        g_svc_entries[free_idx].cells = cells;
        g_svc_entries[free_idx].gate = gate;
    }
    pthread_mutex_unlock(&g_svc_lock);
    return err;
}

void lvmps_host_service_unregister(uint32_t kind, const void *ops)
{
    uint32_t i;

    if (ops == NULL || pthread_mutex_lock(&g_svc_lock) != 0) {
        return;
    }
    for (i = 0u; i < LVMPS_HOST_SERVICE_MAX; ++i) {
        if (g_svc_entries[i].used != 0u &&
            g_svc_entries[i].kind == kind &&
            g_svc_entries[i].ops == ops) {
            memset(&g_svc_entries[i], 0, sizeof(g_svc_entries[i]));
        }
    }
    pthread_mutex_unlock(&g_svc_lock);
}

const void *lvmps_host_service_lookup(uint32_t kind, const lv_arena *arena,
                                      lv_cell_core *cells, lv_gate *gate)
{
    uint32_t i;
    uint32_t matches = 0u;
    uint32_t arena_matches = 0u;
    const void *found = NULL;
    const void *arena_found = NULL;
    uint64_t boot;

    if (cells == NULL) {
        return NULL;
    }
    boot = svc_boot_generation();
    if (boot == 0u || pthread_mutex_lock(&g_svc_lock) != 0) {
        return NULL;
    }
    for (i = 0u; i < LVMPS_HOST_SERVICE_MAX; ++i) {
        const host_svc_entry *e = &g_svc_entries[i];
        if (e->used == 0u || e->kind != kind ||
            e->boot_generation != boot || e->cells != cells ||
            e->gate != gate) {
            continue;
        }
        matches += 1u;
        found = e->ops;
        if (e->arena == arena) {
            arena_matches += 1u;
            arena_found = e->ops;
        }
    }
    pthread_mutex_unlock(&g_svc_lock);
    if (matches == 1u) {
        return found;
    }
    if (matches > 1u && arena_matches == 1u) {
        return arena_found;
    }
    return NULL;
}

uint32_t lvmps_host_service_count(uint32_t kind)
{
    uint32_t i;
    uint32_t n = 0u;

    if (pthread_mutex_lock(&g_svc_lock) != 0) {
        return 0u;
    }
    for (i = 0u; i < LVMPS_HOST_SERVICE_MAX; ++i) {
        if (g_svc_entries[i].used != 0u && g_svc_entries[i].kind == kind) {
            n += 1u;
        }
    }
    pthread_mutex_unlock(&g_svc_lock);
    return n;
}
