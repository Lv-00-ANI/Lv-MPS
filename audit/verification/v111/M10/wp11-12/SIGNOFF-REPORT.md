# M10 WP-11/12 正式 signoff 报告（final6；MPS-28 / MPS-22）

| 项 | 内容 |
|---|---|
| 任务 | task-77（m10-mps28-22-verifier）；M10 WP-11/WP-12 |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 模式 | `--mode signoff`，最终冻结 **final6** |
| 主证据 run-id | **`20261220-wp1112-signoff-final6-02/`**（独立全新 BUILD，`make v111-build v111-cic v111-plugins` rc=0） |
| 复核 run-id | `20261220-wp1112-signoff-final6-03-freshprebuilt/`（同 final6 清单；使用本代理此前独立全新构建的同一 BUILD 产物，并附 provenance 构建日志；结果一致） |
| 失败尝试（保留，不计签收） | `20261220-wp1112-signoff-final6-01/`：build_rc=2，全局 build-lock 占用 180s 超时 → `failed_freeze_mismatch`（未执行探针，非通过/非拒绝）；见下文 |
| 冻结清单 | `audit/verification/v111/M10/freeze-sha-final6.txt`，sha256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`，25 项 |
| 结果 | **MPS-28（T5 切片）：53/53 pass，0 fail，0 blocked**；**MPS-22：27 cases，26 pass，0 fail，1 blocked**（`fault_concurrent_group_exit.crash_restart_persistence`，G-22-1 归 WP-17，不计通过） |
| 结论 | **signoff_valid=true**；`overall=blocked` 仅因 MPS-22 的 1 项显式 blocked（无 fail）；MPS-28 通过本独立探针全部 53 项；MPS-22 记 partial（blocked，G-22-1 未执行）；不替代 WP-19 全量/G 门签收 |

## 1 冻结与 SHA-256 全项校验（主证据 -02）

- 环境：WSL Ubuntu（Linux 6.18.33.2-microsoft-standard-WSL2 x86_64）、gcc 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.5）、GNU Make 4.3、Python 3.10.12。
- 源码状态：git HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`；工作树 **dirty=True**（未提交；lead 宣布所有实现 lane 停写并以 final6 清单冻结；`git status --short` rc=0，条目数 212；`git diff` 文本 sha256 `fbdedc8f43bb3c4fa96dc4ab88f5fbaa901c2f609ff3204908df3614be218c18`）。**正式签收依据是 final6 清单 SHA，而非 clean git 提交**；这一点在 `result.json.env` 中如实记录。
- 全新独立 BUILD：`/var/tmp/lv-mps-m10-wp1112-signoff-final6b/lib`（本代理 runner 以 `make -s -j8 BUILD=... v111-build v111-cic v111-plugins` 构建，`raw/build-v111.log`：rc=0、elapsed=183.42s）。
- 冻结文件校验（清单列出的实际文件）：**25/25 match**。
- 新 BUILD 产物校验（相对清单）：**25/25 match**（liblvmps_v111.a、libcic.a、23 个 kplug `.so` 全部逐字节 SHA 相同）；`kplug_count=23`。
  - `liblvmps_v111.a` = `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`（清单一致）
  - `libcic.a` = `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`（清单一致）
  - kplug 23 项 SHA 见 `env.md` 的 `freeze manifest verification` 段（每项 expected/frozen/fresh 三条 SHA 与 match 布尔值）。
- 独立复核脚本：`tests/v111/independent/m10/wp11-12/scripts/verify_freeze.py` 对另一份独立全新构建 `/var/tmp/lv-mps-m10-wp1112-signoff/lib/v111` 输出 `freeze_verify total=25 frozen_match=25 fresh_match=25`。

## 2 探针执行结果（主证据 -02）

| probe | MPS | source sha256 | status | expected | checked | passes | failures | blocked | exit |
|---|---|---|---|---|---|---|---|---|---|
| M10-WP11-P01 | MPS-28 | `c11d91c41a76f6ff514e188010fa5eeab7b760a94310566876f596022c5c55aa` | **passed** | 53 | 53 | 53 | 0 | 0 | 0 |
| M10-WP12-P01 | MPS-22 | `503e0329f1ee1544f5c57a44e72885c79387b991be1ad71a060bf0f64fc486ac` | **blocked** | 27 | 26 | 26 | 0 | 1 | 2 |

- 计数公式校验通过：MPS-28 `checked=53=passes 53+failures 0`；MPS-22 `checked=26=passes 26+failures 0`、`expected=27=checked 26+blocked 1`。
- 原始日志：`raw/M10-WP11-P01.log`（9585+ byte JSONL+summary）、`raw/M10-WP12-P01.log`；构建日志 `raw/build-v111.log`。
- MPS-28 53 项覆盖 T5 §3.4 全部证据名及 G-28-1 修复后新契约 cases：`pos_roles_same_cell`（含默认 TASK、显式 PROTOCOL_INSTANCE→TASK|PROTOCOL_INSTANCE 且 create_instance+publish、legacy struct_size=248 默认 TASK、子任务不继承父 roles、非法 roles/struct_size 零副作用）、`pos_task_inline_boundaries`（任务不继承父 auth、独立 view 超父、独立 effect 域/账、停任务仅关其准入、在途票据）、`ctrl_role_change`、`neg_protocol_as_cell`、`neg_role_grants`（含全角色任务无 auth 仍拒、有正常 binding 允许）、`fault_task_stop`。
- MPS-22 26 项通过：`pos_two_groups_shared_instance`、`ctrl_last_user_exit`、`neg_group_kills_other`、`neg_stale_index`、`fault_concurrent_group_exit` 的并发/分类/实例隔离等；唯一 blocked 为 `fault_concurrent_group_exit.crash_restart_persistence`（expected=1, checked=0；detail：protocol_system 无持久/重启面，组退出跨进程崩溃/重启需 WP-17/M6b 编排，未执行、不计通过）。

## 3 复核 run `...-03-freshprebuilt`（与 -02 独立复核一致）

- 使用本代理在 freeze 之后单独执行的独立全新 BUILD：`make -s -j8 BUILD=/var/tmp/lv-mps-m10-wp1112-signoff/lib v111-build v111-cic v111-plugins`（终端 rc=0；`raw/build-v111.log` 为 provenance 日志，含 22 行 `[lock] waiting` 后 `[ok]` 与 23 kplug 构建成功）；`verify_freeze.py` 校验该构建 25/25 与 final6 清单一致。
- runner 记录：`build_mode=reused_fresh_build`、`build_rc=0`、`signoff_valid=true`、冻结清单 25/25（frozen/fresh）全部 match；结果与 -02 完全一致：MPS-28 53/53 pass；MPS-22 26 pass / 0 fail / 1 blocked。

## 4 失败尝试/过程（append-only，保留）

- `20261220-wp1112-signoff-final6-01`：同命令 + 新 BUILD `/var/tmp/lv-mps-m10-wp1112-signoff-final6/lib`；make 等待全局 build-lock（其他 signoff 构建占用）超过 180s，rc=2、`blocked_build_failed`，无法生成 fresh 产物，freeze fresh 校验失败 → `overall=failed_freeze_mismatch`，探针均 `failed_freeze_mismatch`（未执行）。该 run **不是**签收结果，仅记录并发构建锁争用；其后 -02 同样构建成功（elapsed=183.42s，含等待）。
- 预检历史全部保留：`preflight-01..05`（修复前、46/47 fail G-28-1）与 `postfix-01-foreignbuild`、`postfix-02-ownbuild`（修复后、53/53）见 `PREFLIGHT-REPORT.md` 与 `PLAN.md`。

## 5 结论与边界

- **MPS-28**：在 final6 冻结产物（25/25 SHA 校验一致，独立全新 BUILD）上，独立探针 `M10-WP11-P01` 53/53 通过（含 G-28-1 修复后契约）；可进入 WP-19 的 MPS 矩阵汇总。正式 signoff 不替代 WP-19 全量/整项与门签收。
- **MPS-22**：final6 上独立探针 `M10-WP12-P01` 26 pass / 0 fail / **1 blocked**；按 lead 裁定 G-22-1 归 WP-17，G-22-2/3 partial（group exit 当前口径 `remove_group`；真实 slot/deps 绑定集成归 WP-16）。**MPS-22 整项仍不得标 pass/关闭 G2**；本报告不把 blocked 计为通过。
- 未提供/外部：U1–U10 全部仍未提供（G8 不进入；不影响本切片 local signoff 记录）；真实多进程/隔离/TSan（WP-16/18/U6）不在本 WP 范围。
- task-77 随本正式 signoff 完成并 complete（rev 6）；本代理未修改实现/公共头/Makefile/scripts/旧树/external/D13；未提交。
