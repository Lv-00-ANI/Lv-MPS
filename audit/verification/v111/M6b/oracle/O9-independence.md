# O9 独立性、静态面与运行器诚信（M6b-P09/P10）

| 项 | 内容 |
|---|---|
| 条款 | T5 §2.3/§2.4/§2.6/§2.8/§2.10、§1.4；AGENTS.md §8/§9/§10；D13 附录 B/C；P-013 D9 |
| 观察面 | 探针/夹具/运行器/静态探针源、编译命令行、include 路径、oracle 来源文档、evidence 目录、result.json |
| 独立生成 | 静态扫描 + 变异对照 + 运行器自检 |

## 静态面检查项（S1–S12）
- S1 探针只 include 公共头 `include/lvmps/**` 与 `tests/v111/independent/m6b/probes/*` 本地头；不得 include `src/v111/**`、`tests/v111/unit|negative|adversarial/**`、`external/**`、旧 `src/runtime`/`tests/*` 头；除公开 ops 入口外无实现内部符号调用（store/artifact/recovery ops 入口符号字符串由头宏定义；artifact provider open/close 与 recovery 若需额外入口按报告登记并在白名单）。
- S2 不读实现预期表/旧 `tests/negative/expected.json`/旧 309 结果/实现测试源；探针不含 expected 表（独立构造预期或独立模型复算）。
- S3 独立模型复算：FNV-1a 64（offset basis 0xcbf29ce484222325、prime 0x100000001b3）、SHA-256、LVMPS-RM 编码/解析、LVMPS-BR envelope、绑定规范字节、首差异偏移、LVMPS-TS 头字段/哈希，均用探针侧实现，不调用实现私有 helper；与公开 encode/decode 交叉时独立生成输入。
- S4 所有临时仓库/存储根/归档/发布区/故障工具在 `/var/tmp`（探针通过 TMPDIR/固定根 + 每 run 独立 scratch；运行器记录实际路径）；不向仓库写入构建产物；构建私有 BUILD。
- S5 运行器证据：新 run 目录独占创建（存在即拒）；result.json 含 target(commit/dirty/tree_hash/lib_sha256/kplug/libcic SHA)、环境、探针 verdict/计数、EU 矩阵、MPS 切片、legacy_309_counted=false、uncovered、命令；raw 日志含命令/rc/signal/timeout/start_error/elapsed/stdout/stderr。
- S6 计数与判定：每个探针 finish 计算 expected/checked/passes/failures/blocked、formula_ok；expected==0 或 checked==0 或公式不平 → fail；blocked>0 → blocked；任何探针 fail/error → 整个 run 非 0 且 EU/MPS 标失败；blocked 永不等于通过。
- S7 对外依赖：M6b 头/探针不引入未登记外部库/命令（除 git CLI、POSIX 系统调用、libc、pthread/dl/m）；静态检查探针链接参数（无 Python/OpenSSL/GPG 等）；实现侧依赖由依赖登记表与 git 缺失探针覆盖；不验签（无 gpg/openssl 调用）。
- S8 旧 309/旧树隔离：独立树不引用旧树；运行器/静态探针确认不编译旧树；legacy 计数恒 false。
- S9 oracle 与 MPS 映射诚实：O1–O8 存在且各有条款/观察/正负例/判定；EU→探针、MPS→探针映射引用的探针存在；未覆盖项（§5）显式；不把 M6b 切片写成关闭整项或 G 门；不宣称生产可用。
- S10 证据 append-only：已存在 run 目录不修改；README/report 只追加运行记录；本轮 planning 与 signoff 分开命名；planning 不计验收。
- S11 变异对照：静态探针含“故意构造的违规样本”检测（如 include 私有头、引用 expected.json、blocked 当 pass 的伪结果）能标为失败，证明检查非空转；探针侧至少一个单点否定/篡改对照（如坏 magic/坏摘要）实际被拒。
- S12 运行器自检（P10）：注入伪探针输出（零判据、计数不平、blocked、timeout/信号/启动失败、空检查、假 pass）均被判 fail/blocked，不得通过；合法 1/1 pass 通过；分类函数（负例超时/信号/启动失败不算拒绝）正确。

## 判定
- 任一 S 检查失败/证据自相矛盾/读实现预期表/越界写区/将 planning 或 blocked 当验收 → 该部分失败；整 run 不得签收。
