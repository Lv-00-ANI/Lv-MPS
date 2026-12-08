# lv-MPS build. Single writer: lead (coordinator). Agents: read-only.
# ASCII-ONLY mandatory: GBK trailing byte 0x5C breaks make/sh continuation.
#
# src/ -> liblvmps.a (no main). Each test has its own main.
#   tests/unit/        -> must PASS
#   tests/negative/    -> neg_*.c only, must FAIL
#   tests/adversarial/ -> adv_*.c only must PASS (verifier asserts correctness)

CC      := cc
SHELL   := sh
CFLAGS  := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
CFLAGS  += -D_POSIX_C_SOURCE=200809L
# header dependency tracking: without this, editing a header does not rebuild
# objects and produces a stale-ABI library (false-positive test failures).
DEPFLAGS := -MMD -MP
INC     := -Isrc
BUILD   := build

LIB_SRC := $(wildcard src/*.c) $(wildcard src/kernel/*.c)
LIB_OBJ := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRC))
LIB     := $(BUILD)/liblvmps.a

# ---- build lock (invariant I1: expensive shared resources must be serialized)
# Several agents share one build/ directory. Concurrent `clean` deletes it mid-run.
# Acquisition is a plain mkdir (atomic on POSIX and on MSYS); failure => retry.
LOCK := $(BUILD)/.buildlock
LOCK_SECS ?= 180

lock-acquire = @mkdir -p $(BUILD); \
	if ! mkdir "$(LOCK)" 2>/dev/null; then \
	  echo "[lock] waiting for $(LOCK)"; \
	  i=0; \
	  while ! mkdir "$(LOCK)" 2>/dev/null; do \
	    i=$$((i+1)); \
	    if [ $$i -gt $(LOCK_SECS) ]; then echo "[lock] timeout"; exit 1; fi; \
	    sleep 1; \
	  done; \
	fi

# each target releases with rmdir (lock dir is empty)
lock-release = rmdir "$(LOCK)" 2>/dev/null || true


.PHONY: all clean test unit negative adversarial lock-check

all: $(LIB)
	@echo "[ok] $(LIB)"

$(BUILD)/%.o: src/%.c src/lv_mps.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INC) -c $< -o $@

$(LIB): $(LIB_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(LIB_OBJ)

# unit: every case must pass
unit: $(LIB)
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	fail=0; \
	for t in tests/unit/*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[unit] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || fail=1; \
	done; \
	exit $$fail

# negative: non-zero exit is success
negative: $(LIB)
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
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

# adversarial: verifier cases must PASS; failure means a real bug
adversarial: $(LIB)
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	fail=0; \
	for t in tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); \
	  echo "[adversarial] $$t"; \
	  $(CC) $(CFLAGS) $(INC) "$$t" $(LIB) -o "$(BUILD)/$$n" || { fail=1; continue; }; \
	  "$(BUILD)/$$n" || { echo "  BUG FOUND by $$t"; fail=1; }; \
	done; \
	exit $$fail

# build lock is held across all three phases so a concurrent clean cannot land mid-way
test: $(LIB)
	$(lock-acquire); \
	trap '$(lock-release)' EXIT INT TERM; \
	fail=0; \
	for t in tests/unit/*.c tests/negative/neg_*.c tests/adversarial/adv_*.c; do \
	  [ -e "$$t" ] || continue; \
	  n=$$(basename "$$t" .c); case "$$t" in tests/unit/*) d=unit;; tests/negative/*) d=negative;; *) d=adversarial;; esac; \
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

lock-check:
	@if [ -d "$(LOCK)" ]; then echo "[lock] held by another process" && ls -la "$(LOCK)"; else echo "[lock] free"; fi

-include $(LIB_OBJ:.o=.d)

clean:
	@rm -rf $(BUILD)
