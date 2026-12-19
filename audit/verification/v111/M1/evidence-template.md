# M1 证据记录模板（每次 run）

复制/引用 `runs/<run-id>/` 下的产物；每次运行使用新 run-id，旧 run 不覆盖。

## 元数据

- run-id：`<YYYYMMDD>-<commit12>[-dirty-<treehash8>]-real-abi-<seq>`
- backend：`real-abi`（M1 主证据）；模型/自检仅探针有效性，不计验收
- 日期/UTC：见 `env.md`
- 提交 / 工作树指纹：`env.md`、`result.json.target`
- 目标库 / 探针二进制 SHA-256：`result.json.target.lib_sha256` 与 `probes[].binary_sha256`
- 环境：`env.md`（uname/GCC/Make/git/Python/构建目录）
- 写区：本目录只增不改；实现/公共头/Makefile 未由验证方修改

## 命令

```sh
# 实际命令见 env.md “commands” 与各 raw 日志首行
```

## 探针结果

| probe | backend | verdict | expected/checked | pass/fail/blocked | 证据 |
|---|---|---|---|---|---|
| M1-Pxx | | | | | `raw/M1-Pxx.log` / `result.json` |

## 逐项判定（EU1–EU8）

- EU1 初始材料与启动根：通过/失败/阻断/未执行 + 依据（case 名、raw 行、对照是否非空转）
- EU2 基础类型/检查器根与无自证：…
- EU3 类型注册 + CIC 最小绑定：…
- EU4 内核默认授权最小 + 默认拒绝：…
- EU5 检查+占用同一提交：…
- EU6 C 直接插件受查：…
- EU7 受限任务准入/拒绝/结算：…
- EU8 故障事实/默认处置/无假通过：…

## 偏差与失败

- 与独立 oracle 的偏差（case、预期、观察、归因：实现缺陷 / 契约或可观察性缺口 / 探针自身 / 环境）
- 超时/信号/启动/编译失败单列，不计成功拒绝
- 探针自身修正记录（保留修改前现象与依据）

## 未覆盖与不能外推

- 未执行项、外部依赖、MPS 切片边界；旧 309/旧 expected 不计入 v1.11/M1 证据
- M1 仅受限；M2–M8 能力未覆盖

## 复核

- 复核人 / 复核命令 / 复核结果位置
