# M10 WP-11/12 independent probes — MPS-28 / MPS-22

独立验证侧（task-77 / m10-mps28-22-verifier）。只写本目录与
`audit/verification/v111/M10/wp11-12/`；不改实现/公共头/Makefile/scripts/旧树。

- `probes/m10_fx.[ch]`：公开 ABI 夹具（arena/CellCore/gate/bootstrap + 真实初始 kplug +
  protocol_system/lifecycle/deps/effect 服务）。不含实现内部头/符号。
- `probes/m10_mps28_probe.c`：`M10-WP11-P01`，MPS-28（T5 §3.4）。
- `probes/m10_mps22_probe.c`：`M10-WP12-P01`，MPS-22（T5 §3.3）。
- `scripts/build_probes.sh`：按给定 lib 构建目录编译两个探针。
- `scripts/run_all.py`：在全新 BUILD 构建 v111 + kplug、编译/运行探针并写
  append-only 证据到 `audit/verification/v111/M10/wp11-12/<run-id>/`。
- `config/probes.conf`：探针注册表。

## 运行（WSL Ubuntu，Linux-only）

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp11-12/scripts/run_all.py \
  --mode preflight --run-id 20261220-wp1112-preflight-02 \
  --build-root /var/tmp/lv-mps-m10-wp1112-preflight
```

正式 signoff 必须由 lead 指定冻结树后执行 `--mode signoff` 新 run-id（runner 会拒绝 dirty 树）；
并先确认 `result.json` 中 env 的 header/lib/kplug SHA 与冻结快照一致。

输出：每个 case 一行 JSON（`probe/case/status/expected/checked/detail`）+ 一行 `summary`；
退出码 0=无 fail/blocked，1=有 fail，2=仅 blocked。runner 校验计数公式。
`blocked`（expected=1, checked=0）与 compile/start/timeout 失败均不算通过。

## 预检结论（2026-12-20，快照/结果见 audit 目录）

- 修复前预检（`20261220-wp1112-preflight-05-snapshot`）：MPS-28 46/47 pass，1 fail（G-28-1）；MPS-22 26 pass，1 blocked（G-22-1）。
- **修复后独立预检（`20261220-wp1112-postfix-02-ownbuild`，独立全新 BUILD，build_rc=0）**：MPS-28 **53/53 pass**（含新契约 cases：默认 TASK、显式 PROTOCOL_INSTANCE → TASK|PROTOCOL_INSTANCE 可 create_instance+publish、legacy 248 默认 TASK、非法位拒绝零副作用、全角色无 auth 仍拒）；MPS-22 26 pass / 0 fail / 1 blocked（G-22-1 归 WP-17）。仍为 preflight，不是冻结 signoff。
- 详见 `audit/verification/v111/M10/wp11-12/PLAN.md`、`ORACLE.md`、`GAP-ANALYSIS.md`、`PREFLIGHT-REPORT.md`。
## lead 裁定（2026-12-20）

- MPS-28 partial（fail G-28-1）：`m10-task-roles` 修 `lv_task_spec.roles`（默认/自动含 TASK；create_task 传递；任务可承担协议实例角色），修复后本探针将增加/更新 roles 请求对照并等冻结树 signoff。
- MPS-22 partial（blocked G-22-1 归 WP-17；G-22-2/3 partial，group exit=`remove_group`，真实绑定集成归 WP-16）。
- task-77 保持 in_progress。
## 正式 signoff（final6，2026-12-20）

- 主证据：`audit/verification/v111/M10/wp11-12/20261220-wp1112-signoff-final6-02/`。
- 命令（WSL，仓库根）：
```sh
python3 tests/v111/independent/m10/wp11-12/scripts/run_all.py \
  --mode signoff --run-id 20261220-wp1112-signoff-final6-02 \
  --build-root /var/tmp/lv-mps-m10-wp1112-signoff-final6b \
  --freeze-manifest /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
```
- 结果：`signoff_valid=true`；freeze 清单 25/25（冻结文件 + 新 BUILD 产物均逐字节匹配）；**MPS-28 53/53 pass**；**MPS-22 27 cases：26 pass / 0 fail / 1 blocked**（G-22-1，归 WP-17）；`overall=blocked` 仅因该 blocked。
- 复核 run：`20261220-wp1112-signoff-final6-03-freshprebuilt/`（本代理此前独立全新 BUILD 的 25/25 匹配产物 + provenance 日志）结果一致。
- `scripts/verify_freeze.py <manifest> <fresh-v111-dir>` 可独立校核清单；详见 `audit/verification/v111/M10/wp11-12/SIGNOFF-REPORT.md`。
