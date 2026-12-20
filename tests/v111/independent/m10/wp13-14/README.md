# M10 WP-13/14 独立探针（task-78）

本目录只包含独立验证方材料；不改实现/公共头/构建脚本。

- `probes/wp13_auth_nested.c` — MPS-20 三层嵌套授权/独立来源/不可借用/环尝试/有界具名深度（public ABI；复用独立 m4 夹具）
- `probes/wp13_unit_boundary.c` — MPS-21 结构边界：深层引用 64/65、16 面孔混合单元、私有面孔版本变异、移除根编排、A→B→A 与 A→B→C→A 具体链（public ABI；复用独立 m3 夹具）
- `probes/wp13_cycle_chain.c` — MPS-21 环链截断：63 节点环 (64 ids, 不截断) / 64 节点环 (65 ids → len=64, truncated=1)（public ABI；独立 m3 夹具）
- `probes/wp14_behavior_substitutability.c` — MPS-24 A/A′/B/C 同签名/同类型层；后置/取消/占用共同观察基；oracle 三态；真实消费者槽位替换；有界取消竞态（probe-level）
- `config/probes.conf` — 探针注册表（id|kind|name|source|timeout）
- `scripts/run_all.py` — 唯一 runner：私有 BUILD 构建 `make v111-build v111-plugins` → 编译三探针 → 运行 → 写 `audit/verification/v111/M10/wp13-14/runs/<run-id>/`
- `scripts/syntax_check.sh` — 只做 gcc 语法检查（非验收）

## 运行（WSL Ubuntu）

```sh
python3 tests/v111/independent/m10/wp13-14/scripts/run_all.py \
  --build-root /var/tmp/lv-mps-m10-wp1314 --run-id <run-id>
```

runner 输出 JSON 摘要到 stdout；结果与原始日志落在 audit 对应 run 目录。`--skip-build` 仅用于同一 BUILD 的复跑诊断。

## 正式 signoff（final6 冻结）

```sh
python3 tests/v111/independent/m10/wp13-14/scripts/run_all.py --backend real-abi \
  --frozen-build /var/tmp/lv-mps-lead-final6/v111 \
  --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt \
  --probe-out /var/tmp/lv-mps-m10-wp1314-final6/probes \
  --run-id 20261220-final6-wp1314-signoff-02 --signoff
```

正式模式只读使用冻结 BUILD；runner 独立重算 freeze 清单 25 项 SHA-256，全部匹配才运行探针；`--signoff` 写入 `evidence_class=formal signoff` 并保存 `freeze-verify.json`。

## 注意

- `M10-WP13-AUTH` 有界深度断言按 lead 2026-12-20 裁定：恰好 16 跳合法；第 17 跳 `LV_E_DEPTH_EXCEEDED` / `LV_REASON_DEPTH_EXCEEDED` / detail `auth.parent_depth`；独立来源 ALLOW 仍 LEGAL。
- `M10-WP13-UNIT` 环链断言读取 `lv_unit_analysis_report.cycle_chain[..len)`（`LVMPS_UNIT_CYCLE_CHAIN_MAX`，M10 WP-13 追加观察面）；若公共头未含该字段（旧冻结）则以 `#ifdef` 回退为 fail（明确记不可观察，不跳过）。
- `M10-WP14-BEHAVIOR` 的 `fault_crash_after_success_before_publish` 有意记 blocked（需 M6b 持久存储+崩溃恢复集成，WP-17），不冒称覆盖。
