# M10 WP-10 独立验证（五维所有权 / kplug.resource）

独立验证侧（task-89 / m10-ownership-verifier）。只写本目录与
`audit/verification/v111/M10/wp10/`；不改实现/公共头/Makefile/scripts/旧树。

- `probes/wp10_fx.[ch]`、`wp10_probe_common.[ch]`：公开 ABI 夹具（arena/CellCore/gate/faults/judge/Stage-0 boot + 7 项初始材料）；改编自 M10 WP-11/12 独立验证方的公开 ABI 夹具，不含实现内部头/内部符号。
- `probes/wp10_helpers.[ch]`：公开 ABI 辅助（通过真实 loader 装载 `kplug_resource.so` 并解析 `lvmps_ownership_ops_v1`；构造请求/所有者/类型 pin；真实 store 打开）。
- `probes/wp10_p01_dims.c` .. `wp10_p05_kplug.c`：五个独立探针（73/84/31/13/31 cases）。
- `scripts/build_probes.sh`：给定已构建 `v111` 目录编译探针。
- `scripts/run_all.py`：在 WSL 全新 BUILD 构建 `_v111_lib _v111_plugins _v111_cic`，编译/运行全部探针，写 append-only 证据到 `audit/verification/v111/M10/wp10/runs/<run-id>/`。
- `config/probes.conf`：探针注册表（说明用）。
- `scripts/run_probe.sh`：单探针本地辅助脚本（可选）。

## 运行（WSL Ubuntu，Linux-only）

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp10/scripts/run_all.py \
  --mode preflight --run-id 20261220-wp10-preflight-01 \
  --build-root /var/tmp/lv-mps-m10-wp10-run1
```

输出：每个 case 一行 JSON（probe/case/status/expected/checked/detail）+ summary；
退出码 0=无 fail/blocked，1=有 fail，2=仅 blocked/异常。runner 校验
`checked == passes+failures`、`expected == checked+blocked`、`total_cases == cases`。

`--mode signoff` 需要 lead 冻结清单（默认 `audit/verification/v111/M10/freeze-sha-final6.txt`，或 `--freeze-manifest <path>`）：校验清单 25 项冻结产物 SHA-256 全部匹配，并在全新 BUILD 中重建后再次逐项比对 25 项产物（必须逐字节一致），然后编译/运行探针；任一缺失/不匹配即拒绝（退出 3）或失败。

正式签收命令：
```sh
python3 tests/v111/independent/m10/wp10/scripts/run_all.py \
  --mode signoff --run-id 20261220-wp10-signoff-final6 \
  --build-root /var/tmp/lv-mps-m10-wp10-signoff \
  --freeze-manifest /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
```

## 预检结论（2026-12-20，run `20261220-wp10-preflight-01`）

- 232 cases：230 pass / 2 fail / 0 blocked。
- **G-WP10-1（真实缺口，WP-10 ownership_service）**：对 OPEN 义务执行 `obligation_resolve(HANDOVER)` 时若 `new_responsible` 等于当前 responsible，仍返回 LV_OK；随后 `END RELEASE` 因 `obligations_open==0` 成功，违背“HANDOVER 须移交新责任主、RELEASE 须义务结清或已移交”的契约。详见 `audit/verification/v111/M10/wp10/GAP-ANALYSIS.md`。
- 其余：五维单主、POOL 活跃定义、双确认/代际/旧主立即失权、未知效果保留、END 三选一、失败关闭/错误映射、store 持久化回放与故障、并发竞态、真实 loader 装载/卸载/重载/缺 gate 失败关闭 均通过。
- 正式 signoff 待 lead 新冻结 15 项 SHA 后在冻结树上重跑 `--mode signoff`。
## 修复复验（run `20261220-wp10-preflight-02`，2026-12-20）
- P02 的 `self_handover_must_not_bypass_release_drain` 已改为无条件执行并回读记录（open=1/HELD/gen1）；`handover_to_same_responsible_rejected...` 断言精确映射 `E_INTERNAL/INTERNAL/ownership.args`。
- m10-ownership 修复 G-WP10-1 后：**232/232 pass、0 fail、0 blocked**（P01 73、P02 84、P03 31、P04 13、P05 31）；仍为 preflight，正式 signoff 待 lead 新冻结 15 项 SHA。
## 正式签收（M10 final6，2026-12-20）
- run `20261220-wp10-signoff-final6`：**232/232 pass、0 fail、0 blocked**；冻结清单 25/25 SHA 匹配，全新 BUILD 重建 25 项产物与冻结逐字节一致。
- G-WP10-1 修复复核通过（P02 same-responsible HANDOVER 拒绝 + 随后 END RELEASE 仍 E_DRAINING/open=1）。
- 详见 `audit/verification/v111/M10/wp10/SIGNOFF-REPORT-final6.md`。
