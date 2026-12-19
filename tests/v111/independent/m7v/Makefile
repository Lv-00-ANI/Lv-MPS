# M7V independent verification probes (M7.V / task-51).
# Builds probes against the public headers + documented M7 service surface.
# The primary runner is scripts/run_all.py; this Makefile is for manual builds.
#   make REAL_LIB=/var/tmp/lv-mps-m7v/lib/v111/liblvmps_v111.a BUILD=/var/tmp/lv-mps-m7v/manual

ROOT     := $(abspath ../../../..)
BUILD    ?= /var/tmp/lv-mps-m7v/manual
CC       ?= cc
CFLAGS   ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
PY_INC   ?= $(shell python3-config --includes 2>/dev/null)
INC      := -I$(ROOT)/include -I$(ROOT)/src/v111 -Iprobes $(PY_INC)
REAL_LIB ?= $(ROOT)/build/linux/v111/liblvmps_v111.a
CIC_LIB  ?= $(dir $(REAL_LIB))libcic.a
PY_LDFLAGS ?= $(shell python3-config --embed --ldflags 2>/dev/null)
LDLIBS   ?= -Wl,--whole-archive $(REAL_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $(PY_LDFLAGS)

PROBE_SRCS := $(sort $(wildcard probes/m7v_p0*.c))
PROBES     := $(patsubst probes/%.c,$(BUILD)/%,$(PROBE_SRCS))
EXTRA      := probes/m7v_helpers.c probes/m7v_probe_common.c

.PHONY: all probes planning clean

all: probes

probes: $(PROBES)

$(BUILD)/%: probes/%.c $(EXTRA) probes/m7v_helpers.h probes/m7v_probe_common.h $(REAL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) $< $(EXTRA) $(LDLIBS) -o $@

planning:
	python3 scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m7v-plan

clean:
	rm -rf -- $(BUILD)
