# M4 independent verification probes (V lane, task-45).
# Build real-ABI probes against the public headers only.
#   make REAL_LIB=/var/tmp/lv-mps-m4v/lib/v111/liblvmps_v111.a BUILD=/var/tmp/lv-mps-m4v/probes
# The primary runner is scripts/run_all.py; this Makefile is for manual builds.

ROOT     := $(abspath ../../../..)
BUILD    ?= /var/tmp/lv-mps-m4v/probes
CC       ?= cc
CFLAGS   ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
INC      := -I$(ROOT)/include -Iprobes
REAL_LIB ?= $(ROOT)/build/linux/v111/liblvmps_v111.a
CIC_LIB  ?= $(dir $(REAL_LIB))libcic.a
PY_LDFLAGS ?= $(shell python3-config --embed --ldflags 2>/dev/null)
LDLIBS   ?= -Wl,--whole-archive $(REAL_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $(PY_LDFLAGS)

PROBE_SRCS := $(sort $(wildcard probes/m4_p[0-9]*.c))
PROBES     := $(patsubst probes/%.c,$(BUILD)/%,$(PROBE_SRCS))
EXTRA      := probes/m4_fixture.c probes/m4_helpers.c probes/m4_model.c probes/m4_user_providers.c probes/m4_binding_oracle.c probes/m4_probe_common.c

.PHONY: all probes clean planning

all: probes

probes: $(PROBES)

$(BUILD)/%: probes/%.c $(EXTRA) probes/m4_fixture.h probes/m4_helpers.h probes/m4_user_providers.h probes/m4_binding_oracle.h probes/m4_probe_common.h $(REAL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) probes/$*.c $(EXTRA) $(LDLIBS) -o $@

planning:
	python3 scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m4v-plan

clean:
	rm -rf -- $(BUILD)