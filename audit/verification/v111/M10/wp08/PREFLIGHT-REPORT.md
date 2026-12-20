# M10 WP-08 预检 / r2 修复复验报告（非最终 signoff）

- 任务：task-92（M10.WP08V）；写入范围仅 `audit/verification/v111/M10/wp08/**`、`tests/v111/independent/m10/wp08/**`。
- 状态：**预检完成 + r2 缺陷修复独立复验通过；正式 signoff 待 lead 给出 final6 新冻结 15 项 SHA 后，在该冻结树以全新 BUILD 复跑本 runner 并签发。** 本文不关闭任何 MPS 整项/G 门；未提交。

## 1 环境与可复跑命令

- WSL2 Ubuntu 22.04（内核 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0，Python 3.10.12，GNU make。
- 源码快照由当前工作树（未提交，HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`）tar 到 `/var/tmp/lv-mps-m10-wp08-*-src`（排除 .git/build/.tmp/audit/docs/archive/examples/formal/validator/9），私有 BUILD `/var/tmp/lv-mps-m10-wp08-*-run*`；未改实现/公共头/Makefile/旧树/external/D13。
- 命令：
```sh
wsl.exe -d Ubuntu -- python3 /mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py \
  --backend real-abi --source-root <snapshot-src> --build-root <private-build> --run-id <run-id>
```
- runner 构建 `v111-build v111-cic v111-plugins`，以公共 include + 探针本地 + M4 独立夹具公共头编译 6 个 C 探针（whole-archive lib+libcic、-rdynamic、CPython embed flags），每个探针独立进程运行，校验退出码/超时/启动/计数公式（expected>0、checked>0、passes/failures/blocked 公式），append-only 写 `runs/<run-id>/`。

## 2 首次预检结果（修复前）

- `runs/20261220-wp08-preflight-01`：初始预检；随后修正 runner 的 WSL git status 超时（status_rc=null→dirty=False 记录不实），保留不改。
- `runs/20261220-wp08-preflight-02`：权威首轮预检快照（source_tree sha256 `0a02e7d6b3fdeb24203bfbe606022027debfaa10b78716f5b357c57827965c19`, 972 files；lib sha256 `890961648da5d3b692f9f339cdb385e28c2b45dc9cbc37bf88fec16324be17c8`；build rc=0； git commit 4963737 dirty=true status_sha256 `ff022388ad38ec715b7d3649d632661203286eff0a0dd26fe0d270b43aa4d7ec`）。
- 结果：**139 pass / 9 fail / 2 blocked**（150 cases）
  - P01 pass 28/28；P05 pass 9/9；P06 pass 8/8。
  - P02 44 pass / 1 fail / 2 blocked；P03 26 pass / 1 fail；P04 24 pass / 7 fail。
- 3 个实现缺陷（详见 `DEFECTS.md`）：D-WP08-01 谎报 N/A；D-WP08-02 失败 attempt 新 gate tuple 未清；D-WP08-03 verify_admission 消耗 constraint view 槽。2 个 blocked 为 C9 不可注入的 AUTH corrupt/provider-unavailable。

## 3 r2 修复后独立复验

- `runs/20261220-wp08-precheck-r2-01`：r2 首轮诊断复验（同一个完整 runner；P03 27/27、P02 45 pass/2 blocked 已修复；P04/P05 仍有 2 个 fail，系本探针 oracle 仍按修复前“强制 N/A/全 N/A verifier”旧假设，非实现回归）。保留不改。
- `runs/20261220-wp08-precheck-r2-02`：按 r2 严格 N/A 语义更新 P04/P05 探针 oracle（新增合法 N/A location 判据正例、未声明 READY 谎报 fail-closed、P05 合法 verifier 报告）后完整复验。**权威复验快照**：
  - source_tree sha256 `353ad533a0b45690a69f5d589b4dffb6de830c63da6ac66abea1573c5f167050`（978 files）
  - lib sha256 `815d2f4a922ac3449e5ca8620ff6aec1c95436b4925eb4af8683a5e6b4bec48d`；build rc=0（全新 BUILD）
  - git commit `4963737ba9fff1c252fcb73857815bbb903683f6`，dirty=true，status_sha256 `579de5d155ab43b80af6a35486a85b4f145da67935f8b535904c89212ab61c57`（198 lines）
  - 23 kplug .so 记录在 result.json（含 kplug_meta_loader.so 导出 assembly ops）。
  - 结果：**149 pass / 0 fail / 2 blocked（151 cases）**
    | 探针 | verdict | pass/fail/blocked |
    |---|---|---|
    | M10-WP08-P01 | pass | 28/0/0 |
    | M10-WP08-P02 | blocked（仅 2 C9 uncovered） | 45/0/2 |
    | M10-WP08-P03 | pass | 27/0/0 |
    | M10-WP08-P04 | pass | 32/0/0 |
    | M10-WP08-P05 | pass | 9/0/0 |
    | M10-WP08-P06 | pass | 8/0/0 |
- 关键复验证据（raw 日志在 `runs/20261220-wp08-precheck-r2-02/raw/`）：
  - P04：7 个原失败 case 全 pass：必需/已声明维 N/A 均 all_ready=0 且 state=6 UNDECIDABLE、首失败维 2/1/3/4/5；N/A+E_NOT_READY 不再升格；stage8 谎报 TYPE N/A 被 E_UNJUDGED/assembly.binding 拒绝且无 tuple/view。
  - P03：`attempt3_stage8_installs_undone_no_admission_left` pass：gate Q/R=E_NOT_READY、constraint Q/R=E_NOT_READY；旧版本 A 保留 PUBLISHED 且 tuple 不变；attempt4 旧 view 恢复、旧 tuple 值恢复（epoch 前进展）。
  - P02：`verify_admission_repeated_300_stays_ready_no_capacity_leak` pass（first_fail_at=-1，last_all_ready=1）；随后 stage8 真实 disposal/user auth tuple 安装成功（auth=5、disposal=5）。AUTH 缺失/M4 工程 READY/过期/撤销/版本/代际、DISPOSAL 全状态、MODE grant 正/撤销、CONSTRAINT compile 失败均 pass。
  - P01/P05/P06 全部 pass（默认 verifier 正例/报告/九阶段、verifier 配置校验、旧 M3 风格请求+slot 发布）。
- 计数公式/预期检查由 runner 校验；无超时/信号/启动失败；静态面检查 `ok=true`（探针及 M4 夹具文件无 src/v111、internal/、实现测试/expected.json 等禁用引用）。

## 4 未覆盖与兼容性（不得计通过）

1. AUTH corrupt 与 provider-unavailable 注入（P02 2 blocked）：公开黑盒 ABI 无法注入；按 gap-plan C9 未覆盖，待 lead 裁定接口或书面范围，不冒称通过。
2. 默认 verifier 缺服务（真实未注册 type/auth/constraint/disposal 服务）与 TYPE checker/view 损坏注入：公开 ABI 单进程/单实例下不可构造，未独立覆盖，仅实现侧测试/静态审阅。
3. UNRESTRICTED 全流程 stage8 发布：MODE 维真实 grant 正例与撤销负例、verify_admission 正例通过；冻结 constraint install 仅接受 RESTRICTED，故 UNRESTRICTED stage8 install 边界记录为不冒称完成。
4. 旧 M3 兼容：未修改的既有独立 M3-P03 探针在其 setup 未给 assembly parent Cell 安装显式授权快照，stage3 在 D-5 新语义下 E_NOT_READY/assembly.binding 失败（22/23，兼容说明，不计 WP-08 缺陷）；带 parent 真实 M1 快照的旧 M3 风格请求在 P06 9 阶段+slot 绑定 8/8 通过。旧实现单测适配与 540 项回归由 lead final6 全量复跑确认，不引用为本 WP 独立证据。
5. 真实多进程/断电/持久恢复不在 WP-08 范围（U3/U6）。

## 5 最终 signoff 待办（冻结后）

- 收到 lead final6 新冻结 15 项 SHA 与冻结树后：
  1. 确认冻结树/15 项 SHA 并记录到新 run 的 env/result（新 run-id，如 `20261220-wp08-signoff-final6-01`，append-only）。
  2. 在冻结树新私有 BUILD 重跑 `run_all.py --backend real-abi` 全套 6 探针 + 静态面；核验 P01–P06 与 r2-02 一致、0 fail、blocked 仅 C9 2 项；记录 lib/kplug/探针源码/二进制 SHA、source_tree sha256、git/冻结 SHA。
  3. 写正式 signoff 结论与未覆盖清单（本报告基础上追加），再更新 task-92 为 completed 并回报 lead。不提交、不关闭 MPS 整项/G 门。

## 6 正式 signoff（final6 冻结，2026-12-20）

- lead 发布 final6 冻结：`audit/verification/v111/M10/freeze-sha-final6.txt`（sha256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`，25 项）；lead BUILD `/var/tmp/lv-mps-lead-final6/v111`。
- **权威 signoff run：`runs/20261220-wp08-signoff-final6-04/`**；详见 `SIGNOFF.md`。
  - 全新私有 BUILD `/var/tmp/lv-mps-m10-wp08-final6-run4`，从 final6 冻结树 cwd `/mnt/c/Users/xingg/Desktop/lv-MPS` 构建，`make ... v111-build v111-cic v111-plugins` rc=0；lib sha256 `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`。
  - **25/25 SHA 全项校验通过**：本 run 全新 BUILD 25/25 matched；lead 冻结 BUILD 25/25 matched；freeze 清单文件 sha256 记录在 result.json。
  - 探针：P01 28/28 pass、P02 45 pass/2 blocked、P03 27/27 pass、P04 32/32 pass、P05 9/9 pass、P06 8/8 pass → **149 pass / 0 fail / 2 blocked**；静态面 ok=true。
  - 2 blocked = C9 不可注入的 AUTH corrupt / provider-unavailable，未覆盖不计通过（lead 口径：WP-08 149 pass + 2 blocked(C9)）。
  - 首轮 3 缺陷均已在 r2 后及 final6-04 再次确认关闭（P04/P03/P02 对应 case pass）。
- 可复现性说明：final6-02 从 tar 快照 cwd 构建，二进制 SHA 与冻结清单不一致（DWARF comp_dir 不同），未用于 signoff；final6-03 因并发验证 lane 占用仓库构建锁，make 180s 锁超时（23/25 kplug 已匹配、lib 未产出），未用于 signoff；二者保留 append-only。final6-04 从冻结源码 cwd 全新 BUILD，25/25 复现冻结 SHA。
- **最终状态：WP-08 独立验证正式 signoff 通过（声明范围 149 pass + 2 blocked C9）；不关闭 MPS 整项/G 门；未提交。** task-92 可 complete。