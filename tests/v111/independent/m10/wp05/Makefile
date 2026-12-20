# WP-05 independent MPS-16 probes (public ABI only).
# Usage: make -C tests/v111/independent/m10/wp05 BUILD=/var/tmp/... V111_BUILD_DIR=/var/tmp/.../v111
ROOT := $(abspath ../../../../..)
BUILD ?= /var/tmp/lv-mps-m10-wp05/bin
V111_BUILD_DIR ?= /var/tmp/lv-mps-m10-wp05/v111
CC ?= cc
CFLAGS ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
INC := -I$(ROOT)/include -Iprobes
V111_LIB := $(V111_BUILD_DIR)/liblvmps_v111.a
CIC_LIB := $(V111_BUILD_DIR)/libcic.a
PROBES := $(BUILD)/wp05_diag_probe $(BUILD)/wp05_fault_evidence_probe $(BUILD)/wp05_effect_evidence_probe $(BUILD)/wp05_child

.PHONY: all clean
all: $(PROBES)

$(BUILD)/wp05_diag_probe: probes/wp05_diag_probe.c probes/wp05_probe_common.c probes/wp05_probe_common.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) probes/wp05_diag_probe.c probes/wp05_probe_common.c $(V111_LIB) -pthread -ldl -lm -o $@

$(BUILD)/wp05_fault_evidence_probe: probes/wp05_fault_evidence_probe.c probes/wp05_probe_common.c probes/wp05_probe_common.h probes/wp05_ops.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) probes/wp05_fault_evidence_probe.c probes/wp05_probe_common.c $(V111_LIB) -pthread -ldl -lm -o $@

$(BUILD)/wp05_effect_evidence_probe: probes/wp05_effect_evidence_probe.c probes/wp05_probe_common.c probes/wp05_probe_common.h probes/wp05_ops.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) probes/wp05_effect_evidence_probe.c probes/wp05_probe_common.c $(V111_LIB) -pthread -ldl -lm -o $@

$(BUILD)/wp05_child: probes/wp05_child.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(INC) probes/wp05_child.c -o $@

clean:
	rm -rf -- $(BUILD)
