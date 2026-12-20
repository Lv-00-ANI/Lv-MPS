# src/v111/kernel/ownership/ — five-dimension ownership service (M10 WP-10)

- Public contract: `include/lvmps/kernel/ownership.h` (frozen M10 C5; kplug.resource).
- `ownership_service.c`: service ops, validation, type/CellCore/gate/faults
  wiring, durable journal persistence + replay, queries, stats, plugin init.
- `ownership_codec.c/.h`: private canonical journal event codec (slots carry
  bounded inline evidence; format "LVMPSOW1", format 1).
- Host helper/plugin identity: `src/v111/internal/ownership/ownership_internal.h`.
- Wrapper: `src/v111/plugins/initial/kplug_resource.c` exports
  `lvmps_kernel_plugin_v1` and `lvmps_ownership_ops_v1`.
- The old `src/v111/kernel/resource/README.md` placeholder is superseded by this
  directory; it remains because it is outside the WP-10 write scope.

Persistence uses the M6b store journal (`append_log`/`scan_log`, kind CUSTOM)
with one complete event per mutation, persisted before the in-memory state is
updated. AT1/AT2 durability are supported; AT3/AT4 fail closed because the
journal API is capped at AT2.
