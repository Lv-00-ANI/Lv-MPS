#!/usr/bin/env bash
# Model self-test + mutation controls (probe validity only; NOT acceptance evidence).
# Usage: check_model.sh [probe-build-dir]
set -u
BUILD="${1:-/var/tmp/lv-mps-m0v-probes}"
fail=0

run_one() { # probe mutation expect_rc
  local probe="$1" mut="$2" want="$3"
  local out rc
  if [ -n "${mut}" ]; then
    out="$(timeout 8 "${BUILD}/probes/${probe}_probe" --mutation "${mut}" 2>/dev/null)"; rc=$?
  else
    out="$(timeout 8 "${BUILD}/probes/${probe}_probe" 2>/dev/null)"; rc=$?
  fi
  local verdict
  verdict="$(printf '%s\n' "${out}" | grep '"summary":true' | sed -n 's/.*"verdict":"\([a-z]*\)".*/\1/p')"
  if [ "${rc}" -eq "${want}" ]; then
    echo "PASS  probe=${probe} mutation=${mut:-none} rc=${rc} verdict=${verdict}"
  else
    echo "FAIL  probe=${probe} mutation=${mut:-none} rc=${rc} want=${want} verdict=${verdict}"
    fail=1
  fi
}

declare -A MUTS
MUTS[arena]="arena_heap_fallback arena_reset_leak arena_overlap arena_capacity_over"
MUTS[handle]="handle_aba handle_stale_access handle_mode_ignore handle_kind_ignore handle_capacity_over handle_cross_table"
MUTS[gate]="gate_deny_callback gate_unknown_allow gate_double_reserve gate_lock_in_callback gate_ticket_reuse gate_settle_leak gate_fault_missing gate_fault_full_allow gate_no_callback"
MUTS[fault]="fault_full_overwrite fault_reopen_lose fault_shared_state"
MUTS[loader]="loader_fail_no_cleanup loader_abi_ignore loader_meta_ignore loader_dup_overwrite loader_failed_replace_drops_old loader_list_drop"

for probe in arena handle gate fault loader; do
  run_one "${probe}" "" 0
  for mut in ${MUTS[${probe}]}; do
    run_one "${probe}" "${mut}" 1
  done
done
exit "${fail}"
