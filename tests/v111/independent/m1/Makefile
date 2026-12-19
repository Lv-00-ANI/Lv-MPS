# M1 independent verification probes (V lane, task-19).
# Build real-ABI probes against the public headers only.
#   make REAL_LIB=/var/tmp/lv-mps-m1v/lib/v111/liblvmps_v111.a BUILD=/var/tmp/lv-mps-m1v/probes
# The primary runner is scripts/run_all.py; this Makefile is for manual builds.

ROOT     := $(abspath ../../../..)
BUILD    ?= /var/tmp/lv-mps-m1v/probes
CC       ?= cc
CFLAGS   ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
INC      := -I$(ROOT)/include -Iprobes -Iport
REAL_LIB ?= $(ROOT)/build/linux/v111/liblvmps_v111.a
CIC_LIB  ?= $(dir $(REAL_LIB))libcic.a
# final4 liblvmps_v111.a includes bridge_python.o, which references CPython
# embed symbols; link the interpreter libraries from python3-config --embed.
PY_EMBED_LDFLAGS := $(shell python3-config --embed --ldflags)
LDLIBS   ?= -Wl,--whole-archive $(REAL_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic -pthread -ldl -lm $(PY_EMBED_LDFLAGS)

PROBE_SRCS := $(sort $(wildcard probes/m1_p[0-9]*.c))
PROBES     := $(patsubst probes/%.c,$(BUILD)/%,$(PROBE_SRCS))

.PHONY: all probes clean planning

all: probes

probes: $(PROBES)

$(BUILD)/%: probes/%.c probes/m1_probe_common.c probes/m1_probe_common.h $(REAL_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) probes/$*.c probes/m1_fixture.c probes/m1_helpers.c probes/m1_model.c probes/m1_probe_common.c $(LDLIBS) -o $@

planning:
	python3 scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m1v-plan

clean:
	rm -rf -- $(BUILD)