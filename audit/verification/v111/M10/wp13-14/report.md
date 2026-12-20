# M10 WP-13/14 验证报告（MPS-20 / MPS-21 / MPS-24）

- 验证方：m10-mps20-24-verifier（task-78，独立于实现方）
- 日期：2026-12-20（Asia/Shanghai）
- 状态：**final6 正式 signoff 已完成（WP-13/14 切片）**；本报告不关闭 MPS-20/21/24 整项（其余 WP 及 WP-17 残余见下）
- 权威正式 run：`20261220-final6-wp1314-signoff-02`
- 冻结构建：`/var/tmp/lv-mps-lead-final6/v111`（只读使用，验证方未改写）
- 冻结清单：`audit/verification/v111/M10/freeze-sha-final6.txt` — **25/25 SHA-256 全部匹配**（lib `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`、libcic `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`、23 kplug；明细见 run 目录 `freeze-verify.json`）
- 记录环境：WSL Ubuntu 22.04（kernel 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0，Python 3.10.12；HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`，工作树 dirty（验证/实现写区未提交；run signoff-02 实测 `git status --porcelain` 203 行，rc=0）

## 1 正式结果（final6 冻结树）

| 探针 | 用例 | 通过 | 失败 | 阻塞 | 结论 |
|---|---:|---:|---:|---:|---|
| M10-WP13-AUTH | 47 | 47 | 0 | 0 | **pass**（MPS-20 授权切片） |
| M10-WP13-UNIT | 34 | 34 | 0 | 0 | **pass**（MPS-21 结构切片） |
| M10-WP13-CYCLECHAIN | 6 | 6 | 0 | 0 | **pass**（MPS-21 环链具体链/截断） |
| M10-WP14-BEHAVIOR | 36 | 35 | 0 | 1 | **blocked**（1 项为有意留待 WP-17 的崩溃恢复；35 项全过） |

runner 总体 verdict=`blocked`（仅因 BEHAVIOR 的 `fault_crash_after_success_before_publish` 记 blocked）；无任何失败用例。

### 1.1 关键观察（run signoff-02）

- **MPS-20**：三层委托（root→child→grand）合法；child 委托超 parent Ct、grandchild ceiling 超 parent、target_instance 不一致、被撤销父再委托均拒绝；父/兄弟绑定 grandchild 独立 grant 拒绝；mid-chain revoke 后委托源 fail-closed 而独立源仍 LEGAL；mid-chain supersede 后旧固定后代 fail-closed、按新父版本重签发后恢复 LEGAL；auth 层以 `descendant-parent supersede` 尝试造环被拒；恰好 16 跳 PARENT_DELEGATE 合法，第 17 跳 `UNDECIDABLE / E_DEPTH_EXCEEDED / DEPTH_EXCEEDED / detail=auth.parent_depth`，同 subject 有独立 ALLOW 时仍 LEGAL；空 Ct 为显式 DENY、缺键非全集。
- **MPS-21**：A.4 层号 0→1→2 变化而原子角色不变；64 层合法、65 层 `E_DEPTH_EXCEEDED/DEPTH_EXCEEDED/unit.depth`；16 面孔混合 unit（ROOT + 2 AUX + 私有/公共 domain/control）注册/分析正确；私有面孔 v2 引用被拒（unit.private_face）、旧 v1 公共面孔引用仍有效；移除根编排的非法形态被拒、合法转为 atomic 的新版本注册并被分析为 atomic/layer0，旧 flow 版本保留；A→B→A `cycle_chain_len=3` 闭合、A→B→C→A `len=4` 闭合；63 节点环 `len=64,truncated=0` 闭合；64 节点环 `len=64,truncated=1` 前缀 c00..c63 且仍 `E_OUT_OF_SCOPE/unit.cycle/cycle_count=1`。
- **MPS-24（C7）**：同协议/版本/content_hash/interface_hash 的 A/A′/B/C 槽位绑定均成功（类型层相等）；固定消费者在 gate 版本元组、目标句柄一致下观察后置/取消/占用。独立 oracle：A=COMPATIBLE、A′=COMPATIBLE、B（成功仅入队，published=0）=INCOMPATIBLE、C（取消后 lease_count=1、占用泄漏）=INCOMPATIBLE；缺后置/占用/空观察基→UNDETERMINED；类型层同签名但 B 不可相容；真实消费者经同一 slot 替换 A→A′ 观察一致、A′→B 检出差异、C 取消泄漏被检出。gate admit reserved=3/in_flight=1 与 finish NOT_PERFORMED 归零均被观测。

完整逐 case 证据：`runs/20261220-final6-wp1314-signoff-02/result.json`、`summary.md`、`freeze-verify.json`、`probes/*/{compile.log,run.log}`。

## 2 正式 signoff 方法（可复跑）

```sh
# 在 WSL Ubuntu 中；对 lead 冻结 BUILD 只读使用；独立探针编译到私有 /var/tmp 目录
python3 tests/v111/independent/m10/wp13-14/scripts/run_all.py --backend real-abi \
  --frozen-build /var/tmp/lv-mps-lead-final6/v111 \
  --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt \
  --probe-out /var/tmp/lv-mps-m10-wp1314-final6/probes \
  --run-id 20261220-final6-wp1314-signoff-02 --signoff
```

- runner 独立重算清单中每个文件的 SHA-256（25 项：1 lib + 1 libcic + 23 kplug）；`all_match=false` 会直接 fail 并拒跑探针。
- 探针以 `-Wall -Wextra -Werror` 编译，public headers + 独立 m3/m4 夹具；不引用实现内部状态或实现预期表。
- `signoff-01`（`20261220-final6-wp1314-signoff-01`）为同日同冻结构建的首次正式运行，结果/冻结校验相同（25/25）；其 `tree.dirty` 因一次 `git status` 采集瞬时为空而记录 False，故以 `signoff-02`（tree rc=0、dirty=True、203 行）为权威；两者原样保留，只增。

## 3 独立 oracle 与共同观察基（C7）

- O20/O21/O24 详见 [ORACLE.md](ORACLE.md)。
- MPS-24 共同观察基：后置 `published`、取消后 gate `in_flight/reserved_units` 与 Cell `in_flight/reserved_units`、slot binding `lease_count`；任一项缺失→UNDETERMINED；类型层相等单独不判行为（B 同签名但 INCOMPATIBLE）。
- MPS-24 判定是独立探针 oracle 在固定观察基上的判定，不是公共兼容性 API，也不是一般行为等价证明。

## 4 缺口、修复与残余

### 4.1 预检发现、task-79 已修并本次复验
- 超深委托此前为 UNDECIDABLE/AUTH_UNAVAILABLE/auth.grant_stale；已加 `LVMPS_AUTH_MAX_PARENT_DEPTH=16u`、`LVMPS_AUTH_DETAIL_PARENT_DEPTH="auth.parent_depth"` 与具名 E_DEPTH_EXCEEDED；正式 run 验证 16 跳 LEGAL、17 跳具名拒绝、独立来源仍 LEGAL。
- 环报告此前无具体链；已追加 `cycle_chain[LVMPS_UNIT_CYCLE_CHAIN_MAX]`、`cycle_chain_len`、`cycle_chain_truncated`；正式 run 验证 2/3 节点链闭合与 63/64 节点截断语义，旧字段与 `unit.cycle` 不变。

### 4.2 未覆盖/阻塞（不计通过；不关闭 MPS 整项）
- `fault_crash_after_success_before_publish`：**blocked**；需持久存储+崩溃/重启恢复集成（M6b），转 WP-17。
- MPS-20 grant expiry / response_deadline 的时点注入未执行（mid-chain revoke 与 parent supersede 已覆盖）；转 WP-17。
- MPS-21 内部递归终止：公开分析器明确 `LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED`；本 WP 仅证跨单元层号、64/65 深度与环检测/链报告，不声称证明内部递归终止。
- MPS-24 取消竞态：探针级互斥模型 200 轮一致，不代表内核并发保证。
- 本 WP 为 MPS-20/21/24 的 WP-13/14 切片证据；MPS-20 的 WP-16/WP-17 证据、MPS-21 的 WP-19 复核等仍按 gap-plan 由相应 WP 提供，整项关闭由 lead 汇总判定。

## 5 预检历史（只增保留；均非 signoff）

| run-id | 说明 | AUTH | UNIT | CHAIN | BEHAVIOR |
|---|---|---|---|---|---|
| precheck-01 | runner 漏 `v111-cic` → 缺 libcic.a（runner 问题，已修） | blocked | blocked | — | blocked |
| precheck-02 | 多面孔重复 signature、分析过滤未含旧版本、WP14 未用函数（探针问题，已修） | pass 40/40 | fail 29/34 | — | blocked(compile) |
| precheck-03 | UNIT 旧版本行未纳入（探针问题，已修） | pass 40/40 | fail 33/34 | — | 35 pass/1 blocked |
| precheck-04 | 有效预检（skip-build，lib `a8d142ef…`） | pass 40/40 | pass 34/34 | — | 35 pass/1 blocked |
| precheck-05 | 新增 parent supersede 用例参数 resource_limit=4<ct 5（探针错误，已修） | fail 43/47 | pass 34/34 | — | 35 pass/1 blocked |
| precheck-06 | 有效预检（含 parent supersede） | pass 47/47 | pass 34/34 | — | 35 pass/1 blocked |
| precheck-07 | 新增 CYCLECHAIN 探针 ids 未初始化即读（探针问题，已修） | pass 47/47 | pass 34/34 | fail | 35 pass/1 blocked |
| precheck-08 | 有效预检（skip-build） | pass 47/47 | pass 34/34 | pass 6/6 | 35 pass/1 blocked |
| precheck-09 | 有效预检（完整增量重建，lib `889a52ca…`） | pass 47/47 | pass 34/34 | pass 6/6 | 35 pass/1 blocked |
| **final6-signoff-01** | 正式 run（冻结构建，25/25 SHA，tree 元数据采集瞬时为空） | pass 47/47 | pass 34/34 | pass 6/6 | 35 pass/1 blocked |
| **final6-signoff-02** | **权威正式 run（同冻结，25/25 SHA，tree dirty=203/rc=0）** | **pass 47/47** | **pass 34/34** | **pass 6/6** | **35 pass/1 blocked** |

预检 01–03/05/07 的失败均为验证方 runner/探针自身问题（已修，非实现失败）；所有历史 run 保留未删改。

## 6 变更文件清单（仅写区）

- `tests/v111/independent/m10/wp13-14/probes/wp13_auth_nested.c`（MPS-20）
- `tests/v111/independent/m10/wp13-14/probes/wp13_unit_boundary.c`（MPS-21）
- `tests/v111/independent/m10/wp13-14/probes/wp13_cycle_chain.c`（MPS-21 环链截断）
- `tests/v111/independent/m10/wp13-14/probes/wp14_behavior_substitutability.c`（MPS-24）
- `tests/v111/independent/m10/wp13-14/config/probes.conf`、`scripts/run_all.py`、`scripts/syntax_check.sh`、`README.md`
- `audit/verification/v111/M10/wp13-14/{PLAN.md,ORACLE.md,README.md,report.md}`
- `audit/verification/v111/M10/wp13-14/runs/20261220-precheck-real-abi-01..09/**`、`runs/20261220-final6-wp1314-signoff-01/**`、`runs/20261220-final6-wp1314-signoff-02/**`（只增）

未修改实现、公共头、Makefile、scripts、旧树、external、D13；未提交/推送。
