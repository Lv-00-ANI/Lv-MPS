# M5 独立验证（task-64 / m5-verifier）

本目录只放 M5 独立验证的计划、oracle、证据与报告；探针在
`tests/v111/independent/m5/**`。只写这两个写区；不改实现/公共头/Makefile/旧树/external/D13；不提交。

## 范围（M5 切片，不关闭任何 MPS 整项）

- 依赖边 D/解析绑定 R/视图 V、两索引、变化键增量刷新/传播去重、committed 冻结/retiring/epoch/无混合轮、无裸名与域隔离、稳定代理/身份敏感/提供者代、等待环；
- plugin/dependencies.h 用户声明/暴露/补偿适配器与宿主边界（fail closed、有界重试、未知不完成）；
- 撤销单位/唯一执行权/冻结排空/独立性证据策略（默认 DENY/ISOLATE）/共享写 REFUSE 或隔离/跨域仅补偿/依赖排序暂停/四栏报告/未知不完成/export+resume；
- 对应 T5：MPS-03/09/10/36/37/38 的 M5 切片。

## 文件

| 路径 | 内容 |
|---|---|
| `acceptance-plan.md` | EU、MPS 切片、探针清单、判定语汇、运行与证据 |
| `oracle/O1..O6-*.md` | 独立 oracle（由冻结头/D13/T5/架构 §9 转写；非实现预期表） |
| `dependency-registry.md` | 本验证实际引用/依赖登记 |
| `evidence-template.md` | run 目录字段与 exit criteria 模板 |
| `report.md` | 结论、run 记录、发现/裁定、覆盖与未覆盖 |
| `runs/<run-id>/` | append-only 证据：env.md、result.json、summary.md、raw/*.log |

## 独立工具（tests/v111/independent/m5）

| 路径 | 说明 |
|---|---|
| `config/probes.conf` | M5-P01..P09 注册表 |
| `probes/m5_probe_common.[ch]` | JSONL 用例/摘要计数 |
| `probes/m5_model.[ch]` | 独立 FNV-1a 64、错误三元组匹配、证据构造 oracle 辅助 |
| `probes/m5_deps_fixture.[ch]` | 真实 kplug.deps 装载（dlopen kplug_deps.so → 描述符 init → ops）与 deps 场景辅助 |
| `probes/m5_effect_double.[ch]` | 探针侧 effect 边界测试替身（按 effect.h 公共语义；验证 M5 编排，不替代 M6a） |
| `probes/m5_p01_deps_core.c` | 目录/域隔离/解析状态/发布/错误映射 |
| `probes/m5_p02_views_refresh.c` | 视图/epoch/committed 冻结/retiring/actual_refs/刷新闭包/代理/环 |
| `probes/m5_p03_deps_host.c` | 扩展宿主边界（非公共宿主符号黑盒集成面 + 公共 plugin/dependencies ABI） |
| `probes/m5_p04_revocation_core.c` | 撤销配置/begin/唯一执行权/冻结排空/独立性/共享写 |
| `probes/m5_p05_revocation_flow.c` | 依赖排序暂停/环/跨域补偿/四栏/未知/export-resume |
| `probes/m5_p08_nocomp.c` | 未配置 compensate 钩子：compensation_unavailable 失败关闭 |
| `probes/m5_p09_noisolate.c` | 未配置 isolate 钩子：isolate_unavailable 失败关闭 |
| `scripts/run_all.py` | real-abi/planning 运行器与证据写入 |
| `scripts/static_surface_probe.py` | M5-P06 静态公共面/独立性/范围诚实 |
| `scripts/runner_selftest.py` | M5-P07 运行器自检 |
| `scripts/compile_check.sh` | 私有 BUILD 下探针编译 |

## 运行（WSL Ubuntu）

```sh
python3 tests/v111/independent/m5/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m5v
python3 tests/v111/independent/m5/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m5v
```

## 当前状态

- **正式 signoff 完成（重出：runner 元数据修正后；VM1 冻结制品 SHA 不变）**：fresh BUILD `/var/tmp/lv-mps-m5v-signoff-03`，run-id `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`；P01–P09 `311/311`，exit_criteria.pass=true；15 个冻结制品 SHA-256 与 lead 清单逐项一致（liblvmps_v111.a `79bc5d5b…`）；`result.json` 的 `mps_slice` 为 MPS-03/09/10/36/37/38 六项、`eu_map` 为 M5 EU1–EU7。原 real-abi-03 的 EU/MPS 元数据错位已作废为记录（探针计数有效），修正/重出见 `report.md` §2.5。
- pre-freeze 记录（301/301、311/311、planning）保留为历史；不作为正式 signoff。
- 不关闭任何 MPS 整项或 G 门，不宣称生产可用。
