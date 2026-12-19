# M5 独立验证验收计划（M5.V / task-64）

| 项 | 内容 |
|---|---|
| 验证代理 | m5-verifier（独立于 m5-contract / m5-deps / m5-revocation 实现 lane） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M5 切片：依赖边 D/解析绑定 R/视图 V、两索引、变化键增量刷新与传播去重、committed 冻结与 retiring 旧代清理、epoch/无混合轮、无裸名与域隔离、稳定代理/身份敏感、等待环；plugin/dependencies.h 用户扩展宿主边界；选择性撤销的撤销单位/唯一执行权/冻结排空/独立性证据策略/共享写策略/跨域仅补偿/依赖排序暂停/四栏报告/未知不完成/export+resume。对应 T5 MPS-03/09/10/36/37/38 的 M5 切片（不关闭整项/G 门）。 |
| 状态 | 计划、oracle、探针与运行器落盘；工作树预冻结 real-ABI 实跑记录于 report.md；正式 signoff 待实现 lane 停写 + lead 冻结快照后以新 run-id 执行。 |
| 权威 | 用户当前指示；D13 v1.11 §4.5–4.6/§5.5/§8.4–8.6/§9.1–9.3/§10.3/§20；P-013 D8/D9；T5 MPS-03/09/10/36/37/38；架构报告 §9；冻结公共头 kernel/{views,deps,revocation,effect}.h 与 plugin/dependencies.h；M5 契约冻结评审 v111-m5-contract-review.md。 |
| 写区 | `audit/verification/v111/M5/**`、`tests/v111/independent/m5/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交。 |
| 独立性 | 探针只 include `include/lvmps/**` 公共头与探针本地头；不 include `src/v111/**`、实现测试或旧 `tests/**` 预期表；不读旧 309 结果。oracle 由冻结头契约文字、D13/T5/架构 §9 独立转写；实现侧报告只用于了解已知歧义和待验证风险，不作预期来源。 |
| 已知边界 | 撤销探针的 M6a effect 边界使用探针自建的、按 effect.h 公共契约实现的 `lv_effect_ops` 测试替身（记录状态/dispose 结果可控，计数可观察）；这验证 M5 编排/分类/策略/报告，不替代 M6a 独立验证。真实 kplug.deps 服务与真实 deps 宿主符号用于 deps/宿主探针。宿主符号为内部导出符号（公共头未声明），探针本地头仅作黑盒集成面声明，已在 O3 显式登记为非公共 ABI。 |

## 1 判定语汇与失败分类

- 正例通过：返回 `LV_OK` 且公开可观察结果（记录字段、视图状态/计数/代数、索引条目、报告四栏/结论、回调观察、导出字节）满足 oracle。
- 负例通过：必须同时满足（a）返回非 `LV_OK` 且 status 精确等于 oracle 期望的 `lv_err`（头内明确给出等价集合时取其一并记录）；（b）reason 精确等于冻结头错误映射；（c）`diag.detail` 精确等于稳定 token；（d）零副作用（记录数/视图代数/回调次数/目录状态不变）。超时/信号/启动失败/编译失败不得算通过。
- blocked：ops 符号缺失/服务未就绪/探针二进制缺失（编译失败不得算拒绝通过）；blocked 永不等于 pass。
- 失败：oracle 不符、错误码/原因不符、副作用残留、计数公式不平、零判据、空检查、把 UNKNOWN 当完成、把 compensated 计入 undone、把无证据 skip 当 skipped 等。
- 运行器后置校验：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`、无超时/信号/启动错误；否则强制 fail。
- 证据只写 `audit/verification/v111/M5/runs/<run-id>/`，run 目录独占创建、不覆盖、不删除。

## 2 验收单元（EU）与探针

| EU | 内容 | 探针 |
|---|---|---|
| EU1 依赖目录/域隔离/解析状态 | D/R 记录与代际；realm 必填且无裸名入口；realm B 缺提供者不命中 realm A；同键异协议 CONFLICT、接口/能力/提供者 pin/后端 pin/身份隐藏各 detail；optional absent；可选/必需；publication 代际单调、同代异协议冲突、broker 重验证缺失拒绝且旧发布保持；withdraw 的 CAS/幂等；未知边/已知 withdrawn；list 短缓冲。 | M5-P01 |
| EU2 视图/epoch/committed 冻结/retiring/两索引 | 每 Cell 独立视图；publish 才切换 committed 并递增 epoch；desired 不影响旧 committed；无变化 publish no-op；epoch CAS/round 错拒绝且零变化；UNSATISFIED 可发布但不伪装满足；旧 committed 有引用者进入 retiring、无引用丢弃；actual_refs 同时返回 committed+retiring 且要求 provider_gen 非零；release_retiring 需 CLEANUP_VERIFIED+匹配 binding_gen、一次性；父子视图互不覆盖；refresh 只改受影响 Cell 且保留未受影响 desired_round；变化键去重与传播闭包；稳定代理后端切换保持 binding、身份敏感/PIN_BACKEND 推进 binding；提供者换代推进 binding；等待环具体链与解除。</br> | M5-P02 |
| EU3 plugin/dependencies 宿主边界 | `lvmps_dependencies_v1` 声明为不可信声明；合法声明映射为插件 Cell 的 deps 边；缺失/非 ACTIVE/ABI 不合法/边界不符 fail-closed 且不注册（原子回滚）；暴露只是声明不自行发布、`exposure_publication` 不发明 provider_gen；补偿适配器要求 OUTBOUND；未知/PENDING/非 OK 永不报完成；先查询再有界重试；COMPENSATED 无证据不成功；重入/并发拒绝；注销在补偿中拒绝；失败关闭。 | M5-P03 |
| EU4 撤销单位/唯一执行权/冻结屏障/独立性/共享写 | begin 参数与 authorize 失败关闭（无记录、零执行）；同 op 同内容幂等、同 op 异内容 duplicate；REQUIRED 回调/effects 缺失 config；政策默认 DENY/REFUSE；责任范围必须 collect 完整，不完整/超容量/重复/未知 → REFUSED scope_incomplete 零执行；probe 任一计数非零 → FREEZING 不冻结、不调 collect、不执行，逐次报告最新计数；全零才 FROZEN；CONTRIBUTIONS 独立性证据逐项校验（缺 tests、镜像矛盾、未证明、CONFLICT、缺/重复对、覆盖数不足、别名、共享写无排他、非 PROVEN）→ 默认 DENY/REFUSED 全项且零执行；ISOLATE 调 isolate(combination) 成功 ISOLATED 不称 undone；共享写/别名无排他 REFUSE→项 REFUSED 且零 dispose、整体 FAILED；ISOLATE/SEQUENTIAL_REBUILD→隔离；排他恢复权交 dispose。 | M5-P04 |
| EU5 撤销排序/暂停/跨域补偿/四栏/恢复 | 依赖者先的拓扑序；依赖者 PENDING/RESIDUAL/REFUSED 时被依赖者分别 PENDING/REFUSED；依赖环 DENY→REFUSED 具体链、ISOLATE→隔离；跨域/EXTERNAL 仅补偿适配器，绝不调用界内 dispose；同域 OOB 走 dispose 前向补偿并记 compensated 非 undone；无 compensate 钩子→REFUSED；适配器结果映射（仅 OK+COMPENSATED/ALREADY+证据才 COMPENSATED；非 OK/未知保持 PENDING；REFUSED/FAILED 对应）；先 query 再 bounded retry；未知 in-bound 不重试不完成、证据后只重读；四栏合计不等于成功且 compensated/pending 不进 undone；UNDONE 需 VERIFIED+证据+重读状态；无证据 SKIPPED → REFUSED skip_unverified；已移交/已结清/REGISTERED 的 skip 依据；export 缓冲不足报所需长度；resume 损坏/截断/哈希/摘要不符→recovery_missing 零变化、不重执行；同 id 同内容幂等、不同→conflict；冻结跨 resume；重现已 UNDONE 为 APPLIED→RESIDUAL。 | M5-P05 |
| EU7 可选钩子缺失失败关闭 | 单进程 configure 缺失可选 compensate 钩子：跨域/外部项 REFUSED basis compensation_unavailable → FAILED，零 dispose、零 compensate 调用；同域界内项仍可正常 dispose → COMPLETED。缺失可选 isolate 钩子：independence ISOLATE 与 shared-write ISOLATE 均不得报 ISOLATED、不得以 dispose 替代；报告 FAILED/REFUSED basis isolate_unavailable（run 可传播 E_NOT_READY），零 dispose。 | M5-P08、M5-P09 |
| EU6 静态独立性/诚信与运行器自检 | 探针只引用公共头/本地头，不出现实现内部路径/旧证据/网络；注册表/oracle/文档覆盖要求 MPS；删除/放行作用面不存在；runner 独占 run 目录、不删证据、不跑实现测试；runner 对超时/信号/公式/零判据/blocked 的自检。 | M5-P06/P07 |

## 3 MPS 切片映射（仅 M5 切片；不关闭整项/G 门）

| MPS | M5 切片与探针 |
|---|---|
| MPS-03 服务解析保持域隔离 | realm 必填、无裸名；realm B 不与 A 合并；同名异协议冲突；乙域缺提供者显式 UNSATISFIED；更新甲域不改变乙域绑定；状态区分（P01）；视图/epoch 父域不变子域（P02）。 |
| MPS-09 只撤销指定贡献 | CONTRIBUTIONS 独立性证据充分性；默认 DENY；共享写/别名 REFUSE/隔离；跨域仅补偿；依赖顺序/暂停/环；四栏报告/未知不完成；按值/无证据 skip 拒绝（P04/P05）。M6a 的贡献记录与逆执行本体由 M6a 验证承担。 |
| MPS-10 依赖视图在退出期间可追溯 | 旧 committed 保留到 publish；retiring 保留旧 provider/gen；actual_refs 含 retiring；release 需证据与 binding_gen；旧代清理用旧代；迟到旧 provider_gen 拒绝；不复活已终结视图（P02）；撤销排空经真实 deps actual_refs（P05 集成场景）。 |
| MPS-36 执行域视图/epoch 与子域视图隔离 | 每 Cell 独立 epoch/desired/committed/retiring；committed 冻结；仅 publish 原子切换；无混轮；父子隔离；状态完整；retiring 保留（P01/P02）。持久崩溃切面由 M6b 验证，不在本切片。 |
| MPS-37 增量依赖刷新与身份敏感解析 | 5 类变化键去重；候选索引（等待者）+实际引用索引（committed+retiring）种子；沿 provider→consumer 传播闭包；未受影响 Cell 不变；稳定代理隐藏后端保持 binding；身份敏感/隐藏后端/PIN_BACKEND；环链具体化且不无限重试；业务调用不扫图（deps API 只有显式 refresh，探针不观察内部扫描；以接口面承认）。 |
| MPS-38 贡献记录与选择性撤销 | 独立性/共享写/跨域补偿/排序/四栏/未知/export-resume 的 M5 编排切片（P04/P05）；贡献记录字段、稳定 ID、逆本体由 M6a 切片验证承担。 |

## 4 探针与 Oracle 清单

| 探针 | 源 | Oracle |
|---|---|---|
| M5-P01 deps/域隔离/解析 | probes/m5_p01_deps_core.c | O1 |
| M5-P02 视图/epoch/retiring/刷新/代理/环 | probes/m5_p02_views_refresh.c | O2 |
| M5-P03 deps 扩展宿主边界 | probes/m5_p03_deps_host.c | O3 |
| M5-P04 撤销单位/唯一执行权/独立性/共享写 | probes/m5_p04_revocation_core.c | O4 |
| M5-P05 撤销排序/补偿/四栏/恢复 | probes/m5_p05_revocation_flow.c | O5 |
| M5-P08 缺 compensate 钩子失败关闭 | probes/m5_p08_nocomp.c | O4/O5 |
| M5-P09 缺 isolate 钩子失败关闭 | probes/m5_p09_noisolate.c | O4/O5 |
| M5-P06 静态独立性/范围诚实 | scripts/static_surface_probe.py | O6 |
| M5-P07 运行器自检 | scripts/runner_selftest.py | O6 |

## 5 运行与证据

```sh
# 静态/独立性（不作验收）
python3 tests/v111/independent/m5/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m5v
# 正式 real-ABI（仅 lane 停写 + lead 冻结后；新 run-id）
python3 tests/v111/independent/m5/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m5v
```

- 证据目录：`audit/verification/v111/M5/runs/<date>-<commit12>[-dirty-<tree8>]-<backend>-NN/`，含 `env.md`、`result.json`、`summary.md`、`raw/*.log`；以 `result.json.exit_criteria` 为当次判定权威。
- 环境：WSL2 Ubuntu 22.04（GCC 11.4.0/GNU Make/CPython 3.10）；Windows 结果不作 Linux 验收。env.md 记录 uname/gcc/make/git/python、commit/dirty/tree_hash、liblvmps_v111.a/libcic.a/kplug .so SHA-256、build/compile rc。
- 私有 BUILD：`/var/tmp/lv-mps-m5v/lib`；探针二进制 `/var/tmp/lv-mps-m5v/bin`；deps 探针通过 `dlopen` 私有构建中的 `kplug_deps.so` 获取真实 `lvmps_deps_ops_v1`。不修改仓库构建产物。
- P08/P09 分别在独立进程中以 `m5_rev_configure_custom` 省略可选 compensate/isolate 回调（每个进程仍只 configure 一次）。

## 6 未覆盖/外部依赖（计划时登记，报告时复核）

1. 不关闭任何 MPS 整项或 G 门；只给 MPS-03/09/10/36/37/38 的 M5 切片证据。
2. M6a 效果记录/影子/逆/补偿本体由 M6a 独立验证承担；M5-P04/P05 使用探针 effect 边界替身验证 M5 编排，不替代 M6a，也不构成真实效果服务端到端证据。M5 撤销对真实 effect 服务的一次联调可作为非计分附加运行记录（若执行）。
3. 真实 lifecycle/outbox 集成（freeze/probe/collect 的生产接线）、真实崩溃/断电/跨进程恢复、TSan/压力、M6c 多进程/隔离/内核更新不在本切片。
4. M6b 持久化：export/resume 只验证字节级规范快照与恢复语义；快照落盘/断电由 M6b 验证承担。
5. 真实网络/GitHub/外部收据：补偿由探针脚本化适配器/钩子驱动；不构成真实外部服务证据（U2/U4）。
6. 旧 309 项、旧 expected.json、实现方测试预期表不计入 M5 证据与计数。
7. deps 宿主 API 非公共 ABI（公共头未声明 `lvmps_deps_host_*`），探针仅以本地声明黑盒调用并逐项登记；其生产接线（meta_loader OUTBOUND/instance_state/slots 桥接）待集成，不由本验证宣称完成。
