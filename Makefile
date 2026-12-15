# lv-MPS build. Single writer: lead (coordinator). Agents: read-only.
# ASCII-ONLY mandatory: GBK trailing byte 0x5C breaks make/sh continuation.
#
# src/ -> liblvmps.a (no main). Each test has its own main.
#   tests/unit/        -> must PASS
#   tests/negative/    -> neg_*.c only, must FAIL
#   tests/adversarial/ -> adv_*.c only, must PASS (failure means a real bug)
#
# Build lock (invariant I1): EVERY entry point that touches build/ takes the
# lock FIRST, including `clean` and the library build. The lock lives outside
# build/ so that `clean` cannot delete it.

CC      := cc
SHELL   := sh
CFLAGS  := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
CFLAGS  += -D_POSIX_C_SOURCE=200809L
# header dependency tracking: without this, editing a header does not rebuild
# objects and produces a stale-ABI library (false-positive test failures).
DEPFLAGS := -MMD -MP
INC     := -Isrc

# CPython embedding (real bridge, not a stub).
PY_CONFIG ?= python3-config
PY_INC := $(shell $(PY_CONFIG) --includes)
PY_LIB := $(shell $(PY_CONFIG) --embed --ldflags)
CFLAGS += -pthread
BUILD ?= build/linux
LOCK    := .buildlock
LOCK_SECS ?= 180
MAKE_SELF := $(MAKE) --no-print-directory

# Any .c under src/ is compiled into the library. Uses two levels of wildcard
# so new subdirectories (manifest/, registry/, runtime/ ...) need no Makefile edit.
LIB_SRC := $(wildcard src/*.c) $(wildcard src/*/*.c)
LIB_OBJ := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRC))
LIB     := $(BUILD)/liblvmps.a

# ---------------------------------------------------------------- lock helpers
# Lock logic lives in scripts/build-lock.sh, not in a Makefile macro:
# make expands $$ inside variable values twice and mangles $owner / $i / $(( )).
LOCK_SH := bash scripts/build-lock.sh

.PHONY: all clean test unit negative adversarial lib-only lock-check

# ---------------------------------------------------------------- entry points
# every entry point: acquire lock -> build lib (recursive) -> do work -> release
all:
	+$(LOCK_SH) acquire $$$$ || exit 1; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	$(MAKE_SELF) lib-only

lib-only: $(LIB)
	@echo "[ok] $(LIB)"

$(BUILD)/bridge/python%.o: src/bridge/python%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) $(PY_INC) -c $< -o $@

$(BUILD)/%.o: src/%.c src/lv_mps.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c $< -o $@

$(LIB): $(LIB_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(LIB_OBJ)

$(BUILD)/ledger.so: examples/ledger.c examples/ledger.h src/runtime/runtime.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -fPIC -shared $< -o $@

$(BUILD)/run_ledger: examples/run_ledger.c examples/ledger.h $(LIB)
	$(CC) $(CFLAGS) $(INC) $< $(LIB) $(PY_LIB) -o $@

.PHONY: demo
demo:
	+@$(LOCK_SH) acquire $$$$ || exit 1; \
	trap '$(LOCK_SH) release' EXIT; \
	$(MAKE_SELF) $(BUILD)/ledger.so $(BUILD)/run_ledger || exit 1; \
	$(BUILD)/run_ledger $(abspath $(BUILD)/ledger.so) $(abspath examples/ledger.py)

TEST_unit := $(wildcard tests/unit/*.c)
TEST_negative := $(wildcard tests/negative/neg_*.c)
TEST_adversarial := $(wildcard tests/adversarial/adv_*.c)
TEST_test := $(TEST_unit) $(TEST_negative) $(TEST_adversarial)
TEST_BINS := $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_test))

$(BUILD)/tests/unit/test_protocols $(BUILD)/tests/unit/test_cold_start: $(BUILD)/ledger.so
$(BUILD)/tests/unit/test_protocols $(BUILD)/tests/unit/test_cold_start: private INC += -DLV_EXAMPLES='"$(abspath examples)"' -DLV_LEDGER_SO='"$(abspath $(BUILD)/ledger.so)"'
$(BUILD)/tests/unit/test_runtime: $(BUILD)/ledger.so
$(BUILD)/tests/unit/test_runtime: private INC += -DLV_LEDGER_SO='"$(abspath $(BUILD)/ledger.so)"' -DLV_LEDGER_PY='"$(abspath examples/ledger.py)"'

$(BUILD)/tests/%: tests/%.c $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) $(PY_INC) $< $(LIB) $(PY_LIB) -o $@

unit negative adversarial test:
	+@$(LOCK_SH) acquire $$$$ || exit 1; \
	trap '$(LOCK_SH) release' EXIT; \
	$(MAKE_SELF) $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_$@)) || exit 1; \
	python3 scripts/run-tests.py $(BUILD) $@

-include $(addsuffix .d,$(TEST_BINS))

clean:
	$(LOCK_SH) acquire $$$$ || exit 1; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	test "$(BUILD)" = build/linux && rm -rf -- build/linux

lock-check:
	@$(LOCK_SH) status

-include $(LIB_OBJ:.o=.d)
