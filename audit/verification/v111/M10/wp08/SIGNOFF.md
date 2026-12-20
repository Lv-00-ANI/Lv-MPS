# M10 WP-08 正式 signoff（final6 冻结）

- 任务：task-92（M10.WP08V，m10-assembly-verifier）
- 依据：lead 2026-12-20 final6 冻结消息；`audit/verification/v111/M10/freeze-sha-final6.txt`（25 项：liblvmps_v111.a、libcic.a、23 kplug）；lead BUILD `/var/tmp/lv-mps-lead-final6/v111`。
- 权威 signoff run：`runs/20261220-wp08-signoff-final6-04/`（`result.json` / `summary.md` / `env.md` / `raw/*.log`）。
- 结论：**WP-08 通过（声明范围）：149 pass / 0 fail / 2 blocked（C9 不可注入未覆盖，不计通过）**。3 个首轮缺陷均已修复并复验通过。不关闭任何 MPS 整项/G 门；未提交、未修改实现/公共头/Makefile/旧树/external/D13。

## 1 冻结与可复现校验

| 项 | 值 |
|---|---|
| freeze list | `audit/verification/v111/M10/freeze-sha-final6.txt` |
| freeze list sha256 | `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e` |
| freeze entry count | 25 |
| lead 冻结 BUILD 校验 | `/var/tmp/lv-mps-lead-final6/v111`：25/25 matched（all_match=true，missing=0，mismatched=0） |
| 本 run 全新 BUILD 校验 | `/var/tmp/lv-mps-m10-wp08-final6-run4/lib/v111`：25/25 matched（all_match=true，missing=0，mismatched=0） |
| liblvmps_v111.a sha256 | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`（= freeze 清单 85f461b0…） |
| libcic.a sha256 | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` |
| 23 kplug .so | 全部逐一匹配 freeze 清单（result.json freeze_verification + info.kplug_sha256） |
| 构建 | `make -s -j8 BUILD=/var/tmp/lv-mps-m10-wp08-final6-run4/lib v111-build v111-cic v111-plugins`，rc=0，全新 BUILD（无 `--skip-build`）；日志 `raw/build-v111.log` |
| 源码根 | `/mnt/c/Users/xingg/Desktop/lv-MPS`（final6 冻结工作树，cwd 与 lead 冻结构建一致） |
| source_tree sha256 | `cb183f981a690538c0cf5684b46901bf25e5774cdbae04a67559426ff90edf46`（1158 files） |
| git commit / dirty | `4963737ba9fff1c252fcb73857815bbb903683f6` / dirty=true（status_sha256 `1f65513ac62b6f6d51e02a3373eef015f67390b5228ce20bde790d9370f9548c`，213 lines） |
| 环境 | WSL2 Ubuntu 22.04，GCC 11.4.0，Python 3.10.12；`LVMPS_V111_KPLUG_DIR` = 本 run 全新 BUILD kplug 目录 |

可复跑命令：

```sh
python3 /mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp08/scripts/run_all.py \
  --backend real-abi --source-root /mnt/c/Users/xingg/Desktop/lv-MPS \
  --build-root /var/tmp/lv-mps-m10-wp08-final6-run4 \
  --run-id 20261220-wp08-signoff-final6-04 \
  --freeze-list /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt \
  --frozen-build /var/tmp/lv-mps-lead-final6/v111
```

### 复现说明（append-only 的中间尝试，均保留）

- `20261220-wp08-signoff-final6-01`：被外部执行超时中断，run 目录为空（无 result.json，不算证据）。
- `20261220-wp08-signoff-final6-02`：从 tar 快照目录 cwd 构建，源码相同但 DWARF `DW_AT_comp_dir` 不同，导致 25 项 SHA 与冻结清单不一致（freeze_ok=false；但 23 kplug 与 01 阶段不可比）；该 run 判 fail，不用于 signoff。说明：冻结 SHA 的可复现构建需与原冻结构建相同源码 cwd；本 run 仅保留为过程证据。
- `20261220-wp08-signoff-final6-03`：从冻结源码 cwd 构建，但并发验证 lane 占用仓库构建锁，`make` v111-build/v111-cic 180s 锁超时 rc=2；23 kplug 已构建且 SHA 匹配；lib 未产出，判 blocked，不用于 signoff。
- `20261220-wp08-signoff-final6-04`：本正式 signoff run，全新 BUILD 全部成功，25/25 冻结 SHA 与 lead 冻结 BUILD 均匹配，全部已执行探针通过。

## 2 探针结果（final6-04）

| 探针 | verdict | expected/checked | pass/fail/blocked | binary sha256 | source sha256 |
|---|---|---|---|---|---|
| M10-WP08-P01 | pass | 28/28 | 28/0/0 | 6f352ae5789ac3420faf4c8ee3f1684777c22cf49e28a34e67a2a9108a2e8918 | 86ff892ed5e4656d78041f5737bf7c48154a65fe70a9ec9438db352551b80a47 |
| M10-WP08-P02 | blocked | 47/45 | 45/0/2 | 07b3066f84973e92d337a76cbc4d949318f0eb284136827cf942c9c46e9d5574 | c92145e969b0671abe1dff22759dfbbecd20275d182bc42ffabd709fc41a3869 |
| M10-WP08-P03 | pass | 27/27 | 27/0/0 | 3d852ff42d347c7bec7d09c49b309ef34b0b26df3cbc87cc013c30b20c33343a | 06f2433b98b9aae6803d2f185ac1bcb5ddb7f2b3f961b2906ee7176352d8800b |
| M10-WP08-P04 | pass | 32/32 | 32/0/0 | c5a94afe3cec25f003ff2a4cd1fce05a2354b74c328e036386fb47f59f66c83a | 3e3ae8baaeb4e2ca2a5acaefe6b4366abe4711d790fc0231896e0dd4ab4c80a7 |
| M10-WP08-P05 | pass | 9/9 | 9/0/0 | 1eee66395333ddbe1962018771f8a03595824a52362869b4aa8a5aeba0a5b6cb | c0fcee573841147caefedd72bbb9aada928cabdd2002ecffc5e27651ed25024b |
| M10-WP08-P06 | pass | 8/8 | 8/0/0 | 017c6aabd9af14266a325a65a3bfdab230293ea381df1f712d38425a25489d81 | 3f1f33dc1e1381e7dc5bdeb546203210e414fb4b735a758b6b1f17e13bee5a7a |

- 合计：**149 pass / 0 fail / 2 blocked（151 cases）**；计数公式/expected>0/checked>0/退出码/超时/启动检查全部由 runner 校验通过。
- P02 的 2 blocked：`auth_corrupt_binding_fail_closed_named`、`auth_provider_unavailable_fail_closed_named`——公开黑盒 ABI 不能持久化损坏 AuthBinding / 不能注入 provider-unavailable（gap-plan C9），**未覆盖、不计通过**；其余 AUTH 真实用例（缺失、域绑定无本地 B、用户插件 AuthBinding READY、真实 200ms 到期、真实 unbind_provider 撤销、版本/代际不符）全部通过。
- 静态面检查：`static_surface.ok=true`；探针与 M4 独立夹具源码无 src/v111、internal/、tests/v111/unit|negative、expected.json、实现测试等禁用引用；只包含公共头/探针本地/既有独立 M4 夹具。
- 兼容说明（不计 WP-08 判定）：未修改的既有独立 M3-P03 探针（旧 fixture setup 缺 D-5 父 Cell 授权快照）22/23，stage3 因治理观测 E_NOT_READY/assembly.binding 失败；带真实父 Cell M1 快照的旧 M3 风格请求在 P06 8/8 通过。

## 3 首轮缺陷关闭确认（final6-04 证据）

- D-WP08-01 谎报 NOT_APPLICABLE：P04 32/32 pass；AUTH/TYPE(有 pin)/DISPOSAL(声明)/MODE/CONSTRAINT 的 N/A 谎报均 all_ready=0、UNDECIDABLE；N/A+非 OK 不升格；合法无 pin TYPE / 未声明 DISPOSAL N/A 有 location 判据且 REQUIRED 清位；stage8 谎报 TYPE N/A 以 E_UNJUDGED/assembly.binding 拒绝且无 tuple/view。
- D-WP08-02 失败 attempt 无旧版本 gate tuple 未清：P03 27/27 pass；stage9 失败后新 admission 的 gate/constraint 均 E_NOT_READY、零部分发布、旧版本保留；有旧版本恢复旧 view/tuple 值（view_epoch 随重装前进）且旧实例保留。
- D-WP08-03 verify_admission 预检耗尽 view 槽：P02 `verify_admission_repeated_300_stays_ready_no_capacity_leak` pass（300 次均 READY），同 run 随后 stage8 真实安装/发布成功。

## 4 未覆盖 / 限制（口径不变）

1. AUTH corrupt / provider-unavailable 注入（C9，2 blocked，未计通过）。
2. 默认 verifier 缺真实服务实例、TYPE checker/view 损坏注入：公开 ABI 单进程/单实例不可构造，未独立覆盖。
3. UNRESTRICTED 全流程 stage8 发布：MODE 维真实 grant 正/撤销负例与 verify_admission 通过；冻结 constraint install 仅接受 RESTRICTED，故不冒称完整发布。
4. 真实多进程/断电/持久恢复（U3/U6）不在 WP-08 范围。
5. 本 signoff 只覆盖 WP-08 独立验证范围；不关闭 MPS-43/04/47/41/42/45/49 整项或任何 G 门；不提交。

## 5 证据清单

- `runs/20261220-wp08-signoff-final6-04/result.json`（含 freeze_verification 25 项 fresh/frozen 匹配、全部 cases、源码/二进制 SHA、kplug 25 项中 23 个 .so SHA）
- `runs/20261220-wp08-signoff-final6-04/summary.md`、`env.md`
- `runs/20261220-wp08-signoff-final6-04/raw/build-v111.log`、`M10-WP08-P0{1..6}.log`、`M3-INDEPENDENT-P03.log`
- 前置证据：`runs/20261220-wp08-preflight-02`（首轮 139 pass/9 fail/2 blocked）、`runs/20261220-wp08-precheck-r2-02`（r2 复验 149/0/2）。
