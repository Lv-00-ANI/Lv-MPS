# M0 机制内核独立验证报告（M0.V / task-10 + task-15 + task-16）

> 版本说明：本报告为 2026-12-18 REV0 历史记录（原 runs 不改写）。**M10.4 final6 正式重签未完成（暂停，task-74 in_progress）**：探针漂移修正与两次 final6 尝试见 `M10.4-drift-and-pre-signoff.md`；flaky 测试证据/日志见 `m10-4-flaky-evidence/README.md`。M0 当前不得宣称 final6 签收通过。

| 项 | 内容 |
|---|---|
| 报告人 | m0-verifier（独立验证子代理） |
| 日期 | 2026-12-18 |
| 论域 | lv-MPS D13 v1.11 机制内核 M0（公共契约/构建骨架 + fp/cell/fault/gate/loader/Stage-0 A0 真实实现） |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `467bc26d…`；未提交 |
| 最终证据 | `runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/`（task-16 最终）、`…-real-abi-01/`（task-15 历史）、`…-model-selftest-01/`（模型自检） |
| 写区 | 仅 `audit/verification/v111/M0/**` 与 `tests/v111/independent/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |

## 1. 结论

1. **M0 验收单元 EC1–EC7 全部通过**（最终真实 ABI run `…-real-abi-03`）。**在已验证范围内未发现实现缺陷**；所有失败均为探针自身 oracle/映射/时序错误，已修正并记录于 §4。**Stage-0 boot A0 已独立验证（P16 12/12）**；A1–A3/旧代保留/回滚/前滚属 M6c，未覆盖。M0 通过不自动等于 MPS 整项通过或生产可用；仍需 lead 复跑与用户审批。
2. **真实 ABI 直接探针（主证据，只依赖公开头 + 构建库 + 外部夹具）**：
   - M0-P12 固定点（arena + handle）：18/18。调用方 64B 对齐存储；capacity=storage−64；精确填满后 +1 字节 `E_ARENA_FULL` 强保证；零长度有效对齐指针不消耗；mark/rewind；非法参数 `E_INTERNAL`；两 arena 独立；不重叠。句柄标签/容量/retire stale/ABA/字段篡改/derive 父链+受限升级拒绝+父退役级联/跨表/非法配置。
   - M0-P13 故障事实：8/8。append-only、capacity+reserved（CRITICAL）、evidence 256B、满 `E_ARENA_FULL/FAULT_LOG_FULL` 且旧记录不变、非法字段不追加、两日志独立、无删除 API（P10）。
   - M0-P14 调用门：12/12。真实 `invoke` allow 恰一次；deny/undecidable 零回调零预留+故障；hook 非 OK 失败关闭；quota 预留/并发恰一赢家；回调期间 helper invoke 完成（无锁）；hook 内 set_versions→提交点 `E_CONSTRAINT_CHANGED`；finish 幂等/冲突；UNKNOWN 写故障并释放；故障满仍拒绝+`FAULT_UNRECORDED`+`fault_emit_failures`；过期 deadline。
   - M0-P15 loader：10/10。真实 `.so` 夹具：ok/alt 装载记录与 Cell READY；init 失败 FAILED 记录+fini+Cell 销毁+无 ACTIVE 残留；bad ABI/缺入口/重复 ACTIVE id 拒绝；unload；USER/expected-id；记录容量含失败尝试 `E_POOL_FULL`。
   - **M0-P16 Stage-0 A0：12/12**（新增）。create→SELECTED、非法配置 `E_INTERNAL`；dev 无签名 select+verify→STAGING、`checks_passed==A0` 且 A1–A3 清零；未选/错阶段 verify 与空初始 commit 失败关闭；完整 dev 流程 commit→ACTIVE、post-commit abort `E_NOT_READY`、已提交插件保持 ACTIVE；不可信 commit `E_OUT_OF_SCOPE`→REJECTED；dev 带签名引用/release 无或空签名引用/双 flag/无 flag/保留位全部拒绝，release 带引用接受（仅引用一致性，不验签名）；A0 选择期（格式/ABI major/codec/schema）与 verify 期（空 artifact/零 digest/错误 digest 算法/路径逃逸）逐项拒绝且不置 A0；初始装载失败清理已装载初始插件（alt 卸载+fini、Cell 销毁、FAILED、fini 均被调）；USER 角色初始材料拒绝；pre-commit abort 卸载初始材料、重复 abort 安全、abort 后 commit 拒绝；release-signed 全流程 A0-only；NULL/参数错误。
   - M0-P11 契约 helper 9/9；M0-P10 公共面 6/6（19 头自包含、声明、固定点不可替换/不透明、故障无删除 API/符号、loader+boot 符号、无旧头）。
3. **`port/real_adapter.c` 端口交叉验证**：P01 9/9、P02 10/10、P03 12/12、P04 7/7；P05 抽象 loader 语义（按 id、无 FAILED 墓碑、替换）不适用，**显式 blocked**（真实由 P15/P16 覆盖）。
4. **构建锁/树/旧 309/运行器**：P06 **33/33**（13 个公共入口含 v111-unit/negative/adversarial/test 全部 `complete=yes` 完成复跑；owner/PID/started/cmd；release 拒绝；SIGKILL 新持有者；LOCK_SECS；自定义 BUILD clean；bash test-lock；cwd；锁持久+源文件不变）；P07 8/8；P08 5/5；P09 5/5。
5. **模型自检**：33/33（5 正常 + 28 单点变异全部被检出），仅探针有效性，非验收。

## 2. 证据表（最终 real run `…-real-abi-03`）

| probe | 结果 | 类别 |
|---|---|---|
| M0-P12 / P13 / P14 / P15 / P16 | 18/18、8/8、12/12、10/10、12/12 | 直接真实 ABI 主证据 |
| M0-P01–P04 | 9/9、10/10、12/12、7/7 | `real_adapter.c` 交叉验证 |
| M0-P05 | blocked（1 项） | 抽象 loader 语义不适用；真实由 P15/P16 |
| M0-P06 / P07 / P08 / P09 | 33/33、8/8、5/5、5/5 | 外部进程/构建/证据自检 |
| M0-P10 / P11 | 6/6、9/9 | 公共面静态 + 契约 helper |
| EC1–EC7 | **全部通过** | EC1=P12；EC2=P14；EC3=P13+P14；EC4=P06–P08；EC5=P15+P16+P10；EC6=P08+P09；EC7=P09 |

## 3. 独立 oracle 与边界

- oracle 来自 D13 v1.11（附录 B/C、§14/§16/§17–19）、P-013、`oracle/O1–O8` 与公开头契约；不读取旧 `tests/negative/expected.json`、实现内部状态表或实现方测试断言。
- P12–P16 不 include 任何 `src/v111` 私有头；只 include `include/lvmps/**`、探针框架与 `contract_backend.c`（结果标签）。
- 夹具由公开目标 `v111-negative` 构建（仅作夹具准备，其测试结果不作 oracle）。
- 并发记录：P14 G6 barrier 到达=2、timeout=0；P06 各入口 held-phase 1.5s 与完成时延见 raw 日志；P16 无并发（阶段机顺序）。

## 4. 探针自身错误纠正记录（均非实现缺陷）

| # | 探针 | 现象 | 根因/修正 |
|---|---|---|---|
| 1 | C9 契约 | 机制表“全部能力”失败 | 误用 `~0ULL`（含未定义位）；实现对未定义位 fail-closed 正确。改显式 8 位+新增未定义位拒绝 |
| 2 | P12 A6 | mark/rewind 失败但值正常 | 先 fill 再检查 used==0；提前捕获 used_after_rw0 |
| 3 | P12/P13 | 编译/字段 | 未用变量、unused store、fault 满用 `lvmps_err_name` 打印 reason（改 `lvmps_reason_name`） |
| 4 | P13/P04 | flush/reopen、cap0 | M0 故障日志内存（持久化 M6a）；真实 capacity≥1；真实分支跳过 F5、cap0 期望 create `E_INTERNAL` |
| 5 | P14 | G5/G6/G8 级联失败 | cell 配额误写 4（应 2）；G8 重试后读取被覆盖的 diag.reason。修正 12/12 |
| 6 | P15 | children 计数不符 | `cell_core` 契约注明 children 为历史计数（含 DESTROYED）；改用 FAILED 记录+Cell 销毁+ACTIVE 保留 |
| 7 | P15 L1/L4 | trace 值异常、plugin_id 断言过强 | 格式参数错位与 pre-cell 失败不要求 plugin_id |
| 8 | P15 夹具 | — | 真实夹具：`loader_ok.so`/alt/init_fail 等；复用需避免重复 ACTIVE id（P16 按 ok/alt/reuse 分配） |
| 9 | P16 B6 | zero_digest 期望 `E_NOT_READY/MISSING_COVERAGE`，实得 `E_TYPE_MISMATCH/TYPE_MISMATCH` | 探针 `memset` 把 algorithm 也清零，先触发“非 SHA-256”；实现正确。改仅清 bytes 并保留 algorithm/ reserved |
| 10 | P16 B7 | fini 计数 0 | alt 夹具 trace 为 `fini:alt:magic`（非 `fini:ok`）；改匹配 |
| 11 | P16 B11 | 编译 | 误写占位语句与 GNU `typeof`；改标准 C 匿名结构变量 |
| 12 | P08 E1 | 改为通过后 README 判定失败 | 原 E1 强制 README 含“未完成/未通过”；改为“显式 M0 总判定（通过/未完成均可）+ 旧 309 排除 + EC 矩阵” |
| 13 | P06 | 完成复跑 + 并发导致 P06 300s 超时（run -02）、B6 超时/B7 blocked（task-15 首轮） | 非锁缺陷：他方长构建持锁。B6 180s、等锁空闲、holder 启动放宽；run_all 中 P06 预算 600s；最终 33/33 |
| 14 | 运行器 | blocked-only 判 fail | C/Python finish 修正：blocked>0 且无 fail → blocked；仅 expected==0 或 checked==0 且 blocked==0 → fail；覆盖公式 `expected==checked+blocked` |

## 5. 观察与残余风险

1. **Stage-0 A1–A3/旧代保留/回滚/前滚/元进程重建**属 M6c，未覆盖；P16 验证 M0 A0 启动尝试与阶段机/清理/abort/commit 语义，不做签名校验（签名/信任锚属部署策略，D13 明确底层不校验）。
2. **P05 抽象端口 blocked**：真实 loader 证据为 P15；依赖激活/替换/旧代保留属 M3/M6c。
3. **适配器 gate 边界**：抽象 P03 commit 直接调用目标回调；真实 invoke 路径由 P14 验证。
4. **故障持久化**：M0 内存日志；断电/重开耐久、限流、外部上报属 M6a。
5. **范围**：MPS-16/17/29/30/35/44/50/51/52 仅 M0 级预验；M0 之外未验证。
6. **环境**：WSL2 Ubuntu 22.04 / GCC 11.4 / CPython 3.10；无 ASan/TSan/长压；并发代理构建下 P06 已鲁棒化，最终 33/33；未做多进程 Stage-0 监督。
7. **L0-01**：`lvmps_git_read_file` 指针化不涉及本套探针；后续 git 探针按新签名。
8. **根目录空文件 9**：多次出现、非本代理产生（本代理只写 /var/tmp、测试区、audit/verification）；已清理并建议其他 lane 统一 TMPDIR=/var/tmp；m0-contract 已确认其脚本无裸 `>9`。
9. **证据只增不改**：最终保留 task-15 real run (-01)、task-16 real run (-03)、model run；开发期失败/不完整 run 已清理（未作为证据）。

## 6. 复核命令

```sh
# 真实 ABI（约 6–8 分钟；P05 交叉验证 blocked；EC1–EC7 全通过；run_all 返回 2）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m0v'
# 模型自检（约 15s）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend model-selftest --build-root /var/tmp/lv-mps-m0v'
```

复核点：新 run `result.json` 中 P01–P04/P06–P16 为 pass（P05 blocked）、`exit_criteria` EC1–EC7 全部通过、无 fail/error；P15 10/10、P16 12/12、P06 33/33；P16 关键断言（A0-only/A1–A3 清零、post-commit abort 拒绝、失败清理）见 raw/M0-P16.log。
