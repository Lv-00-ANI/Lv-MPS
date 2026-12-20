# M10 WP-09 独立验证计划（task-91；MPS-14/42 第二合法 registry 与快照首差异）

- 日期：2026-12-20（Asia/Shanghai）；验证方：m10-type-verifier（独立于 m10-type 实现方）。
- 写区：`tests/v111/independent/m10/wp09/**`、`audit/verification/v111/M10/wp09/**`；**不改**实现、公共头、Makefile、旧测试树、`external/`、D13、其他 WP；不提交。
- 依据：`AGENTS.md`；D13 v1.11 §5.4/§7/§12/§17/附录 C MPS-14/42；P-013 D2/C3；`v111-m10-contract-report.md` §2.3；`v111-m10-contract-review.md` D-6；`v111-m10-gap-plan.md` WP-09；冻结 `include/lvmps/kernel/type.h`（API 3、`_M2=2`）；`include/lvmps/type.h`（LVMPS-TS 容器布局）；M2/M6b 独立验证基础设施（`tests/v111/independent/m2/**`、`m6b/**`）。
- 不复用实现方测试、实现侧预期表、旧 `tests/negative/expected.json` 或旧 309 结论；实现源码仅作为缺陷定位对象，不作为 oracle。

## 1 预检（precheck）与正式 signoff 的边界

1. 当前工作树为并发的未提交修改（其他 lane 仍在写），先在真实 WSL Ubuntu + 新鲜私有 BUILD 上做预检：只用于发现实现缺陷/探针缺陷、验证探针自身计数与零变更判定；预检 run 明确标记 `precheck/pre-freeze (not signoff)`。
2. 任何失败先定位：探针缺陷修正并新 run-id 重跑；实现缺陷写入 `PREFLIGHT-REPORT.md` 并立即报 lead（不改实现）。
3. 正式 signoff 必须等 lead 发布**新冻结 15 项 SHA**：以 `--mode signoff --freeze-file <manifest>` 运行；runner 逐项比对 manifest 中每个相对路径的 SHA-256，任何不匹配即拒绝且不生成 signoff run。
4. signoff run 使用全新 BUILD 目录与新 run-id，复制一次为最终 `runs/<id>/`；`evidence_class=signoff`，全部 expected=checked、零失败/阻塞/超时。signoff 后才在报告写结论并 complete task-91。

## 2 独立探针（tests/v111/independent/m10/wp09）

| 探针 | 覆盖 | 独立工具 |
|---|---|---|
| M10-WP09-DERIVED | 派生注册治理：显式/继承 checker、父/根不可变、幂等、冲突、参数校验、CIC 经真实固定点重判（含缺 decider/UNDECIDABLE/PROBLEM 失败关闭）、checker 根闭包/构成对应、新版本旧记录/旧 pin/旧 view 不变、容量满 E_POOL_FULL/CAPACITY 零变更 | m2_fixture/helpers/model + wp09_util |
| M10-WP09-SNAPSHOT | 真实第二合法 registry 状态（register_derived_type 构造 B；第三真实 env 同 generation 不同用户类型）；compare_snapshot equal/首差异（header generation=24、payload 用户类型记录、多差异最早偏移、结构校验 malformed/version/hash、坏参数、截断、4 MiB 容量边界）；纯 helper 独立 oracle 差分（200 对 + 8 KiB 向量）；导入回放 equal=1 | m2_fixture/helpers/model + wp09_util |
| M10-WP09-COMPAT | API 常量 3 与 `_M2=2`；`lv_type_system_ops` 旧 14 指针偏移冻结、新 2 指针尾部追加、尺寸；旧 M1/M2 操作（register/export/import/pin/current/view/invalidate/revalidate/stats）在 M10 ops 使用前后仍成立 | m2_fixture/helpers/model |
| M10-WP09-LOOKUP | `lvmps_type_service_lookup(cells,gate)` 失败关闭：精确活动实例、只读、NULL 参数、跨实例错配、未启动/无实例、fini 后不返回陈旧指针、存活对等实例仍可解析（**内部 seam 探针，非公共 ABI**） | m2_fixture + `internal/type/type_service_lookup.h` |
| M10-WP09-RECOVERY | 与 M6b recovery 对齐：真实 M6b store 存 anchor A、真实 recovery 服务在 registry 已为 B 时运行 → `LV_RECOVERY_ISOLATED`、`LV_RECOVERY_DIFF_SNAPSHOT`、`first_diff_offset == compare_snapshot == pure helper == 独立字节扫描`；B/B 对照无 snapshot 差异 | m6b_fixture/helpers/model + m2_probe_common |
| M10-WP09-STATIC | 静态独立性：公共探针不含实现内部头/实现测试/预期表；仅 LOOKUP 显式包含内部 seam 头；runner 不编译/读取实现测试 | `scripts/static_surface.py` |

## 3 证据与判据

- 每个 case 输出 JSONL（`m2_probe_common` 格式）；`expected=checked`、`count_formula_ok=true`、`verdict=pass` 才计通过；编译失败/超时/信号/启动失败绝不计为成功拒绝。
- 结果落盘 `audit/verification/v111/M10/wp09/runs/<run-id>/{result.json,summary.md,env.md,raw/**,probes/<ID>/{compile.log,run.log}}`；run 目录只新建不覆盖。
- 证据包含：git HEAD/dirty 状态、15 个实现/工具文件 SHA-256、构建日志、lib/libcic/kplug `.so` SHA-256、各探针二进制 SHA-256 与源码。

## 4 完成定义（DoD）

- 预检：所有探针可编译、可运行、零探针缺陷；实现缺陷已报 lead 并登记（如无则说明）；`PREFLIGHT-REPORT.md` 落盘。
- signoff：lead 新冻结 15 项 SHA manifest 校验通过；全新 BUILD、新 run-id、全部探针 pass、无 blocked/timeout；`SIGNOFF-REPORT.md` 落盘并 complete task-91。

## 5 未覆盖/边界（预先声明）

- 不关闭 MPS-14/42 整项；U3（断电/介质耐久）外部、不执行；U5（CIC 外部批准版本）不在本 WP 证明范围（使用当前 boot 安装的真实 decider）。
- compare_snapshot 只校验容器头/哈希，不解析 payload 语义；构造的 header-valid anchor 用于偏移/结构负例，合法第二状态证据来自真实派生注册 + 导入回放。
- lookup 的“同 (cells,gate) 多活动实例”歧义分支无法经公共 boot 构造（不伪造内部状态），列为未覆盖；LOOKUP 为内部 seam 证据。
- 持久 git 快照仓/分段/锚点/完整崩溃恢复编排属 M6b/WP-17；本 WP 仅验证 compare_snapshot 与真实 recovery 首差异语义对齐。
