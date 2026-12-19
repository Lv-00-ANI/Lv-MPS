# M6c 证据模板

每个 run 目录 `runs/<run-id>/` 只增不改，至少包含：

```
env.md          环境（uname/gcc/内核/仓库 HEAD/tree_hash/dirty 标识/时间）
result.json     运行器结构化结果（backend、probes[]、eu[]、mps[]、exit_criteria、冻结 SHA 比对）
summary.md      人类可读摘要（逐探针 verdict/计数、EU/MPS 映射、未覆盖）
raw/*.log       每条命令的 rc/signal/timed_out/elapsed/stdout/stderr；探针 JSONL 行
```

## 探针 JSONL 行（stdout）

```json
{"case":"P03.C01","probe":"M6c-P03","desc":"...","expected":"...","actual":"...","status":"pass"}
{"summary":true,"probe":"M6c-P03","verdict":"pass","expected":42,"checked":42,"passes":42,"failures":0,"blocked":0}
```

- `expected` 只统计探针真正调用并判定的 oracle 检查点；blocked 计入 expected 但不计入 checked。
- 运行器要求：`checked == passes + failures`、`expected == checked + blocked`、`checked > 0`；否则 fail。
- 不写"实现说通过"；每条 case 的 expected/actual 均来自探针在黑盒调用后由 oracle 判定的结果。

## real-abi run 必须记录

- 两 lane 停写确认 + lead 冻结通知时间/消息；
- `git rev-parse HEAD`、`git status --porcelain` 摘要、tree_hash（如 lead 给定）；
- 构建命令 `make -j8 BUILD=/var/tmp/lv-mps-m6cv/lib v111-build v111-cic v111-plugins` 的 rc 与日志；
- liblvmps_v111.a、liblvmps_cic.a、kplug_boot_update.so、kplug_control.so 及 lead 冻结清单中其他文件的 SHA-256，逐项与 lead 冻结值比对（不一致即 fail）；
- 探针二进制 SHA-256；每探针 rc/timeout/signal/elapsed；
- 环境工具版本：uname -a、gcc --version、python3 --version、/bin/sleep 存在与摘要、/proc/self/stat 可读、seccomp/cgroup/namespace 可用性观察（用于解释 P04 的 REFUSE 结论）。

## 预冻结/非验收 run 标记

- `backend=planning` 或 `dry` 的 run 必须在 env.md/summary.md/result.json 顶层显式标注 `"acceptance": false`；不得命名为 signoff；不得被 report 引用为通过证据。
