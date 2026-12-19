# O10 独立性、证据诚实与范围

- 依据：AGENTS.md §8/§9（实现与独立验证分离）、T5 §1（独立性、反例与 oracle 异源、判定语汇）、T5 §2（证据体系）、P-013 D9；本 M2 验收计划。

## 不变量

1. 探针只 include `include/lvmps/**` 与探针本地头；不 include `src/v111/internal/**`、旧树头、实现测试；不链接实现测试对象；只链接真实库/初材与探针夹具。
2. 不读实现预期表、`tests/negative/expected.json`、旧 309 结果或实现内部状态表作为 oracle；oracle 由 D13/T5/P-013/冻结头独立推导；M2 契约只对齐 ABI/错误映射。
3. 负例口径：返回码+具名 reason+零效果同时成立；超时/信号/启动/编译失败不算成功拒绝；零判据/空检查/计数不平判失败；blocked-only 判 blocked；planning 自检不计验收。
4. 证据 append-only：`runs/<run-id>/` 只增不改；记录 commit/tree_hash/lib SHA/探针二进制 SHA、命令、环境、原始日志、每 case、退出判据、MPS 切片、未覆盖、`legacy_309_counted=false`。
5. 范围诚实：M2 仅 MPS-41/42/43/45/47 切片；不关闭整项/G 门；未执行/未覆盖显式；不把 M2 写成完整实现/生产可用；不隐藏失败、契约缺口或探针自身缺陷（探针修正保留记录）。
6. 实现与验证分离：验证写区仅 `audit/verification/v111/M2/**` 与 `tests/v111/independent/m2/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交。

## 可观察/可检查

- 静态面脚本（S1–S9）：include 面、旧树/预期表引用、探针注册表与源码齐全、oracle/计划/文档在盘、公共头自包含（可经 v111-check 复跑）、配置与运行器一致、无旧 309 计数。
- 运行器自检（R1–R7）：空判据/计数变异/超时/信号/启动失败/blocked-only/run 目录只增。
- `result.json` 自洽：probes 全 pass 才可判通过；target/环境字段一致；exit_criteria/mps_slice/uncovered 存在。

## 判定

- 静态面任一项失败→EU8 失败（独立性/诚实性缺陷）。静态面通过不等于实现正确，只证明验证材料独立且诚实；实现正确性由 P01–P09 真实 ABI 决定。
