# M10 WP-07 independent verification probes (kplug wrappers / manifest / snapshot)

Independent public-ABI verification assets for task-94 (M10.WP07V). Nothing
here is linked into the product or into implementation tests.

- `probes/wp07_common.[ch]`: independent oracle table (derived from P-013 D1,
  frozen `kernel/initial.h` and public ops headers), JSON-lines case emitter,
  minimal real loader environment, real `lvmps_plugin_loader_load` helper and
  snapshot cross-audit against `lvmps_plugin_loader_get`.
- `probes/wp07_p01_manifest.c`: 25-entry manifest oracle, flags/classes,
  hashes/artifacts/ops symbols, dependency invariants, M1 catalogue unchanged,
  real artifact directory checks.
- `probes/wp07_p02_snapshot.c`: real-loader snapshot and manifest_check matrix
  (empty/full/resource/optional/unload/reload/duplicate/failed/missing/mismatch/
  unlisted/NULL identity/capacity/arguments/read-only/multi-loader).
- `probes/wp07_p03_newwrappers.c`: nine new wrappers direct dlopen descriptor,
  exported symbols, init/fini lifecycle and real loader load/resolve/unload;
  effects+revocation; bridge/bridge_python shared LVMPS_BRIDGE_SYMBOL.
- `probes/wp07_p04_oldwrappers.c`: old fourteen wrappers still load ACTIVE and
  resolve valid ops through the real loader.
- `fixtures/wp07_fixture.c`: verification-side hostile/control kernel plugin
  fixtures (six build variants; never product artifacts).
- `scripts/build_probes.sh`: compile probes and fixtures against a built v111
  library directory (uses whole-archive liblvmps_v111.a + libcic.a, -rdynamic).
- `scripts/static_surface.py`: `nm -D --defined-only` exact `lvmps_*` exported
  symbol sets for the nine new wrappers and required old symbols/artifacts.
- `scripts/run_all.py`: fresh-BUILD runner, case accounting, append-only evidence
  under `audit/verification/v111/M10/wp07/runs/<run-id>/`, signoff gate requiring
  the lead's frozen final6 SHA manifest (25 entries) via `--freeze-file`.

## Quick run (WSL Ubuntu)

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp07/scripts/run_all.py \
  --mode precheck --run-id 20261220-wp07-precheck-01 \
  --build-root /var/tmp/lv-mps-m10-wp07-precheck01
```

Only public headers are included by the probes. The independent oracle table and
all expected counts are in the probe sources, not copied from implementation
test expected tables. See `audit/verification/v111/M10/wp07/ORACLE.md`.