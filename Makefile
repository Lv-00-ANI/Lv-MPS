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
# Stale-lock handling: an aborted/killed build leaves $(LOCK) behind and blocks
# every later build. The owner PID is recorded inside the lock; if that PID is
# gone, the lock is stale and is taken over.
lock-acquire = if ! mkdir "$(LOCK)" 2>/dev/null; then \
	  echo "[lock] waiting"; i=0; \
	  while ! mkdir "$(LOCK)" 2>/dev/null; do \
	    i=$((i+1)); \
	    if [ -f "$(LOCK)/pid" ]; then \
	      owner=$(cat "$(LOCK)/pid" 2>/dev/null); \
	      if [ -n "$owner" ] && ! kill -0 "$owner" 2>/dev/null; then \
	        echo "[lock] stale lock from dead pid $owner, taking over"; \
	        rm -rf "$(LOCK)" 2>/dev/null; continue; \
	      fi; \
	    fi; \
	    if [ $i -gt $(LOCK_SECS) ]; then echo "[lock] timeout"; exit 1; fi; \
	    sleep 1; \
	  done; \
	fi; \
	echo $$ > "$(LOCK)/pid"
lock-release = rmdir "$(LOCK)" 2>/dev/null || true

.PHONY: all clean test unit negative adversarial lib-only lock-check

# ---------------------------------------------------------------- entry points
# every entry point: acquire lock -> build lib (recursive) -> do work -> release
all:
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	$(MAKE_SELF) lib-only

lib-only: $(LIB)
	@echo "[ok] $(LIB)"

$(BUILD)/%.o: src/%.c src/lv_mps.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c $< -o $@

$(LIB): $(LIB_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(LIB_OBJ)

unit:
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/unit/*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[unit] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || fail=1; \
	done; \
	exit $$fail

negative:
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/negative/neg_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[negative] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  if "$(BUILD)/$$n" >/dev/null 2>&1; then fail=1; echo "  FAIL: unexpectedly passed"; \
	  else echo "  OK: failed as expected"; fi; \
	done; \
	exit $$fail

adversarial:
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[adversarial] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || { echo "  BUG FOUND by $$t"; fail=1; }; \
	done; \
	exit $$fail

# whole suite under ONE lock: no concurrent clean can land mid-way
test:
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	$(MAKE_SELF) lib-only || exit 1; \
	fail=0; \
	for t in tests/unit/*.c tests/negative/neg_*.c tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  case "$$t" in tests/unit/*) d=unit;; tests/negative/*) d=negative;; *) d=adversarial;; esac; \
	  echo "[$$d] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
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
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	rm -rf $(BUILD)

lock-check:
	@if [ -d "$(LOCK)" ]; then echo "[lock] held"; else echo "[lock] free"; fi

-include $(LIB_OBJ:.o=.d)
