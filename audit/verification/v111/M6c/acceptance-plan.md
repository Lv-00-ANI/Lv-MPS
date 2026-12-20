# M6c 独立验证验收计划（M6c.V / task-65）

| 项 | 内容 |
|---|---|
| 验证代理 | m6c-verifier（独立于 m6c-update / m6c-host 实现 lane 与 m6c-contract 契约 lane） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M6c 切片：内核更新/自举（A0–A3、A2 旧规则契约、候选规则 commit 前不生效、禁止自证、A3 拒 IDENTICAL/VERSION_ONLY、由实际依赖决定的兼容自举、commit CAS、旧代保留、rollback 新代、retire hold 阻止旧材料 release）；Stage-0 监督（控制代唯一/单调、重启先 fence 旧控制、worker/isolated spawn 拒绝与无静默降级）；跨进程通道（Unix 域套接字、LVMPS-XF 帧、SCM_RIGHTS、共享内存权限/撤销/世代）、远程四态（发送≠执行、UNKNOWN≠零效果）、最小授权证明、控制代交接 6 步、元进程重建 6 步（ALIVE/LOST/UNVERIFIABLE、存活不重跑、pending 不盲重放、takeover list 完整性）；信任/隔离两轴（不验签、实际隔离）。MPS-12/19/31/48/49/51 的 **M6c 切片**，不关闭整项或 G 门。 |
| 状态 | **正式 real-abi signoff 通过（M6c 切片，M10 final6 冻结，2026-12-20）**：run `20261220-m6cv-final6-signoff-01`、全新 BUILD `/var/tmp/lv-mps-m6cv-p06-signoff`；P01–P08 全 pass（219/219：P01 22、P02 27、P03 v2 56、P04 22、P05 49、P06 23、P07 10、P08 10）、EU1–EU10 全 pass、MPS-12/19/31/48/49/51 的 M6c 切片全 pass；25/25 SHA 与 final6 冻结一致；HEAD 4963737b… clean、tree_hash e3b0c44298fc1c14。不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成。 |
| 权威 | D13 v1.11 §5.3、§10.4/§10.6、§11.2–11.3、§13、§18.2、附录 C MPS-12/19/31/48/49/51；P-013 D4/D5/D6；T5；lead 裁定 D-1–D-13（`audit/implementation/v111-m6c-contract-review.md`）；冻结 4 头 `include/lvmps/kernel/{update,process,host,trust}.h` 及其传递依赖头（store/git/image/artifact/retire/binding/recovery/channel/common 等）。 |
| 写区 | `audit/verification/v111/M6c/**`、`tests/v111/independent/m6c/**`。不改实现/公共头/Makefile/旧树/external/D13；不提交。 |
| 实现输入（仅作事实材料，不作 oracle） | `audit/implementation/v111-m6c-contract-report.md`、`v111-m6c-update-report.md`、m6c-host 报告（落盘中）；实现 lane 的单元/负例测试只用于了解 documented 构造入口，不读其预期表、不复用其断言。 |
| 独立性 | 探针只 include `include/lvmps/**` 公共头与探针本地头；不 include `src/v111/internal/**`，不 include 实现测试头，不读旧 expected.json / 旧 309。FNV-1a 64、SHA-256 装载摘要、A2 `contract_hash`、`artifact_set_digest`、takeover-list 摘要、git 提交/树核对由探针侧 `m6cv_model.[ch]` 独立实现。断言来自 D13/T5/冻结头/本计划 oracle。 |
| 独立工具 | 私有 BUILD、探针二进制、临时 store/git/artifact/socket/进程 scratch 全部在 `/var/tmp`（`lvmps-m6cv-*`），不向仓库写构建产物；仅证据写入本写区。 |

## 0 独立性声明与预对接事实

- 实现 lane 状态（2026-12-19 11:22 观察）：m6c-update（task-61）报告称实现 + 定向自测完成；m6c-host（task-62）进行中，`src/v111/kernel/{host,process}/`、`src/v111/host/trust.c`、`src/v111/plugins/initial/kplug_control.c` 正在落盘。**本阶段不跑真实 ABI 验收**；只做语法/独立编译/规划自检（planning，非验收）。
- 公共头已由 lead 冻结（4 头 + 52 头组合/独立 C17 -Werror 编译 PASS；M0 契约 lane 统一整合入口矩阵）。探针按冻结头编写，若实现与此冲突，以头为契约并登记偏差。
- 已知实现自报限制（待独立复核，不计通过也不先认定失败）：update lane 的 A1 只做 staged 结构/预算自检，未启动候选真实代码/插件装载（§5 未覆盖 U-A1 登记）；commit unknown 未经故障注入实跑；retire hold 对细粒度 type_pin 选择器可能不命中。
- 探针获取服务入口：`lvmps_control_ops_v1()`（`LVMPS_CONTROL_OPS_SYMBOL`，lib 导出）；`lvmps_boot_update_ops_v1()` 经 `dlopen` 真实 `kplug_boot_update.so` 并 init 后取表（init 前/ fini 后 NULL 失败关闭本身在 P03 先验证）；`lvmps_store_ops_v1()`；artifact 经 `lvmps_artifact_provider_open/close`；git 走 `lvmps_git_*` 公共函数；retire guard 经 `lvmps_retire_guard_service_create/destroy` 与 `lvmps_retire_guard_ops_v1`。

## 1 判定语汇与失败分类

- **正例通过**：返回 `LV_OK` 且公开可观察结果（attempt/generation/txn 字段、状态/代数、git commit/树、store 记录、文件字节/digest、进程记录、fd 可读性）满足 oracle。
- **负例通过**：同时满足 (a) 返回非 `LV_OK` 且 `status` 精确等于 oracle 期望；(b) `reason` 精确等于 oracle（头内明列等价映射除外）；(c) `diag.detail` 精确匹配 oracle 的稳定 token；(d) 无副作用（attempt/active generation/git tip/store 记录/进程表/发布代数与调用前一致，或按 oracle 明列的 fail-closed 中间态）；(e) 非超时/信号/启动失败/编译失败。
- **阻断（blocked）**：ops 符号缺失、依赖服务未就绪、实现文件尚未落盘。`blocked` 永不计 pass；planning 永不计验收。
- **失败**：oracle 不符、错误三元组不符、副作用残留、计数公式不平、零判据、空检查、把 unknown 当完成/把 ACCEPTED 当 EXECUTED/把未签当已验/把 blocked 当通过。
- **运行器后置校验**：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`，无超时/信号/启动错误，否则强制 fail；pass 时 rc 必须为 0。
- **计分**：一个"检查点"= 一条具名 oracle 断言；只有在探针对真实 ABI 执行并得到结果后计数。实现自测的 57 checks、旧 309 项均不计入。

## 2 验收单元（EU）与 MPS 切片

| EU | 内容 | 探针 |
|---|---|---|
| EU1 信任/隔离两轴、不验签、实际隔离 | 受限/非受限与 trust_class/isolation_form 独立；trust 不由 mode/签名/语言/来源推断（decision 对应 inferred 字段恒 0、lower_layer_signature_verified 恒 0）；untrusted 同进程/托管进程/受限能力拒绝；UNRESTRICTED 不能顶替隔离（mode_trust_conflation）；独立/隔离进程需最小 OS 权限 + 实际 enforced 资源入口（observed_only/未实际强制→拒）；anchor 缺失/过期/不匹配拒绝；声明与核验责任记录；dev 强制无签名，release 签名引用存在≠已验；需验签而缺证据→拒；不静默降级 | P01、P09 |
| EU2 跨进程通道 / SCM_RIGHTS / 发送≠执行 | 真实 Unix 域套接字 listen/connect/accept；accept 的 peer 身份来自 OS 凭据（SO_PEERCRED）与注册事实；帧字段/负载往返、帧版本/codec/超大负载/过期 deadline/伪造 sender 声明拒绝且零入队；SCM_RIGHTS 描述符随帧原子传递，接收 fd 可读且 inode 一致；接收容量不足关闭全部已收 fd 并显式失败（不静默截断）；空接收 NOT_READY；close 语义；fork 子进程真实对端 | P02、P09 |
| EU3 远程四态 / 最小授权证明 / shm | face 仅慢路径且要求证明；proof 为 holder-bound、单操作/有限期、不可转移（换 sender 身份/目标代/过期/重复使用/已结算→拒绝或 replay 标记）；valid 仍必须本地重新过门（must_revalidate_gate 恒 1）；face_call 返回 ACCEPTED≠EXECUTED；ACCEPTED→结算后 query_call 见 EXECUTED+receipt；重复 op 不二次执行；UNKNOWN 的 effect_state=2 且责任保留，不报零效果；shm grant 权限/世代/owner/target 校验、READ 不写、WRITE 可写、revoke 后拒绝新 attach/使用且不回收已读字节、越界 offset/size 拒绝、永不 execute | P02、P05、P09 |
| EU4 控制代唯一/交接 6 步/重建 6 步 | 控制代持久、单调、不复用；同一时刻至多一个已发布控制代；handover prepare→inner_stable→transfer→switch→release 严格顺序，未确认不推进，switch 为唯一发布点，abort 仅 switch 前且保留旧代有效（不复活被失效的旧代）；switch 后旧代命令被拒（control.old_generation）、新代命令被接受、endpoint/holder 不匹配拒绝；rebuild begin 先 fence 旧代（无隔离证明拒绝、旧命令立即被拒、新代未 publish 前被拒）；classify 计数 ALIVE/LOST/UNVERIFIABLE 与 takeover list 一致；takeover list 缺失/不完整/摘要不合→不发布；ALIVE 不重启/不重发（只读分类，不产生新独占权）；只有 LOST 记录 reauthorized；UNVERIFIABLE 无独占权且 blocked；pending 只读对账不重放；report ISOLATED→拒绝发布；INCOMPLETE/BLOCKED 仅在 ALLOW_BLOCKED_AFFECTED 下发布且 affected blocked；kernel_bindings_changed 恒 0；old_command_accepts 在 fence/switch 后恒 0；old_command_rejects 递增 | P05、P06、P09 |
| EU5 A0–A3 / A2 旧规则契约 / 禁止自证 | A2 `contract_hash` 与 `artifact_set_digest` 用独立模型复算后与实现输出一致；candidate 自带更宽松契约/新规则代自证→update.self_approval 且不评估任何项；候选 new_rules 仅作安装输入，A0–A3 输出的 `validated_rule_generation`/`validated_kernel_auth_ref` 始终为捕获的旧/当前值，`candidate_rules_active` 恒 0；检查顺序 A0→A1→A2→A3，乱序 update.check_order；A0 制品摘要/机制支持/部署准入；A1 预算不足/耗尽 update.a1_budget、无部分通过；A2 required 项缺失/不符/不可判定拒绝；A3：`old_product_verified` 必须为 1、旧代引用必须匹配，未声明观察面差异不能建立实质差异，缺摘要/不可核验→UNDECIDABLE，逐字节复制→IDENTICAL/update.a3_copy，仅版本元数据→VERSION_ONLY/update.a3_version_only，合法正例由声明内容面实质差异通过——并以单点变异（同一旧代、仅一个声明面改变）作对照 | P03、P09 |
| EU6 commit CAS / 旧代保留 / rollback 新代 / retire hold release | commit 要求 A0–A3 全通过且 compat=COMPATIBLE；CAS 三元组（expected_old_generation/rule_generation/kernel_auth_ref）不匹配精确拒绝且 git tip 不前进；候选规则被他人提前安装→update.candidate_rules_active 拒绝；COMMITTED 前 `candidate_rules_active=0`（attempt 与各 check 结果）、COMMITTED 后为 1；commit 后 abort 被拒 update.abort_after_commit；commit 成功产生新 ACTIVE 代，旧代为 RETAINED 且旧 commit 可达；rollback 生成 **新** generation + **新** commit（parent=当前 tip，树=目标代），`history_rewritten=0`，被替换代保留为 ROLLED_BACK/RETAINED；release_old 无独立服务/责任完整证据→update.old_release_blocked 且状态不变；旧代 kernel-auth/base types/checkers 仍有 live retire hold→update.old_refs_live（用真实 retire guard 登记 hold，经公开 API 核对命中，不以实现的聚合 hash 选择器为准）；hold 解除后满足证据才可 RETIRED，历史保留；重复释放拒绝；跨服务重开状态恢复一致 | P03、P09 |
| EU7 兼容自举由实际依赖决定（MPS-31 切片） | 大版本跳跃但机制/ABI/codec/format/schema/能力/模式/manifest 均实际兼容→COMPATIBLE（version_only_used=0，jump_versions 仅信息位）；仅版本号接近而机制缺失/ABI 或 codec 不等/能力缺失/模式不兼容→INCOMPATIBLE 且 first_failure/状态/原因映射具体；不可判定→UNDECIDABLE 拒绝；不兼容但有显式 migration_plan_ref→MIGRATION_REQUIRED（LV_OK 决策、不自动执行）；无迁移计划的硬失败非 LV_OK；required mechanisms 不被当前支持必须拒（不能仅凭版本号） | P03、P09 |
| EU8 Stage-0 监督 / 控制代唯一 / 重启先 fence / spawn 拒绝 | host create 校验 operator anchor 与自身部署；`allocate_control_generation` 经 kplug.control 持久单调递增、不复用；start_control 仅 CONTROL_INITIAL、已运行/重复启动拒绝 host.control_running；控制代未分配/陈旧→拒绝；restart_control 先终止并确认旧控制进程失效（SIGKILL 后可确认）再分配新代与拉起新控制，旧 pid 已不在（kill(pid,0)!=0）；新代 > 旧代且不复用；旧控制仍存活且无法确认时不得产生第二个有效控制（host.old_control_unconfirmed 或先完成 fence）；陈旧显式 generation 在 fence 前被拒（host.control_gen）且当前控制未被误杀；worker spawn 验证制品摘要/部署（缺失/不符/未验→拒）；untrusted/ISOLATED_WORKER 无实际隔离→拒绝且无 RUNNING 记录、子进程被终止（不静默降级为同进程）；trusted/worker 正常运行与受控退出；stop 不谎报未停机 | P04、P09 |
| EU9 静态面/独立性/无假通过/运行器自检 | 探针只 include 公共头与本地头；不 include 内部头/实现测试/旧树；不读旧 309/expected.json；MPS/EU 映射诚实（只 M6c 切片、不关闭整项/G 门）；未执行/blocked 不计通过；运行器计数公式、超时/信号、编译失败、零判据、假通过自检；证据 append-only；依赖登记覆盖实际引用 | P07、P08 |
| EU10 证据与依赖（MPS-18/49 切片） | 每项 run 记录环境、HEAD/tree、lib/kplug SHA、命令、退出码、时间；外部依赖（git CLI、POSIX socket/SCM_RIGHTS/pipe、/proc、/bin/sleep、WSL 内核、seccomp/cgroup/namespace 可用性、未做的真实 GitHub/签名/断电）登记；前提移除（如无隔离能力）使对应结论失效 | P07、P08、dependency-registry.md |

MPS 切片映射（仅 M6c 切片；不关闭任何 MPS 整项或 G 门）：

| MPS | M6c 切片 | 探针 |
|---|---|---|
| MPS-12（控制进程与实例可分离） | 唯一控制代单调/不复活；handover 6 步单发布点；rebuild 先 fence 旧控制再发布新代；旧控制指令被拒；ALIVE 存活实例不重跑不重授；真实进程级 start/fence/restart（/bin/sleep 控制子进程） | P04、P05、P06、P09 |
| MPS-19（自举旧规则检验/禁止自证） | 旧/当前规则与内核授权在 stage 前捕获；候选 new_rules 仅输入；A2 旧契约篡改→self_approval；A0–A3 candidate_rules_active 恒 0；提交后生效；失败/abort 保留旧代；A3 拒逐字节复制/仅版本；初始根由 operator anchor + active_rules 声明 | P03、P09 |
| MPS-31（任意兼容版本自举） | 由实际机制/ABI/codec/format/schema/能力/模式/manifest 决定；跳版本合法通过、仅版本号不符/相近不能决定；不可兼容需显式迁移或拒绝 | P03、P09 |
| MPS-48（元进程重建与恢复绑定） | rebuild fence/classify ALIVE/LOST/UNVERIFIABLE；ALIVE 不重启不重发；LOST 才记录 reauthorized（经正常门，不复活旧任务授权）；UNVERIFIABLE 不发独占权、blocked；takeover list 完整性；pending 只读对账不重放；缺失绑定阻断不默认放行；kernel_bindings_changed=0；不改变内核绑定 | P05、P06、P09 |
| MPS-49（启动顺序/故障默认/插件替换） | host 监督 Stage-0 与控制进程分离；控制代唯一/先 fence；控制失败重启不复活旧临时授权不重跑存活；worker/isolated spawn 拒绝与无静默降级；trust 两轴不推断；用户授权插件失效不进默认授权由 M4/M3/M6a 证据覆盖，本切片仅接口交叉引用 | P01、P04、P09 |
| MPS-51（受限/非受限两模式与显式授予） | 模式轴与信任/隔离轴独立（非受限≠可信/已隔离；受限≠已隔离）；信任不因 mode/语言/来源/签名成立；untrusted 必独立进程+最小 OS 权限+实际 enforced 资源入口；未达到拒绝装载；模式不因隔离部署自动升级（deployment.mode_axis 只记录、不推导 trust/isolation） | P01、P04、P09 |

## 3 探针清单（real ABI，C + py）

| 探针 | 源 | oracle | 说明 |
|---|---|---|---|
| M6c-P01 | probes/m6cv_p01_trust.c | O3 | trust/isolation 两轴/不验签/实际隔离/anchor/签名责任矩阵（纯公共 API，真实 `lvmps_deployment_*`） |
| M6c-P02 | probes/m6cv_p02_xproc.c | O4 | 真实 Unix socket 通道、帧往返、SCM_RIGHTS、容量不足关闭 fd、sender 身份/过期/超大拒绝、fork 真实对端 |
| M6c-P03 | probes/m6cv_p03_update.c | O1/O2 | boot_update 经真实 kplug dlopen/init；A2/A3/独立哈希复算/自证拒绝/检查顺序/commit CAS/旧代保留/rollback 新代/abort 后拒/retire hold 阻止 release/重复释放；兼容自举矩阵 |
| M6c-P04 | probes/m6cv_p04_host.c | O6 | Stage-0 host + kplug.control + 真实 /bin/sleep 控制/worker 进程：控制代唯一单调、重复启动拒、kill 后 restart 先 fence 再分配新代、陈旧代拒绝不误杀、worker 制品校验、未隔离/不可信 spawn 拒绝且无 RUNNING |
| M6c-P05 | probes/m6cv_p05_control.c | O4/O5 | kplug.control：代分配/单发布；远程 face、holder-bound proof、ACCEPTED→EXECUTED/UNKNOWN 四态、重复 op；shm 权限/撤销/世代；handover 6 步与 abort、旧代命令拒绝；rebuild begin fence/classify/publish 前置（不依赖 recovery 的部分） |
| M6c-P06 | probes/m6cv_p06_rebuild.c | O5 | rebuild 的 recovery 结合面（若 recovery 公共入口可用）：takeover list 完整性、ISOLATED 不发布、INCOMPLETE 仅 ALLOW_BLOCKED_AFFECTED、pending 不重放、kernel_bindings_changed=0；不可构造则显式记 blocked 并登记未覆盖 |
| M6c-P07 | scripts/static_surface_probe.py | O7 | 静态公共面/独立性/范围/旧证据排除/oracle 来源/依赖登记（S1–S12） |
| M6c-P08 | scripts/runner_selftest.py | O7 | 运行器计数/判定/假通过自检（R1–R8） |

探针夹具：`probes/m6cv_probe_common.[ch]`（JSONL 用例/摘要/计数公式）；`probes/m6cv_model.[ch]`（独立 FNV-1a 64、SHA-256 装载摘要、A2 contract_hash、artifact_set_digest、takeover digest、文件摘要、/proc starttime）；`probes/m6cv_fixture.[ch]`（/var/tmp scratch、真实 store/artifact/git/arena/CellCore/retire guard、trust anchor/部署/规则/契约/candidate 构造、update ops dlopen/init、错误三元组 helper）。

## 4 运行与证据

```sh
# 语法与静态（不验收）
bash tests/v111/independent/m6c/scripts/syntax_check.sh
python3 tests/v111/independent/m6c/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6cv-plan
# 真实 ABI（仅两 lane 停写 + lead 冻结通知后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m6cv/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6c/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6cv
```

证据目录：`audit/verification/v111/M6c/runs/<timestamp>-<head>-<dirtyhash>-<backend>-<NN>/`，含 `env.md`、`result.json`、`summary.md`、`raw/*.log`。run 目录只增不覆盖；planning 与 dry 运行保留并明确标为非验收。signoff 需 lead 冻结清单：两 lane 停写、HEAD/tree、liblvmps_v111.a/liblvmps_cic.a/相关 kplug（含 kplug_boot_update.so、kplug_control.so）SHA-256 逐项比对。

## 5 未覆盖与显式限制（不冒充完成）

- **U-A1 候选真实执行**：冻结 `update.h` 的 A1 请求只含 attempt/预算/staging_path，无 loader/CellCore/隔离执行器参数；实现自报 A1 为有界 staged 结构/预算自检。本验证只能验证 A1 的接口契约（预算、顺序、拒绝、无候选规则生效）；"在隔离暂存中真实启动候选并自检" 记为未覆盖/需契约变更，不计 MPS-19 A1 全量满足。
- **U-UNKNOWN commit**：commit 结果未知路径需故障注入（store sync 失败/git I/O 中途失败）；若公共 ABI 无注入点则不伪造通过，登记未覆盖，可在 P03 以既有失败注入接口（store 环境开关/只读目录）尝试；未实际观察到则不计。
- **U-REBUILD-FULL（M10 重开后已覆盖，dry run 待签收）**：P06 现用真实 Stage-0 boot 夹具取得真实 type_system + 真实 store snapshot/bindings/registration + 真实 lv_recovery_ops，覆盖 begin→classify→recover→publish→finish 与 BLOCKED/INCOMPLETE 发布门、ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、拒绝路径。**U-REBUILD-ISOLATED**：经 lv_control_step→rebuild_recover 的真实 recovery 不能产生 ISOLATED（control 不传 materials/txns；M6b 已证快照重导出 mismatch 不能仅由公共 ABI 构造），发布门 ISOLATED 分支以公共 lv_recovery_ops 表注入真实形状 report.state=ISOLATED 验证（case 明确标注 injected），不冒称真实 recovery 输出；真实 recovery 的 ISOLATED 语义归 M6b 证据。
- **U-ISOLATION-OS**：真实 seccomp/cgroup/namespace/uid 降权依赖 WSL 环境能力；P04 验证的是实现实际强制/拒绝的公开可观察结果（无实际强制→REFUSE、无 RUNNING 记录、子进程终止），不证明任意内核上的隔离强度；未实际应用的内核控制不宣称。
- **U-SIGNATURE**：底层不验签；真实 GitHub Releases、密钥与签名校验（U2/U4）不在本地验证范围；只验证"存在签名引用/锚点不构成已验、lower_layer_signature_verified=0、验签责任显式、需验签缺证据拒绝"。
- **U-POWER/PERF**：断电耐久（U3）、并发压力/TSan/热路径性能（M8）不在 M6c；探针为单进程确定性黑盒加有限 fork/子进程。
- **U-OTHER-GATES**：M2 类型语义/CIC、M3 生命周期、M4 授权、M5 依赖视图、M6a 效果/outbox、M6b 存储/恢复自身正确性不重新证明；M6c 仅验证 u5 的交叉界面（update 捕获旧规则、rebuild 分类输入与只读对账、release 的 retire hold）。
- **旧证据**：旧 309 项、旧 expected.json、实现方自测 57 checks、实现内部测试断言不计入 M6c 计数与通过。
- **真实跨机分布式**：不承诺、不在范围（D13 §11.2）；仅同机 Unix 域套接字/SCM_RIGHTS/shm。

## 6 歧义、裁定请求与观察点（实现对接）

| 编号 | 问题 | 本计划暂定 oracle | 状态 |
|---|---|---|---|
| Q-M6c-01 | A2 `contract_hash` 排序：按 `item_id` 字节序升序，`str` = u32 len + bytes，digest 40B 小端 | 独立模型按头注释复算；若实现不同，头注释为准并登记偏差 | 待 real-abi 核对 |
| Q-M6c-02 | `artifact_set_digest`：按 name 字节序排序的 (str name || digest) FNV-1a 64，count 为 u32 | 同上 | 待 real-abi 核对 |
| Q-M6c-03 | A3 初始引导（old_generation=0）basis 须与 active_rules.image_commit 对应；正常升级须匹配 RETAINED 旧代 image/digest | 正例从初始引导开始；旧代匹配以 generation 为据 | 待 real-abi 核对 |
| Q-M6c-04 | release_old 的"独立服务/责任完整"仅由请求两个 evidence 字段非空表达（冻结头形状），无两阶段先置位 API | 只验证：无证据拒、有直播 hold 拒、解除后放行、历史保留；两阶段证明语义记为接口限制 | 登记 |
| Q-M6c-05 | retire hold 命中：实现按聚合 provider hash/type content hash 查询；若测试用更细粒度 type_pin 登记，按实现报告提示以实际 hold 记录核对 | 探针以公开 retire guard API 登记旧 kernel-auth provider 与 base types/checkers 的 hold，并核对 release 被拒；不以实现内部选择器反推 | 待 real-abi 核对 |
| Q-M6c-06 | takeover_list_digest 具体编码由实现版本化；公共头只给语义摘要 | 探针用自身摘要算法传非零值，服务须校验 list_ref/digest 非零与完整性；不把特定编码当 oracle | 登记 |
| Q-M6c-07 | A3 "单点变异对照" 候选选择 | 同一旧代/同一 basis，仅把声明内容面的候选摘要改一处使差异（或从相等改成不等），验证相等→IDENTICAL、单点变异→SUBSTANTIVE；不依赖实现预期 | 待 real-abi 核对 |
| Q-M6c-08 | host `restart_control` 对存活旧控制：先 fence 再分配/拉起（头注释）；实现自测断言新代 = 旧代+2（中间可能另一次分配） | 只断言新代 > 旧代、不复用、旧 pid 终止、无双重有效控制；不断言具体数值 | 待 real-abi 核对 |
| Q-M6c-09 | spawn 参数：path/argv 使用系统 `/bin/sleep` 与 /bin/true，摘要由探针独立 SHA-256 计算 | 依赖 /bin/sleep 存在性与 /proc/stat starttime（Linux） | 登记外部依赖 |
| Q-M6c-10 | 控制代 publish 的初始值：allocate 后首个代是否立即 published | 独立观察 get_control.published 与 authorize_command 结果，不假定实现内部；oracle 为"任一时刻至多一个已发布代，旧代在 switch/fence 后不被接受" | 待 real-abi 核对 |

## 7 门与 signoff 条件

1. 两实现 lane（m6c-update、m6c-host）停写并经 lead 明示冻结快照；本代理收到冻结通知后才跑 real-abi（当前仅 planning/语法自检）。
2. `make v111-build v111-cic v111-plugins` 在私有 BUILD 成功；lib/kplug SHA 与 lead 冻结值逐项一致，写入 env.md。
3. P01–P08 全部 pass（或对未覆盖项显式 blocked 并在 report 登记），无 fail/error/timeout/signal；EU1–EU10 的已执行项逐项通过；MPS 切片只按实际执行证据落结论。
4. report.md 回填：结论、证据路径、缺陷（V-M6c-xx）、未覆盖、残余风险、复跑命令；不改写旧 run。
5. 不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成；不提交。