# 单一写入者：协调者。代理只读，写它会失败（预期行为）。
CC      := cc
CFLAGS  := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter
CFLAGS  += -D_POSIX_C_SOURCE=200809L
INC     := -Isrc
BUILD   := build

SRC     := $(wildcard src/kernel/*.c) $(wildcard src/*.c)
OBJ     := $(patsubst src/%.c,$(BUILD)/%.o,$(SRC))

.PHONY: all clean test unit negative

all: $(BUILD)/lv-mps-selftest

$(BUILD)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(BUILD)/lv-mps-selftest: $(OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(OBJ) -o $@

unit: all
	@for t in tests/unit/*.c; do \
	  [ -e "$$t" ] || continue; \
	  echo "[unit] $$t"; \
	  $(CC) $(CFLAGS) $(INC) $$t $(OBJ) -o $(BUILD)/unit-test || exit 1; \
	  $(BUILD)/unit-test || exit 1; \
	done

negative: all
	@for t in tests/negative/*.c; do \
	  [ -e "$$t" ] || continue; \
	  echo "[negative] $$t"; \
	  $(CC) $(CFLAGS) $(INC) $$t $(OBJ) -o $(BUILD)/neg-test || exit 1; \
	  if $(BUILD)/neg-test; then echo "FAIL: $${t} 应当失败但通过了"; exit 1; \
	  else echo "OK: $${t} 如期失败"; fi; \
	done

test: unit negative

clean:
	rm -rf $(BUILD)
