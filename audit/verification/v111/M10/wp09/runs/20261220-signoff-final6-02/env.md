# M10 WP-09 independent environment

- run_id: 20261220-signoff-final6-02
- mode: signoff
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- python: 3.10.12
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_head: 4963737ba9fff1c252fcb73857815bbb903683f6
- dirty: False
- libbuild: /var/tmp/lv-mps-m10-wp09-signoff-run2/lib
- lib: /var/tmp/lv-mps-m10-wp09-signoff-run2/lib/v111/liblvmps_v111.a
- lib_sha256: 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3
- freeze: {"file": "/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt", "entries": 25, "matched": 25, "mismatches": []}
- signoff reproducibility: {"manifest": "/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt", "entries": 25, "matched": 25, "mismatches": [], "fresh_artifacts": ["kplug_artifact.so", "kplug_base_checkers.so", "kplug_base_types.so", "kplug_boot_update.so", "kplug_bridge.so", "kplug_bridge_python.so", "kplug_constraint.so", "kplug_control.so", "kplug_decider_cic.so", "kplug_deps.so", "kplug_diag.so", "kplug_effects.so", "kplug_faults.so", "kplug_kernel_auth.so", "kplug_lifecycle.so", "kplug_meta_loader.so", "kplug_outbox.so", "kplug_protocol_system.so", "kplug_recovery.so", "kplug_resource.so", "kplug_slots_handover.so", "kplug_store.so", "kplug_type_system.so", "libcic.a", "liblvmps_v111.a"]}

## oracle / independence

- Oracle: D13 v1.11 MPS-14/42, P-013 C3, frozen include/lvmps/kernel/type.h (API 3), include/lvmps/type.h snapshot format, WP-09 plan/oracle.
- Probes reuse only independent M2/M6b verification fixtures (never implementation tests, src/v111 internal headers except the explicit M10-WP09-LOOKUP seam, or expected tables).
- Precheck runs are not signoff; a signoff run requires the lead's frozen SHA manifest via --freeze-file (final6: 25 artifacts) and the fresh build must reproduce every listed SHA.
