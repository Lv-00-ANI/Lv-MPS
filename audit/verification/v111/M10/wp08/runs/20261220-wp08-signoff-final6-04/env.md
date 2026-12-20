# M10 WP-08 environment

- run_id: 20261220-wp08-signoff-final6-04
- backend: real-abi
- started_utc: 2026-12-20T02:04:01.701086+00:00
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- source_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- build_root: /var/tmp/lv-mps-m10-wp08-final6-run4
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: True
- git_status_sha256: 1f65513ac62b6f6d51e02a3373eef015f67390b5228ce20bde790d9370f9548c
- source_tree_sha256: cb183f981a690538c0cf5684b46901bf25e5774cdbae04a67559426ff90edf46 files=1158
- lib_sha256: 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3
- kplug_dir: /var/tmp/lv-mps-m10-wp08-final6-run4/lib/v111/kplug
- build_skipped: False
- freeze_list: /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt ok=True entries=25
- python: 3.10.12

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
~~~

Command:

~~~sh
/mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py --backend real-abi --source-root /mnt/c/Users/xingg/Desktop/lv-MPS --build-root /var/tmp/lv-mps-m10-wp08-final6-run4 --run-id 20261220-wp08-signoff-final6-04 --freeze-list /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt --frozen-build /var/tmp/lv-mps-lead-final6/v111
~~~

Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,
v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.
No implementation expected table/test/old evidence is used as oracle.
