# M6b 独立验证（M6b.V / task-50）

| 项 | 内容 |
|---|---|
| 验证代理 | m6b-verifier（独立于 m6b-contract / m6b-store / m6b-recovery 实现 lane） |
| 论域 | D13 v1.11 M6b 切片：三平面与 AT0–AT4/显式降级/写结果不冒充完成；不可变对象/分段日志撕裂尾与中段损坏/缓存/归档/原子发布与同步；真实 git 提交/CAS/tag/回滚/段归档/Continues-From/段链；ProgramImage/LVMPS-RM/制品/可复现/签名引用不验签/发布；恢复（先决条件/历史/快照导入重导出首差异/AUTH/DISPOSAL/MODE/TYPE_BINDING/实例 ALIVE/LOST/UNVERIFIABLE/正常迁移 vs 崩溃重建/2x2/待定/回填/对账/责任移交/未结清不 COMPLETE/tombstone fail-closed）。MPS-12/14/15/18/32/54 的 M6b 切片。 |
| 状态 | **正式 real-abi signoff 通过（M6b 切片）**：run 20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01；P01–P10 全 pass、442/442、EU1–EU9 全通过、exit 0；lib/libcic/kplug SHA 与 lead 冻结值逐项一致（tree_hash 897efd7422287c78）。不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成。 |
| 写区 | `audit/verification/v111/M6b/**`、`tests/v111/independent/m6b/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划（EU/探针/MPS 切片/未覆盖/门） | acceptance-plan.md |
| 独立 oracle O1–O9 | oracle/ |
| 证据模板 | evidence-template.md |
| 外部依赖登记（MPS-18 切片） | dependency-registry.md |
| 探针/夹具/独立模型/独立输入构造/运行器 | tests/v111/independent/m6b/ |
| 规划/静态自检 run（非验收） | runs/<run-id>-planning-XX/ |
| 真实 ABI signoff run | runs/<run-id>-real-abi-XX/（待冻结后） |
| 最终报告 | report.md（signoff 后回填） |

## 结论口径

1. **M6b 切片**：仅覆盖 MPS-12/14/15/18/32/54 的 M6b 部分；**不关闭任何 MPS 整项或 G 门**；不宣称生产可用/全量完成。
2. **未覆盖（显式，详见 acceptance-plan §5 与 report）**：真实多进程/控制进程重建与存活实例上下文（M6c/M8）；真实 outbox/外发收据/五故障切面（M6a）；真实 GitHub Releases/签名/信任锚（U2/U4）；断电/介质耐久（U3）；并发压力/TSan/性能（M8）；用户类型 CIC 注册与“退休用户类型不复活”正例（依赖内部 CIC 前端，未在独立探针构造）；内部 codec（D-2/D-3/D-4）仅作 documented 输入构造，不作 oracle。
3. **判定权威**：每次 run 的 `result.json.exit_criteria`；blocked/超时/信号/编译失败永不计通过；planning 不是验收。
4. **独立性**：探针只 include 公共头与探针本地头；不 include `src/v111/internal/**`、实现测试或旧 `src/runtime/`；不读实现预期表/旧 expected.json/旧 309；FNV-1a 64、SHA-256、LVMPS-RM/LVMPS-BR/绑定规范字节/LVMPS-TS 头与首差异由 `m6b_model.c` 独立实现；D-3/D-4 输入记录仅经文档化构造 helper 生成并由探针独立核对公开 magic/digest/锚点/行为。
5. **独立工具在 /var/tmp**：私有 BUILD、探针二进制、临时 git 仓库/store root/制品区/归档均在 `/var/tmp`；不向仓库写入构建产物。

## 当前证据

- **规划/静态自检 run**：见 `runs/` 下 planning run（P09/P10；EU 其余未执行，非验收）。
- **正式 real-abi signoff**：runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/（env.md/result.json/summary.md/raw 14 文件）；P01 59、P02 58、P03 51、P04 97、P05 39、P06 45、P07 44、P08 27、P09 13、P10 9 = **442/442**；EU1–EU9 全通过；MPS-12/14/15/18/32/54 切片通过；无 fail/error/blocked/timeout/signal；legacy_309_counted=false。目标：commit e1f1a39d dirty、tree_hash 897efd7422287c78、liblvmps 88cdd725…66b9b、libcic 360eb27c…6aa83、kplug 7 项 SHA 与 lead 冻结值一致（见 env.md）。
- 预冻结证据：planning run 20261219-e1f1a39dc7b5-dirty-f49bc1b5-planning-01（P09/P10）；dry run 20261219-e1f1a39dc7b5-dirty-f49bc1b5-real-abi-01（非最终 signoff，保留）。
- 缺陷闭环：V-M6b-01/02（artifact manifest decode 非 NUL 切片 / serialize content_digest 顺序）、V-M6b-03/04（recovery LOST dev signature_ref / report.ledger_writer_id）由实现 lane 修复并经 P05/P06 复跑确认。
- 未覆盖：快照重导出首差异正例与用户类型 retirement 不复活正例（公共 ABI 无法构造第二合法 registry 状态）；U2/U3/U4 外部；真实多进程/outbox/性能/隔离（M6c/M6a/M8）。详见 report.md §5。

## 复跑

```sh
# 真实 ABI（仅 lane 停写 + lead 冻结快照后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m6bv/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv
# 规划/静态自检（不作验收）
python3 tests/v111/independent/m6b/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6bv-plan
# 语法/编译自检
bash tests/v111/independent/m6b/scripts/syntax_check.sh
bash tests/v111/independent/m6b/scripts/compile_check.sh
```

## 对接状态

- 2026-12-19：m6b-store 确认入口（`lvmps_store_ops_v1`/`lvmps_artifact_ops_v1` + `lvmps_artifact_provider_open/close`；git 公共函数；`posix`/`volatile` 后端；`LVMPS_STORE_FAULT`；D-3 登记 codec 在 store_internal.h）；m6b-recovery 确认恢复入口、构造规格、2x2 约定、错误三元组表与 D-4 retirement 记录（namespace "retirement"，`LVMPS-RT`）；lead 裁定 L0-M6b-01（rollback 无变化 = `LV_E_TYPE_MISMATCH/TYPE_MISMATCH/git.no_change`）。已按此落盘 O1–O9、P01–P10 与 runner。
- 待：两 lane 停写 + lead 冻结快照 → 真实 ABI signoff；任何失败/阻塞在 report.md 登记并向 lead 报告。