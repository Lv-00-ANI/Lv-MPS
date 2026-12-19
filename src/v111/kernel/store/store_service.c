/* lv-MPS v1.11 store service: ops table and exported symbol lvmps_store_ops_v1. */
#include <lvmps/kernel/store.h>

#include "../../internal/store/store_internal.h"

static const lv_store_ops g_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .ctx = NULL,
    .open = lvmps_store_open,
    .close = lvmps_store_close,
    .caps = lvmps_store_caps,
    .info = lvmps_store_info,
    .publish_object = lvmps_store_publish_object,
    .read_object = lvmps_store_read_object,
    .sync = lvmps_store_sync,
    .append_log = lvmps_store_append_log,
    .scan_log = lvmps_store_scan_log,
    .cache_put = lvmps_store_cache_put,
    .cache_get = lvmps_store_cache_get,
    .cache_verify = lvmps_store_cache_verify,
    .cache_list = lvmps_store_cache_list,
    .cache_evict = lvmps_store_cache_evict,
    .archive = lvmps_store_archive,
    .put_type_snapshot = lvmps_store_put_type_snapshot,
    .get_type_snapshot = lvmps_store_get_type_snapshot,
    .list_type_snapshots = lvmps_store_list_type_snapshots,
    .put_binding = lvmps_store_put_binding,
    .get_binding = lvmps_store_get_binding,
    .list_bindings = lvmps_store_list_bindings
};

const lv_store_ops *lvmps_store_ops_v1(void)
{
    return &g_store_ops;
}
