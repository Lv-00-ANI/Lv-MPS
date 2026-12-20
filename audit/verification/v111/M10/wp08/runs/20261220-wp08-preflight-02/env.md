# M10 WP-08 environment

- run_id: 20261220-wp08-preflight-02
- backend: real-abi
- started_utc: 2026-12-20T01:19:10.830751+00:00
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- source_root: /var/tmp/lv-mps-m10-wp08-src
- build_root: /var/tmp/lv-mps-m10-wp08-run2
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: True
- git_status_sha256: ff022388ad38ec715b7d3649d632661203286eff0a0dd26fe0d270b43aa4d7ec
- source_tree_sha256: 0a02e7d6b3fdeb24203bfbe606022027debfaa10b78716f5b357c57827965c19 files=972
- lib_sha256: 890961648da5d3b692f9f339cdb385e28c2b45dc9cbc37bf88fec16324be17c8
- kplug_dir: /var/tmp/lv-mps-m10-wp08-run2/lib/v111/kplug
- build_skipped: False
- python: 3.10.12

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
~~~

Command:

~~~sh
/mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py --backend real-abi --source-root /var/tmp/lv-mps-m10-wp08-src --build-root /var/tmp/lv-mps-m10-wp08-run2 --run-id 20261220-wp08-preflight-02
~~~

Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,
v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.
No implementation expected table/test/old evidence is used as oracle.
