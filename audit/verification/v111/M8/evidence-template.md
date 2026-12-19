# M8 独立验证证据模板

- run_id / backend / acceptance（planning 永远 false）
- date_utc / 操作者 m8-verifier
- git HEAD / tree_hash（sha256(git status --porcelain || git diff --binary)[:16]）/ dirty
- 环境：/proc/version、uname、CPU 型号、nproc、内存、编译 flags、taskset 亲和、Python/cc 版本
- 构建：make 命令、rc、liblvmps_v111.a/libcic.a/13 kplug SHA-256 与冻结清单逐项对比
- 运行：每条命令、退出码、stdout/stderr 原始日志路径
- 探针：ID、expected/checked/passes/failures/blocked、逐 case JSONL、oracle 引用、失败摘要
- 隔离事实：/proc/<pid>/status、/proc/<pid>/limits、/proc/<pid>/cgroup、ns inode 对照原文
- 性能事实：硬件/负载/样本数/预热/重复；每操作分配/syscall/锁/时钟计数；p50/p95/p99/p99.9/max（ns）；strace 差值；slow/strict-hot 对照；N/10N 元域增量
- 结论：EU 与 MPS 切片；U9 budget 未声明；未覆盖项；缺陷编号与复现
- 声明：旧 309/实现自测/m8-perf 自报不计入；不关闭整项/G 门；不宣称生产可用；未提交。
