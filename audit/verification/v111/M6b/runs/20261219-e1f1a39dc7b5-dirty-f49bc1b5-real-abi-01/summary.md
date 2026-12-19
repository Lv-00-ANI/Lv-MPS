# M6b 独立验证 run 20261219-e1f1a39dc7b5-dirty-f49bc1b5-real-abi-01

- backend: real-abi
- target: commit=e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree_hash=f49bc1b544db1dd3
- lib_sha256: ba367f56d48aae635d7064b8ed50a3a73377c6fb6c621d0f456c89f87fbb07e8
- started: 2026-12-18T21:59:57Z  finished: 2026-12-18T22:02:08Z

- **M6b 在声明范围内通过（M6b 切片）**：EU1–EU9 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G 门。

## probes

| probe | verdict | pass/fail/blocked | name |
|---|---|---|---|
| M6b-P01 | pass | 59/0/0 | 三平面/耐久AT0-AT4/显式降级/写结果不变量 |
| M6b-P02 | pass | 58/0/0 | 对象/分段日志撕裂尾与中段损坏/缓存/归档 |
| M6b-P03 | pass | 51/0/0 | 类型快照/缓存/关键绑定持久化 |
| M6b-P04 | pass | 97/0/0 | 真实git写入/CAS/tag/回滚/段归档/Continues-From/段链 |
| M6b-P05 | pass | 39/0/0 | ProgramImage/制品/LVMPS-RM/可复现/签名引用不验签/发布 |
| M6b-P06 | pass | 45/0/0 | 恢复先决条件/历史/快照首差异/绑定/实例/缓存/tombstone |
| M6b-P07 | pass | 44/0/0 | 待定/2x2探测/回填/对账/责任移交/未持久不完成 |
| M6b-P08 | pass | 27/0/0 | 存储故障注入/只读/git前提移除/不谎报 |
| M6b-P09 | pass | 13/0/0 | 静态面/独立性/范围诚实/依赖登记 |
| M6b-P10 | pass | 9/0/0 | 运行器与诊断诚信自检 |

## exit criteria (EU)

- EU1 三平面/耐久AT0-AT4/显式降级/写结果不变量: 通过
- EU2 对象/分段日志撕裂尾与中段损坏/缓存/归档: 通过
- EU3 类型快照/缓存/关键绑定持久化: 通过
- EU4 真实git写入/CAS/tag/回滚/段归档/Continues-From/段链: 通过
- EU5 ProgramImage/制品/LVMPS-RM/可复现/签名引用不验签/发布: 通过
- EU6 恢复先决/历史/快照首差异/绑定/实例/缓存/tombstone: 通过
- EU7 待定/2x2探测/回填/对账/责任移交/未持久不完成: 通过
- EU8 存储故障注入/只读/git前提移除/依赖登记: 通过
- EU9 静态面/独立性/无假通过/运行器自检: 通过

## MPS slice

- MPS-12 控制进程与实例可分离（恢复分类/不重授/登记核验）: 通过
- MPS-14 恢复依据独立于缓存（快照+登记权威/首差异/不复活授权）: 通过
- MPS-15 未确认外发不得盲目重放（待定/2x2/回填/移交）: 通过
- MPS-18 外部依赖必须有出处（git/fsync/WSL/U2-U4登记）: 通过
- MPS-32 git程序版本与发布/开发规则（历史/段锚/可复现/不验签）: 通过
- MPS-54 关键绑定持久化与存储降级（显式默认/同绑定/显式降级）: 通过

## uncovered

- M6b 切片只补充 MPS-12/14/15/18/32/54 的 M6b 证据；不关闭任何 MPS 整项或 G 门，不宣称生产可用。
- 真实多进程/控制进程 SIGKILL/唯一控制代/存活实例上下文与见证（M6c/M8）不在 M6b；M6b 恢复通过公开 ABI 与真实 store/type_system/artifact 验证决策、分类与报告，不替代元进程重建联调。
- 真实 outbox/外发适配/外部收据/五故障切面与实际外部效果（M6a）不在 M6b；M6b 验证待定账本/2x2 矩阵/只读探测/回填/对账/责任移交的恢复侧契约，不验证发送与外部效果计数。
- 真实 GitHub Releases/独立制品区承载与发布流程（U2）、签名形式/密钥/信任锚与真实验签（U4）不在本地验证范围：M6b 只验证签名引用形状/摘要一致与“底层不验签、存在签名不等于信任”。
- 断电/介质耐久（U3）不在 WSL 验证范围：实现声明 POWERLOSS_UNVERIFIED；M6b 覆盖进程内写/同步/提交失败注入、外部撕裂尾/中段损坏与重开，不外推到任意 Linux 断电保证。
- M6b 不重新证明 M2 类型语义/CIC 判定与 M4 授权相对权威规则；M6b 验证快照容器字节、恢复导入/重导出比对、绑定 envelope/锚点/代际/状态与恢复同绑定，其余以 M2/M4 证据为准。
- D-2/D-3/D-4 内部 codec（缓存材料表示、实例登记、待定账本、retirement record）由实现版本化并登记；探针通过 documented 构造 helper 生成合法输入并独立校验公开规范（LVMPS-RM/LVMPS-BR/绑定/LVMPS-TS），内部 codec 字节布局不作独立 oracle；日志 checksum 规范字节未在公共头固定，仅验证非零/稳定/损坏检测。
- D-4 retirement 正例“用户类型 retirement 后不复活”需要可退休非 base 类型；CIC 用户类型注册依赖内部前端，探针未构造；M6b 覆盖 retirement 记录发布/读取、base 类型 retire fail-closed 与冲突不 COMPLETE，其余以 M3/M2 与实现报告为限。
- 并发/压力/TSan/热路径性能（M8）不在 M6b；探针为单进程确定性黑盒与故障/损坏注入。
- 旧 309 项、旧 expected.json、实现方测试预期表与实现内部测试不计入 M6b 证据与计数。

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。
- Model/planning runs never count as acceptance evidence.
