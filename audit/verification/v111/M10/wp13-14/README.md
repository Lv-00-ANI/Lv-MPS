# M10 WP-13/14 独立验证（MPS-20 / MPS-21 / MPS-24）— task-78

- 验证方：m10-mps20-24-verifier（独立于实现方）
- 状态：**final6 正式 signoff 完成（WP-13/14 切片）**；不关闭 MPS-20/21/24 整项（残余见 report）。
- 权威正式 run：`runs/20261220-final6-wp1314-signoff-02/` — 冻结清单 `audit/verification/v111/M10/freeze-sha-final6.txt` **25/25 SHA 匹配**；冻结构建 `/var/tmp/lv-mps-lead-final6/v111`（只读使用）；lib `85f461b0…`。
- 写区：仅 `audit/verification/v111/M10/wp13-14/**` 与 `tests/v111/independent/m10/wp13-14/**`；未提交、未改实现/公共头/Makefile/旧树/external/D13。

## 1 正式结果（final6 冻结）

| 要求 | WP 切片结论 | 正式证据 | 仍余（不关闭整项） |
|---|---|---|---|
| MPS-20 嵌套授权/引用环 | **WP-13 切片 formal pass**（AUTH 47/47 + UNIT 环用例） | `runs/20261220-final6-wp1314-signoff-02` | expiry/response_deadline 注入、WP-16 真实用户授权 → WP-17 |
| MPS-21 结构边界 | **WP-13 切片 formal pass**（UNIT 34/34 + CYCLECHAIN 6/6） | 同上 | 内部递归终止仅 UNCHECKED（不冒称证明）；WP-19 复核 |
| MPS-24 行为可替换性 | **WP-14 切片 formal 35 pass / 1 blocked / 0 fail** | 同上 | 成功后发布前崩溃 blocked → WP-17；取消竞态仅探针级模型；oracle 非公共 API |

| 探针 | 用例 | 通过 | 失败 | 阻塞 |
|---|---:|---:|---:|---:|
| M10-WP13-AUTH | 47 | 47 | 0 | 0 |
| M10-WP13-UNIT | 34 | 34 | 0 | 0 |
| M10-WP13-CYCLECHAIN | 6 | 6 | 0 | 0 |
| M10-WP14-BEHAVIOR | 36 | 35 | 0 | 1（`fault_crash_after_success_before_publish`，有意转 WP-17） |

## 2 文件索引

- [PLAN.md](PLAN.md)：验证计划、用例映射、范围/不覆盖项
- [ORACLE.md](ORACLE.md)：O20/O21/O24 独立 oracle 与判定规则
- [report.md](report.md)：正式 signoff 报告（冻结 25/25 校验、结果、残余、预检历史）
- 探针：`tests/v111/independent/m10/wp13-14/probes/{wp13_auth_nested.c,wp13_unit_boundary.c,wp13_cycle_chain.c,wp14_behavior_substitutability.c}`
- runner：`tests/v111/independent/m10/wp13-14/scripts/run_all.py`（`--frozen-build --freeze-sha --signoff` 正式模式；默认构建私有 BUILD 预检模式）
- 正式证据：`runs/20261220-final6-wp1314-signoff-02/{result.json,summary.md,freeze-verify.json,raw?,probes/*}`（signoff-01 同冻结同日首次正式 run，保留）
- 预检证据：`runs/20261220-precheck-real-abi-01..09/`（01–03/05/07 为验证方 runner/探针自身修正保留，04/06/08/09 为有效预检）

## 3 正式复跑命令（WSL Ubuntu）

```sh
python3 tests/v111/independent/m10/wp13-14/scripts/run_all.py --backend real-abi \
  --frozen-build /var/tmp/lv-mps-lead-final6/v111 \
  --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt \
  --probe-out /var/tmp/lv-mps-m10-wp1314-final6/probes \
  --run-id <new-run-id> --signoff
```

runner 先重算清单全部 25 项 SHA-256（不匹配直接 fail 不跑探针），再以 public headers + 独立夹具编译并运行 4 个探针。预检模式（不传 `--frozen-build`）会在私有 BUILD 重建 `v111-build v111-cic v111-plugins`。

## 4 诚实性声明

- 正式结论仅适用于 WP-13/14 切片及上述冻结构建；不把切片签收表述为 MPS-20/21/24 整项关闭。
- 预检历史 run 中 01–03/05/07 的失败为验证方自身 runner/探针问题，非实现失败；已保留原样未删改。
- 不把类型层/签名相等当行为相容；不把结构分析当内部递归终止证明；blocked 项不计通过。
