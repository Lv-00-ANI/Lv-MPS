# M10 WP-08 独立验证计划与执行记录

- 任务：task-92；子代理 m10-assembly-verifier；写区：`audit/verification/v111/M10/wp08/**`、`tests/v111/independent/m10/wp08/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交。
- 依据：AGENTS.md、P-013（D3/D4/D7/D9）、`v111-m10-contract-review.md`（D-4/D-5）、`v111-m10-gap-plan.md`（C2、WP-08）、`v111-m10-decisions.md`、`include/lvmps/kernel/assembly.h`、M3 独立验证工具（README/oracle O3/m3_p03_assembly 等）、M4 独立 validation 夹具（公共 ABI）。
- oracle：见 `ORACLE.md`；不复制实现预期表/实现测试/旧 309。

## 独立探针与用例映射

| 探针 | 源 | 覆盖 |
|---|---|---|
| M10-WP08-P01 | `tests/v111/independent/m10/wp08/probes/wp08_p01_default_verify.c` | 默认 verifier 真实服务五维正例；报告各字段（TYPE 真实 pin/checker/view、AUTH 真实 M1 版本=2 非合成 1、DISPOSAL 未声明 N/A、MODE 实际 restricted、CONSTRAINT 真实编译）；auth_version 0 采用/非 0 精确/不符具名；stage1–9 成功；stage8 安装 view/binding/gate tuple 与真实观测一致；get_verification 存报/错误映射；stage9 发布；verify_admission 不写 tuple/view；上下文参数/未知 assembly/未验证 Cell。 |
| M10-WP08-P02 | `wp08_p02_default_negative.c` | TYPE：合法 pin、不存在版本目标（ABSENT/OUT_OF_SCOPE/MISSING_COVERAGE）、内容哈希不符、未注册 type_id、无 pin N/A。AUTH：缺失、域级显式 AuthBinding 但无本地 B、真实 M4 用户插件 AuthBinding READY/USER 标志、期望版本不符、代际不符、真实 200ms 到期→EXPIRED、真实 unbind_provider 撤销→AUTH_DENIED；corrupt/provider-unavailable 记 blocked。DISPOSAL：absent/显式默认/域回退/代际不符/corrupt/expired/revoked/plugin 可用/plugin provider 不可用/store 不可用/未声明 N/A。MODE：对 restricted Cell 声明 UNRESTRICTED 不符、真实 ModeGrant UNRESTRICTED 正例、撤销后 fail closed。CONSTRAINT：非法 allow entry compile 失败具名；连续 300 次有效 verify_admission 不得耗尽容量。stage8 真实默认 disposal + 用户 AuthBinding 安装 tuple。 |
| M10-WP08-P03 | `wp08_p03_stage9_atomic.c` | attempt1 九阶段完成发布 A + 旧 view/tuple；attempt2 auth_version 不符 stage8 具名失败，ABORTED、旧 view/tuple/A 保留、新实例未发布、失败报告可读、不可续跑；attempt3 两 admission stage8 都 READY 后 stage9 因第二 provider 非 RUNNING 失败，零 entry 发布、两 admission 的 view 与 gate tuple 均清除、旧版本保留、存储报告仍可读；attempt4 两 admission（第一 P1 已有旧版本且先安装，第二缺 auth 失败）回滚恢复旧 view 版本与 tuple 值、清第一本次新装 tuple/view、旧实例仍发布、两报告分别保留。 |
| M10-WP08-P04 | `wp08_p04_explicit_verifier.c` | 显式 verifier 合法全 READY、all_ready 双向重算、AUTH/Type/Disposal/Constraint 观测零或与期望不符拒绝、合法 N/A 判据（REQUIRED 清位+location）、未声明维谎报 READY 拒绝、AUTH/MODE/CONSTRAINT/已声明维 N/A 谎报全部 UNDECIDABLE 拒绝（含 N/A+非 OK 不升格）、结构畸形 E_INTERNAL、verifier 回调错误传播与 stage8 存储报告、stage8 用显式报告观测值写 tuple（含 disposal/type）、谎报 TYPE N/A stage8 拒、失败 attempt 保留旧 tuple。 |
| M10-WP08-P05 | `wp08_p05_verifier_config.c` | verifier api_version/struct_size/verify 非法 → E_INTERNAL/assembly.args 且无半配置；未配置时 verify_admission NOT_READY；之后合法配置成功并使用 verifier；二次 configure 拒绝 E_NOT_READY/assembly.phase。 |
| M10-WP08-P06 | `wp08_p06_m3_compat.c` | 旧 M3 风格请求（无 pin/无 disposal/显式 auth_version=真实 M1 观测/PROTOCOL_ONLY 与 slot 绑定）九阶段完成、gate tuple 真实 auth 版本非 1、type/disposal=0、报告 TYPE/DISPOSAL N/A、slot BOUND 且实例发布。 |
| M3-INDEPENDENT-P03（兼容说明，不计 WP-08 判定） | 既有 `tests/v111/independent/m3/probes/m3_p03_assembly.c` 未改动 | 记录其在 D-5 新语义下因 fixture 未给父 Cell 安装显式授权快照而在 stage3 fail closed；属旧探针 setup 过期，不计 WP-08 缺陷。 |

## 环境与命令

- 环境：WSL2 Ubuntu 22.04，GCC 11.4.0，Python 3.10.12，git HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`（dirty，快照构建）。
- 预检命令（每次全新快照 + 全新 BUILD `/var/tmp/lv-mps-m10-wp08-*-run`）：
```sh
wsl.exe -d Ubuntu -- python3 /mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py \
  --backend real-abi --source-root <snapshot-src> --build-root <private-build> --run-id <run-id>
```
- runner 先构建 `v111-build v111-cic v111-plugins`（真实 libcic + 23 kplug .so），再只用公共头编译六个 C 探针（whole-archive lib + libcic + -rdynamic + CPython embed flags + M4 独立夹具），逐个运行、解析 JSON 行、校验计数公式/预期>0/检查>0/退出码/超时/启动失败、写 append-only 证据；失败/超时/信号/启动失败绝不计成功拒绝。
- 证据目录：`runs/<run-id>/{result.json,summary.md,env.md,raw/*.log}`；raw 含 lib/kplug SHA、探针二进制/源码 SHA、编译/运行 stdout/stderr。

## 运行记录（append-only）

| run-id | 目的 | 后台版本 | 结果 |
|---|---|---|---|
| 20261220-wp08-preflight-01 | 首轮预检（快照） | 修复前 | fail：139 pass / 9 fail / 2 blocked（暴露 3 缺陷） |
| 20261220-wp08-preflight-02 | 首轮预检复核快照（含本探针源码；git dirty 记录修正） | 修复前 | fail：139 pass / 9 fail / 2 blocked |
| 20261220-wp08-precheck-r2-01 | m10-assembly r2 修复后首轮诊断复验 | 修复后 | P03 27/27、P02 45 pass/2 blocked；P04/P05 探针 oracle 仍按旧“强制 N/A”/全 N/A verifier 断言，2 fail 为探针过时假设 |
| 20261220-wp08-precheck-r2-02 | 更新 P04/P05 oracle 到 r2 严格 N/A 语义后的完整复验 | 修复后 | 149 pass / 0 fail / 2 blocked（仅 C9 不可注入子项 blocked） |
| 20261220-wp08-signoff-final6-01 | final6 首次 signoff 尝试（被外部超时中断，空目录） | final6 冻结 | 中断/无证据 |
| 20261220-wp08-signoff-final6-02 | final6 signoff 尝试（tar 快照 cwd 构建） | final6 冻结 | fail：源码同但 DWARF comp_dir 不同致 25 项 SHA 不匹配；不用于 signoff |
| 20261220-wp08-signoff-final6-03 | final6 signoff 尝试（冻结源码 cwd 构建，并发 lock 超时） | final6 冻结 | blocked：build rc=2 锁超时；不用于 signoff |
| 20261220-wp08-signoff-final6-04 | **final6 正式 signoff（冻结源码 cwd 全新 BUILD + 25 项 SHA 校验）** | final6 冻结 | **pass 声明范围：149 pass / 0 fail / 2 blocked(C9)；25/25 fresh & frozen SHA matched** |

## 状态与冻结

- 正式 signoff 已完成于 `runs/20261220-wp08-signoff-final6-04`（见 `SIGNOFF.md`）；25 项冻结 SHA 本 run 全新 BUILD 与 lead 冻结 BUILD 均 25/25 匹配；WP-08 声明范围 149 pass + 2 blocked(C9)。
- 每个 run 独立目录、只增不改；旧 run 保留。