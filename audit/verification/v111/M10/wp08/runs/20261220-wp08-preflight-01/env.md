# M10 WP-08 environment

- run_id: 20261220-wp08-preflight-01
- backend: real-abi
- started_utc: 2026-12-20T01:15:58.937905+00:00
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- source_root: /var/tmp/lv-mps-m10-wp08-src
- build_root: /var/tmp/lv-mps-m10-wp08-run
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: False
- git_status_sha256: e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
- source_tree_sha256: 272ba90ffd597896713bf3d0a3f77129ad147313413fc7a67940957fe4728ba3 files=936
- lib_sha256: 0bda0bd6334607a01b32383d9ec06948c8f64f0329a2ecedbb17c34c4c3d8f3f
- kplug_dir: /var/tmp/lv-mps-m10-wp08-run/lib/v111/kplug
- build_skipped: False
- python: 3.10.12

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
~~~

Command:

~~~sh
tests/v111/independent/m10/wp08/scripts/run_all.py --backend real-abi --source-root /var/tmp/lv-mps-m10-wp08-src --build-root /var/tmp/lv-mps-m10-wp08-run --run-id 20261220-wp08-preflight-01
~~~

Oracle: D13 v1.11 5.2/6.x/9.1/12.5/19.x, P-013 D3/D4/D7, v111-m10-gap-plan C2/WP-08,
v111-m10-contract-review D-4/D-5, include/lvmps/kernel/assembly.h M10 C2 clauses.
No implementation expected table/test/old evidence is used as oracle.
