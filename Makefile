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
# NOTE: -lpython3.14 gets mangled by this shell into '-lpython3' + '.14',
# so the import library is passed by FULL PATH instead.
PY_INC  := -IC:/msys64/mingw64/include/python3.14
PY_LIB  := C:/msys64/mingw64/lib/libpython3.14.dll.a
PY_SRC  := $(wildcard src/bridge/python*.c)
PY_OBJ  := $(patsubst src/%.c,$(BUILD)/%.o,$(PY_SRC))
BUILD   := build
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
LOCK_SH := sh scripts/build-lock.sh

.PHONY: all clean test unit negative adversarial lib-only lock-check

# ---------------------------------------------------------------- entry points
# every entry point: acquire lock -> build lib (recursive) -> do work -> release
all:
	$(LOCK_SH) acquire $$$$; \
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

unit:
	$(LOCK_SH) acquire $$$$; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/unit/*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[unit] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) $(PY_LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || fail=1; \
	done; \
	exit $$fail

negative:
	$(LOCK_SH) acquire $$$$; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/negative/neg_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[negative] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) $(PY_LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  if "$(BUILD)/$$n" >/dev/null 2>&1; then fail=1; echo "  FAIL: unexpectedly passed"; \
	  else echo "  OK: failed as expected"; fi; \
	done; \
	exit $$fail

adversarial:
	$(LOCK_SH) acquire $$$$; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[adversarial] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) $(PY_LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || { echo "  BUG FOUND by $$t"; fail=1; }; \
	done; \
	exit $$fail

# whole suite under ONE lock: no concurrent clean can land mid-way
test:
	$(LOCK_SH) acquire $$$$; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/unit/*.c tests/negative/neg_*.c tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  case "$$t" in tests/unit/*) d=unit;; tests/negative/*) d=negative;; *) d=adversarial;; esac; \
	  echo "[$$d] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) $(PY_LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  if [ "$$d" = "negative" ]; then \
	    if "$(BUILD)/$$n" >/dev/null 2>&1; then fail=1; echo "  FAIL: unexpectedly passed"; \
	    else echo "  OK: failed as expected"; fi; \
	  else \
	    "$(BUILD)/$$n" || { [ "$$d" = "adversarial" ] && echo "  BUG FOUND"; fail=1; }; \
	  fi; \
	done; \
	if [ $$fail -eq 0 ]; then echo "[all tests passed]"; fi; \
	exit $$fail

clean:
	$(LOCK_SH) acquire $$$$; \
	trap '$(LOCK_SH) release' EXIT INT TERM; \
	rm -rf $(BUILD)

lock-check:
	@$(LOCK_SH) status

-include $(LIB_OBJ:.o=.d)
