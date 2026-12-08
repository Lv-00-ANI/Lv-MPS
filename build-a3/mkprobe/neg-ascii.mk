BUILD := build-a3
LIB := $(BUILD)/liblvmps.a
CC := cc
CFLAGS := -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
INC := -Isrc

negative_ascii:
	@fail=0; \
	for t in tests/negative/*.c; do \
	  echo "[negative] $$t"; \
	  $(CC) $(CFLAGS) $(INC) $$t $(LIB) -o $(BUILD)/neg-test || { fail=1; continue; }; \
	  if $(BUILD)/neg-test >/dev/null 2>&1; then \
	    echo "  FAIL: $$t should-fail-but-passed"; fail=1; \
	  else echo "  OK: $$t failed-as-expected"; fi; \
	done; \
	exit $$fail
