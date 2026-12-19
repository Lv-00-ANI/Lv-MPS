# lv-MPS build. Single writer: L0 (contract/build owner). ASCII-only mandatory.
#
# Two independent trees, never mixed into one library:
#   legacy (read-only during migration): src/ -> $(BUILD)/liblvmps.a
#   v1.11: include/lvmps + src/v111 -> $(BUILD)/v111/liblvmps_v111.a
# New v1.11 sources are discovered only under src/v111/**.c (auto-discovery via
# find; the legacy src/ tree is never matched). New lane files take effect on
# the next make invocation without a Makefile edit; tests/v111/harness checks
# that discovery matches disk and that the archive contains only v111 objects.
# v1.11 tests are auto-discovered under tests/v111/{unit,negative,adversarial}.
#
# All public entry points that touch BUILD take the build lock first through
# scripts/build-lock.sh run. Artifact rules exist only in internal mode
# (LV_MPS_INTERNAL=1), so bare 'make build/.../x' or bare internal goals fail
# instead of bypassing the lock.
#
# Public entries:
#   all lib-only                 legacy library (kept for baseline/regression)
#   test unit negative adversarial demo   legacy tests/demo (NOT v1.11 evidence)
#   v111 v111-check v111-build   v1.11 library + contract/header checks
#   v111-cic                     external CIC (read-only) -> $(BUILD)/v111/libcic.a
#   v111-plugins                 initial kplug wrappers -> $(BUILD)/v111/kplug/*.so
#   v111-examples                user C plugin examples -> $(BUILD)/v111/examples/*.so
#   v111-unit v111-negative v111-adversarial v111-test   v1.11 tests (tests/v111;
#                                link whole-archive libs + -rdynamic for kplug dlopen)
#   v111-harness                 build-system + CIC + plugin + CPython + runner self-verification
#   clean                        remove exactly $(BUILD) (custom BUILD supported)
#   CPython (M7): PY_CONFIG ?= python3-config; PY_INC/PY_LIB come from
#   '$(PY_CONFIG) --includes' / '--embed --ldflags'. v111 bridge sources and
#   tests get PY_INC; every target linking the whole-archive v111 archive
#   (tests, contract_check) links PY_LIB. Public headers stay Python-free.
#   lock-check lock-test         lock status / mutual-exclusion self-test
#   check-ascii check-doc check-ownership   repository checks (read-only)
#   help                         list entries

SHELL := /bin/bash
CC := cc

# ---------------------------------------------------------------- legacy config
CFLAGS := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
CFLAGS += -D_POSIX_C_SOURCE=200809L
DEPFLAGS := -MMD -MP
INC := -Isrc

PY_CONFIG ?= python3-config
PY_INC := $(shell $(PY_CONFIG) --includes 2>/dev/null)
PY_LIB := $(shell $(PY_CONFIG) --embed --ldflags 2>/dev/null)
CFLAGS += -pthread

BUILD ?= build/linux
LOCK_SH := bash scripts/build-lock.sh
MAKE_SELF := $(MAKE) --no-print-directory

# Explicit legacy source list (frozen old tree; no wildcard, no v111 files).
LEGACY_SRC := \
	src/bridge/bridge.c \
	src/bridge/python_bridge.c \
	src/bridge/python_value.c \
	src/kernel/arena.c \
	src/kernel/constraint.c \
	src/kernel/effect.c \
	src/kernel/errors.c \
	src/kernel/handle.c \
	src/kernel/journal.c \
	src/kernel/pool.c \
	src/kernel/registry.c \
	src/kernel/report.c \
	src/kernel/store.c \
	src/kernel/store_fs.c \
	src/kernel/sync.c \
	src/manifest/parse.c \
	src/manifest/schema.c \
	src/meta/blocks.c \
	src/meta/boot.c \
	src/meta/handover.c \
	src/meta/slots.c \
	src/plugin/host.c \
	src/runtime/cell.c \
	src/runtime/loader.c \
	src/runtime/outbox.c \
	src/runtime/protocol.c \
	src/runtime/recover.c
LEGACY_OBJ := $(patsubst src/%.c,$(BUILD)/%.o,$(LEGACY_SRC))
LIB := $(BUILD)/liblvmps.a

TEST_unit := $(wildcard tests/unit/*.c)
TEST_negative := $(wildcard tests/negative/neg_*.c)
TEST_adversarial := $(wildcard tests/adversarial/adv_*.c)
TEST_test := $(TEST_unit) $(TEST_negative) $(TEST_adversarial)
TEST_BINS := $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_test))

# ---------------------------------------------------------------- v111 config
# External CIC root (read-only; see docs/proposals/CIC-001-cic-kernel-requirements.md).
CIC_ROOT ?= external/level-cic-kernel
V111_CFLAGS := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
V111_CFLAGS += -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef
V111_CFLAGS += -D_POSIX_C_SOURCE=200809L -pthread
V111_INC := -Iinclude
# CPython bridge (M7): src/v111/kernel/bridge/*.c and bridge tests include
# Python.h / structmember.h; PY_INC comes from python3-config --includes.
# Public headers (V111_INC / check-headers.sh) stay Python-free.
V111_PY_INC := $(PY_INC)
V111_PY_LIB := $(PY_LIB)
# src/v111 library/test compiles may include CIC headers (adapter in
# src/v111/cic); public headers (V111_INC / check-headers.sh) never do.
V111_SRC_INC := -Iinclude -Isrc/v111 -I$(CIC_ROOT)/src $(V111_PY_INC)
V111_TEST_INC := -Iinclude -Isrc/v111 -Itests/v111 -I$(CIC_ROOT)/src $(V111_PY_INC)
V111_BASE_LDLIBS := -ldl -lm -pthread
# Every target linking the whole-archive v111 archive needs CPython --embed
# libs: bridge_python*.o are pulled in by --whole-archive and reference Py_*.
V111_TEST_LDLIBS := $(V111_PY_LIB) $(V111_BASE_LDLIBS)
V111_BUILD := $(BUILD)/v111
V111_TEST_TIMEOUT ?= 60
V111_INTERNAL_HEADERS := $(sort $(shell find src/v111 -type f -name '*.h' 2>/dev/null))

# ---------------------------------------------------------------- external CIC
# level-cic-kernel is a read-only external dependency (CIC-001). It is compiled
# as its own static library with C11 flags (CIC_CFLAGS), separate from
# V111_CFLAGS (C17) and from the lv-MPS archive; v111 tests link both
# liblvmps_v111.a and libcic.a. External CIC objects live under
# $(V111_BUILD)/obj/cic/*.o; lv-MPS adapter sources under src/v111/cic/*.c are
# mapped to obj/cic_adapter/*.o so the two object sets never share a directory.
# -fPIC keeps libcic.a usable from PIE test executables and future .so builds;
# CIC_CFLAGS deliberately does NOT inherit V111_CFLAGS (e.g. -Wswitch-enum
# breaks CIC's rewrite.c; CIC is C11, lv-MPS is C17).
CIC_CFLAGS := -std=c11 -O2 -g -Wall -Wextra -Werror -fPIC -I$(CIC_ROOT)/src
CIC_SRC := $(sort $(wildcard $(CIC_ROOT)/src/*.c))
CIC_HEADERS := $(sort $(wildcard $(CIC_ROOT)/src/*.h) $(wildcard $(CIC_ROOT)/src/*/*.h))
CIC_OBJ := $(patsubst $(CIC_ROOT)/src/%.c,$(V111_BUILD)/obj/cic/%.o,$(CIC_SRC))
CIC_LIB := $(V111_BUILD)/libcic.a
# Fixtures export plugin entry points whose prototypes are defined by the
# loader contract rather than a header; keep all other -Werror checks.
V111_FIXTURE_CFLAGS := $(filter-out -Wmissing-prototypes,$(V111_CFLAGS)) -Wno-unused-function -fPIC

# Auto-discovery restricted to src/v111/**.c (never the legacy src/ tree and
# never external CIC sources). src/v111/plugins/** are kernel-plugin wrapper
# sources built as .so by v111-plugins, NOT library objects (they export
# lvmps_kernel_plugin_v1; compiling them into the host archive would duplicate
# entry symbols). lv-MPS CIC adapter sources src/v111/cic/*.c are still
# discovered here, but map to obj/cic_adapter/*.o: external CIC owns
# obj/cic/*.o (see above).
V111_SRC := $(sort $(shell find src/v111 -type f -name '*.c' ! -path 'src/v111/plugins/*' 2>/dev/null))
V111_SRC_CIC := $(filter src/v111/cic/%,$(V111_SRC))
V111_PY_SRC := $(filter src/v111/kernel/bridge/%,$(V111_SRC))
V111_OBJ := $(patsubst src/v111/%.c,$(V111_BUILD)/obj/%.o,$(filter-out src/v111/cic/%,$(V111_SRC))) \
	$(patsubst src/v111/cic/%.c,$(V111_BUILD)/obj/cic_adapter/%.o,$(V111_SRC_CIC))
V111_LIB := $(V111_BUILD)/liblvmps_v111.a
V111_CHECK := $(V111_BUILD)/contract_check
V111_HEADERS := $(sort $(wildcard include/lvmps/*.h include/lvmps/*/*.h))

# Initial-material kernel-plugin wrappers: src/v111/plugins/initial/kplug_*.c
# build as standalone .so (no host library linked; lvmps_*/lz2_* references are
# resolved by the host executable at dlopen time via -rdynamic + whole-archive).
V111_PLUGIN_SRC := $(sort $(wildcard src/v111/plugins/initial/kplug_*.c))
V111_KPLUG_NAMES := $(patsubst src/v111/plugins/initial/kplug_%.c,%,$(V111_PLUGIN_SRC))
V111_PLUGIN_SO := $(patsubst src/v111/plugins/initial/kplug_%.c,$(V111_BUILD)/kplug/kplug_%.so,$(V111_PLUGIN_SRC))
V111_KPLUG_DIR := $(abspath $(V111_BUILD)/kplug)
V111_PLUGIN_CFLAGS := $(filter-out -Wmissing-prototypes,$(V111_CFLAGS))

# Example user C plugins: examples/v111/*.c and examples/v111/python/*.c ->
# $(V111_BUILD)/examples/<name>.so (-fPIC -shared -Iinclude, no host library
# linked; public user ABI only). M7 c_business.c lives under python/ and its
# .so is located via LVMPS_V111_BUILD_DIR/examples/c_business.so.
V111_EXAMPLE_BASE_SRC := $(sort $(wildcard examples/v111/*.c))
V111_EXAMPLE_PY_SRC := $(sort $(wildcard examples/v111/python/*.c))
V111_EXAMPLE_SRC := $(V111_EXAMPLE_BASE_SRC) $(V111_EXAMPLE_PY_SRC)
V111_EXAMPLE_SO := $(patsubst examples/v111/%.c,$(V111_BUILD)/examples/%.so,$(V111_EXAMPLE_BASE_SRC)) \
	$(patsubst examples/v111/python/%.c,$(V111_BUILD)/examples/%.so,$(V111_EXAMPLE_PY_SRC))
V111_EXAMPLE_CFLAGS := -std=c17 -O2 -g -Wall -Wextra -Werror -fPIC -shared -Iinclude

# v1.11 tests: one C file = one test executable, auto-discovered under
# tests/v111/<suite>. Fixture plugin sources in tests/v111/fixtures/*.c are
# built as shared objects; tests locate them via LVMPS_V111_FIXTURE_DIR and the
# compile-time macro of the same name. See tests/v111/README.md.
V111_UNIT_SRC := $(sort $(wildcard tests/v111/unit/*.c))
V111_NEG_SRC := $(sort $(wildcard tests/v111/negative/*.c))
V111_ADV_SRC := $(sort $(wildcard tests/v111/adversarial/*.c))
V111_UNIT_BINS := $(patsubst tests/v111/%.c,$(V111_BUILD)/tests/%,$(V111_UNIT_SRC))
V111_NEG_BINS := $(patsubst tests/v111/%.c,$(V111_BUILD)/tests/%,$(V111_NEG_SRC))
V111_ADV_BINS := $(patsubst tests/v111/%.c,$(V111_BUILD)/tests/%,$(V111_ADV_SRC))
V111_TEST_BINS := $(V111_UNIT_BINS) $(V111_NEG_BINS) $(V111_ADV_BINS)
V111_FIXTURE_SRC := $(sort $(wildcard tests/v111/fixtures/*.c))
V111_FIXTURE_SO := $(patsubst tests/v111/fixtures/%.c,$(V111_BUILD)/tests/fixtures/%.so,$(V111_FIXTURE_SRC))
V111_TEST_DEFS := -DLVMPS_V111_FIXTURE_DIR='"$(abspath $(V111_BUILD)/tests/fixtures)"' -DLVMPS_V111_BUILD_DIR='"$(abspath $(V111_BUILD))"' -DLVMPS_V111_KPLUG_DIR='"$(V111_KPLUG_DIR)"' -DLVMPS_M7_EXAMPLE_DIR='"$(abspath examples/v111/python)"'
# Whole-archive both static libraries so every lvmps_*/lz2_* symbol lands in the
# dynamic symbol table for kplug .so resolution; -rdynamic exports them.
V111_TEST_LDFLAGS := -Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic

export V111_CFLAGS V111_INC

ifeq ($(LV_MPS_INTERNAL),1)

# ============================================================ internal rules
# Only reachable through a public entry point (or an explicit internal call
# made by a locked harness). Do not invoke directly.

.PHONY: _legacy_all _legacy_lib _legacy_test _legacy_unit _legacy_negative
.PHONY: _legacy_adversarial _legacy_demo _clean _v111_lib _v111_check
.PHONY: _v111_unit _v111_negative _v111_adversarial _v111_test
.PHONY: _v111_cic _v111_plugins _v111_examples _v111_test_bins _cic-check _py-check _v111_harness
.PHONY: _print-v111-src _print-legacy-src _print-cic-src

_legacy_all: _legacy_lib
_legacy_lib: $(LIB)
	@echo "[ok] $(LIB)"

$(BUILD)/bridge/python%.o: src/bridge/python%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) $(PY_INC) -c $< -o $@

$(BUILD)/%.o: src/%.c src/lv_mps.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c $< -o $@

$(LIB): $(LEGACY_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(LEGACY_OBJ)

$(BUILD)/ledger.so: examples/ledger.c examples/ledger.h src/runtime/runtime.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -fPIC -shared $< -o $@

$(BUILD)/run_ledger: examples/run_ledger.c examples/ledger.h $(LIB)
	$(CC) $(CFLAGS) $(INC) $< $(LIB) $(PY_LIB) -o $@

$(BUILD)/tests/unit/test_protocols $(BUILD)/tests/unit/test_cold_start: $(BUILD)/ledger.so
$(BUILD)/tests/unit/test_protocols $(BUILD)/tests/unit/test_cold_start: private INC += -DLV_EXAMPLES='"$(abspath examples)"' -DLV_LEDGER_SO='"$(abspath $(BUILD)/ledger.so)"'
$(BUILD)/tests/unit/test_runtime: $(BUILD)/ledger.so
$(BUILD)/tests/unit/test_runtime: private INC += -DLV_LEDGER_SO='"$(abspath $(BUILD)/ledger.so)"' -DLV_LEDGER_PY='"$(abspath examples/ledger.py)"'

$(BUILD)/tests/%: tests/%.c $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) $(PY_INC) $< $(LIB) $(PY_LIB) -o $@

_legacy_test: $(TEST_BINS)
	@python3 scripts/run-tests.py $(BUILD) test

_legacy_unit: $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_unit))
	@python3 scripts/run-tests.py $(BUILD) unit

_legacy_negative: $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_negative))
	@python3 scripts/run-tests.py $(BUILD) negative

_legacy_adversarial: $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_adversarial))
	@python3 scripts/run-tests.py $(BUILD) adversarial

_legacy_demo: $(BUILD)/ledger.so $(BUILD)/run_ledger
	$(BUILD)/run_ledger $(abspath $(BUILD)/ledger.so) $(abspath examples/ledger.py)

_clean:
	@bash scripts/clean-build.sh "$(BUILD)"

# External CIC (read-only): build its own C11 static library in obj/cic/.
# _cic-check runs before CIC_SRC-dependent work and fails with a CIC-001
# pointer when the external checkout is missing/empty.
_cic-check:
	@bash scripts/cic-check.sh "$(CIC_ROOT)"

# CPython 3.10 config check (python3-config --includes / --embed --ldflags).
_py-check:
	@bash scripts/py-check.sh "$(PY_CONFIG)"

$(V111_BUILD)/obj/cic/%.o: $(CIC_ROOT)/src/%.c $(CIC_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CIC_CFLAGS) $(DEPFLAGS) -c $< -o $@

$(CIC_LIB): _cic-check $(CIC_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(CIC_OBJ)
	@echo "[ok] $(CIC_LIB)"

# lv-MPS CIC adapter sources (src/v111/cic/*.c) compile as C17 v111 objects
# into obj/cic_adapter/ with the CIC headers on the include path.
$(V111_BUILD)/obj/cic_adapter/%.o: src/v111/cic/%.c $(V111_HEADERS) $(CIC_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_CFLAGS) $(DEPFLAGS) $(V111_SRC_INC) -c $< -o $@

# v1.11 library: auto-discovered src/v111/**.c only, public headers as deps.
$(V111_BUILD)/obj/%.o: src/v111/%.c $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_CFLAGS) $(DEPFLAGS) $(V111_SRC_INC) -c $< -o $@

ifneq ($(strip $(V111_SRC_CIC)),)
# Adapter sources include external CIC headers; fail with CIC-001 before any
# compile if the external checkout is missing.
$(V111_LIB): _cic-check
endif

ifneq ($(strip $(V111_PY_SRC)),)
# CPython bridge sources include Python.h/structmember.h; fail with an
# actionable Python-config error before any compile if Python 3.10 is missing.
# Order-only on objects makes the check run before the first bridge compile;
# the V111_LIB prerequisite also covers incremental builds (objects up to date).
$(V111_OBJ): | _py-check
$(V111_LIB): _py-check
endif

$(V111_LIB): $(V111_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(V111_OBJ)

# The contract check links the full v111 stack (lvmps + external CIC) but does
# not reference CIC symbols itself; linking CIC keeps the check binary aligned
# with test binaries and makes a missing CIC fail clearly via CIC-001.
$(V111_CHECK): tests/v111/harness/contract_check.c $(V111_LIB) $(CIC_LIB) $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_CFLAGS) $(V111_INC) $< $(V111_TEST_LDFLAGS) $(V111_TEST_LDLIBS) -o $@

_v111_lib: $(V111_LIB)
	@echo "[ok] $(V111_LIB)"

_v111_cic: $(CIC_LIB)
	@echo "[ok] $(CIC_LIB)"

_v111_plugins: $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)
	@if [ -z "$(V111_PLUGIN_SRC)" ]; then \
		echo "[kplug] ERROR: no src/v111/plugins/initial/kplug_*.c; M1 requires 7 initial wrappers" >&2; \
		echo "[kplug] expected: meta_loader kernel_auth type_system decider_cic base_checkers base_types constraint" >&2; \
		exit 2; \
	fi
	@echo "[kplug] built $(words $(V111_PLUGIN_SO)) wrapper(s): $(notdir $(V111_PLUGIN_SO))"
	@if [ -n "$(V111_EXAMPLE_SRC)" ]; then \
		echo "[examples] built $(words $(V111_EXAMPLE_SO)): $(notdir $(V111_EXAMPLE_SO))"; \
	else \
		echo "[examples] no examples/v111/*.c present (optional)"; \
	fi

_v111_examples: $(V111_EXAMPLE_SO)
	@if [ -z "$(V111_EXAMPLE_SRC)" ]; then \
		echo "[examples] no examples/v111/*.c present (optional; pending M1 loop lane)"; \
	else \
		echo "[examples] built $(words $(V111_EXAMPLE_SO)): $(notdir $(V111_EXAMPLE_SO))"; \
	fi

_v111_check: $(V111_CHECK)
	@echo "[v111] contract check"
	@$(V111_CHECK)
	@echo "[v111] header self-containment check"
	@bash tests/v111/harness/check-headers.sh

# v1.11 tests: one executable per C file; fixture plugins built as .so.
# Fixtures link no host archive (whole-archive is not used), so they need only
# the base system libs, not PY_LIB.
$(V111_BUILD)/tests/fixtures/%.so: tests/v111/fixtures/%.c $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_FIXTURE_CFLAGS) $(V111_INC) -shared $< $(V111_BASE_LDLIBS) -o $@

# Initial-material kernel-plugin wrappers: standalone .so, no host library
# linked (undefined lvmps_* are resolved by the host executable at dlopen via
# -rdynamic + whole-archive exported symbols). -Wmissing-prototypes is relaxed
# for exported entry symbols (lvmps_kernel_plugin_v1 / ops entry); other
# -Werror checks stay.
$(V111_BUILD)/kplug/kplug_%.so: src/v111/plugins/initial/kplug_%.c $(V111_HEADERS) $(V111_INTERNAL_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_PLUGIN_CFLAGS) $(V111_SRC_INC) -fPIC -shared $< -o $@

# Example user C plugins: standalone .so, public user ABI only (-Iinclude),
# no host library linked. Top-level examples/v111/*.c and M7 python/ examples
# both land flat under $(V111_BUILD)/examples/<name>.so.
$(V111_BUILD)/examples/%.so: examples/v111/%.c $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_EXAMPLE_CFLAGS) $< -o $@

$(V111_BUILD)/examples/%.so: examples/v111/python/%.c $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_EXAMPLE_CFLAGS) $< -o $@

# Test binaries: host object -> --whole-archive (lvmps, cic) -> --no-whole-archive
# -rdynamic -ldl -lm -pthread, so kplug .so references resolve against one host.
$(V111_BUILD)/tests/%: tests/v111/%.c $(V111_LIB) $(CIC_LIB) $(V111_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(V111_CFLAGS) $(V111_TEST_INC) $(V111_TEST_DEFS) $< $(V111_TEST_LDFLAGS) $(V111_TEST_LDLIBS) -o $@

# Build all v111 test binaries/fixtures without running them (used by the
# build harness to inspect link lines; v111-unit/negative/adversarial run).
_v111_test_bins: $(V111_TEST_BINS) $(V111_FIXTURE_SO) $(V111_EXAMPLE_SO)

_v111_unit: $(V111_UNIT_BINS) $(V111_FIXTURE_SO) $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)
	@LVMPS_V111_KPLUG_DIR="${LVMPS_V111_KPLUG_DIR:-$(V111_KPLUG_DIR)}" \
	 LVMPS_V111_FIXTURE_DIR="${LVMPS_V111_FIXTURE_DIR:-$(abspath $(V111_BUILD)/tests/fixtures)}" \
	 LVMPS_V111_BUILD_DIR="$(abspath $(V111_BUILD))" \
	 python3 scripts/run-v111-tests.py --suite unit --build "$(V111_BUILD)" --timeout "$(V111_TEST_TIMEOUT)"

_v111_negative: $(V111_NEG_BINS) $(V111_FIXTURE_SO) $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)
	@LVMPS_V111_KPLUG_DIR="${LVMPS_V111_KPLUG_DIR:-$(V111_KPLUG_DIR)}" \
	 LVMPS_V111_FIXTURE_DIR="${LVMPS_V111_FIXTURE_DIR:-$(abspath $(V111_BUILD)/tests/fixtures)}" \
	 LVMPS_V111_BUILD_DIR="$(abspath $(V111_BUILD))" \
	 python3 scripts/run-v111-tests.py --suite negative --build "$(V111_BUILD)" --timeout "$(V111_TEST_TIMEOUT)"

_v111_adversarial: $(V111_ADV_BINS) $(V111_FIXTURE_SO) $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)
	@LVMPS_V111_KPLUG_DIR="${LVMPS_V111_KPLUG_DIR:-$(V111_KPLUG_DIR)}" \
	 LVMPS_V111_FIXTURE_DIR="${LVMPS_V111_FIXTURE_DIR:-$(abspath $(V111_BUILD)/tests/fixtures)}" \
	 LVMPS_V111_BUILD_DIR="$(abspath $(V111_BUILD))" \
	 python3 scripts/run-v111-tests.py --suite adversarial --build "$(V111_BUILD)" --timeout "$(V111_TEST_TIMEOUT)"

_v111_test: _v111_check $(V111_TEST_BINS) $(V111_FIXTURE_SO) $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)
	@LVMPS_V111_KPLUG_DIR="${LVMPS_V111_KPLUG_DIR:-$(V111_KPLUG_DIR)}" \
	 LVMPS_V111_FIXTURE_DIR="${LVMPS_V111_FIXTURE_DIR:-$(abspath $(V111_BUILD)/tests/fixtures)}" \
	 LVMPS_V111_BUILD_DIR="$(abspath $(V111_BUILD))" \
	 python3 scripts/run-v111-tests.py --suite all --build "$(V111_BUILD)" --timeout "$(V111_TEST_TIMEOUT)"

_v111_harness: _v111_check $(CIC_LIB) _py-check
	@echo "[v111] build-system harness"
	@bash tests/v111/harness/run-build-checks.sh

_print-v111-src:
	@printf '%s\n' $(V111_SRC)

_print-legacy-src:
	@printf '%s\n' $(LEGACY_SRC)

_print-cic-src:
	@printf '%s\n' $(CIC_SRC)

-include $(LEGACY_OBJ:.o=.d)
-include $(addsuffix .d,$(TEST_BINS))
-include $(V111_OBJ:.o=.d)
-include $(CIC_OBJ:.o=.d)

else

# ============================================================ public entries
# Every entry that touches BUILD acquires the lock first. All other entries are
# read-only checks or lock introspection.

.PHONY: all lib-only test unit negative adversarial demo clean
.PHONY: v111 v111-build v111-check v111-cic v111-plugins v111-examples v111-harness
.PHONY: v111-unit v111-negative v111-adversarial v111-test
.PHONY: lock-check lock-test check-ascii check-doc check-ownership help

all:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_all

lib-only:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_lib

test:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_test

unit:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_unit

negative:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_negative

adversarial:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_adversarial

demo:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _legacy_demo

clean:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _clean

v111: v111-check
v111-check:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_check

v111-build:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_lib

v111-cic:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_cic

v111-plugins:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_plugins

v111-examples:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_examples

v111-harness:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_harness

v111-unit:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_unit

v111-negative:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_negative

v111-adversarial:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_adversarial

v111-test:
	+@$(LOCK_SH) run -- $(MAKE_SELF) LV_MPS_INTERNAL=1 _v111_test

lock-check:
	@bash scripts/build-lock.sh status

lock-test:
	@bash scripts/test-lock.sh

check-ascii:
	@bash scripts/check-ascii.sh

check-doc:
	@bash scripts/check-doc.sh

check-ownership:
	@bash scripts/check-ownership.sh

help:
	@printf '%s\n' \
		'lv-MPS build entries:' \
		'  make v111                 build v1.11 library + contract/header checks' \
		'  make v111-build           build v1.11 library only (auto src/v111/**/*.c)' \
		'  make v111-cic             build external CIC (read-only) -> libcic.a' \
		'  make v111-plugins         build initial kplug wrappers -> kplug/*.so' \
		'  make v111-examples        build user C plugin examples -> examples/*.so' \
		'  make v111-check           contract + header self-containment checks' \
		'  make v111-unit            run tests/v111/unit (exit 0 = pass)' \
		'  make v111-negative        run tests/v111/negative (named rejection protocol)' \
		'  make v111-adversarial     run tests/v111/adversarial (exit 0 = pass)' \
		'  make v111-test            v111-check + unit + negative + adversarial' \
		'  make v111-harness         build-system + CIC + plugin + CPython + runner self-verification' \
		'  PY_CONFIG=...             python3-config for v111/M7 bridge (default python3-config)' \
		'  make clean [BUILD=...]    remove exactly BUILD (default build/linux)' \
		'  make lock-check           show build-lock holder' \
		'  make lock-test            lock mutual-exclusion self-test' \
		'  make check-ascii|check-doc|check-ownership' \
		'  legacy: all lib-only test unit negative adversarial demo' \
		'  Build dir: BUILD=... (default build/linux); all BUILD entries take the lock.'

endif
