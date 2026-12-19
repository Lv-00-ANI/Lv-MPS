# M3 independent verification probes (V lane, task-41).
# Build real-ABI probes against the public headers only.
#   make REAL_LIB=/var/tmp/lv-mps-m3v/lib/v111/liblvmps_v111.a BUILD=/var/tmp/lv-mps-m3v/probes
# The primary runner is scripts/run_all.py; this Makefile is for manual builds.

ROOT     := $(abspath ../../../..)
BUILD    ?= /var/tmp/lv-mps-m3v/probes
CC       ?= cc
CFLAGS   ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
INC      := -I$(ROOT)/include -Iprobes
REAL_LIB ?= $(ROOT)/build/linux/v111/liblvmps_v111.a
CIC_LIB  ?= $(dir $(REAL_LIB))libcic.a
PY_LDFLAGS ?= $(shell python3-config --embed --ldflags)
LDLIBS   ?= -Wl,--whole-archive $(REAL_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $(PY_LDFLAGS)
COMMON   := probes/m3_fixture.c probes/m3_helpers.c probes/m3_model.c probes/m3_build.c \
            probes/m3_services.c probes/m3_proto_model.c probes/m3_unit_model.c probes/m3_probe_common.c

PROBE_SRCS := $(sort $(wildcard probes/m3_p[0-9]*.c))
PROBES     := $(patsubst probes/%.c,$(BUILD)/%,$(PROBE_SRCS))

.PHONY: all probes clean planning

all: probes

probes: $(PROBES)

$(BUILD)/%: probes/%.c $(COMMON) probes/m3_probe_common.h $(REAL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) probes/$*.c $(COMMON) $(LDLIBS) -o $@

planning:
	python3 scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m3v-plan

clean:
	rm -rf -- $(BUILD)
