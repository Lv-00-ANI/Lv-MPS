# WP-06 验证计划与预检/冻结流程（task-95）

## 1 范围与写区

- 任务：task-95（M10.WP06V gate-origin 全字段 fault observer 独立验证，C1，L0-M10-02）。
- 唯一写区：`audit/verification/v111/M10/wp06/**`、`tests/v111/independent/m10/wp06/**`。
- 只读：`include/lvmps/**`、`src/v111/**`、`tests/v111/{unit,negative,adversarial}/**`、`Makefile`。
- 未修改实现/公共头/Makefile/旧树/`external/`/D13；未提交/推送。

## 2 输入阅读（开工前）

已读：`AGENTS.md`；`docs/proposals/P-013-v111-architecture-contract.md`；
`audit/implementation/v111-m10-contract-review.md`（D-2/D-3 等）；
`audit/implementation/v111-m10-contract-report.md` C1 节；
`audit/implementation/v111-m10-gap-plan.md` §4 C1、§7 WP-06；
`audit/implementation/v111-m10-decisions.md`（C1、L0-M10-02）；
`audit/implementation/v111-m10-wp06-report.md`（实现侧声明，仅作材料，不作 oracle）；
`include/lvmps/kernel/{fault,gate}.h` 冻结公共头；
`audit/verification/v111/M6a/oracle/O5-fault-v2-report-ingest.md` 与
`tests/v111/independent/m6a/{probes/m6a_probe_common.*,probes/m6a_model.*}`（独立验证模式参考）；
`tests/v111/independent/m10/wp11-12/probes/m10_fx.*`（公共 ABI 夹具模式参考）。

## 3 独立探针设计

- P01 `wp06_p01_gate_observer.c`（仅公共头）：覆盖 O1–O5。包含：
  create 非法 observer（api/size/observe NULL）无 arena 增长；observer 结构拷贝后改写
  调用方副本/加用户 hook 不能抑制；CHECK/AUTH/DISPOSAL 决定 hook 拒绝全字段；
  缺必需 CHECK/AUTH/DISPOSAL 的 L0-M10-02 类别与 reason/detail；mode 违规；
  结构非法 mode/op；版本不匹配；无效 subject 不产事实；在途 op 存在时拒绝的
  affected_inflight；恶意 observer（改 fact/伪造 out_diag/返回 OK 或错误）；
  UNKNOWN 全字段/指针拷贝/幂等/冲突/两在途/新鲜事实；NULL/非 NULL 失败最小回退、
  observer 恢复、UNKNOWN 回退、最小日志满 FAULT_UNRECORDED（拒绝与 UNKNOWN）；
  4 stats 与最小记录不变；observer 回调内采样 stats；双线程锁外回调证明。
- P02 `wp06_p02_bridge_capacity.c`（公共 fault/gate 契约 + 内部 host 适配器头）：
  公共 `ops->emit` observer 注入（无预留满→最小回退）；真实
  `lvmps_gate_fault_bridge_open/init/inject` + gate；普通 emit 占满普通容量后
  gate 用预留槽成功，append_audit 也不能占预留；事实/审计双边界、超预留、参数、
  晚配置、外来 ops、NULL 参数；服务内全字段 fact、audit、report_status；
  `ingest_minimal` 空日志 no-op 与不覆盖全字段；桥后成功热路径不调 observer。
- P03 `wp06_p03_hotpath.c`（仅公共头 + `--wrap`）：128 次成功 admit+finish，
  有/无 observer 差分 clock_gettime、pthread_mutex_lock/unlock、malloc/calloc/
  realloc/free 以及 arena 用量；observer 调用数与最小日志计数。
- P04 `scripts/static_surface_probe.py`：公共头常量/结构/4 stats 字段；无
  observer/fault 变更 API；observer 非 hook kind；bridge 不在公共头；导出符号；
  探针 ASCII。
- runner `scripts/run_all.py`：全新 BUILD、新 run-id、编译、运行、解析 JSONL、
  校验计数公式/退出码；signoff 校验 lead 25 项冻结 SHA。

## 4 预检记录（final6 冻结前）

- 预检使用 dirty 工作区与 `/var/tmp/lv-mps-m10-wp06v-pre`，**不作为 signoff**。
- 首轮草稿暴露均为探针自身缺陷，已修正（不是实现缺陷，不报实现方）：
  1. 非法 observer create 测试未把 `cfg.fault_observer` 指向被破坏副本；
  2. A/B 组 hook context 生命周期或首次 admission 后再 `add_hook`（契约仅允许首次
     admission 前注册），改为全量前置注册并保持 ctx 存活；
  3. F3 未把 CHECK hook 切回 LEGAL，导致 UNKNOWN 路径未被走到；
  4. H1/H2 并发证明中等待条件写成主线程返回后置位，改为等待另一线程 done；
     H1 另一线程被同一拒绝 hook 拦截，改为无 hook 的模式违规拒绝；
  5. P02 取错第一事实的 op 对照（应为第一请求 op，不是第二请求）；
  6. 若干 stats 详情实参在 stats 调用前被求值（C 参数求值顺序未指定），改为
     先 `lvmps_gate_stats` 再 `wp06_check`；F3 预期 finished 误写 2（应为 1）。
- 修正后 dirty 预检（`/var/tmp/lv-mps-m10-wp06v-pre`）：P01 143/143、P02 77/77、
  P03 13/13；P04 在 final6 产物上 15/15。**truncated 事故**：预检期间一次整文件
  读取/重写把 P01 尾部截断，已按原探针设计恢复并复跑全部 143 项通过；未影响实现树。
- 预检未发现已确认实现缺陷。

## 5 冻结 signoff 流程（final6）

1. lead 给出 `audit/verification/v111/M10/freeze-sha-final6.txt`（25 项：lib、libcic、
   23 kplug）与 all-green 日志；所有实现 lane 停写。
2. `run_all.py --mode signoff` 要求给定的 BUILD 目录不存在（全新），新建
   `runs/<run-id>/`（run-id 不存在）。
3. 从当前树全新构建 `v111-build v111-cic v111-plugins`；计算本次 BUILD 的 25 项
   SHA 与冻结文件 25 项 SHA，逐项比对；同时校验冻结路径文件自身哈希；不一致即失败。
4. 编译/运行 P01–P04，解析 JSONL，校验 exit=0、summary verdict=pass、failures=0、
   blocked=0、expected==checked、cases==expected、passes==len(cases)。
5. 写 `result.json`/`summary.md`/`env.md`/`raw/*.log`；`overall_pass` 为判定权威。

## 6 残余与边界

- 不关闭 MPS-52 整项/G 门；真实用户 `.so` 处置插件联调归 WP-16；断电/崩溃/耐久归
  对应 WP/U3；U9 性能预算不宣称。
- V-WP06-01（非阻塞解释）：`gate.h` 正文 "Observer failure/unavailability" 段同时
  列出 `fault_minimal_fallbacks++` 与 `fault_observer_failures++`，而 `lv_gate_stats`
  字段注释写 `fault_observer_failures` = "observer returned non-LV_OK"。
  实现与独立 oracle 采用字段注释：NULL observer = 显式最小回退（`minimal_fallbacks++`、
  diag FALLBACK_USED），`observer_failures` 仅对非 NULL 返回非 LV_OK 递增。
  建议 lead 记 L0 澄清，不改冻结头/实现。
- R-WP06-02（残余）：M0 最小日志 fault_id 与 M6a 服务 fault_id 各自从 1 编号；
  `ingest_minimal` 按 fault_id 幂等，可能跳过与已有全字段事实同 id 的最小回退记录
  （要求“不覆盖全字段”成立）。需要后续跨源 id/对账设计，不属 C1 本次判定。
- P02 以内部 host 适配器头驱动真实桥；内部头不属于公共 ABI，不宣称其为公共观察面。
- 热路径 wrap 仅对成功 admit+finish；失败路径成本另由 P01/P02 的并发/容量/回退
  行为与 `observer_outside_lock` 覆盖，不以此宣称 U9 预算。
