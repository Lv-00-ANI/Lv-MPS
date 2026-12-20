#!/usr/bin/env bash
# Compile-time header check: every public header must be self-contained and
# warning-free in C17 with the v111 warning set. Also rejects quoted/internal
# includes in public headers, checks the required header set (M0-M10: 53
# headers), and enforces that user-facing headers (common/abi/type/bridge/
# control/protocol + plugin/* including dependencies) do not pull in kernel
# headers or expose kernel mechanism tables/internal surfaces. Does not link
# or run.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$ROOT" || exit 1

CC="${CC:-cc}"
CFLAGS="${V111_CFLAGS:--std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread}"
INC="${V111_INC:--Iinclude}"

fail=0
count=0

required=(
    # M0-M2 (26): common/abi/type/bridge/control, M1 plugin 4 + kernel 17,
    # M2 kernel/cic.h.
    common.h abi.h type.h bridge.h control.h
    plugin/plugin.h plugin/checker.h plugin/auth.h plugin/disposal.h
    kernel/fixed_point.h kernel/judge.h kernel/channel.h kernel/cell.h
    kernel/gate.h kernel/fault.h kernel/mechanism.h kernel/plugin.h
    kernel/image.h kernel/git.h kernel/boot.h kernel/type.h
    kernel/constraint.h kernel/auth.h kernel/meta.h kernel/initial.h
    kernel/cic.h
    # M3 (10): top-level protocol + kernel protocol/assembly/slots/handover/
    # lifecycle/retire/unit + plugin protocol/meta.
    protocol.h
    kernel/protocol.h kernel/assembly.h kernel/slots.h kernel/handover.h
    kernel/lifecycle.h kernel/retire.h kernel/unit.h
    plugin/protocol.h plugin/meta.h
    # M4 (2 new; kernel/auth.h + plugin/auth.h already above).
    kernel/binding.h kernel/modes.h
    # M6b (3 new; kernel/git.h + kernel/image.h already above).
    kernel/store.h kernel/recovery.h kernel/artifact.h
    # M5 (4 new): dependency views/edges/revocation orchestration + user
    # dependency/compensation ABI.
    kernel/views.h kernel/deps.h kernel/revocation.h plugin/dependencies.h
    # M6a (3 new; kernel/fault.h + plugin/disposal.h already above).
    kernel/effect.h kernel/outbox.h kernel/disposal.h
    # M6c (4 new; kernel-only: update/process/host/trust; not user-facing).
    kernel/update.h kernel/process.h kernel/host.h kernel/trust.h
    # M10 C5 (1 new; kernel-only: five-dimensional ownership; not user-facing).
    kernel/ownership.h
)
for rel in "${required[@]}"; do
    if [ ! -f "include/lvmps/$rel" ]; then
        echo "FAIL required public header missing: include/lvmps/$rel"
        fail=1
    fi
done

while IFS= read -r h; do
    [ -n "$h" ] || continue
    count=$((count + 1))
    rel="${h#include/lvmps/}"
    if grep -Eq '#include[[:space:]]+"' "$h"; then
        echo "FAIL header uses quoted/internal include: $h"
        fail=1
    fi
    if ! out="$(printf '#include <lvmps/%s>\n' "$rel" | $CC $CFLAGS $INC -fsyntax-only -x c - 2>&1)"; then
        echo "FAIL header not self-contained: $h"
        if [ -n "$out" ]; then printf '%s\n' "$out"; fi
        fail=1
    fi
done < <(find include/lvmps -type f -name '*.h' | sort)

# User-facing headers must not include kernel headers or expose kernel
# mechanism tables / internal plugin environments. type.h is shared public
# declaration data; plugin/* includes it (and abi/common), never kernel/*.
# M3 adds top-level protocol.h plus plugin/protocol.h and plugin/meta.h to the
# user-facing surface; they must stay kernel-free like the M1 user headers.
for h in include/lvmps/common.h include/lvmps/abi.h include/lvmps/type.h \
         include/lvmps/bridge.h include/lvmps/control.h \
         include/lvmps/protocol.h \
         include/lvmps/plugin/plugin.h include/lvmps/plugin/checker.h \
         include/lvmps/plugin/auth.h include/lvmps/plugin/disposal.h \
         include/lvmps/plugin/protocol.h include/lvmps/plugin/meta.h \
         include/lvmps/plugin/dependencies.h; do
    [ -f "$h" ] || continue
    if grep -Eq '#include[[:space:]]*<lvmps/kernel/' "$h"; then
        echo "FAIL user-facing header includes kernel header: $h"
        fail=1
    fi
    if grep -Eq 'lv_mechanism_table|lv_kernel_plugin_env|lv_gate[[:space:]]*\*|src/v111|internal/' "$h"; then
        echo "FAIL user-facing header exposes kernel mechanism/internal surface: $h"
        fail=1
    fi
done

if [ "$count" -eq 0 ]; then
    echo "FAIL no public headers found under include/lvmps"
    exit 1
fi
if [ "$fail" -eq 0 ]; then
    echo "[headers] PASS: $count public headers compile standalone (C17, -Werror); required set (53) present; user/kernel surface separated"
fi
exit "$fail"
