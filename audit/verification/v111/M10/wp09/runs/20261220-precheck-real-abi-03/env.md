# M10 WP-09 independent environment

- run_id: 20261220-precheck-real-abi-03
- mode: precheck
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- python: 3.10.12
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_head: 4963737ba9fff1c252fcb73857815bbb903683f6
- dirty: False
- libbuild: /var/tmp/lv-mps-m10-wp09-pre2/lib
- lib: /var/tmp/lv-mps-m10-wp09-pre2/lib/v111/liblvmps_v111.a
- lib_sha256: aeda07991e8c755e3d30deb6943cc384a136142eb0e66a270914598d0f57463d
- freeze: null

## oracle / independence

- Oracle: D13 v1.11 MPS-14/42, P-013 C3, frozen include/lvmps/kernel/type.h (API 3), include/lvmps/type.h snapshot format, WP-09 plan/oracle.
- Probes reuse only independent M2/M6b verification fixtures (never implementation tests, src/v111 internal headers except the explicit M10-WP09-LOOKUP seam, or expected tables).
- Precheck runs are not signoff; a signoff run requires the lead's frozen 15-item SHA manifest via --freeze-file.
