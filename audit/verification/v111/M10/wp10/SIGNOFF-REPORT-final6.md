# WP-10 正式签收报告 — M10 final6 冻结（task-89）

| 项 | 内容 |
|---|---|
| 任务/范围 | task-89（M10.WP10V）；五维所有权 + kplug.resource；独立验证 232 cases |
| 冻结 | lead final6；冻结产物清单 `audit/verification/v111/M10/freeze-sha-final6.txt`（25 项，sha256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`） |
| 签收 run | `audit/verification/v111/M10/wp10/runs/20261220-wp10-signoff-final6/` |
| 模式 | `--mode signoff` |
| 全新 BUILD | `/var/tmp/lv-mps-m10-wp10-signoff`（probe 产物在其 `probes/`） |
| 结果 | **PASS — 232/232 pass、0 fail、0 blocked；25/25 冻结产物 SHA 匹配；全新重建 25/25 与冻结逐字节一致** |
| 状态 | **正式签收通过（M10 final6）** |

## 1. 命令
```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp10/scripts/run_all.py \
  --mode signoff --run-id 20261220-wp10-signoff-final6 \
  --build-root /var/tmp/lv-mps-m10-wp10-signoff \
  --freeze-manifest /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
```
runner 依次：(a) 校验 lead 清单中 25 项文件 SHA-256；(b) 从当前工作树在全新 BUILD 目录构建 `_v111_lib _v111_plugins _v111_cic`；(c) 将重建的 25 项产物与清单逐项比对（必须全部逐字节一致）；(d) 用该全新 BUILD 的产物编译 5 个独立探针；(e) 运行并校验计数公式与 summary。全部通过才输出 `overall=pass`，退出码 0。

## 2. 冻结产物 SHA 校验（25/25）
- 清单 25 项（`liblvmps_v111.a`、`libcic.a`、23 个 `kplug_*.so`）在冻结目录 `/var/tmp/lv-mps-lead-final6/v111` 全部存在且 SHA-256 与清单一致。
- 关键项：`liblvmps_v111.a` = `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`；`libcic.a` = `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；`kplug_resource.so` = `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c`；`kplug_type_system.so` = `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe`。
- 全新 BUILD 重建的 25 项产物 SHA-256 与清单全部一致（`fresh_rebuild_reproduces_freeze=true`）；逐项 expected/冻结 actual/重建 actual 见 `runs/20261220-wp10-signoff-final6/env.md` 与 `result.json.freeze.checks`。
- 冻结清单副本归档于 `runs/20261220-wp10-signoff-final6/raw/freeze-manifest.txt`。

## 3. 签收结果（232/232）
| probe | 覆盖 | cases | pass | fail | blocked | exit |
|---|---|---:|---:|---:|---:|---:|
| M10-WP10-P01 | 五维单主/取得派生/真实类型 pin/check_write/错误映射/查询/容量/故障事实 | 73 | 73 | 0 | 0 | 0 |
| M10-WP10-P02 | 双确认/代际/旧主失权/义务结清移交/unknown/END 三选一/活跃池 | 84 | 84 | 0 | 0 | 0 |
| M10-WP10-P03 | 真实 store 持久化/双确认间崩溃回放/END/故障注入失败关闭 | 31 | 31 | 0 | 0 | 0 |
| M10-WP10-P04 | 并发竞态（acquire/begin/confirm/END×unknown/check_write×confirm） | 13 | 13 | 0 | 0 | 0 |
| M10-WP10-P05 | 真实 loader 装载/解析/卸载/重载/manifest/loaded/多实例/缺 gate fail-closed | 31 | 31 | 0 | 0 | 0 |
| **合计** | | **232** | **232** | **0** | **0** | |

计数一致性：5 个 probe 均 `counts_consistent=true`（`checked==passes+failures`、`expected==checked+blocked`、`total_cases==cases`）。

G-WP10-1 修复项在签收 run 中复核：
- `ob.handover_to_same_responsible_rejected_new_owner_required` — PASS：`rc=255 status=255 reason=24 detail=ownership.args`（E_INTERNAL/INTERNAL/ownership.args，未填输出、零变更）。
- `ob.self_handover_must_not_bypass_release_drain` — PASS：`END RELEASE rc=31 detail=ownership.obligations; record state=1 open=1 gen=1`（HELD，open 仍 1，未被绕过）。

## 4. 观察到的源文件 SHA-256（15 项，签收时工作树；供追溯，非 lead 清单替代）
| # | path | sha256 |
|---:|---|---|
| 1 | include/lvmps/kernel/ownership.h | `619d1aa34c27d2a34644896bd78a45c1be1daa7fc53aaef65157d2dca8e81908` |
| 2 | include/lvmps/kernel/initial.h | `6159a2e10d0aa126b688fd13a5fb4bf4b2dbfd13233c38e4c26d02755f5b9f11` |
| 3 | include/lvmps/kernel/store.h | `9c94dca094a36718944ced2b74d35144021588cc556bb67d51b12fb2c15848b3` |
| 4 | include/lvmps/kernel/type.h | `919533f6381d38fd7b76356f8c41c4193667cef182939607f958da03989b78d9` |
| 5 | include/lvmps/kernel/plugin.h | `68d02a595eeb2ff500b8ce7f3d2499066aba575b540484f2a198bfe3c2ff5e6c` |
| 6 | src/v111/internal/ownership/ownership_internal.h | `186419615225aaff7ff9dd54830567c9a7cbddaf4d312ccdee810e5d3e3c6c02` |
| 7 | src/v111/kernel/ownership/ownership_codec.h | `c9f93e45fe7f9e128e445fc1f4016927f18eefab1835281550493c4227a006ba` |
| 8 | src/v111/kernel/ownership/ownership_codec.c | `a5223f752c826f1dfb694f52ad70e59e790f90c2232d4992b612cdddf3af5fe0` |
| 9 | src/v111/kernel/ownership/ownership_service.c | `03366473406138d85fbb447051e87151404bddd6f4da6e302dd45f2fd2274bd7` |
| 10 | src/v111/plugins/initial/kplug_resource.c | `07cd8b506e013a21b9e3b5434bd235f84308911288a321b1c3208804bfdd9fcf` |
| 11 | src/v111/kernel/initial/kernel_plugin_manifest.c | `0896029040edcdaf2c1b156267b9a6b5a7cf203572d31035f5e2c9ca88cdce88` |
| 12 | src/v111/kernel/initial/kernel_plugin_snapshot.c | `c4ec3f29f51796e9431f1902bc5a8aeb78825ecf9d036d7666424d776565a439` |
| 13 | src/v111/boot/plugin_loader.c | `cf00ad4129bf83dd2a3bc87bfb4266a07dcb04af8f5c839d9e0e0a25e0178421` |
| 14 | src/v111/kernel/store/store_log.c | `5d28cdbc5b3b6ab5c9caa9846430c17f4c946da8dbabf07fae9aa3d7a7e2535f` |
| 15 | src/v111/kernel/type/base_types.c | `1a5a9f7e35ed3eeba9f769e322d74724f04476058d6d93c5a3cd79ac1124574d` |

## 5. 结论与不宣称
- WP-10（五维所有权 + kplug.resource）独立验证在 M10 final6 冻结产物上**正式签收 PASS：232/232**；先前预检缺口 G-WP10-1 已修复并复核。
- 本签收只覆盖 task-89 的 WP-10 独立验证范围（MPS-34/35/46/28 的相应切片），不代替 lead 的全量门报告、不关闭整项 MPS 或 U1–U10 外部证据；未做 U3 断电/介质耐久、真实多进程 WP-18、跨模块自动联调 WP-16/17（同前报告残余）。
- 未改实现/公共头/Makefile/scripts/旧树/external/D13；仅写本审计目录与 `tests/v111/independent/m10/wp10/`；未提交。
