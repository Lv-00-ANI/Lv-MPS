# lv-MPS build. Single writer: lead (coordinator). Agents: read-only.
# NOTE: this file MUST stay ASCII-only. GBK-encoded Chinese can contain 0x5C
#       as a trailing byte, which make/sh treats as an escape and breaks recipes.
#
# Design: all of src/ compiles into a static library (liblvmps.a) with NO main;
#         each test provides its own main and links the library.

CC      := cc
SHELL   := sh
CFLAGS  := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
CFLAGS  += -D_POSIX_C_SOURCE=200809L
INC     := -Isrc
BUILD   := build

LIB_SRC := $(wildcard src/*.c) $(wildcard src/kernel/*.c)
LIB_OBJ := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRC))
LIB     := $(BUILD)/liblvmps.a

.PHONY: all clean test unit negative

all: $(LIB)
	@echo "[ok] $(LIB)"

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(LIB): $(LIB_OBJ)
	@mkdir -p $(dir $@)
	@rm -f $@
	ar rcs $@ $(LIB_OBJ)

unit: $(LIB)
	@fail=0; \
	for t in tests/unit/*.c; do \
	  [ -e "$$t" ] || continue; \
	  echo "[unit] $$t"; \
	  $(CC) $(CFLAGS) $(INC) $$t $(LIB) -o $(BUILD)/unit-test || { fail=1; continue; }; \
	  $(BUILD)/unit-test || fail=1; \
	done; \
	exit $$fail

negative: $(LIB)
	@fail=0; \
	for t in tests/negative/*.c; do \
	  [ -e "$$t" ] || continue; \
	  echo "[negative] $$t"; \
	  $(CC) $(CFLAGS) $(INC) $$t $(LIB) -o $(BUILD)/neg-test || { fail=1; continue; }; \
	  if $(BUILD)/neg-test >/dev/null 2>&1; then fail=1; echo "  FAIL: test unexpectedly passed"; \
	  else echo "  OK: failed as expected"; fi; \
	done; \
	exit $$fail

test: unit negative
	@echo "[all tests passed]"

clean:
	@rm -rf $(BUILD)
