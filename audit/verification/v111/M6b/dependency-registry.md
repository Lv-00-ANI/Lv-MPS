# M6b 外部依赖登记（MPS-18 切片）

| 依赖 | 身份/版本 | 契约/最小能力 | 引用方 | 依据 | 兑现条件 | 证据位置 | 状态 | 失效后果 |
|---|---|---|---|---|---|---|---|---|
| git CLI | 系统 `git`（WSL 实测 2.34.1） | 标准 git 仓库读写、plumbing、CAS/ref/tag/commit-tree/fsck、`merge-base --is-ancestor` | `src/v111/boot/git_cli.c`（M6b 扩展）；P04/P05/P06/P08 外部核对 | D13 §18.3、P-013 D5；T5 MPS-32/18 | 可用、版本满足、标准仓库 | P04 真实 git 外部核对；P08 PATH 去 git 前提移除（显式失败、ref 不动）；env.md 记录版本 | realized（本地 WSL）；版本漂移另记 | 结构提交/回滚/归档/段链显式失败（git.unavailable/git.io/not_repo）；不得静默成功 |
| POSIX 文件系统（AT1/AT2/AT3 原子发布/同步） | Linux/WSL2 本地文件系统（ext4/overlay 由 BUILD 目录所在卷决定） | 同目录独占暂存、完整写/短写检查、fsync 文件/目录、rename/link 原子发布；目录枚举 | store（对象/日志/缓存/快照/绑定/归档）、artifact（两区/发布） | D13 §12.2、P-013 D7；T5 MPS-54 | 文件系统提供原子 rename/fsync；失败显式报告 | P01/P02 正常路径；P08 fsync_file/fsync_dir/rename/write/enospc/short_write 注入；POWERLOSS_UNVERIFIED 声明 | realized（功能/进程崩溃级）；**断电不声称** | 写/同步失败非成功、旧状态保留或未知重查；能力不足拒绝耐久操作 |
| 断电/介质耐久 | WSL2 虚拟文件系统/宿主磁盘 | 真实块设备断电后持久性 | 全部耐久声明 | D13 §12.2；T5 U3 | 需真实 Linux VM/硬件或批准的故障注入 | 实现恒报 POWERLOSS_UNVERIFIED；P01 验证该标志；P08 只做进程/故障注入 | **未验证（U3）** | 不得把 WSL 结果外推为任意 Linux 断电保证；相关子项保持未关闭 |
| 外部发布制品区/发布流程 | GitHub Releases 或等价独立区域；本地测试用 `/var/tmp` 目录替代 | 不可变、内容寻址、独立于开发缓存；清单可核对 | artifact 服务；P05 本地 provider | D13 §12.1/§18.3、P-013 D5；T5 MPS-32 | 本地目录可验证机制；真实承载/流程需发布方提供 | P05 本地 release/ 区 put/verify/locate/publish/verify_release；U2 未覆盖 | 机制 realized；**真实承载未验证（U2）** | 真实发布/制品区可用性不由本地通过声称；MPS-32 保持外部未关闭 |
| 签名与信任锚 | 分离式 `lv_signature_ref`（形状/摘要一致）；真实 gpg/密钥/验签流程未定义 | 底层只校验引用形状与 signed_digest；不验签、不取密钥、不判信任 | image.h/artifact.h；P05/P09 静态扫描 | D13 §12/§18；P-013 D5；T5 MPS-32 | 发布方/操作者提供流程、密钥、信任锚与验签证据 | P05 伪造签名引用仍 signature_verified=0 且不被判“已验”；P09 静态扫描无 gpg/openssl；U4 未覆盖 | **未验证（U4）**；底层“不验签”已机制验证 | 签名存在不得当信任；真实发布关闭需 U2/U4 |
| C 工具链/构建 | GCC 11.4.0、GNU make、binutils、CPython 3.10.12（仅构建/运行器；M6b 库不嵌入 Python） | C17；独立 BUILD；`python3-config --embed` 供全量归档链接（M7/M1 目标） | 构建/验证工具；P09 静态扫描 | T4/T5；P-013 D9 | 可用且版本记录 | env.md；P09 静态面 | realized（验证工具）；非 lv-MPS 运行时依赖 | 构建/验证不可复跑；不属 M6b 机制依赖 |
| 时钟 | 系统单调时钟（`lvmps_clock_mono`）/墙钟（日志 occurred_at） | 单调 boot_generation 时钟；到期比较 now>=deadline；墙钟仅显示 | 绑定到期/恢复 now 评估；日志时间戳 | D13 §4/§12；binding.h | 同 boot generation 单调 | P03 过期/有效期边界；P07 账本 occurred_at 非零 | realized（WSL 时钟） | 时钟 basis 不符按过期/不可用失败关闭；不用于跨 boot 比较 |
| 独立算法实现（探针侧） | SHA-256/FNV-1a 64（C 实现于探针 m6b_model.c） | 独立复算 LVMPS-RM/LVMPS-BR/绑定/快照/首差异 | P02–P08 oracle | T5 §2.6 独立 oracle | 探针侧实现，不调用实现内部 helper | S11 静态检查；P03/P05 字节级比对 | realized（测试工具） | 复算不符即判失败；非被测机制外部依赖 |
| 外部网络/服务 | 无（M6b 实现不访问网络） | 不引入网络客户端 | 实现静态扫描 | D13 §12/§18；P-013 D5 | 静态无 socket/curl/wget/http | P09 S12 扫描 | realized（无） | 若出现未登记网络使用 → 静态/验证失败 |

## 前提移除记录（MPS-18）
- 移除 `git`（PATH 不含 git）：P08 验证结构写/提交显式失败、ref 不推进、无完成宣称；恢复 git 后可用。相关“结构写/历史/段链通过”结论在 git 缺失条件下失效，不能沿用；本轮 signoff 不依赖缺 git 的通过。
- 移除/篡改文件系统能力（只读、fsync/rename/write/ENOSPC/短写注入）：P08 验证拒绝/未知/旧状态保留；相关耐久完成结论不成立。
- 移除制品区/签名信任：P05/U2/U4 → 相关 MPS-32 关闭结论保持未关闭。
- WSL 断电：U3 → 相关断电耐久子项保持未关闭；实现显式 POWERLOSS_UNVERIFIED。
