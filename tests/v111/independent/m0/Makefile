# Independent M0 verification probes (V lane).
# Default backend is the independent reference model (self-test + mutation
# controls only; NOT acceptance evidence). Real acceptance requires the public
# ABI adapter (port/real_adapter.c) and the frozen public headers/library.

ROOT     := $(abspath ../../../..)
BUILD    ?= /var/tmp/lv-mps-m0v-probes
CC       ?= cc
CFLAGS   ?= -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L
LDFLAGS  ?=
LDLIBS   ?= -pthread
BACKEND  ?= model
INC      := -Iport -Iprobes

PROBE_NAMES := arena handle gate fault loader
PROBES      := $(addprefix $(BUILD)/probes/,$(addsuffix _probe,$(PROBE_NAMES)))

COMMON_SRC := probes/probe_common.c
ifeq ($(BACKEND),model)
  BACKEND_SRC := port/probe_model.c
else ifeq ($(BACKEND),real)
  BACKEND_SRC := port/real_adapter.c
  INC += -I$(ROOT)/include
  CFLAGS += -DLVMPS_PROBE_REAL_ABI=1
  REAL_LIB ?= $(ROOT)/build/linux/v111/liblvmps_v111.a
  LDLIBS += $(REAL_LIB) -ldl -lm
else
  $(error BACKEND must be model or real)
endif

CONTRACT_BUILD ?= $(BUILD)/real-contract
CONTRACT_PROBE := $(CONTRACT_BUILD)/contract_probe
V111_LIB := $(ROOT)/build/linux/v111/liblvmps_v111.a

.PHONY: all model real clean check contract

all: $(PROBES)

model:
	$(MAKE) BACKEND=model all

real:
	@test -f port/real_adapter.c || { echo "BLOCKED: port/real_adapter.c not written; public ABI adapter pending (I1/I3/I4/I5/I7)."; exit 2; }
	@test -f $(REAL_LIB) || { echo "BLOCKED: real library $(REAL_LIB) missing; build v111 first."; exit 2; }
	$(MAKE) BACKEND=real all

$(BUILD)/probes/%_probe: probes/%_probe.c probes/probe_common.h probes/probe_common.c $(BACKEND_SRC) port/lvmps_probe_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@

check: all
	@set -e; for p in $(PROBES); do echo "== $$p"; $$p; done

# M0-P11: public contract-helper probe linked against the real v111 library.
# Build the library first: make -C ../.. BUILD=build/linux v111-build
# (or pass V111_LIB=/path/to/liblvmps_v111.a).
contract:
	@test -f $(V111_LIB) || { echo "BLOCKED: $(V111_LIB) missing; run 'make BUILD=build/linux v111-build' first"; exit 2; }
	@mkdir -p $(CONTRACT_BUILD)
	$(CC) $(CFLAGS) -I$(ROOT)/include -Iport -Iprobes probes/contract_probe.c probes/probe_common.c port/contract_backend.c $(V111_LIB) -pthread -o $(CONTRACT_PROBE)
	@$(CONTRACT_PROBE)

clean:
	rm -rf -- $(BUILD)
