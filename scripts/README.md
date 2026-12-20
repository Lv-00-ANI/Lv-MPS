# scripts/ — build and verification helpers

All scripts here are ASCII-only and run with bash on Linux/WSL. They are
deterministic helpers, not policy: no script silently modifies source files.

## Build lock (T4 fixes)

`scripts/build-lock.sh` uses `flock` on `.buildlock/lock` (outside `BUILD`,
persistent inode). The holder process keeps the lock for the whole command
tree; the kernel releases it on exit/crash.

```sh
bash scripts/build-lock.sh run -- <command> [args...]  # lock + run + auto release
bash scripts/build-lock.sh status                      # free or holder metadata
bash scripts/build-lock.sh check                       # exit 0 free / 1 held
```

Metadata is written to `.buildlock/meta` as `owner=... pid=... started=...
cmd=...`; `status` prints `[lock] held by pid <pid> owner=<owner> started=<epoch>
cmd=<...>`. Nested make/harness invocations inherit `LV_MPS_LOCK_HELD=1` and
the locked fd 9 and re-enter without deadlock. There is no cross-process
`acquire`/`release` (flock cannot be held by a short-lived helper).

`scripts/test-lock.sh` (also `make lock-test`) is the bash mutual-exclusion
self-test: A holds the lock ~2s, B must wait, owner/pid are checked, and
`.buildlock` is never deleted.

## Other scripts

| Script | Purpose |
|---|---|
| `cic-check.sh [CIC_ROOT]` | Read-only check that `$(CIC_ROOT)/src` exists and contains `*.c` (default `external/level-cic-kernel`). Exits 2 with a CIC-001 pointer when missing/empty; never writes to `external/`. |
| `py-check.sh [PY_CONFIG]` | Read-only M7 CPython config check: `python3-config --includes` and `--embed --ldflags`, then compiles a `Python.h` + `structmember.h` probe. Exits 2 with a `[py] ERROR` + `PY_CONFIG` pointer when CPython dev files are missing; never writes the repo. |
| `clean-build.sh <BUILD>` | Remove exactly the requested BUILD dir; refuses /, HOME, repo root, ancestors, system dirs, and in-repo paths outside `build/`; never touches `.buildlock`. |
| `check-ascii.sh` | Reject non-ASCII/CRLF in Makefile, scripts, public headers, v111 sources and harness. |
| `check-doc.sh` | Current v1.11 doc layout: required docs, D13 version, no pending blocks in effective D13, proposals registered, no obsolete archived paths. |
| `check-ownership.sh` | Informational shared-path report (L0/lead-owned paths); `--strict` exits 1 on shared changes. |
| `run-tests.py <BUILD> <suite>` | Legacy v1.2 test runner (unit/negative/adversarial). Root resolved from script location; legacy oracle, NOT v1.11 evidence. |
| `run-v111-tests.py --suite unit|negative|adversarial|all --build <V111_BUILD> [--timeout N]` | v1.11 test runner for `tests/v111/{unit,negative,adversarial}`. Positive/adversarial: exit 0 = pass. Negative: first-line `LVMPS-NEG:` directive + exactly one `LVMPS-NEG-RESULT ... side_effect=0` line + exact declared exit/reason; timeout/signal/start error/wrong code are failures. Exit codes: 0 pass, 1 test failure, 2 empty suite/config. Never reads the legacy oracle. Conventions in `tests/v111/README.md`. |

## External CIC (read-only)

`external/level-cic-kernel` is a read-only external dependency (CIC-001). The
Makefile compiles `$(CIC_ROOT)/src/*.c` (default `CIC_ROOT=external/level-cic-kernel`)
to `$(BUILD)/v111/obj/cic/*.o` and archives `$(BUILD)/v111/libcic.a` with
`CIC_CFLAGS` (`-std=c11 -O2 -g -Wall -Wextra -Werror -fPIC -I$(CIC_ROOT)/src`),
independent of `V111_CFLAGS` (C17). lv-MPS adapter sources `src/v111/cic/*.c`
compile as C17 v111 objects into `obj/cic_adapter/*.o` and may include CIC
headers via `-I$(CIC_ROOT)/src`. `v111-build` never compiles CIC into
`liblvmps_v111.a`; `v111-cic` builds `libcic.a`; v111 test binaries link
`liblvmps_v111.a` then `libcic.a` plus `PY_LIB` and `-ldl -lm -pthread`. A
missing/empty `CIC_ROOT` fails with a CIC-001 pointer via
`scripts/cic-check.sh`. The build never writes to `external/` or `CIC_ROOT`.

## Plugins, examples and host-exported symbols (M1)

- `src/v111/plugins/initial/kplug_*.c` are kernel-plugin wrappers and are
  **excluded** from `V111_SRC`; `make v111-plugins` builds them to
  `$(BUILD)/v111/kplug/kplug_<name>.so` with `-fPIC -shared` and does **not**
  link `liblvmps_v111.a`/`libcic.a`. Undefined `lvmps_*`/`lz2_*` references
  are resolved by the host executable at `dlopen` time.
- `examples/v111/*.c` and `examples/v111/python/*.c` build flat to
  `$(BUILD)/v111/examples/<name>.so` (`-fPIC -shared -Iinclude`, public user
  ABI only, no host library); `v111-plugins` also builds examples, and
  `v111-examples` builds them alone. M7 `examples/v111/python/c_business.c`
  becomes `$(BUILD)/v111/examples/c_business.so`; `lvmps_bridge_value_*`
  helpers resolve from the host at dlopen time.
- v111 test binaries and `contract_check` link:
  `-Wl,--whole-archive $(BUILD)/v111/liblvmps_v111.a $(BUILD)/v111/libcic.a
  -Wl,--no-whole-archive -rdynamic $(PY_LIB) -ldl -lm -pthread`, so every
  `lvmps_*`/`lz2_*` symbol is in the dynamic symbol table (one host state per
  process; M1 ruling: exported host symbols, no shared liblvmps) and every
  `Py_*` reference pulled in by whole-archive is resolved from CPython.
- `LVMPS_V111_KPLUG_DIR` compile-time macro defaults to
  `$(abspath $(BUILD)/v111/kplug)`; runtime env `LVMPS_V111_KPLUG_DIR`
  overrides it (failure-injection probes copy the dir elsewhere). Test recipes
  pass `${LVMPS_V111_KPLUG_DIR:-<default>}` so an operator-provided value wins.

## CPython bridge (M7)

- `PY_CONFIG ?= python3-config`; `PY_INC := $(PY_CONFIG) --includes` and
  `PY_LIB := $(PY_CONFIG) --embed --ldflags` (reused from the legacy config
  block; stderr suppressed so `scripts/py-check.sh` reports the error).
  Override with `make PY_CONFIG=<path> ...`.
- `V111_SRC_INC`/`V111_TEST_INC` carry `$(PY_INC)`, so bridge sources
  (`src/v111/kernel/bridge/*.c`, including `bridge_python*.c` with
  `<Python.h>`/`<structmember.h>`) and bridge tests compile. Public headers
  (`V111_INC`/`check-headers.sh`) stay Python-free.
- `V111_TEST_LDLIBS = $(PY_LIB) -ldl -lm -pthread`; tests and `contract_check`
  link it after the whole-archive block. Fixtures and kplug/example `.so` do
  not link `PY_LIB` (they do not whole-archive the host library).
- When `src/v111/kernel/bridge/*.c` exists, `_py-check` runs before the first
  v111 object compile and before archiving; a missing/broken CPython config
  fails with `[py] ERROR` + `PY_CONFIG` and creates no archive. `v111-harness`
  also depends on `_py-check`.
- `V111_TEST_DEFS` adds `LVMPS_M7_EXAMPLE_DIR=examples/v111/python` (absolute)
  and `LVMPS_V111_BUILD_DIR`; tests locate
  `$(BUILD)/v111/examples/c_business.so` and the Python example sources.
- m7 tests `tests/v111/{unit/m7_bridge_*,negative/neg_m7_bridge_*,adversarial/adv_m7_bridge_*}.c`
  are auto-discovered like all other v111 tests.

## Entry matrix and contract integration

- `tests/v111/independent/config/entrypoints.conf` lists the public
  BUILD-touching entries (lock matrix): legacy `all/lib-only/test/demo/clean`
  plus `v111-build`, `v111`, `v111-check`, `v111-cic`, `v111-plugins`,
  `v111-examples`, `v111-harness`, `v111-unit/negative/adversarial/test`.
  `tests/v111/harness/run-build-checks.sh` verifies that every public v111
  entry is present.
- `check-doc.sh` requires the v1.11 reports (M0/M1/M7 build, M3/M4/M6b, M5/M6a,
  M6c and M10 integration) and current public-header README;
  `include/lvmps/README.md` registers 53 headers and L0-08..L0-17. M5/M6a/M6c/M10
  headers are covered by `check-headers` (required 53) and `contract_check`
  (179 checks). M10 `kernel/ownership.h` (and M6c update/process/host/trust) are
  kernel-only (not user-surface); `LVMPS_UPDATE_API_VERSION=2` and
  `LVMPS_TYPE_SYSTEM_API_VERSION=3`.
- Non-initial kplug wrappers `kplug_boot_update.c`, `kplug_control.c` and
  `kplug_deps.c` are auto-discovered by `v111-plugins` via
  `src/v111/plugins/initial/kplug_*.c` (14 wrappers currently, incl M10 C6 `kplug_resource` from WP-07),
  auto-discovered the same way. There is no new public
  BUILD target, so the entry matrix is unchanged.

## Rules

- Every Make entry that touches `BUILD` runs through `build-lock.sh run`.
- Legacy sources are an explicit list; v1.11 sources are auto-discovered only
  under `src/v111/**/*.c`. The new tree and legacy tree are never linked into
  the same library.
- v1.11 test sources are auto-discovered under `tests/v111/{unit,negative,adversarial}/*.c`;
  fixture plugins under `tests/v111/fixtures/*.c` become `.so`. Empty suites are
  never a pass (runner exits 2).
- No fake pass: a missing tool or failed build exits non-zero; scripts do not
  swallow errors or convert them into success.
