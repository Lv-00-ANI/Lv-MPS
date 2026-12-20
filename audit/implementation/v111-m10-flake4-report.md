# M10.FLAKE-4 adv_m1_constraint_concurrent_reinstall 间歇失败排查与测试稳定化报告

| 项 | 内容 |
|---|---|
| 任务 | task-99（M10.FLAKE-4，隶属 M10 flaky 排查） |
| 日期 | 2026-12-20 |
| 状态 | **测试已修复并经压力复跑；未提交；实现/公共头/构建脚本未改**；待独立验证 lane 在新冻结上复跑 |
| 写区（仅此两处） | `tests/v111/adversarial/adv_m1_constraint_concurrent_reinstall.c`（227→408 行）、`audit/implementation/v111-m10-flake4-report.md` |
| 对照冻结 | final6 `liblvmps_v111.a = 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`（`audit/verification/v111/M10/freeze-sha-final6.txt`） |
| 工作树 | HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`；工作树 dirty（含其他 M10 lane 既有未提交改动）；本次仅改上述两文件，不提交 |
| 环境 | WSL2 Ubuntu 22.04.5（`6.18.33.2-microsoft-standard-WSL2`），GCC 11.4.0，Python 3.10.12，`nproc=12` |
| 构建 | 压力用：final6 已有 BUILD `/var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111` 的 85f461b0… 归档，以 Makefile 同 flags 重编译测试；另在全新 BUILD `/var/tmp/lv-mps-m10-flake4-20261220` 跑过 `make … v111-adversarial` |

## 1. 输入与依据

- `AGENTS.md`、`docs/proposals/P-013-v111-architecture-contract.md`（D3/D4/D9）。
- M8 独立复核 `audit/verification/v111/M8/report.md` §9.6、`audit/verification/v111/M8/oracle/O4-m10-hotpath-reverification.md`：无负载 30 对 current 4/30、12 忙循环 20 对 13/20，失败仅在 `allowed_never_under_deny_and_denied_observed`（denied=0），其余安全/对账断言全 PASS；原始日志 `audit/verification/v111/M8/reverify-m10/m10v-adv-{ab,load,base30}.log`。
- M0 flaky 证据 `audit/verification/v111/M0/m10-4-flaky-evidence/`（README 及 `isolated-all-suite-repeat-run1-fail.log`）：`allowed_never_under_deny_and_denied_observed: ok=119 denied=0 stale=481 writes=1551`。
- 实现：`src/v111/kernel/constraint/constraint_service.c`（`constraint_lookup`/seqlock binding/`constraint_hook_evaluate`）、`src/v111/kernel/cell/gate.c`（`gate_check_versions`/`gate_lookup_versions`/`gate_read_version_node`/`lvmps_gate_admit`/`lvmps_gate_set_versions`）、`tests/v111/unit/m1_constraint_test_util.h`。本用例仅用 CHECK hook（`LV_GATE_REQUIRE_CHECK`），auth 路径不参与。

## 2. 复现（原始测试，final6 85f461b0）

二进制：`/var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111/tests/adversarial/adv_m1_constraint_concurrent_reinstall`（`LVMPS_V111_KPLUG_DIR=$B/kplug`）。

| 条件 | 通过/总数 | 失败分类（仅按失败输出中的 FAIL 行） |
|---|---|---|
| 首次顺序 100 次 | 80/100 | 17 次仅 `allowed_never…` 且 ok>0 denied=0；1 次 ok=0 denied=194；2 次 `no_bad_outcomes: bad=7`（插桩确认 E_UNJUDGED/MISSING_COVERAGE） |
| 顺序 100 次（M10 其他 lane 并行验证期间） | 82/100 | coverage allow-only 15、all-stale 1、bad_outcome 2（其中 1 次同时 coverage 失败） |
| `taskset -c 0` 单核 100 次 | 1/100 | all-stale 68、deny-only 10、allow-only 17、bad_outcome 4 |
| 32 进程并行 128 次 | 94/128 | allow-only 24、deny-only 6、all-stale 1、bad_outcome 3（其中 1 次同时 coverage 失败） |

典型输出（均显示所有安全/对账行 PASS，只有覆盖性或未分类分支失败）：

- `FAIL allowed_never_under_deny_and_denied_observed: ok=118 denied=0 stale=482 writes=1178`，其余 `no_bad_outcomes/all_attempts_classified/stats_reconcile/fault_facts_reconcile/stop_clean` 全 PASS。
- 单核全 stale 例：`FAIL allowed_never…: ok=0 denied=0 stale=600 writes=25128`，其余安全/对账 PASS。
- 未分类分支例（插桩原版 200 次命中 3 次）：`err=21(E_UNJUDGED) diag.reason=2(MISSING_COVERAGE) loc=lvmps_gate_admit.hook_undecidable calls=0 effects=0 outcome=0`；该 run 的 `stats_reconcile` 失败仅因为 `undecidable` 增量比 `hver` 计数多 1（`undec=228/227 checks=281/280`）。
- 另一类在修复后的高压复跑中捕获（前版测试仅分类了 MISSING_COVERAGE，12 忙循环下 1200 次仍偶发 2 次）：`err=30(E_NOT_READY) diag.reason=23(NOT_READY) loc=lvmps_gate_admit.versions calls=0 effects=0 report.outcome=0 view_id=2`。

以上均直接复现了 M8 的 A/B 结论：**同一 final6 构建上，单次 run 的结果混合强烈依赖调度；失败不是安全语义回归。**

## 3. 根因

### 3.1 覆盖性/liveness 期望不确定（主因，占失败绝大多数）

原测试在同一个 4 worker × 150 次 + 1 writer 的 free-running run 中要求同时 `ok>0 && denied>0 && (gch+hver)>0 && wops>0`。writer 在 allow/deny 间连续 `install`（取 constraint mutex、写 binding、占用窗口）后 `set_versions`（取 gate spinlock、更新版本元组）；worker 先 `get_binding` 取快照再 `invoke`。调度器/互斥体竞争会使一次 run 锁定在同一相位，合法结果只有一种：

- 全部 allow：`ok>0 denied=0`（M8 与本次顺序/32 路最常见）；
- 全部 deny：`ok=0 denied>0`（本次观察到）；
- 全部 stale：`ok=0 denied=0`，600 次均为 gate_changed/hook_version（本次单核最常见，writes 可达数万）。

这些 run 的 `no_bad_outcomes`（允许恰好执行一次、拒绝 0 次执行、无未分类）、`stats_reconcile`、`fault_facts_reconcile`、`stop_clean` 全部成立。因此单次 run 要求“两种结果都出现”是**测试覆盖性期望**问题，不是安全不变量失败；M8 §9.6 已建议按合法结果集合调整。

### 3.2 合法 fail-closed 结果未列入测试白名单（次因，约 1–2% run）

1. **`E_UNJUDGED / LV_REASON_MISSING_COVERAGE`（constraint hook 有界 seqlock 重试耗尽）**
   - 路径：`constraint_hook_evaluate` → `constraint_lookup`（`constraint_service.c:250`，`LVMPS_CONSTRAINT_SNAPSHOT_RETRIES=64`，:55）读取 binding 的 seq 奇偶快照；writer `constraint_binding_write` 在持 `st->lock` 时把 seq 写为奇数→写多字段→偶数（:318–356）。
   - 若 reader 在 writer 更新中途（seq 为奇）或在抢占下连续 64 次尝试都未读到一致快照，`constraint_lookup` 返回 false，hook 置 `LV_TRI_UNDECIDABLE/LV_REASON_MISSING_COVERAGE`（:470 附近 / :479 / :501），`st->undecidable+1`；gate 返回 `E_UNJUDGED`，经 `gate_reject` 记 fault fact 且不进 ticket/不调用 target。
   - 原测试把它落到 `else bad_outcome=7`，未增加任何结果计数，随后 `all_attempts_classified` 差 1、`stats_reconcile` 的 undecidable 对比 `hver` 差 1；`fault_facts_reconcile` 仍 PASS。

2. **`E_NOT_READY / LV_REASON_NOT_READY`（gate 已安装版本元组有界 seqlock 重试耗尽）**
   - 路径：`lvmps_gate_admit` → `gate_check_versions`（`gate.c:358`）→ `gate_lookup_versions`（:322）→ `gate_read_version_node`（:285，`GATE_READ_RETRIES=256`，:50）。writer `lvmps_gate_set_versions`（:1131）持 `gate->lock` 把版本节点 seq 写奇→更新 view_epoch/constraint_version 等→写偶。
   - 抢占下 reader 有界重试耗尽返回 0，`gate_lookup_versions` 返回 -1，`gate_check_versions` 返回 `LV_E_NOT_READY / LV_REASON_NOT_READY`（:365–371）；此时未到 hooks/target（`stats.checks/allowed/denied/undecidable` 均不变），`gate_reject` 记 fault +1。
   - 12 忙循环 + 抢占时曾在**单个 run 中出现 255 次**此类拒绝（同一 run 的 churn 已累计约 255 次快照丢失，安全仍守恒）；这是可用性/尾延迟边界，不是安全违约。

两类的共同根因是 **P-013 要求热路径有界/无锁后采用的有界 seqlock 重试策略在并发写 + 线程被抢占时会耗尽并转为具名 fail-closed 拒绝**；不是误放行、不是丢绑定（见 §4 末的最终一致性断言）、不是统计回归。lead 2026-12-20 裁定：二者均为合法 fail-closed，允许测试单列并守恒断言；不因此改实现/头。

## 4. 修复（仅测试文件）

文件：`tests/v111/adversarial/adv_m1_constraint_concurrent_reinstall.c`。无 sleep、无重试循环、无对实现/公共头的修改；只使用 `pthread_barrier_t` 有界同步。

1. **确定性有界同步覆盖阶段**（4 workers + main，`phase_bar` count=5；每阶段 4×16 次）：
   - allow 阶段：main 已 `install(allow)+set_versions`，保留原 gateway 调用路径。硬断言：64/64 为 `LV_OK`、每请求 `obs.calls==1 && obs.effects==1 && report.outcome==LV_FINISH_PERFORMED`，且 **`snap.view_id == allow_v.view_id`**（直接钉住“被允许只能来自 allow 视图”）。`denied/gate_changed/hook_version/missing_cov/gate_unstable` 增量均必须为 0。
   - deny 阶段：main 在 worker 停在 barrier 时 `install(deny)+set_versions(deny)`。硬断言：64/64 为 `LV_E_OUT_OF_SCOPE/LV_REASON_OUT_OF_SCOPE`、`obs.calls==0 && obs.effects==0 && report.outcome==LV_FINISH_NOT_PERFORMED`，且 **`snap.view_id == deny_v.view_id`**（直接钉住“denied 必来自 deny 视图、target 零执行”）。allow 增量必须为 0，其余 fail-closed/stale 增量也必须为 0。
   - 这两阶段使每一次 run 都必然观测到 allow 与 deny，且把“安全不变量断言”从名称级加强为 view_id + report.outcome + zero-effect 的直接校验。
2. **保留自由竞争 churn 阶段**（4 workers × 150，writer 不再停）：writer 在 `churn_bar` 前先做一个有界 `install+set_versions` 步以保证 `writer_ops>0` 与调度无关；worker/main/writer 经 `churn_bar`（count=6）同时释放。churn 阶段**不再要求**出现某种 allow/deny 混合（其混合是调度依赖的），但保留/加强全部安全与对账：
   - 每次结果按合法集合分类：OK（allow view、一次执行）、OUT_OF_SCOPE（deny view、0 执行）、E_CONSTRAINT_CHANGED/VERSION_MISMATCH、E_UNJUDGED/VERSION_MISMATCH、E_UNJUDGED/MISSING_COVERAGE（`missing_cov`）、E_NOT_READY/NOT_READY（`gate_unstable`）；**其余任何 err/reason 仍为 `bad_outcome=7` 失败**。所有非 OK 分支都校验 `calls==0/effects==0/report.outcome==NOT_PERFORMED`。
3. **合法 fail-closed 守恒断言**：
   - `all_attempts_classified: attempts == 4*(16+16+150) == 728 && ok+denied+gch+hver+miss+gu == attempts`；
   - `stats_reconcile: allowed_delta>=ok && allowed_delta-ok<=gch && denied_delta==denied && undecidable_delta==hver+miss && checks_delta==allowed_delta+denied_delta+undecidable_delta && views_compiled_delta==0`（`gate_unstable` 不进入 hook 统计，符合 hook 未到达的事实）；
   - `fault_facts_reconcile: faults_delta == attempts-ok == denied+gch+hver+miss+gu`（每个非 OK 尝试都恰有一个 fault fact）；
   - 确定性 allow/deny 阶段要求 `missing_cov` 与 `gate_unstable` 增量均为 0（lead 裁定要求）。
4. **新增最终一致性断言 `final_binding_matches_gate_tuple`**：writer join 后（无并发写）读取 `get_binding` 与 `lvmps_gate_get_versions`，要求 `view_epoch` 与 `constraint_version` 一致。它排除“版本节点/绑定真的丢失”被误归入快照重试耗尽；结合 64/64 确定性阶段视图 id 校验，确保分类不掩盖丢绑定或误放行。最终共 8 项 check（原 7 项 + 本项）。
5. 未修改任何确定性阶段的 `gate_changed/hook_version/missing_cov/gate_unstable` 为 0 的要求；未把 free-churn 的 `E_NOT_READY` 当成功（它单独计数、非 OK、必有 fault、零效果）。

## 5. 验证证据

### 5.1 最终测试压力复跑（final6 归档 85f461b0…，Makefile 同 flags 重编译到 /var/tmp/m10-flake-fixed/adv_fixed）

| 条件 | 通过/总数 | 失败 |
|---|---|---|
| 顺序（无额外负载） | **500/500** | 0 |
| `taskset -c 0` 单核 | **500/500** | 0 |
| 32 进程并行（重复批次） | **1024/1024** | 0 |
| 12 个 `yes>/dev/null` 忙循环 + 顺序 | **500/500** | 0 |
| 12 忙循环 + 32 进程并行 | **512/512** | 0 |
| 12 忙循环 + `taskset -c 0` 单核 | **300/300** | 0 |
| **合计** | **3336/3336** | **0** |

原始日志/汇总 JSON：`/var/tmp/m10-flake-stress/final-*.json`（不写入仓库，遵守写区）。每次 8/8 PASS、`passed=8 failed=0`，含新增 `final_binding_matches_gate_tuple`。

- 含 **未分类结果打印**的诊断构建（仅临时插桩到 /var/tmp，不在仓库）：最终版 12 忙循环 1000/1000 通过、单核+6 忙循环 300/300 通过，**无一条 `UNEXPECTED err=…`**（说明合法集合之外无其他 err/reason）。
- 分类覆盖前的中间版失败对照：在尚未分类 E_NOT_READY 时，12 忙循环 200 次失败 1 次、单核+12 忙循环 100 次失败 1 次，均 `bad=7, gate_changed/hook_version/missing=0`；插桩确认正是 `E_NOT_READY/NOT_READY @ lvmps_gate_admit.versions`（单 run 255 次），修复分类后同类场景 1500/1500 + 1000/1000 通过。说明分类是必要的，而不是把既有失败隐藏。

### 5.2 churn 仍然真正竞争（计数器诊断，仅临时构建）

对最终逻辑的计数打印版（/var/tmp，不提交）采集 20 次空闲 + 60 次 12 忙循环：

| 指标 | 空闲 20 run 范围 | 12 忙循环 60 run 范围 | 结论 |
|---|---|---|---|
| allow_phase / deny_phase | 恒 64 / 64 | 恒 64 / 64 | 确定性覆盖每次成立 |
| ok 总数（含确定性 allow 64） | 64..560 | 64..565 | churn 仍频繁 allow（churn ok 最高 501） |
| denied 总数（含确定性 deny 64） | 64..304 | 64..514 | churn 仍频繁 deny（churn denied 最高 450） |
| gch（E_CONSTRAINT_CHANGED） | 41..545 | 75..533 | 每次非零 |
| hver（E_UNJUDGED/VERSION_MISMATCH） | 29..227 | 0..300（59/60 非零） | 仍频繁版本过期 |
| missing_cov | 0 | 0（本 60 样本；原版/高压其它样本见过） | 合法 fail-closed 路径保留 |
| gate_unstable | 0 | 0..29（1/60 非零） | 高竞争下确实偶发，单列且守恒 |
| writer_ops | 512..15471 | 319..79932 | writer 全程运行，churn 未被同步成静态阶段 |

因此删除单 run 的 allow+deny 混合 liveness 期望并未削弱对抗强度；安全断言覆盖所有结果类型且比原测试更直接（view_id/report/calls/effects）。

### 5.3 构建集成

- final6 归档 85f461b0… 下用 Makefile 的 `V111_CFLAGS`（`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread`）+ `V111_TEST_INC`/`V111_TEST_DEFS`/`V111_TEST_LDFLAGS` 重编译通过，无警告。
- 全新 BUILD `make -j12 BUILD=/var/tmp/lv-mps-m10-flake4-20261220 v111-adversarial`：67/67 PASS，含 `adv_m1_constraint_concurrent_reinstall exit=0 (3ms)`；该 BUILD 的 lib 为当前 dirty 工作树产物 `98a6893f…b32`（非 final6；仅作构建集成证据）。最终版新增只读一致性 check 后在同 flags 下重编译并通过上述 3336 次压力；因 build lock 被其他 lane 的 `_v111_test` 占用，未再重跑全量 67 项——独立验证时以新冻结构建重跑为准。

## 6. 残余与限制（不冒充完成）

1. **可用性残余（非安全）**：有界 seqlock 重试在“writer 持锁更新被抢占 + 高压过订阅”下会耗尽并 fail-closed 为 `E_UNJUDGED/MISSING_COVERAGE`（constraint hook，64 次）或 `E_NOT_READY/NOT_READY`（gate 版本读，256 次）。本次在 12 忙循环下观察到单个 600-churn run 中最高 255 次 gate_unstable（总请求 728）；正常/32 路并行下为 0 或偶发。它不误放行、不执行 target、每拒绝一条 fault、统计守恒；但属于**尾延迟/可用性边界**，应登记为 M10 残余；若要减少高竞争下的拒绝，需另行提案/实现 lane（例如更合理重试/退避），本任务不改实现/头。
2. 原测试的旧失败证据（M0/M8）仍是历史事实，不删除；修复后的冻结与重签需由 lead/独立验证 lane 重新执行。M0 正式重签仍以新冻结为准。
3. 未做 TSan/未证明无限稳态；未改 `external/`、D13、旧树、公共头、Makefile、scripts、harness。未提交、未 push。

## 7. 变更文件与复跑命令

- 修改：`tests/v111/adversarial/adv_m1_constraint_concurrent_reinstall.c`（+277/-96；227→408 行）。新增：本报告。
- 临时构建/压力脚本在 WSL `/mnt/c/Users/xingg/Desktop/artex/.m10-flake-scratch/`、结果在 `/var/tmp/m10-flake-stress/`、`/var/tmp/m10-flake-fixed/`，均不属仓库交付。
- 独立复跑（新 BUILD 路径任意）：
  ```sh
  wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make -j12 BUILD=/var/tmp/<new-build> v111-adversarial'
  # 或单测压力（用上述 make 产物）：
  B=/var/tmp/<new-build>/v111
  export LVMPS_V111_KPLUG_DIR=$B/kplug
  for i in $(seq 1 500); do "$B/tests/adversarial/adv_m1_constraint_concurrent_reinstall" || break; done
  seq 1 1024 | xargs -P 32 -I{} "$B/tests/adversarial/adv_m1_constraint_concurrent_reinstall"
  taskset -c 0 "$B/tests/adversarial/adv_m1_constraint_concurrent_reinstall"
  ```
