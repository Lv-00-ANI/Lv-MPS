# M10 WP-08 environment

- run_id: 20261220-wp08-precheck-r2-02
- backend: real-abi
- started_utc: 2026-12-20T01:35:59.610736+00:00
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- source_root: /var/tmp/lv-mps-m10-wp08-r2-src
- build_root: /var/tmp/lv-mps-m10-wp08-r2-run2
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: True
- git_status_sha256: 579de5d155ab43b80af6a35486a85b4f145da67935f8b535904c89212ab61c57
- source_tree_sha256: 353ad533a0b45690a69f5d589b4dffb6de830c63da6ac66abea1573c5f167050 files=978
- lib_sha256: 815d2f4a922ac3449e5ca8620ff6aec1c95436b4925eb4af8683a5e6b4bec48d
- kplug_dir: /var/tmp/lv-mps-m10-wp08-r2-run2/lib/v111/kplug
- build_skipped: False
- python: 3.10.12

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
~~~

Command:

~~~sh
/mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py --backend real-abi --source-root /var/tmp/lv-mps-m10-wp08-r2-src --build-root /var/tmp/lv-mps-m10-wp08-r2-run2 --run-id 20261220-wp08-precheck-r2-02
~~~

Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,
v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.
No implementation expected table/test/old evidence is used as oracle.
