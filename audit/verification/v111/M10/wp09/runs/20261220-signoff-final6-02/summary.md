# M10 WP-09 independent run 20261220-signoff-final6-02

- mode: **signoff**; evidence: signoff (frozen manifest verified)
- verdict: **pass**
- started: 2026-12-20T09:59:19.473527; finished: 2026-12-20T10:02:31.133942
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=False)
- lib sha256: 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3
- freeze: {"file": "/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt", "entries": 25, "matched": 25, "mismatches": []}
- signoff reproducibility (fresh build vs manifest): {"manifest": "/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt", "entries": 25, "matched": 25, "mismatches": [], "fresh_artifacts": ["kplug_artifact.so", "kplug_base_checkers.so", "kplug_base_types.so", "kplug_boot_update.so", "kplug_bridge.so", "kplug_bridge_python.so", "kplug_constraint.so", "kplug_control.so", "kplug_decider_cic.so", "kplug_deps.so", "kplug_diag.so", "kplug_effects.so", "kplug_faults.so", "kplug_kernel_auth.so", "kplug_lifecycle.so", "kplug_meta_loader.so", "kplug_outbox.so", "kplug_protocol_system.so", "kplug_recovery.so", "kplug_resource.so", "kplug_slots_handover.so", "kplug_store.so", "kplug_type_system.so", "libcic.a", "liblvmps_v111.a"]}

| probe | status | cases | pass | fail | blocked | failed cases |
|---|---|---:|---:|---:|---:|---|
| M10-WP09-STATIC | pass | 6 | 6 | 0 | 0 |  |
| M10-WP09-DERIVED | pass | 59 | 59 | 0 | 0 |  |
| M10-WP09-SNAPSHOT | pass | 43 | 43 | 0 | 0 |  |
| M10-WP09-COMPAT | pass | 27 | 27 | 0 | 0 |  |
| M10-WP09-LOOKUP | pass | 14 | 14 | 0 | 0 |  |
| M10-WP09-RECOVERY | pass | 16 | 16 | 0 | 0 |  |

## not covered / limits

- Formal signoff run against the lead freeze manifest /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt: all 25 listed SHA-256 entries verified and the fresh private build reproduced all 25 artifacts.
- MPS-14/42 whole items are not closed by this slice; U3 power-loss/durability is external and not executed.
- CIC approved external version U5 is not established here; the boot-installed current CIC decider is used and independently queried.
- lookup ambiguity (>1 active instance for the exact same (cells,gate) key) is not constructible via public boot; no-match/mismatch/before-instance/post-fini/surviving-peer are covered. M10-WP09-LOOKUP is an internal-seam probe, not public ABI.
- compare_snapshot validates the LVMPS-TS container header/hashes only (not payload semantics); crafted anchors are header-valid, and legal second-state evidence comes from real derived registries + import replay.
- Durable git snapshot repository/segments/anchors and full crash-recovery orchestration are M6b scope; only compare_snapshot <-> real recovery first-diff offset alignment on one anchor/current pair (plus equal control) is evidenced here.

Raw compile/run logs and binary SHA-256 are under probes/ and result.json; this run directory is append-only.
