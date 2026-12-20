# M10 WP-08 environment

- run_id: 20261220-wp08-signoff-final6-02
- backend: real-abi
- started_utc: 2026-12-20T01:56:29.637200+00:00
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- source_root: /var/tmp/lv-mps-m10-wp08-final6-src2
- build_root: /var/tmp/lv-mps-m10-wp08-final6-run2
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: True
- git_status_sha256: c8fd5a41c186fab3cd4ae0d46f68a9f126e171f6d4274192b7b4b4958e92530b
- source_tree_sha256: be18fae1863f346fd8a68b1a27cf53fcfc22b430fd69436d6ca92887675acd33 files=979
- lib_sha256: 9c7c927d157dda6b727719d082d1c378c623b24f76f028e9601263acaf00a41b
- kplug_dir: /var/tmp/lv-mps-m10-wp08-final6-run2/lib/v111/kplug
- build_skipped: False
- freeze_list: /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt ok=False entries=25
- python: 3.10.12

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
~~~

Command:

~~~sh
/mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py --backend real-abi --source-root /var/tmp/lv-mps-m10-wp08-final6-src2 --build-root /var/tmp/lv-mps-m10-wp08-final6-run2 --run-id 20261220-wp08-signoff-final6-02 --freeze-list /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt --frozen-build /var/tmp/lv-mps-lead-final6/v111
~~~

Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,
v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.
No implementation expected table/test/old evidence is used as oracle.
