# M0 证据记录模板（每次 run）

复制/引用 `runs/<run-id>/` 下的产物；每次运行使用新 run-id，旧 run 不覆盖。

## 元数据

- run-id：`<YYYYMMDD>-<commit12>[-dirty-<treehash8>]-<backend>-<seq>`
- backend：`real-abi` | `model-selftest` | `external-process`
- 日期/UTC：见 `env.md`
- 提交 / 工作树指纹：`env.md`、`result.json.target`
- 目标库 SHA-256：`result.json.target.lib_sha256`（若有）
- 环境：`env.md`（uname/GCC/Make/git/Python）
- 写区：本目录只增不改；实现/公共头/Makefile 未由验证方修改

## 命令

```sh
# 实际命令见 env.md “commands” 与各 raw 日志首行
```

## 探针结果

| probe | backend | verdict | expected/checked | pass/fail/blocked | 证据 |
|---|---|---|---|---|---|
| M0-Pxx | | | | | `raw/M0-Pxx.log` / `result.json` |

## 逐项判定

- EC1 固定点：通过/失败/阻断/未执行 + 依据（case 名、raw 行）
- EC2 调用门：…
- EC3 故障事实：…
- EC4 构建锁与树隔离：…
- EC5 合成内核插件装载：…
- EC6 旧 309 不计：…
- EC7 诊断/证据自检：…

## 偏差与失败

- 与独立 oracle 的偏差（case、预期、观察、原因分类：实现缺陷 / 契约缺口 / 环境 / 探针错误）
- 超时/信号/启动失败/断言失败单列，不计成功拒绝

## 未覆盖与不能外推

- 未执行项、外部依赖（断电/多进程/真实发布等）、MPS 覆盖边界
- 模型后端与旧 309 均不计入 v1.11 通过证据

## 复核

- 复核人 / 复核命令 / 复核结果位置
