# 证据记录模板（M6b）

每条用例/运行证据至少含：

| 字段 | 内容 |
|---|---|
| MPS / EU / 探针 | 如 MPS-54 / EU1 / M6b-P01 用例名 |
| 要求与条款 | D13 章节、P-013、T5 条目、公共头行/契约报告条目 |
| 论域/实现版本 | 仓库 commit、tree_hash、liblvmps_v111.a SHA-256、libcic SHA-256、相关 kplug SHA-256 |
| 环境 | uname/发行版、GCC、make、git、Python（如用）、文件系统；链至 env.md |
| 前置状态与输入 | 临时根/仓库/制品/绑定/快照/登记/待定构造；输入摘要（digest） |
| 操作序列 | 调用顺序、故障注入点与注入值（env 变量/外部文件截断/翻转/只读） |
| 独立预期与来源 | oracle 文件与条款；探针侧独立模型复算值；失败时记录的期望三元组 |
| 运行命令 | 完整可复跑命令（含 BUILD/RUNS 参数、环境变量） |
| 观察记录 | 退出码/信号/超时/启动错误；返回 status/reason/detail；outcome/achieved/persisted；报告计数；外部 git 输出/文件字节/digest；provider 调用次数 |
| 偏差 | 与独立预期的差异；已排除的环境因素；契约歧义与 lead 裁定引用 |
| 结论 | 通过/失败/阻断/需外部证据/未执行 |
| 未覆盖与不能外推 | 适用范围、限制（如 U2/U3/U4） |
| 复核 | 复核人/命令/输出位置 |

故障/损坏试验另存：注入前文件/对象摘要、注入方式与偏移、注入后摘要、重开后的重读事实。
证据目录 append-only：`runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`；planning 与 real-abi 分开命名；不覆盖既有 run。
