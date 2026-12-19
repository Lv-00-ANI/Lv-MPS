# M7 independent verification summary - 20261219-e1f1a39dc7b5-dirty-2d0c3efd-planning-02

- backend: **planning**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=2d0c3efde67dcb8d
- v111 lib sha256: None
- C fixture sha256: None
- build_skipped: True

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M7-P10 | fail | 15/15 | 13/2/0 | public headers Python-free; bridge.h carries frozen bridge contract tokens; MPS-17 static slice: Python bridge path_class=SLOW, C identity=FAST, no fast Python hook |
| M7-P11 | pass | 24/24 | 24/0/0 |  |

## M7 acceptance units (EU1-EU10)

| unit | status |
|---|---|
| EU1 唯一解释器生命周期与属主 | 未执行（仅探针/运行器自检，非验收） |
| EU2 GIL/引用/异常/清理 | 未执行（仅探针/运行器自检，非验收） |
| EU3 值/完整 48B 句柄身份 | 未执行（仅探针/运行器自检，非验收） |
| EU4 写回不足/零写入/EFFECT_UNKNOWN/模式违规 | 未执行（仅探针/运行器自检，非验收） |
| EU5 C<->Python 调用/交接/失败零未记录效果 | 未执行（仅探针/运行器自检，非验收） |
| EU6 用户插件角色慢路径与失败关闭 | 未执行（仅探针/运行器自检，非验收） |
| EU7 detach/init 失败/fini 重试/在途卸载 | 未执行（仅探针/运行器自检，非验收） |
| EU8 strict-hot 拒绝时 Python=0 与 fork 崩溃隔离 | 未执行（仅探针/运行器自检，非验收） |
| EU9 静态面、独立性与范围诚实 | 通过 |
| EU10 运行器/诊断诚实自检 | 通过 |

## MPS slice mapping (M7 slice only; no item closed)

| MPS | M7 slice status |
|---|---|
| MPS-13 真实跨语言实例可替换（M7 桥级切片） | 未执行 |
| MPS-17 高频机制路径上界（M7 切片：FAST/慢路径/strict-hot；无 U9 负载与分位） | 失败 |
| MPS-29 类型/能力完整与安全（M7 切片：句柄身份/模式/角色失败关闭；不含不可信隔离） | 失败 |

## verdict

- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M7 实现证据。
- M7 实现验收：**未执行/未完成**。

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
