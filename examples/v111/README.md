# examples/v111 — C direct user plugin examples (M1)

These files are real user plugins built as standalone shared objects from the
public user ABI only (`-fPIC -shared -Iinclude`, no host library linked; they
are not compiled into `liblvmps_v111.a`). The build owner's `v111-plugins` /
`v111-examples` targets place them under `$(BUILD)/v111/examples/`.

They are loaded only through `kplug.meta_loader` (`lv_meta_loader_ops`
in `include/lvmps/kernel/meta.h`): loading and binding are not authority, and
every governed call still passes the invocation gate under the task's type,
constraint and authorization bindings. User plugins are trusted same-process C
in M1; no untrusted isolation is claimed (M8).

| File | Role |
|---|---|
| `user_plugin_demo.c` | C direct BUSINESS user plugin: governed call entry, explicit outcome, optional output buffer, demonstration/test knobs for init/fini failure, call outcome and in-flight delay |
| `user_plugin_checker_demo.c` | C direct CHECKER user plugin: exports `lvmps_checker_v1`, type-layer tri-state judgment only; used for `get_checker_ops` and user checker registration |
| `user_plugin_badabi.c` | intentionally invalid (user API version 99) — rejected by the meta loader with `LV_E_TYPE_MISMATCH` |
| `user_plugin_nocall.c` | intentionally invalid (BUSINESS hook without `desc.call`) — rejected with `LV_E_TYPE_MISMATCH` |
| `user_plugin_hookmismatch.c` | intentionally invalid (CHECKER hook without `lvmps_checker_v1`) — rejected with `LV_E_TYPE_MISMATCH` |
| `user_plugin_extra_checker.c` | intentionally invalid (exports `lvmps_checker_v1` without the CHECKER hook bit) — rejected with `LV_E_TYPE_MISMATCH` |
| `user_plugin_kernel_claim.c` | intentionally invalid (user id claims the reserved `kplug.` kernel namespace) — rejected with `LV_E_TYPE_MISMATCH` |

The intentionally invalid files exist so unit, negative and adversarial tests
(and the independent verifier's own fixtures) can exercise ABI/hook/id
rejection and bypass handling against real shared objects. They are not
templates for real plugins.

## Demo knobs (environment; never trust-bearing)

`user_plugin_demo.c` reads:

- `LVMPS_DEMO_TRACE=<path>` — append `init` / `fini` / `call` trace lines;
- `LVMPS_DEMO_INIT_FAIL=1` — init fails after allocating state (the loader
  still invokes `fini`);
- `LVMPS_DEMO_FINI_FAIL=1` — fini fails without freeing state so an unload
  retry can succeed;
- `LVMPS_DEMO_CALL_OUTCOME=performed|not_performed|partial|unknown|none|invalid`
  — overrides the explicit call outcome (the outcome is never inferred from
  status);
- `LVMPS_DEMO_CALL_STATUS=error` — call returns `LV_E_INTERNAL` with an
  explicit UNKNOWN outcome;
- `LVMPS_DEMO_CALL_SLEEP_MS=<n>` — delay inside the call (in-flight unload
  tests).

`user_plugin_checker_demo.c` reads `LVMPS_DEMO_CHECKER_TYPE_ID`,
`LVMPS_DEMO_CHECKER_TYPE_VERSION`, `LVMPS_DEMO_CHECKER_DEP_ID`,
`LVMPS_DEMO_CHECKER_DEP_HASH` and `LVMPS_DEMO_CHECKER_VERDICT`
(`legal` | `problem` | `undecidable`).

## Build and run

```sh
make v111-plugins
make BUILD=/var/tmp/lv-mps-loop v111-unit        # m1_loop_* unit tests
make BUILD=/var/tmp/lv-mps-loop v111-negative    # neg_m1_loop_*
make BUILD=/var/tmp/lv-mps-loop v111-adversarial # adv_m1_loop_*
```
