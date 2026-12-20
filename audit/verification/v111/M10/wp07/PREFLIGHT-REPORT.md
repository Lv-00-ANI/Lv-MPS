# M10 WP-07 独立验证预检报告（kplug 包装器/清单/装载快照）

- 任务：task-94（M10.WP07V）；owner：m10-wp07-verifier；独立于实现方 task-90 `m10-wp07-manifest`。
- 日期：2026-12-20（Asia/Shanghai）。
- 结论：**预检通过 321/321（0 fail / 0 blocked）；非正式 signoff**。未发现 WP-07 实现缺陷；后续 final6 正式 signoff 已通过（321/321，freeze 25/25），见 `SIGNOFF-REPORT.md` 与 run `20261220-wp07-signoff-02`。
- run：`runs/20261220-wp07-precheck-01/`（append-only；`result.json`、`env.md`、`summary.md`、`observed-artifacts-sha256.txt`、`raw/*.log`）。

## 1 环境与冻结口径

| 项 | 值 |
|---|---|
| 平台 | WSL2 Ubuntu（Linux localhost 6.18.33.2-microsoft-standard-WSL2 x86_64） |
| 编译器 | GCC 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.5） |
| Python | 3.10.12 |
| 仓库 HEAD | `4963737ba9fff1c252fcb73857815bbb903683f6`（dirty；工作区含未提交实现/验证变更） |
| 私有 BUILD | 库/插件：`/var/tmp/lv-mps-m10-wp07-precheck01/lib`（`lib/v111/...`）；probes：`.../probes`；fixtures：`.../fixtures` |
| 证据模式 | precheck（工作树 dirty；不属于签收） |
| freeze | 预检时未提供；final6 正式 signoff 已用 lead 25 项冻结清单完成全项 SHA 校验（见 `SIGNOFF-REPORT.md`） |

命令（WSL Ubuntu）：
```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp07/scripts/run_all.py --mode precheck \
  --run-id 20261220-wp07-precheck-01 \
  --build-root /var/tmp/lv-mps-m10-wp07-precheck01
```
runner 内部：`make -s -j8 BUILD=<buildroot>/lib LV_MPS_INTERNAL=1 _v111_lib _v111_cic _v111_plugins` → `build_probes.sh`（`-Wall -Wextra -Werror` 编译 4 探针 + 6 夹具）→ `static_surface.py`（`nm -D --defined-only`）→ 4 个探针逐进程运行（`LVMPS_V111_KPLUG_DIR`、`LVMPS_WP07_FIXTURE_DIR`）。退出码 0。

## 2 预检结果

| entry | 状态 | cases | pass | fail | blocked | 覆盖 |
|---|---|---:|---:|---:|---:|---|
| M10-WP07-STATIC | pass | 26 | 26 | 0 | 0 | 23 `.so` 集合、9 新包装器 `lvmps_*` 定义符号精确集合、旧 14 必需符号、6 夹具 |
| M10-WP07-P01 | pass | 114 | 114 | 0 | 0 | 25 清单 oracle（flags/类/id/hash/artifact/ops/依赖）、M1 catalogue 不变、目录 23 `.so` |
| M10-WP07-P02 | pass | 89 | 89 | 0 | 0 | 空/满装/resource/optional/卸载重载/重复 ACTIVE/缺失/failed init/版本与 kind 不符/未列/NULL 身份/容量与参数/只读/多 loader |
| M10-WP07-P03 | pass | 61 | 61 | 0 | 0 | 9 新包装器直接 dlopen 描述符与符号生命周期 + 真实 loader 装载/解析/卸载/重载；effects+revocation；bridge/bridge_python 共享符号 |
| M10-WP07-P04 | pass | 31 | 31 | 0 | 0 | 旧 14 包装器真实 loader 装载 ACTIVE + manifest ops 解析与表校验 |
| **合计** | **pass** | **321** | **321** | **0** | **0** | `result.json` totals 一致 |

计数一致性：每个探针 `summary.expected==checked`、`checked==passes+failures`、`count_formula_ok=true`，且与 case JSONL 行数一致（runner 复核）；未出现超时、信号、启动失败或异常退出。

## 3 关键复核结论

### 3.1 依赖自依赖告警复核
- 此前静态阅读疑点（manifest meta_loader/lifecycle 自依赖）经实现方核查并修订：原数组按被依赖项命名造成归属误读；meta_loader 条目为 `depends_on=NULL/count=0`，lifecycle 为 `{2,3,7}`；数组已全部改为消费者语义命名（`k_deps_kernel_auth`、`k_deps_slots_handover/k_deps_deps/k_deps_control` 等），新增 `src/v111/internal/initial/initial_manifest_internal.h` 与 `lvmps_initial_manifest_validate_dependencies`，`lvmps_kernel_plugin_manifest` 返回前 fail-closed 校验。
- 本独立验证不依赖其内部校验器：P01 由公共 `lvmps_kernel_plugin_manifest` 取清单，逐条断言：所有依赖 id 已知、严格 `< entry.id`、无重复；前 7 项依赖集合与公共 `lvmps_initial_catalog` 相等；25 条 `identity/class_flags_ops/depends_on_order` 全部通过。故**自依赖疑点已澄清，非真实缺陷；当前无开放 WP-07 缺陷**。

### 3.2 核心实测证据摘要（全部来自公共 ABI run `20261220-wp07-precheck-01`）
- 空 loader：`manifest_ok=0, loaded=0, missing=22, matched=0, first_missing_id=1/kplug.meta_loader`；check 前后 loader count=0。
- 新鲜 loader 真实装载 22 个 REQUIRED `.so`：每条 ACTIVE、load_id 递增、Cell 非零、身份/hash/version/kind 匹配；`loaded_count=22, matched=22, manifest_required=22, manifest_ok=1`，missing/not_active/mismatched/unlisted/duplicate 全 0；重复 snapshot/check 后记录数与内容不变且结果稳定。
- resource（AVAILABLE-only）额外 ACTIVE：snapshot id=23/flags=0/matches=1；check 仍 `matched=22, manifest_ok=1`。verify_hooks fixture ACTIVE：`optional_loaded=1, manifest_ok=1`；卸载后 `optional_loaded=0, manifest_ok=1`。
- 卸载 effects → UNLOADED 保留、`matched=21, not_active=1, duplicate=0, manifest_ok=0/NOT_READY`；重载新增 ACTIVE、load_id 更大、历史两条均 DUPLICATE、`matched=22, duplicate=1, manifest_ok=0/TYPE_MISMATCH`。
- ACTIVE 时重复装载尝试 → FAILED 记录保留、`duplicate=1, matched=22, mismatched=unlisted=not_active=0, manifest_ok=0/TYPE_MISMATCH`。
- 失败 init（fixture store）→ 已列 FAILED 记录 flags=0/matches=1、`matched=21, not_active=1, manifest_ok=0/NOT_READY`。
- foreign v2 包装器以 expected_version=0 装入 ACTIVE → flags=VERSION_MISMATCH、`matched=21, mismatched=1, manifest_ok=0/TYPE_MISMATCH/VERSION_MISMATCH`；以 expected_version=1 尝试被 loader 在 descriptor 校验阶段拒绝（早于身份元数据复制）→ 记录 FAILED/plugin_id=NULL，计 `missing=1, unlisted=1, mismatched=0, manifest_ok=0/MISSING_COVERAGE`。
- kind 反向不符（DECIDER↔GENERIC）→ ACTIVE flags=ID_MISMATCH、`matched=21, mismatched=1, manifest_ok=0/TYPE_MISMATCH/TYPE_MISMATCH`。
- 未列 ACTIVE fixture → id=0/flags=UNLISTED/matches=0；`matched=22, unlisted=1, manifest_ok=0/OUT_OF_SCOPE/OUT_OF_SCOPE`，first_unlisted_plugin=kplug.unlisted_probe、diag 命名。NULL 身份（dlopen 不存在路径、USER 角色预拒）→ FAILED/plugin_id=NULL/id=0/flags=UNLISTED，计 unlisted；作为首条未列时 `first_unlisted_plugin=NULL`、diag.detail 非空；与 missing 并存时 first_error=MISSING_COVERAGE 且 unlisted 仍计数。
- 快照容量/参数：计数查询 LV_OK/22；out=NULL cap!=0、out_count=NULL、loader=NULL → LV_E_INTERNAL；cap=5/21 → LV_E_ARENA_FULL/CAPACITY、填 cap 条、总数=22、哨兵区未写；cap=0 非空 out → ARENA_FULL 且不写；cap=22/30 → LV_OK、不越界。check 参数：NULL loader/out → INTERNAL；out->flags 非零 → INTERNAL；struct_size=0 且 diag=NULL 可完成比较。
- 双 loader：A 满装/B 空互不影响；A 卸载 effects 后 B 仍空/缺失 22；分区两 loader 各 11 条（无重叠）各自 snapshot=11/matched=11，C 首缺失 12/deps，D 首缺失 1/meta_loader；全部卸载后新 loader 满装 22 仍 manifest_ok=1。
- 9 新包装器直接 dlopen：描述符 api/kind/version/id/hash/abi/init/fini 均合法；init 前所有 ops 入口 NULL、init 后发布合法表、重复 init NOT_READY、fini 清空、可再 init/fini；真实 loader 装载全部 ACTIVE、per-handle resolve 得到合法表；effects 同时导出 `lvmps_effect_ops_v1`+`lvmps_revocation_ops_v1`；bridge 与 bridge_python 同时装载时 LVMPS_BRIDGE_SYMBOL 各自解析、两 Python 表同指针且 c_identity（C/FAST）不同表；卸载其一另一仍可解析；bridge 重载新 load_id 更大且 ops 恢复合法。
- 旧 14 包装器：真实 loader 全部 ACTIVE；manifest ops 逐项解析并校验 api/struct/关键入口；旧 14 同时装载后 snapshot=14（含 resource）、`matched=13, missing=9, first_missing_id=14/kplug.effects`。

### 3.3 符号导出独立检查（STATIC）
- 真实 kplug 目录恰 23 个 `.so`，与 manifest 的 id1..23 artifact 完全对应；scheduler/verify_hooks 无产物。9 新包装器 `nm -D --defined-only` 过滤 `lvmps_*` 与预期集合精确相等（无 extra/missing）；旧 14 均定义 `lvmps_kernel_plugin_v1` + 对应 ops 符号。

## 4 观察到的 SHA-256（工作树/产物；非 lead 冻结清单）

- 完整产物列表：`runs/20261220-wp07-precheck-01/observed-artifacts-sha256.txt`（2 库 + 23 kplug `.so` = 25 项）；完整输入源/头 SHA 表：同 run `env.md`。
- 关键产物：`lib/v111/liblvmps_v111.a` = `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`；`lib/v111/libcic.a` = `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`。
- 新 9 包装器示例：`kplug_effects.so` = `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335`；`kplug_bridge.so` = `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8`；`kplug_bridge_python.so` = `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230`；其余见文件。
- 这些 SHA 是本次 precheck 观察值，不冒充 lead final6 冻结清单（25 项）；正式 signoff 以 `--freeze-file` 逐条重算比对为准（已通过，见 `SIGNOFF-REPORT.md`）。

## 5 未覆盖项/残余

- 预检已由 final6 正式 signoff 接续（321/321；25/25 SHA 校验，见 `SIGNOFF-REPORT.md`）。
- MPS-30/53 整项不由此切片关闭；MPS-30 固定点/隐式特权/替换路径、MPS-53 outbox 其它子项由 lead 在 T5 矩阵中结合其它 WP 裁定。
- `kplug.resource` 按 D-9 仅 AVAILABLE，不要求匹配；scheduler/verify_hooks 无产品产物；verify_hooks 仅以独立 fixture 验证 OPTIONAL 计数语义。
- 同 wrapper `.so` 为单映射单实例：直接重复 init 返回 NOT_READY；未把同 wrapper 同时装入两个 loader 实例作为受支持部署验证。
- 未在本 WP 复跑 M1 七材料组 seal/commit；已核 M1 catalogue 不变与旧 14 真实 loader 装载/ops 解析。
- bridge/bridge_python 仅验证宿主 `LVMPS_BRIDGE_SYMBOL` 共享与指针/语言/path 类别；解释器生命周期、其它语言桥、跨进程路径不在本 WP。
- U3 断电耐久、U6 真实多进程/内核隔离、U7 GPU/Lean、其它 U 外部证据不在本 WP 范围。