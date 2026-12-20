# M0 机制内核独立验证（M0.V / task-10 + task-15 + task-16）

> **M10.4 状态（2026-12-20，final6）**：旧探针已按 final4/final6 树事实修正（新自包含副本 `tests/v111/independent/m0/**`）；final6 正式重签**尚未通过**：attempt01 因并发持锁 P06 blocked（EC4 阻断），attempt02 因 final6 树 flaky 并发测试 P06 37/39（`v111-adversarial`/`v111-test` rc=2；25/25 freeze 与其余探针全 pass），按 lead 裁定暂停并保留证据。详见 `M10.4-drift-and-pre-signoff.md` 与 `m10-4-flaky-evidence/README.md`。以下 2026-12-18 内容及 runs 保留为 REV0 历史记录。

| 项 | 内容 |
|---|---|
| 任务 | task-10（探针/计划）、task-15（真实 ABI 接入：real_adapter + P01–P05）、task-16（Stage-0 boot A0：P16） |
| 作者 | m0-verifier（独立验证子代理） |
| 日期 | 2026-12-18 |
| 写区 | 仅 `audit/verification/v111/M0/**` 与 `tests/v111/independent/**` |
| 依据 | D13 v1.11（§14、§16–19、附录 B/C）、P-013、`v111-implementation-plan.md`、`v111-architecture-plan.md` §3.4/§18/§19、`v111-verification-plan.md`（G0/G1）、`v111-code-audit.md` F1–F9、`v111-env-baseline.md` |
| 最终报告 | `report.md` |

## 当前结论（2026-12-18，证据见 `runs/`）

- **M0 验收单元 EC1–EC7：全部通过**（最终真实 run `20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03`）。**Stage-0 boot A0 已独立验证**（P16 12/12）：可信 commit、dev 无签名/release 签名引用规则、A0 可装载检查、初始材料装载/失败清理、commit 后拒绝 abort、A1–A3 不声称。**在已验证范围内未发现实现缺陷**（探针自纠见 `report.md` §4）。
- **真实 ABI 直接探针**：P12 固定点 18/18、P13 故障日志 8/8、P14 调用门 12/12、P15 loader 10/10、**P16 Stage-0 A0 12/12**；P11 契约 helper 9/9；P10 公共面 6/6。
- **`port/real_adapter.c` 交叉验证**：P01 9/9、P02 10/10、P03 12/12、P04 7/7；P05 抽象端口为模型语义，**blocked**（真实 loader 由 P15 覆盖；替换属 M3/M6c）。
- **构建/锁/树/旧 309/运行器**：P06 **33/33**（13 个公共入口含 v111-unit/negative/adversarial/test 全部 `complete=yes` 复跑成功；owner/PID、SIGKILL、LOCK_SECS、自定义 BUILD clean、bash test-lock、cwd、锁持久）、P07 8/8、P08 5/5、P09 5/5。
- **模型自检**（`runs/20261218-e1f1a39dc7b5-dirty-467bc26d-model-selftest-01`）：P01–P05 33/33（5 正常 + 28 变异全部被检出），仅探针有效性，非验收。
- **旧 309（27 unit + 234 negative + 48 adversarial）不计入 v1.11/M0 证据**；旧 `tests/negative/expected.json` 不作 oracle。
- **M0 通过不自动等于 MPS 整项通过或生产可用**；仍需 lead 复跑与 M0 出口评审/用户审批。

## M0 出口状态矩阵

| 单元 | 状态 | 主证据 | 说明 |
|---|---|---|---|
| EC1 固定点（arena/句柄代际 ABA/模式/容量） | **通过** | P12 18/18；P01/P02 9/9、10/10；P11 9/9 | 调用方内存/容量/对齐/零长/mark-rewind/强失败；句柄 issue/require/derive/级联/篡改/跨表/容量/ABA |
| EC2 调用门（拒绝零回调/检查+占用同一提交/无锁回调） | **通过** | P14 12/12；P03 12/12 | 真实 invoke：deny/undecidable 零回调零预留；quota 并发恰一赢家；hook 内 set_versions→提交点 E_CONSTRAINT_CHANGED；无锁回调；finish 幂等/冲突；UNKNOWN；故障满 unrecorded；过期 deadline |
| EC3 故障事实（不可删/满时失败关闭） | **通过** | P13 8/8；P10 C4；P14 G2/G10 | 内存日志 append-only、无删除 API/符号、reserved 槽、evidence 256B、满 E_ARENA_FULL/FAULT_LOG_FULL、门拒绝写 BLOCKED、故障满仍拒绝+FAULT_UNRECORDED |
| EC4 构建锁与树隔离 | **通过** | P06 33/33、P07 8/8、P08 5/5 | 13 公共入口（含 4 个新 v111 测试目标 complete=yes 复跑成功）持锁；owner/PID；无 release；SIGKILL；LOCK_SECS；自定义 BUILD clean；自动发现仅 src/v111；无旧符号；旧树不变 |
| EC5 合成内核插件装载/Stage-0 A0 | **通过** | P15 10/10、P16 12/12、P10 6/6 | loader：ok/alt、FAILED 清理+fini、bad ABI/缺入口/重复 id、unload、USER/expected-id、容量；Stage-0：可信 commit、dev/release 引用规则、A0 检查（artifact/digest/格式/ABI/codec/schema）、失败清理、pre-commit abort、post-commit abort 拒绝、A0-only（A1–A3 清零） |
| EC6 旧 309 不计 | **通过** | P08 5/5、P09 5/5 | 不读取旧 expected.json/旧 runner；v111 入口只用 run-v111-tests.py；旧 309 显式排除；计数仅 M0-P* |
| EC7 诊断/证据自检 | **通过** | P09 5/5、run 元数据 | 零判据/超时/信号/启动失败分类；负例五条件；计数公式；run 只增不改 |

## 证据 runs（只增不改）

| run-id | backend | 结果摘要 |
|---|---|---|
| `runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03` | real-abi | **task-16 最终**：P01–P04、P06–P16 pass；P05 blocked；P06 33/33；P16 12/12；EC1–EC7 全部通过 |
| `runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-01` | real-abi | task-15 历史证据：P06 29/29、P12–P15 pass、EC1–EC7 全部通过（未含 P16） |
| `runs/20261218-e1f1a39dc7b5-dirty-467bc26d-model-selftest-01` | model-selftest | P01–P05 33/33 模型自检+变异；P09 5/5（非验收） |

开发期不完整/失败 run（P06 超时、P08 旧判定）已清理，不作为证据；每个正式 run 含 `env.md`、`result.json`、`summary.md`、`raw/*.log`，run-id 已存在时拒绝覆盖。

## 复跑

```sh
# 真实 ABI（约 6–8 分钟；P06 含 13 入口与 4 个 v111 测试套件完成复跑；P05 交叉验证 blocked；退出码 2）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m0v'
# 模型自检（约 15s；非验收）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend model-selftest --build-root /var/tmp/lv-mps-m0v'
```

注：`run_all.py` 返回 0=全通过、1=失败、2=有阻断；因 P05 抽象端口交叉验证为 blocked，real run 返回 2（`wsl.exe` 包装可能显示 1）；判定以 `result.json` 的 `exit_criteria` 与 `summary.md` 为准。P06 在并发代理构建下已做等锁/超时鲁棒化，run_all 给 P06 的预算为 600s。

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划（§10 骨架对齐、§11 task-15、§12 task-16） | `acceptance-plan.md` |
| 独立 oracle O1–O8 | `oracle/` |
| 验证报告 | `report.md` |
| 证据模板 | `evidence-template.md` |
| 真实端口适配器 | `tests/v111/independent/port/real_adapter.c` |
| 直接真实 ABI 探针 | `tests/v111/independent/probes/real_{fp,fault,gate,loader,boot}_probe.c`（P12–P16） |
| 抽象端口探针（模型自检 + 真实交叉验证） | `tests/v111/independent/probes/{arena,handle,gate,fault,loader,contract}_probe.c` |
| 端口/模型/契约后端 | `tests/v111/independent/port/{lvmps_probe_port.h,probe_model.c,contract_backend.c,real_adapter.c}` |
| 外部/构建探针与运行器 | `tests/v111/independent/scripts/`、`config/entrypoints.conf`（13 项，4 个 v111 测试目标 complete=yes） |
| 证据 runs | `audit/verification/v111/M0/runs/` |

## 未覆盖与风险

1. **Stage-0 A1–A3/旧代保留/回滚/前滚**属 M6c，未覆盖；P16 只验证 M0 A0 启动尝试（不校验签名；签名/信任锚属部署策略）；未验证真实多进程 Stage-0 监督/重启。
2. **P05 抽象端口 blocked**：真实 loader 证据为 P15；替换/依赖激活/旧代保留属 M3/M6c。
3. **范围**：MPS-16/17/29/30/35/44/50/51/52 仅 M0 级预验，不构成整项通过；M0 之外（协议/槽位/交接/效果/outbox/存储恢复/桥/多进程/隔离/性能/发布/自举 A0–A3）未验证。
4. **故障持久化**：M0 为内存日志；断电/重开耐久、故障限流、外部上报属 M6a。
5. **适配器 gate 边界**：抽象 P03 的 commit 直接调用目标回调；真实 invoke/hook/版本/无锁/finish 由 P14 直接验证。
6. **环境/并发**：WSL2 Ubuntu 22.04 / GCC 11.4 / CPython 3.10；无 ASan/TSan/长压；并发代理构建下 P06 已鲁棒化（等锁空闲、B6 180s、run_all P06 预算 600s）；本次 33/33。
7. **契约变更**：L0-01（`lvmps_git_read_file` 指针化）不涉及本套探针（无 git 探针）；后续增补按新签名。
8. **根目录空文件 9**：多次出现（非本代理产生；本代理只写 /var/tmp、测试区、audit/verification）；已清理并建议其他 lane 统一 TMPDIR=/var/tmp；m0-contract 已确认其脚本无裸 `>9`。
9. **人工/评审**：M0 出口评审与提交由 lead/用户决定；本报告不替代 lead 复跑与用户审批。
