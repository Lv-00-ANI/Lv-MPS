# M10 WP-07 独立验证正式 signoff 报告（final6）

- 任务：task-94（M10.WP07V）；owner：m10-wp07-verifier；独立于实现方 task-90。
- 日期：2026-12-20（Asia/Shanghai）。
- **正式 signoff 结论：通过（321/321 cases pass，0 fail，0 blocked）**。
- 正式 run：`runs/20261220-wp07-signoff-02/`（`--mode signoff`，append-only 完整证据：`result.json`、`env.md`、`summary.md`、`observed-artifacts-sha256.txt`、`raw/*.log`）。
- 冻结清单：`audit/verification/v111/M10/freeze-sha-final6.txt`（25 项：`liblvmps_v111.a`、`libcic.a`、23 个 `kplug/*.so`）。

## 1 正式 signoff 命令与环境

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp07/scripts/run_all.py --mode signoff \
  --run-id 20261220-wp07-signoff-02 \
  --build-root /var/tmp/lv-mps-m10-wp07-final6-02 \
  --freeze-file audit/verification/v111/M10/freeze-sha-final6.txt
```

| 项 | 值 |
|---|---|
| 平台 | WSL2 Ubuntu（Linux 6.18.33.2-microsoft-standard-WSL2 x86_64） |
| GCC / Python | GCC 11.4.0 / Python 3.10.12 |
| 仓库 HEAD | `4963737ba9fff1c252fcb73857815bbb903683f6`（dirty；含未提交实现/验证变更；正式签收以冻结 SHA 而非干净 git 树为据） |
| 全新 BUILD | `/var/tmp/lv-mps-m10-wp07-final6-02/lib`（`lib/v111/liblvmps_v111.a`、`lib/v111/libcic.a`、`lib/v111/kplug/*.so`） |
| 构建 | `make -s -j8 BUILD=<libbuild> LV_MPS_INTERNAL=1 _v111_lib _v111_cic _v111_plugins` rc=0，38.75s；23 kplug 构建成功 |
| 探针编译 | `build_probes.sh` 4 探针 + 6 独立夹具，`-Wall -Wextra -Werror` rc=0 |
| 时间 | 2026-12-20T09:58:55.917897 → 2026-12-20T10:00:29.854497 |
| 证据分类 | signoff (frozen SHA manifest verified) |

## 2 Freeze 全项 SHA 校验

- `result.json.freeze`：`entries=25, matched=25, mismatches=[]`，`rows` 记录每条 `expected`、`actual`（fresh BUILD 产物）、`resolved`、`source_path`（freeze 所指 `/var/tmp/lv-mps-lead-final6/v111/...`）、`source_sha256`。
- 校验规则：每条 freeze 项同时核对 **fresh signoff 构建产物**（按 `/v111/<tail>` 映射到本 run 的 `libbuild/v111/<tail>`）与 **freeze 源路径**；两路 SHA-256 都必须等于 freeze 值，源缺失/不匹配即拒签。结果 25/25 两路匹配。
- 例：`liblvmps_v111.a`：expected/fresh/source 均 `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`；`libcic.a` 均 `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；fresh resolved 例：`/var/tmp/lv-mps-m10-wp07-final6-02/lib/v111/liblvmps_v111.a`，source：`/var/tmp/lv-mps-lead-final6/v111/liblvmps_v111.a`。
- 完整 25 项 fresh 产物 SHA：`runs/20261220-wp07-signoff-02/observed-artifacts-sha256.txt` 与 `result.json.artifacts_sha256`。

## 3 正式 signoff 结果

| entry | 状态 | cases | pass | fail | blocked |
|---|---|---:|---:|---:|---:|
| M10-WP07-STATIC | pass | 26 | 26 | 0 | 0 |
| M10-WP07-P01 | pass | 114 | 114 | 0 | 0 |
| M10-WP07-P02 | pass | 89 | 89 | 0 | 0 |
| M10-WP07-P03 | pass | 61 | 61 | 0 | 0 |
| M10-WP07-P04 | pass | 31 | 31 | 0 | 0 |
| **合计** | **pass** | **321** | **321** | **0** | **0** |

计数公式逐探针一致：`expected==checked`、`checked==passes+failures`、`count_formula_ok=true`、summary 与 case JSONL 行数一致；无超时/信号/启动失败/异常退出。

覆盖范围与 `ORACLE.md` 一致：25 清单 flags（22 REQUIRED|AVAILABLE、resource 仅 AVAILABLE、scheduler 声明-only、verify_hooks OPTIONAL）、依赖全部 `dep<id` 且前 7 项与 M1 catalogue 一致；matched==required 且 missing/not_active/mismatched/unlisted/duplicate=0 的满装正例；duplicate 含失败/卸载历史；NULL 身份 unlisted；snapshot 枚举真实 loader 记录并与 `loader_get/count` 交叉核对；9 新包装器描述符/导出符号/ops/init-fini 生命周期/真实装载（含 effects+revocation、bridge/bridge_python 共享 `LVMPS_BRIDGE_SYMBOL`）；旧 14 包装器装载与 ops 解析；resource/optional、容量/参数、只读、多 loader 均按 `ORACLE.md` 通过。

## 4 关联 run 与缺陷结论

- `runs/20261220-wp07-precheck-01/`：预检（非签收）321/321；观察到的 25 项产物 SHA 与 lead final6 freeze 全部一致（为后续复现性提供对照）。
- `runs/20261220-wp07-signoff-01/`：在 runner 仅做 evidence_class 措辞修订（15-item→通用 frozen SHA）前执行的同内容 signoff，同样 321/321、freeze 25/25、mismatches=0；保留不改。**本报告以 `20261220-wp07-signoff-02` 为正式引用 run。**
- 未发现开放 WP-07 实现缺陷。原依赖自依赖告警复核为数组命名误归属；实现方修订（消费者语义重命名 + 返回前 `lvmps_initial_manifest_validate_dependencies` fail-closed）后，独立 P01 断言仍全部通过，且不依赖该内部校验器。

## 5 未覆盖项/残余（与预检相同）

- MPS-30/53 整项不由此 WP 切片单独关闭；固定点/隐式特权/替换路径与 MPS-53 其它子项按 T5 矩阵由 lead 结合其它 WP 裁定。
- resource 仅 AVAILABLE；scheduler/verify_hooks 无产品产物，verify_hooks 以独立 fixture 验证 OPTIONAL 语义。
- 同 wrapper `.so` 单映射单实例（重复 init NOT_READY）；未将同 wrapper 同时装入两个 loader 实例作为受支持部署验证。
- 未在本 WP 复跑 M1 七材料组 seal/commit；已核 M1 catalogue 不变与旧 14 真实装载/ops。
- 其它语言桥、解释器生命周期、跨进程桥不在范围；U3 断电、U6 隔离、U7 GPU/Lean 等外部证据不在本 WP。
- 未改实现/公共头/Makefile/旧树/external/D13；未提交/推送；只写 `audit/verification/v111/M10/wp07/**` 与 `tests/v111/independent/m10/wp07/**`。