# O5 — 合成内核插件装载/失败清理独立 oracle

- 条款：架构 §3.4.3–3.4.4、§5.1–5.3；P-013 D1/D5；MPS-30/49 的 M0 基础。
- 观察面：loader 端口（真实实现由 Stage-0/装载器公开入口或合成 `.so` 夹具适配）+ 清单枚举 + 失败后的可观察计数/状态 + 外部文件（如产物/清单，若公开）。不读内部注册表。
- 独立模型：装载器维护活动插件集合；每个插件记录 id/version/abi/state/Cell 世代；init 失败或 ABI/元数据校验失败不得留下半注册项；替换失败保留旧代；卸载移除活动项。

| 断言 | 预期 |
|---|---|
| 正例 | 合成插件装载成功：count=1、state=active、id/version/abi 一致、Cell 世代非零 |
| 清单一致 | 连续装载多个：按装载记录枚举，集合与已成功装载集合一致，无多/漏 |
| init 失败 | 返回失败；count 不变；按 id 查询 not-found；无半注册；随后合法装载成功（无卡死槽位） |
| ABI 不符 | 拒绝（ABI 类）；不执行 init；count 不变；既有插件不受影响 |
| 元数据缺失 | 拒绝；无残留 |
| 重复 ID | 非替换装载同 id 被拒；原插件仍 active |
| 卸载 | 成功移除；count 减一；未知 id → not-found；不影响其他插件 |
| 卸载后重装 | 同 id 可再装载；状态正常 |
| 替换失败保旧代 | X v1 active→装 X v2 且 init 失败：失败、X 仍 v1 active；随后装 v2 成功则新版 active、旧代不再 active |
| 失败后清理 | init 失败不留活跃 Cell/在途计数；后续装载/运行正常 |

M0 边界：仅验证"装载→记录身份/Cell→失败清理/旧代保留"；不要求初始材料完整装配、A/B/L 授权绑定、类型/检查绑定；这些属 M1–M3。合成插件夹具应覆盖：ok、init-fail、bad-abi、missing-meta、duplicate、replace-fail 六类。真实 ABI 映射（I5）前，L1–L10 仅有模型自检证据，不得记为 M0 通过。

变异对照（模型）：`loader_fail_no_cleanup`、`loader_abi_ignore`、`loader_meta_ignore`、`loader_dup_overwrite`、`loader_failed_replace_drops_old`、`loader_list_drop`。要求均被检出。

未覆盖：真实 dlopen/符号/元数据解析、Stage-0 监督/重启、内核插件清单与真实装载集合的完整比对（M0 只验合成夹具）、内核更新/回滚/自举（M6c）。

## 公共契约对齐（2026-12-18）

- 真实 ABI（`kernel/plugin.h`）：`lvmps_plugin_loader_{create,load,unload,get,count}`；入口符号 `lvmps_kernel_plugin_v1`；描述含 api_version/kind/version/plugin_id/id_hash/abi_major/minor/required_mechanisms/dependencies/build_id/init/fini；load 成功创建 Cell（CREATED→LOADING→READY）；**init 失败仍调 fini**，清理成功则 Cell FAILED→DESTROYED；**load 失败会存 FAILED 记录（容量允许时）**，`count` 统计含失败尝试的记录；`unload` 按 **load_id**；USER 角色 M0 拒绝 `LV_E_OUT_OF_SCOPE`；期望 id/hash/version 不符→`LV_E_TYPE_MISMATCH`；缺机制→`LV_E_NOT_READY`；fini 失败保留 `FINI_FAILED` 可重试；M0 不提供内核插件替换（替换/依赖激活属 M3/M6c）。
- 因此抽象模型端口（按 plugin_id 枚举、失败不留记录、REPLACE 语义）只用于自检；**真实 P05 适配必须**：用合成 `.so` 夹具（ok / init-fail / bad-abi / missing-meta / duplicate-id / fini-fail / 缺机制），断言失败后无 ACTIVE/LOADING 残留、FAILED 记录可查且 state=FAILED、Cell 已销毁、后续合法 load 成功、`unload(load_id)` 成功/未知 id 拒绝；替换失败保留旧代（L9）在 M0 无公共替换入口，**移出 M0**（M3/M6c 验）。
- 模型 L1–L10 保留为探针逻辑/变异对照；真实用例编号另立（P05R-*），不把模型通过记入 M0。

## 实跑结果（task-15，2026-12-18）

- 真实 loader 由 **M0-P15**（`probes/real_loader_probe.c`，公开头 + 合成 `.so` 夹具）直接验证：10/10 通过（ok/alt 装载、FAILED 记录+init 失败仍调 fini+Cell 销毁、bad ABI/缺入口/重复 ACTIVE id 拒绝、unload、USER/expected-id、记录容量含失败尝试 `E_POOL_FULL`）。
- 抽象端口 P05 的模型语义（按 id 枚举、失败不留记录、REPLACE）与真实 loader（load_id、FAILED 墓碑、M0 无替换）不同：`real_adapter.c` 下 P05 显式 **blocked**，不冒充通过；替换/依赖激活/旧代保留属 M3/M6c。
- **Stage-0 boot A0**（select/verify_image/load_initial/commit/abort）尚未独立执行，待 m0-boot 修复后补 P16。

## task-16 更新：Stage-0 boot A0（P16 实跑 12/12）

- `probes/real_boot_probe.c` 直接验证 `lvmps_boot_{create,select,verify_image,load_initial,commit,abort,status}`：仅受信 commit；dev 无签名 / release 签名引用一致性（不验签名）；A0 仅置 `LV_BOOT_CHECK_A0`、A1–A3 清零；artifact 列表/相对路径/SHA-256 摘要为 A0 条件；初始材料经真实 loader 装载，失败清理已装载初始插件（卸载+fini+Cell 销毁+FAILED）；USER 角色拒绝；pre-commit abort 清理且可重试；post-commit abort 拒绝且已提交插件保持 ACTIVE；release-signed 全流程。
- A1–A3 候选检查、旧代保留/回滚/前滚、元进程重建属 M6c，未覆盖；签名验证/信任锚属部署策略（底层不校验）。
