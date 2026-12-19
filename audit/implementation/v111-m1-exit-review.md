# M1 出口评审（初始材料与最小受治理闭环，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-18 |
| 范围 | M1：7 初材（meta_loader/kernel_auth/type_system/decider_cic/base_checkers/base_types/constraint）、类型注册/基础根、CIC 最小判定、内核默认授权最小、约束允许视图、C 直接用户插件/受限任务闭环、初材装配/失败清理 |
| 结论 | **M1 通过（M1 切片）；不关闭任何 MPS 整项或 G2/G3，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013（实施契约，最终统一审核）+ M1 冻结评审（`v111-m1-contract-review.md`） |
| 证据边界 | 旧 309 项不计入；M1 仅受限模式/最小默认授权/LV_EFFECT_NONE/空 facts；M2+ 能力未覆盖 |

## 1 交付物

- 契约：`include/lvmps/` 25 头（M1 冻结）；新增 `type.h`、`kernel/{type,constraint,auth,meta,initial}.h`、终稿 `plugin/*`、L0-02 `lvmps_plugin_loader_resolve`、L0-03 `lv_checker_ops.budget`。
- 实现：`src/v111/initial/**`（catalog/plan/group/seal/失败清理）、`kernel/type/**`（type_system/base_types/base_checkers，11 项目录/4 必需根）、`kernel/auth/**`+`kernel/constraint/**`（per-instance 最小默认授权/允许视图）、`kernel/protocol/meta_loader.*`（per-env 多实例/C 插件宿主）、`boot/plugin_loader.c`（resolve）、`cic/**`（lvcic-model/workspace/translate/decider）、`plugins/initial/kplug_*.c`（7 初材包装）、`examples/v111/**`。
- 构建：`Makefile`（CIC 只读构建 `libcic.a`、kplug/examples、whole-archive+`-rdynamic`、`plugins/**` 排除、`LVMPS_V111_KPLUG_DIR`）、harness 24 项、`scripts/run-v111-tests.py`。
- 测试：`v111-test` 118 项（unit 37、negative 57、adversarial 24）；独立探针 11 个/202 case。
- 报告：`audit/implementation/v111-m1-{contract,init,types,auth,loop,cic}-report.md`、`v111-m1-build-report.md`、`v111-m1-cic-build-report.md`、本文件；独立验证 `audit/verification/v111/M1/**`。

## 2 Lead 最终冻结快照复跑

- 命令：`BUILD=/var/tmp/lv-mps-lead-m1-final3`（Word 字面路径；日志 `/var/tmp/lead-m1-final3.log`）。
- 结果：`v111-plugins` RC=0（7+7）；`v111-check` RC=0（89 checks/25 headers）；`v111-test` **118/118 PASS**；`v111-harness` **24/24 PASS**；`check-ascii` 71 files；`check-doc` OK；`lock-test` ALL PASS。
- 库 SHA-256：`11f33324b605dab3a7adc3e1534f22a18a33e2b0a2ab39b7c90c66f1a4e61a77`。
- `lock-test` 时序加固：clean 阶段持锁 1.5s→2.5s（高负载下曾出现测试断言抖动，非机制缺陷）；加固后全过。
- 清理：`/v111` 早先误产物与根空文件 `9`；`/v111` 由 lead 命令中 `$B` 被展开为空所致（非 Makefile 缺陷），已改用字面路径。

## 3 独立验证（m1-verifier，signoff run）

- **Signoff run**：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/`；tree `5a999bc3694c3f6b`；lib SHA `11f33324…a77`（与 lead 最终 build 一致）。
- **11 探针全部 pass，202/202**：P01 29、P02 26、P03 17、P04 24、P05 23、P06 18、P07 22、P08 18、P09 9、P10 9、P11 7；`result.json` 核验 `fails=0, blocked=0, timed_out=0, signal=[], start_error=[], nonzero_exit=[]`；`legacy_309_counted=false`。
- **EU1–EU8 全部通过**；MPS-05/06/23/29/35/41/44/50/51/52 仅 M1 切片通过，不关闭整项或 G2/G3。
- 交叉对照：同 lib SHA 的较早 runs（`a4cd4a17`、`d7e8cd55`）202/202；规划自检非验收。
- 探针仅用公共头 + 真实库 + 真实 7 个 kplug + 自编 C 用户插件夹具；独立 lvcic-model 编码器与 m1-cic `minimal_legal` 107B 逐字节一致。

## 4 发现并闭环的缺陷

| 类别 | 问题 | 处理 |
|---|---|---|
| 实现 | 初材服务进程单例（meta_loader `g_meta_active`；auth/constraint 全局态）导致同进程多 boot/fixture 失败 | loop per-env 多实例；auth/constraint per-instance state + per-instance hook token；P01 多 fixture/复制目录 29/29 |
| 实现 | 用户类型 `resolve_root` depth=0（应 ≥1） | 修复 depth=1/root_type=0x1001/root_checker=base.checker.memory；P02 26/26 |
| 契约 | `lv_checker_ops` 缺 budget 字段导致 USER checker 只能硬编码默认 | L0-03：增加 `lv_checker_budget budget`，显式非零，无默认；base 1024/4096/8；零/缺预算失败关闭 |
| 契约/构建 | CIC 构建/链接与初材 `.so` 状态分叉风险 | CIC 只读独立 `libcic.a`；初材 `.so` 不链宿主库；宿主 whole-archive+`-rdynamic` 单一状态；`kplug` 目录与源码布局裁定 |
| 探针/夹具 | P04 `fbefore` 覆盖、P06 `reserved_units`、P01 复制过滤、P03 缓冲/绑定/diag、P07/P08 版本元组/stale load_id、夹具 fini 重试 double free 等 | 独立验证侧修正并记录 `M1/report.md` §5；实现侧无对应缺陷 |

## 5 已知限制与残留（M1）

- P03 未知 `type_version` 实际返回 `E_NOT_READY/VERSION_MISMATCH`（具名失败关闭、零效果）；按契约接受并记录；统一为 `E_CONSTRAINT_CHANGED` 属微调项。
- M1 仅受限模式；内核默认授权仅最小显式绑定；`LV_EFFECT_NONE`；facts 为空；允许视图键 `(effect_kind,target_type)`；容量 256/4096/256；无持久化；FNV-1a 64 非密码学；hook token 保留；ops destroy 后失效。
- `decider_cic` 每 `.so` 映射单例（M1 限制，复制目录规避）；`resolve` 无 diag（group 补 `MISSING_COVERAGE`）；committed group 无公共卸载入口；基础类型中扩展项目录声明性（资源执行 M2/M4/M6/M8）。
- 未覆盖：M2 类型快照/持久版本/完整 CIC；M3 协议/装配/交接；M4 用户授权/多来源/非受限；M5 依赖/撤销；M6a 效果/outbox/持久故障；M6b 存储/恢复/git 写入/映像；M6c A1–A3/元进程重建；M7 Python 桥；M8 跨进程/隔离/性能；U1–U10 外部证据。

## 6 结论与下一步

- **M1 出口通过（M1 切片）**；实现、构建、测试与独立验证一致；实现源码在独立 signoff run 后未再变化（lib SHA 一致）。
- 下一步进入 **M2**：完整 CIC（IND/CONSTRUCT/CASE/FIX、判定池/缓存）、类型快照/版本/恢复、检查链/编译视图、基础类型目录/ownership 描述、用户类型/检查；随后并行 M3/M4/M6b/M7 等并推进 M5/M6/M8/M9。
- 本文件与全部 M1 证据未提交；最终统一审核/重构与批准后提交。
