# M8 独立验证（M8.V / task-69）

| 项 | 内容 |
|---|---|
| 验证代理 | m8-verifier（独立于 m8-isolation / m8-perf 实现 lane） |
| 论域 | 真实 OS 隔离准入与实际强制（/proc 独立事实、helper 实测）、不可信不可绕过、热路径逐操作成本独立观测（分配/锁/时钟/系统调用/延迟）、N/10N 元域增量、slow/strict-hot、可观测性零分配/可关闭/有界、静态可达与预算未声明（U9）诚实边界、真实多进程分离切片 |
| 状态 | **最新 M10.3 复验 signoff 通过（final6 冻结）**：`audit/verification/v111/M8/runs/20261220-m8v-final6-signoff-01/`；113/113 pass；V-M8-01 按 lead 批准口径关闭（mutex 0/op、alloc 0、syscall 增量 0、clock_gettime 1/admission vDSO；静态 gate 根 forbidden=[]）；MPS-17 仍不通过（U9 预算未声明），MPS-12/48 不关闭；见 report.md §9。历史 final4 run `20261219-m8v-vm1-signoff-02`（110/3 fail）保留 |
| 写区 | `audit/verification/v111/M8/**`、`tests/v111/independent/m8/**`（不含 m8-perf 自用 `tests/v111/independent/m8/perf/**`） |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划 | acceptance-plan.md |
| oracles | oracle/O1-isolation-os-enforcement.md、O2-hotpath-measurement.md、O3-admission-bypass-and-slices.md |
| 证据模板 / 依赖登记 | evidence-template.md、dependency-registry.md |
| C 探针 / helper / 拦截器 | tests/v111/independent/m8/probes/（m8v_p01..p05、m8v_child.c、m8v_introspect.c、m8v_fixture、m8v_model） |
| Python 探针 / 运行器 | scripts/run_all.py、static_surface_probe.py、runner_selftest.py、build_probe.sh、syntax_check.sh |
| 配置 | config/probes.conf |
| runs（规划/真实验收） | runs/<run-id>/（append-only） |

## 运行

```sh
bash tests/v111/independent/m8/scripts/syntax_check.sh
python3 tests/v111/independent/m8/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m8v-plan
# 仅在两 lane 停写 + lead 冻结后：
python3 tests/v111/independent/m8/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m8v --freeze-sha audit/verification/v111/M8/freeze-sha-vm1.txt
```

## 口径

- 不关闭任何 MPS 整项/G 门；U9 预算未声明 → MPS-17 只报观测值，不判通过；MPS-12/48 不关闭（M6c P06/U-REBUILD-FULL 未实现）。
- 旧 309/实现自测/m8-perf 自报不计入独立 check；探针断言来自 D13/T5/冻结头与本目录 oracle。
- P03/P04 使用 m8-perf 内部诊断头 `internal/diag/perf_internal.h`（明确标注：内部诊断面、非公共 ABI）仅用于计数器/可观测性属性；延迟/分配/锁/时钟/系统调用以独立拦截器与 strace 为准。
