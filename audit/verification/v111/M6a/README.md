# M6a 独立验证（task-63 / m6a-verifier）

本目录只放 M6a 独立验证的计划、oracle、证据与报告；探针在
`tests/v111/independent/m6a/**`。只写这两个写区；不改实现/公共头/Makefile/旧树/external/D13；不提交。

## 范围（M6a 切片，不关闭任何 MPS 整项）

- 效果域、贡献/逐操作处置记录、稳定 ID、共享写与排他恢复权、独立性证据、影子九步（真实写=0/失败零状态）、逆与补偿、resolve/transfer/close/export_pending；
- 处置宿主：绑定解析/顺序/显式默认/缺失/损坏/过期/撤销/存储不可用、provider 校验、retire guard、锁外回调、有界重试、响应期限、fallback+关联事实+审计、不得放行或删事实；
- outbox：九态、NOT_SENT/WITHDRAWN、at-least-once、未知不完成、不盲重试、持久意图、SENT 先行、单发送权、被阻断不入、查询/回填/补偿、移交、适配失效失败关闭；
- 完整故障 v2：全字段、默认动作表、append-only/无删除、报告策略、持久 flush、ingest_minimal 标 MINIMAL_PROJECTION、M0 gate 最小记录 vs 全字段来源区分。
- 对应 T5：MPS-07/08/15/38/52/53/54 的 M6a 切片。

## 文件

| 路径 | 内容 |
|---|---|
| `acceptance-plan.md` | 验收单元 EU、MPS 切片、探针清单、判定语汇、运行与证据 |
| `oracle/O1..O6-*.md` | 独立 oracle（逐项依据冻结头/D13/T5；非实现预期表） |
| `dependency-registry.md` | 本验证实际引用/依赖登记 |
| `evidence-template.md` | run 目录字段与 exit criteria 模板 |
| `report.md` | 结论、run 记录、发现/裁定、覆盖与未覆盖 |
| `runs/<run-id>/` | append-only 证据：env.md、result.json、summary.md、raw/*.log |

## 独立工具（tests/v111/independent/m6a）

| 路径 | 说明 |
|---|---|
| `config/probes.conf` | M6a-P01–P07 注册表 |
| `probes/m6a_probe_common.[ch]` | JSONL 用例/摘要计数（expected/checked/passes/failures/blocked） |
| `probes/m6a_model.[ch]` | 独立 FNV-1a 64、默认动作表 oracle（由 fault.h 文字转写）、错误三元组精确匹配 |
| `probes/m6a_fixture.[ch]` | 仅公共头的真实服务夹具：arena/store(posix)/faults/effects/outbox/host、/var/tmp scratch、绑定构造 |
| `probes/m6a_p01_effect.c` | 模板/域/begin/影子九步/apply/dispose/共享写/独立性证据 |
| `probes/m6a_p02_effect_lifecycle.c` | UNKNOWN 待定、批量 resolve/冲突/ROLLED_BACK、transfer、close 保留待定、export_pending |
| `probes/m6a_p03_disposal_host.c` | 绑定状态/顺序/provider 校验/守卫/重试/期限/回退事实与审计/重入/容量压力 |
| `probes/m6a_p04_outbox.c` | 九态/被阻断不入/未知/无盲重试/查询回填补偿/单发送权/移交/适配失效 |
| `probes/m6a_p05_faults.c` | v2 全字段/默认表/阶段一致性/append-only 审计/报告与 flush 诚实/容量/最小投影 |
| `scripts/run_all.py` | real-abi / planning 运行器与证据写入（run 目录独占、不覆盖） |
| `scripts/static_surface_probe.py` | M6a-P06 静态公共面/独立性/范围诚实核对 |
| `scripts/runner_selftest.py` | M6a-P07 运行器/诊断诚信自检 |
| `scripts/compile_check.sh` | 私有 BUILD 下探针编译自检 |

## 运行（WSL Ubuntu；Windows 运行结果不作 Linux 验收）

```sh
# 静态/独立性自检（不作验收）
python3 tests/v111/independent/m6a/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6av

# 正式 real-ABI（lane 停写 + lead 冻结快照后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m6av/lib v111-build v111-cic v111-plugins
bash tests/v111/independent/m6a/scripts/compile_check.sh /var/tmp/lv-mps-m6av/lib /var/tmp/lv-mps-m6av/bin
python3 tests/v111/independent/m6a/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6av
```

runner 自己会执行 `make` 与 compile_check（real-abi）。run 目录路径：
`audit/verification/v111/M6a/runs/<date>-<commit12>[-dirty-<tree8>]-<backend>-NN/`，
已存在则递增 NN；以 `result.json.exit_criteria` 为当次判定权威。

## 当前状态

- 已实现并实跑（预冻结工作树）：real-abi run-01（lib 3b894c3c…）、run-02（m6c-host 修复后 lib 64885f22…）与 run-03（tree 7497e53d204b7619、lib 49d36753…；P03 增补 DOMAIN/CELL 绑定解析顺序后 209 条真实 ABI 断言）均全通过（run-03：242/242 = P01–P05 209 + P06 20 + P07 13），exit_criteria=true；run-id 与 SHA 见 `report.md` §2。
- 已登记/裁定：V-M6a-01（report_status 未知 id 错误映射，已修并复跑）、V-M6a-02（outbox arm claim 错误映射，已修并复跑）、V-M6a-03/L0-M6a-01（事实满 FAULT_LOG_FULL / 审计满 CAPACITY，接受）。
- **正式 real-ABI signoff（2026-12-19，VM1/lead-final3 冻结树）**：run `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01`（tree_hash `957223e4ae8e1c79`，全新 BUILD `/var/tmp/lv-mps-m6av-final3`）：242/242 checks pass（P01–P05 209 + P06 20 + P07 13），exit_criteria=true；`liblvmps_v111.a` SHA-256 `79bc5d5b…345d`、`libcic.a` `360eb27c…aa83` 与 13 kplug **15/15 项与 lead 冻结值一致**。详见 `report.md` §2/§6。
- 不关闭任何 MPS 整项或 G 门，不宣称生产可用。
