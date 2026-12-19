# M7 independent verification summary - 20261219-e1f1a39dc7b5-dirty-2d0c3efd-real-abi-02

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=2d0c3efde67dcb8d
- v111 lib sha256: bc2d8f2d638c935adb439081bedd9e56716084f2d1c79ff657965f0ff50212a4
- C fixture sha256: None
- build_skipped: False

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M7-P01 | pass | 32/32 | 32/0/0 |  |
| M7-P02 | pass | 17/17 | 17/0/0 |  |
| M7-P03 | pass | 30/30 | 30/0/0 |  |
| M7-P04 | fail | 66/66 | 64/2/0 | lv_mps.Handle: non-constructible, readonly, eq, no dict; Handle equality/hash by full identity (type differs) |
| M7-P05 | fail | 23/23 | 20/3/0 | short writeback did not roll back the already-performed effect (counter=5); C identity exact buffer succeeds; writeback_short stat counted, handle/inflight clean |
| M7-P06 | fail | 42/42 | 41/1/0 | C plugin short writeback: E_ARENA_FULL required=9 zero-write NOT_PERFORMED; effect retained (counter=13) |
| M7-P07 | fail | 57/57 | 56/1/0 | checker declared dependencies preserved in ops (count=1, hash valid) |
| M7-P08 | pass | 33/33 | 33/0/0 |  |
| M7-P09 | pass | 24/24 | 24/0/0 |  |
| M7-P10 | pass | 15/15 | 15/0/0 |  |
| M7-P11 | pass | 24/24 | 24/0/0 |  |

## M7 acceptance units (EU1-EU10)

| unit | status |
|---|---|
| EU1 唯一解释器生命周期与属主 | 通过 |
| EU2 GIL/引用/异常/清理 | 通过 |
| EU3 值/完整 48B 句柄身份 | 失败 |
| EU4 写回不足/零写入/EFFECT_UNKNOWN/模式违规 | 失败 |
| EU5 C<->Python 调用/交接/失败零未记录效果 | 失败 |
| EU6 用户插件角色慢路径与失败关闭 | 失败 |
| EU7 detach/init 失败/fini 重试/在途卸载 | 通过 |
| EU8 strict-hot 拒绝时 Python=0 与 fork 崩溃隔离 | 通过 |
| EU9 静态面、独立性与范围诚实 | 通过 |
| EU10 运行器/诊断诚实自检 | 通过 |

## MPS slice mapping (M7 slice only; no item closed)

| MPS | M7 slice status |
|---|---|
| MPS-13 真实跨语言实例可替换（M7 桥级切片） | 失败 |
| MPS-17 高频机制路径上界（M7 切片：FAST/慢路径/strict-hot；无 U9 负载与分位） | 失败 |
| MPS-29 类型/能力完整与安全（M7 切片：句柄身份/模式/角色失败关闭；不含不可信隔离） | 失败 |

## verdict

- **M7 未通过（实现缺陷/失败）**：['M7-P04', 'M7-P05', 'M7-P06', 'M7-P07']。见 result.json cases 与 raw 日志。

## uncovered

- M7 切片只补充 MPS-13/17/29 的 M7 证据；不关闭任何 MPS 整项或 G6/G7/G3 门，不宣称生产可用。
- M3 slot/service-generation/lifecycle/authorization orchestration, M4 user auth host binding, M6a disposal host/effect settlement/outbox, M6b persistence/recovery/crash cuts, M6c kernel update and M8 untrusted Python process/OS-right/resource-entry isolation and performance percentiles are outside M7.
- Role probes verify the M7 adapter ops contracts and the real gate rejection path for slow hooks; they do not claim end-to-end admission through type_system/auth host/disposal host (not wired in M7).
- Bridge does not hold the handle table: structural validity, per-call identity accounting and mode tag are verified; semantic handle validity (existence/generation/owner/derivation) is owned by the resource entry/gate (M0/M3).
- Timeout/step budgets are cooperative trace checks; threads blocked in C extensions/syscalls/infinite native loops are not preempted. U9 load model/budgets/percentiles/target hardware are not declared, so MPS-17 is only a slice observation and is not judged passed.
- In-process CPython crash/signal is not recoverable by the bridge; P09-B proves process-boundary isolation only and does not claim untrusted isolation (M8).
- Borrowed-interpreter coverage is limited to a host interpreter and a host-owned lv_mps conflict (fail-closed); arbitrary third-party extension modules after finalize/rebuild are not guaranteed.
- Python evidence crosses as FNV digest only (data=NULL,len=0); full evidence byte transport is not validated.
- Old v1.2 slice (309 tests), old tests/negative/expected.json, implementation expected tables and m7-bridge self-built tests/v111/independent/m7/** are excluded from v1.11/M7 evidence and counts.

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查/假 pass 被后置校验判失败。
- Probe-owned fixtures under tests/v111/independent/m7v/fixtures; m7-bridge self-built tests/v111/independent/m7/** are not reused as oracle.
- Planning/self-check runs never count as acceptance evidence.
