# M4 独立验证（M4.V / task-45）

| 项 | 内容 |
|---|---|
| 验证代理 | m4-verifier（独立于 m4-contract / m4-auth / m4-modes 实现 lane） |
| 论域 | D13 v1.11 M4 切片：授权/多来源/跨对象/关键绑定/非受限模式/生命周期授权连续性；MPS-33/34/39/40/46/51/54 的 M4 切片 |
| 状态 | **M4.V 独立验收在声明范围内通过（lead 第二版冻结树 signoff run `…-dirty-897efd74-real-abi-01`：13/13 探针、460/460 case、EU1–EU9 全通过；含 L0-M4-09）；待 lead 签收；不关闭 MPS 整项/G 门** |
| 写区 | `audit/verification/v111/M4/**`、`tests/v111/independent/m4/**`；未改实现/公共头/Makefile/scripts/harness/旧树/external/D13；未提交 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划（EU/探针/MPS 切片/未覆盖/门） | `acceptance-plan.md` |
| 独立 oracle O1–O10 | `oracle/` |
| 证据模板 | `evidence-template.md` |
| 探针/夹具/运行器 | `tests/v111/independent/m4/` |
| 规划自检 run（非验收） | `runs/<run-id>-planning-XX/` |
| 真实 ABI signoff run（待停写+冻结快照） | `runs/<run-id>-real-abi-XX/`（尚未产生） |
| 最终报告 | `report.md`（待真实 ABI 后完成） |

## 当前结论（signoff 后）

1. **正式 signoff run（冻结树）**：`runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-06/`（`env.md`/`result.json`/`summary.md`/`raw/` 15 文件）；**13/13 探针 pass、460/460 case、EU1–EU9 全通过、无 fail/error/blocked/timeout/signal**；`legacy_309_counted=false`、`build_skipped=false`；tree_hash `fe7403436d15efb7`、lib SHA `973bc310…dc50`、kplug_kernel_auth SHA `0e16bd99…6a05`（与 lead 冻结快照逐项一致）；全新 BUILD `/var/tmp/lv-mps-m4v-signoff3`，构建 rc=0（27.36s）。run-05 为同树同产物 SHA 的 pre-freeze 强证据（保留）。
3. **pre-signoff 诊断（非验收，保留作历史）**：`…-real-abi-03` 12/13（P08 编译时源码在编辑 blocked）；`…-real-abi-02`（skip-build）10/13；`…-real-abi-01/04` blocked（构建锁超时/03:11 构建期内部头重复枚举）。L0-M4-09 反例在 03:06 构建上 4 fail，修复后 run-05 通过。
4. **范围**：M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据；**不关闭任何 MPS 整项或 G3/G4/G5 门**；不宣称生产可用/全量完成。
5. **planning 自检 run（非验收）**：`runs/20261219-e1f1a39dc7b5-planning-01/`，M4-P12 12/12、M4-P13 8/8；EU1–EU8 均“未执行”。
6. **未覆盖（M4 范围外/待对接）**：M6b 持久化/崩溃/断电/存储降级；M6a 效果结算/outbox/响应期限执行；M3 完整生命周期/交接/retire guard/user plugin loader；M7 桥/语言放置；M8 跨进程/隔离/信任锚/性能/插桩；MPS-34 五维所有权与双确认（M3/M5/M6b）；旧 309 与旧 expected 不计入。详见 `acceptance-plan.md` §6 与 `report.md`。
7. **真实 ABI signoff 前提**：m4-auth/m4-modes 实现停写；lead 冻结快照（tree/lib/kplug SHA）；以新 run-id 复跑；`result.json` 为判定权威。

## 复跑

```sh
# 仅规划/静态自检（非验收；在真实 ABI 之前运行）
python3 tests/v111/independent/m4/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m4v-plan
# 真实 ABI（待 M4 实现停写、lead 冻结快照后）
make -j8 BUILD=/var/tmp/lv-mps-m4v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m4v
```

## 对接状态

- 2026-12-19：lead 第二版冻结后 signoff run `…-dirty-897efd74-real-abi-01` 通过（13/13、460/460、EU1–EU9；tree 897efd74；12 项产物 SHA 与 lead 冻结清单逐项一致）；L0-M4-09 反例 P08 E2 16 case 通过；D-1/D-2/D-3 全部闭环；此前 run-05/run-06（fe740343、旧库 SHA）保留作历史。
- 2026-12-19：已读 AGENTS.md、P-013、M4 冻结评审与 5 头、T5 MPS-33/34/39/40/46/51/54、M2 独立验证报告/工具、架构 §8/§10（M3 独立验证目录尚未落盘，已与 m3-verifier 对齐约定）。
- 已与 m4-auth/m4-modes 对齐公开观察面：kplug.kernel_auth 经公共 loader resolve 导出 `lvmps_kernel_auth_model_ops_v1`/`lvmps_mode_ops_v1`；用户 provider 通过公开 `bind_provider` 传入探针本地 `lv_auth_ops`/`lv_auth_m4_ops` 夹具；gate AUTH hook 在 M4 完整 B 路径要求 `versions.auth_version == B.auth_version`、缺 AuthBinding 返回 `E_UNJUDGED/AUTH_MISSING`；strict-hot 通过 gate 标志在服务创建时生效。
- 待实现停写/冻结快照后运行 real-abi signoff，并据实记录失败/缺陷与未覆盖项。