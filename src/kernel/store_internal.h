/* lv-MPS 存储逻辑层（规格 §10）—— 非 ABI 内部脸
 *
 * 规格依据（LV-MPS-ENG-SPEC-001@v1.2）：
 *   §10.1  三个平面：版本库 / 日志 / 缓存；缓存可重算，不得成为事实来源
 *   §10.2  一切皆增量：回滚 = 新提交，历史永不改写
 *   §10.3  段归档：segments/<段名> 已归档、repo 当前活跃段；
 *          段间锚点为 "Continues-From: <旧段名>#<提交标识>"
 *   §10.9  目录全貌：data/{repo,segments,journal,cache,types-snapshot}
 *   §6.8   约束集缓存与重建：缓存携带 type_id/type_version/content_hash/
 *          cache_digest/created_by；崩溃后必须从 types-snapshot + 实例注册表重建；
 *          重建结果须与崩溃前缓存规范字节等价
 *   §9.3   原子文件替换 = 「要么旧要么新」（本层 write 对象级原子性的规格依据）
 *   §14.6  I-S1 版本库历史永不改写 / I-S3 段间锚点存在因果链不断 /
 *          I-S4 缓存重建规范字节等价
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 *
 * ---------------------------------------------------------------------------
 * 本层是**逻辑层**，不直接调用 fopen/WriteFile/OpenFile
 * ---------------------------------------------------------------------------
 * 所有持久化都经过 lv_store_io 的三个回调（read / write / list）。
 * 真实文件系统绑定是 lv_store_io 的**一个实现**，不是本层的一部分：
 *   1. 逻辑可测：内存 IO 就能跑全部判据，不需要真实文件系统；
 *   2. 平台无关：未来 io_uring / POSIX / 内存 都能接同一个脸；
 *   3. **IO 失败必须能注入**：崩溃恢复的正确性主要靠「IO 半途失败」来验，
 *      直接调文件 API 就注入不了（可注入性是正确性的前提）。
 *
 * 本头不是 ABI 面（与 src/kernel/internal.h 同一定位）：lv_mps.h 是共享只读头，
 * 由协调者维护；本批（B10）的新符号只在这里声明，测试以 -Isrc 直接包含。
 *
 * ---------------------------------------------------------------------------
 * 版本库平面的存储模型（本层的映射，不改变 §10.3 的语义）
 * ---------------------------------------------------------------------------
 *   segments/<段名>/<8 位序号>   一个对象 = 一个提交记录（只写一次，永不重写）
 *   segments/<段名>/00000000     首提交；非根段的首提交是**锚点提交**
 *                                （空载荷，携带 "Continues-From: <旧段名>#<id>" 尾注）
 *
 *   - 根段固定名为 "repo"（对齐 §10.9 的「repo 当前活跃段」）。
 *   - 活跃段 = 锚点链的末端（没有任何段把它写进自己的锚点）；段号由引用关系导出，
 *     与 §10.3「这与层号由引用关系导出同构」同一构造。活跃段不靠单独的指针文件
 *     表示，因此归档不需要 rename/delete（IO 抽象没有这两个原语）。
 *   - 归档 = 写新段的首提交（一次 write 即提交点）：旧段对象的字节从头到尾不碰，
 *     I-S1 由「旧段对象在归档后没有任何写路径」结构性保证；负例用字节快照核对。
 *   - 一次 append = 写一个全新的提交对象（不是重写段文件），所以写失败不会破坏
 *     已有提交；同一实例可原地重试，open 会把撕裂的尾部对象当作未完成提交丢弃
 *     （§10.7「不完整条目整体丢弃」的同精神）。
 *
 * 提交记录（单对象，自描述，含校验和；对齐 §10.7 的条目标题口径）：
 *   "LVC1" | seq u32 | id u64 | parent u64 | anchor_len u16 | payload_len u32
 *          | anchor[anchor_len] | payload[payload_len] | crc32 u32
 *   - id = FNV-1a 64 覆盖除 id/crc 外的全部字段（内容标识 = 提交标识）；
 *   - crc32（IEEE）覆盖除自身外的全部字节；
 *   - parent = 段内上一提交的 id（seq==0 时为 0）。
 *   小端序；长度与校验和先于载荷判定 => 半途写入只会留下可判定的撕裂尾部。
 *
 * ---------------------------------------------------------------------------
 * 缓存平面（I-S4 / §6.8）
 * ---------------------------------------------------------------------------
 *   types-snapshot/<content_hash 16 hex>   类型定义不可变快照（只追加、内容寻址）
 *   instances/<实例 id>                    实例注册表记录（type_id/version/快照哈希）
 *   cache/<实例 id>                        编译后的约束集缓存（含版本绑定头）
 *
 * 重建函数吃「类型快照 + 实例注册表」，产出规范字节；它**不读 cache/ 平面**。
 * 校验函数先校验 content_hash 链（快照对象的内容哈希必须等于其名字），再拿重建
 * 结果与磁盘缓存逐字节比对；不等 -> E_INTERNAL 并给出首个差异偏移。
 * 本层没有「把 cache/<id> 直接当约束集用」的接口：缓存唯一的用途是被校验/被丢弃重建。
 * 这条是三平面边界（§10.1）的载体：缓存不是事实来源。
 *
 * ---------------------------------------------------------------------------
 * 错误码（只用 src/lv_mps.h 的既有闭集，不新增码；§14.7「未发射的码不加」）
 * ---------------------------------------------------------------------------
 *   E_INTERNAL      非法入参（NULL/空串/闭集外造型）、对象内容不自洽、
 *                   锚点格式错、链断、内容哈希不符、重建与缓存不等
 *   E_STALE_HANDLE  对象不存在（段/提交/快照/实例/缓存）
 *   E_ARENA_FULL    调用方 arena 不足；容量上限（段数/提交数/名字过长）；
 *                   读缓冲容量不足（*out_len 给出所需长度）
 *   E_TYPE_MISMATCH 身份冲突（重复归档名、注册表重复 id、同一内容地址下出现不同内容）
 *   E_NOT_READY     归档空段（没有可继续的用户提交）
 */
#ifndef LV_MPS_KERNEL_STORE_INTERNAL_H
#define LV_MPS_KERNEL_STORE_INTERNAL_H

#include "lv_mps.h"
#include "kernel/constraint.h"

/* ---------------------------------------------------------------- 容量常量 */

/* 段名：小写字母、数字、连字符；1..31 字符（文件系统绑定留余量） */
#define LV_STORE_SEG_NAME_MAX      31u
#define LV_STORE_SEG_NAME_CAP      (LV_STORE_SEG_NAME_MAX + 1u)

/* 内容标识：64 位 FNV-1a，渲染 16 位小写十六进制 */
#define LV_STORE_HASH_CHARS        17u

/* 锚点尾注上限："Continues-From: " + 段名 + '#' + 16 hex */
#define LV_STORE_ANCHOR_MAX        79u

/* 段数上限（进程内固定控制块；与 journal 的写入者子账同口径） */
#define LV_STORE_MAX_SEGMENTS      64u
/* 单段提交数上限（8 位序号对象名的可表示范围之内，显式设上限而非静默溢出） */
#define LV_STORE_MAX_COMMITS       1000000u
/* 单提交载荷上限（版本库承载核心结构，不是大对象存储） */
#define LV_STORE_MAX_PAYLOAD       (1024u * 1024u)

/* 类型快照：层数 / 每层条目数 / 键与层名长度 / 编码后总长 */
#define LV_STORE_MAX_SNAP_LAYERS   8u
#define LV_STORE_MAX_SNAP_ENTRIES  64u
#define LV_STORE_MAX_KEY           63u
#define LV_STORE_MAX_SNAPSHOT      (128u * 1024u)

/* 缓存编码总长上限 */
#define LV_STORE_MAX_CACHE         (256u * 1024u)

/* 实例 id 上限（与登记表 id 口径一致：63 + NUL，G21） */
#define LV_STORE_MAX_INSTANCE_ID   63u
#define LV_STORE_INSTANCE_CAP      (LV_STORE_MAX_INSTANCE_ID + 1u)

/* ---------------------------------------------------------------- IO 抽象 */

/* 读一个对象。语义（绑定实现必须满足）：
 *   - 对象存在：*out_len = 对象长度；buf == NULL 或 cap == 0 时只回长度并返回 LV_OK；
 *     cap >= 长度时把内容写入 buf 并返回 LV_OK；cap < 长度时不写 buf，返回 E_ARENA_FULL
 *     且 *out_len 给出所需长度。
 *   - 对象不存在：返回 E_STALE_HANDLE，*out_len = 0（0 不代表「空对象」）。
 *   - IO 故障：返回绑定的错误码（本层原样上抛），*out_len 不可依赖。
 *   - 本调用不得修改任何对象。 */
typedef lv_err (*lv_store_read_fn)(void *io, const char *name,
                                   uint8_t *buf, size_t cap, size_t *out_len);

/* 写一个对象（**对象级原子性**，规格 §9.3「原子文件替换：要么旧要么新」的同精神）：
 *   - 成功：对象内容恰好是 buf[0..len)。
 *   - 失败：对象内容可能是 buf 的**任意前缀**（含空、含完整长度为 len 的情况），
 *     但绝不允许是「中间被改写」或「与 buf 无关的内容」。返回绑定的错误码。
 *   - len == 0 表示「空对象」；本接口没有删除原语（规格 §10.8「日志一般不删，
 *     靠人工删除」——删除属管理插件/人工，不是存储逻辑层的原语）。
 *   - 名字冲突时整体替换（版本库平面从不重写旧段，靠调用规约，不靠 IO 强制）。 */
typedef lv_err (*lv_store_write_fn)(void *io, const char *name,
                                    const uint8_t *buf, size_t len);

/* list 的逐项回调：name 以 NUL 结尾，len 是对象长度。
 * 返回非 LV_OK 终止枚举并把该码作为 list 的返回值（回调不得重入同一 io）。 */
typedef lv_err (*lv_store_list_cb)(void *ctx, const char *name, size_t len);

/* 枚举名字以 prefix 开头的对象（顺序未定义；前缀为 NULL 视作空串）。 */
typedef lv_err (*lv_store_list_fn)(void *io, const char *prefix,
                                   lv_store_list_cb cb, void *ctx);

typedef struct {
    lv_store_read_fn  read;
    lv_store_write_fn write;
    lv_store_list_fn  list;
    /* 绑定上下文：每次回调的第一个实参。绑定实现把自己的对象放这里
     * （内存绑定 = lv_store_mem_io；文件系统绑定 = 其句柄）。
     * store 打开时整体拷贝本结构，因此调用方 struct 本身可以随后释放，
     * 但 self 指向的对象必须活到 store 关闭（回调要用它）。 */
    void             *self;
} lv_store_io;

/* 内存 IO：IO 契约的参考绑定 + 故障注入器（测试/平台无关回退）。
 * 它**不是**本层的文件系统绑定；真实绑定是 lv_store_io 的另一个实现。 */
typedef struct lv_store_mem_io lv_store_mem_io;

lv_store_mem_io *lv_store_io_mem_create(lv_arena *a, size_t capacity);
const lv_store_io *lv_store_io_mem_face(lv_store_mem_io *m);

/* 故障注入：第 call 次 write（1 起）先落下 prefix_bytes 字节再返回 fail_err。
 * 这正是「半途失败」：对象内容成为 buf 的前缀，调用方能观察到 error 但字节已部分落盘。
 * prefix_bytes >= 请求长度 == 整段已落盘后才报错（「结果未知」的一种合法形态）。 */
void lv_store_io_mem_fail_write_at(lv_store_mem_io *m, uint32_t call,
                                   size_t prefix_bytes);
void lv_store_io_mem_fail_read_at(lv_store_mem_io *m, uint32_t call);
void lv_store_io_mem_fail_list_at(lv_store_mem_io *m, uint32_t call);
void lv_store_io_mem_clear_faults(lv_store_mem_io *m);

/* 原始写：绕过故障注入与调用计数（测试用来模拟外部篡改/伪造对象） */
lv_err lv_store_io_mem_seed(lv_store_mem_io *m, const char *name,
                            const uint8_t *buf, size_t len);
/* 直接读某对象的字节（不经过 read 回调、不计调用数；用于字节级留证） */
const uint8_t *lv_store_io_mem_peek(lv_store_mem_io *m, const char *name,
                                    size_t *out_len);
uint32_t lv_store_io_mem_write_calls(const lv_store_mem_io *m);
uint32_t lv_store_io_mem_read_calls(const lv_store_mem_io *m);
uint32_t lv_store_io_mem_list_calls(const lv_store_mem_io *m);
size_t   lv_store_io_mem_bytes(const lv_store_mem_io *m);

/* ---------------------------------------------------------------- 三个平面 */

/* §10.1 的三个平面。本层实现版本库与缓存两个平面的逻辑；日志平面的内存语义
 * 由 B7-b（src/kernel/journal.c）承载，其物理绑定是 lv_store_io 的另一实现
 * （不在 B10 范围，见 audit/report-B10.md）。
 * 本枚举的作用是把 §10.1 的表格落成可机械检查的载体（单测逐平面核对名字与回滚方式）。 */
typedef enum {
    LV_PLANE_REPO    = 0,   /* 版本库：核心结构，低频，可版本化 */
    LV_PLANE_JOURNAL = 1,   /* 日志：运行时状态，高频，只追加 */
    LV_PLANE_CACHE   = 2,   /* 缓存：约束集，可重算 */
    LV_PLANE__COUNT  = 3
} lv_store_plane;

/* §10.1 表格第一列 / 第四列的字面投影（不解释、不翻译成策略） */
const char *lv_store_plane_name(lv_store_plane p);
/* 回滚方式：版本库 = 新提交；日志 = 按 §9 恢复；缓存 = 重新计算（删/重建） */
const char *lv_store_plane_rollback(lv_store_plane p);

/* ---------------------------------------------------------------- 版本库平面 */

typedef struct lv_store lv_store;

/* 提交句柄：纯值，可跨 store 打开周期比较（段名 + 段内序号 + 内容标识）。
 * id 是内容哈希，所以「同一提交」在任意时刻读出的 id 相同 —— I-S1 的判据
 * 「旧段的可读提交序列是原序列的前缀」可以按 id 序列直接比较。 */
typedef struct {
    uint64_t id;                                  /* 提交标识（内容哈希） */
    uint32_t seq;                                 /* 段内序号，0 起 */
    uint32_t seg;                                 /* 段下标，0 = 最旧 */
    char     segment[LV_STORE_SEG_NAME_CAP];      /* 段名（稳定，跨打开周期同值） */
} lv_store_commit;

/* 打开：只读扫描 IO 空间，按锚点链重建段的顺序（0 最旧 .. n-1 活跃）。
 *
 * 校验内容（任何一条不成立 -> E_INTERNAL，*out = NULL；不降格为「空的库」）：
 *   1. segments/ 下每个段的对象名形如 <段名>/<8 位序号>，序号连续（0..max，无洞）；
 *   2. 每个提交自描述校验：magic / 长度 / 段内序号 / parent 链 / crc32 / 内容标识；
 *      **唯一允许被丢弃的是「最后一个提交对象无效」**（写半途失败的撕裂尾部），
 *      丢弃后该段有效提交为 0..max-1（§10.7「不完整条目整体丢弃」）；
 *   3. 每个非根段首提交携带锚点，格式合法，指向的段存在且其最后一个提交 id 相等；
 *   4. 恰好一个根段（无锚点）与一个末端（没有被任何段引用）；从末端沿锚点回溯
 *      必须覆盖全部有效段（链不断、无环、无第二棵根）。
 *
 * 打开是只读的：全程不调用 IO 的 write（单测以 write_calls 不变断言）。
 * 打开后段的顺序不再变化；append 只追加到活跃段，archive 只新增段。
 *
 * 无任何段 == 新库：活跃段名为 "repo"，下一次 append 创建根段。 */
lv_err lv_store_open(lv_arena *a, const lv_store_io *io, lv_store **out);

/* 释放控制块（内存归 arena，本函数不触碰 IO；可容忍 NULL） */
void lv_store_close(lv_store *s);

/* 活跃段名（新库为 "repo"）；s == NULL 返回 NULL */
const char *lv_store_active_segment(const lv_store *s);

/* 有效段数（含活跃段；新库为 0） */
uint32_t lv_store_segment_count(const lv_store *s);
/* 第 seg 段的段名（0 最旧）；越界返回 NULL */
const char *lv_store_segment_name(const lv_store *s, uint32_t seg);

/* 第 seg 段的**可读提交数**（含非根段的首提交 = 锚点提交） */
uint32_t lv_store_segment_commits(const lv_store *s, uint32_t seg);
/* 第 seg 段的**用户提交数**（非根段扣掉锚点提交；根段不扣）。
 * 归档判据用它：只有锚点提交的段没有可归档的新历史 -> E_NOT_READY。 */
uint32_t lv_store_segment_user_commits(const lv_store *s, uint32_t seg);

/* 按段名查下标（测试与绑定用来走链）；找不到 -> E_STALE_HANDLE */
lv_err lv_store_find_segment(const lv_store *s, const char *name, uint32_t *seg);

/* 取第 seg 段第 seq 个提交（读时校验 crc32 与内容标识）。
 * 读缓冲在 store 内（scratch），故接口不吃 const。 */
lv_err lv_store_segment_commit(lv_store *s, uint32_t seg, uint32_t seq,
                               lv_store_commit *out);

/* 第 seg 段首提交携带的锚点原文（"Continues-From: <旧段名>#<提交标识>"）。
 * 根段 / 新库 / 越界 -> NULL（根段没有锚点，不是「锚点缺失」的错误路径）。 */
const char *lv_store_segment_anchor(const lv_store *s, uint32_t seg);

/* 取某提交携带的锚点原文：只有非根段 seq==0 返回非 NULL，其余 *out = NULL + LV_OK */
lv_err lv_store_commit_anchor(const lv_store *s, const lv_store_commit *c,
                              const char **out_text);

/* 读提交载荷。buf == NULL / cap == 0 时只回长度（*out_len）；
 * cap 不足返回 E_ARENA_FULL 且 *out_len 给出所需长度。 */
lv_err lv_store_commit_payload(lv_store *s, const lv_store_commit *c,
                               uint8_t *buf, size_t cap, size_t *out_len);

/* 追加一个提交到活跃段（文件系统绑定里 = 写一个全新对象）。
 *
 * 顺序保证：成功返回时，提交在后续 open 中可读；失败返回时**不声称成功**：
 *   - 失败后本实例的内存视图不变（lv_store_segment_commits 不增）；
 *   - 半途写入留下的撕裂对象被后续 open 丢弃，或用同一 seq 重试覆盖；
 *   - 「整段已落盘后才报错」时提交可能已在下一个 open 中可读 —— 这是 IO 契约
 *     允许的「结果未知」，本层不隐瞒：错误码是唯一确定信息（报告「破坏情况 3」）。
 * 失败不会破坏任何已提交的提交（每个提交是独立对象，append 不重写别的对象）。 */
lv_err lv_store_append(lv_store *s, const uint8_t *payload, size_t len,
                       lv_store_commit *out);

/* 段归档（§10.3）：把当前活跃段封存，开一个不继承历史的新段。
 *
 * 实现 = 写新段的首提交（锚点提交）**一次 write**，内容为
 *   "Continues-From: <当前活跃段名>#<其最后一个提交 id>"
 * 旧段对象的字节一个也不改（归档后旧段没有任何写路径）——这是 I-S1 的载体。
 *
 * 前置：name 合法（小写字母/数字/连字符，1..31，不为 "repo"）、不与链上段重名、
 *       当前活跃段至少有一个用户提交、段数未到上限。
 * 返回：LV_OK 时活跃段变为 name，旧段仍在 segments/<旧名> 下可读。
 * 失败：返回 IO 错误；活跃段不变；若写半途失败，留下的是一个「无效段对象」，
 *       后续 open 把它当作未完成归档忽略（不进入链），同名可重试。 */
lv_err lv_store_archive(lv_store *s, const char *name);

/* ---------------------------------------------------------------- 锚点格式 */

/* 锚点格式（§10.3 字面）：
 *   "Continues-From: <旧段名>#<16 位小写十六进制提交标识>"
 * 严格校验：前缀逐字、段名合法、'#' 位置、恰好 16 位小写 hex、无尾随字符。
 * 返回 LV_OK / E_INTERNAL。 */
lv_err lv_store_anchor_validate(const char *text);

/* 解析锚点；out_seg 容量至少 LV_STORE_SEG_NAME_CAP。 */
lv_err lv_store_anchor_parse(const char *text,
                             char out_seg[LV_STORE_SEG_NAME_CAP],
                             uint64_t *out_id);

/* ---------------------------------------------------------------- 类型快照平面 */

/* 一个「提供层」= §6.2 的来源段（layer）。快照是层序列的规范编码，层序即优先级
 * （后者赢，M1）。条目只允许键 + 位图掩码，与 constraint.h 的 lv_cs 一一对应。 */
typedef struct {
    const char         *name;      /* 层名（来源追踪用；1..63 字符） */
    const char *const  *keys;      /* n_entries 个键（1..63 字符，互不相同） */
    const uint64_t     *masks;     /* n_entries 个位图掩码 */
    uint32_t            n_entries;
} lv_store_snap_layer;

/* 写一个类型快照（只追加、内容寻址）：
 *   对象名 = "types-snapshot/" + FNV-1a64(bytes) 的 16 位小写 hex。
 *   同名对象已存在且内容相同 -> LV_OK（幂等）；
 *   同名对象已存在但内容不同 -> E_TYPE_MISMATCH（内容地址不可被不同内容占用）。
 * out_hash（可为 NULL）回填 16 位 hex + NUL。 */
lv_err lv_store_snapshot_put(lv_store *s, const uint8_t *bytes, size_t len,
                             char out_hash[LV_STORE_HASH_CHARS]);

/* 用「层序列」构造规范快照并写入（编码缓冲取自 scratch，可重置）。
 * 校验规则见 lv_store_snap_layer 注释；编码格式是本层的内部规范（报告 §B 给出布局）。 */
lv_err lv_store_snapshot_put_layers(lv_store *s, lv_arena *scratch,
                                    const lv_store_snap_layer *layers,
                                    uint32_t n_layers,
                                    char out_hash[LV_STORE_HASH_CHARS]);

/* 读快照对象并**校验内容哈希等于对象名**（content_hash 链的第一环）：
 *   对象不存在 -> E_STALE_HANDLE；内容与名字不符 -> E_INTERNAL（快照被改写）。 */
lv_err lv_store_snapshot_get(lv_store *s, const char *hash,
                             uint8_t *buf, size_t cap, size_t *out_len);

/* ---------------------------------------------------------------- 实例注册表平面 */

/* 一条实例注册记录（§6.8 磁盘布局的 instances/）：类型身份 + 版本 + 快照内容地址。 */
typedef struct {
    char     id[LV_STORE_INSTANCE_CAP];        /* 实例 id */
    uint64_t type_id;                          /* 类型身份（0 = 非法，同登记表口径） */
    uint32_t type_version;                     /* 类型版本（版本绑定证明的一部分） */
    char     snapshot_hash[LV_STORE_HASH_CHARS]; /* types-snapshot/<hash> */
} lv_store_instance;

/* 内存注册表：重建函数的「注册表」输入。按 id 唯一（重复 add -> E_TYPE_MISMATCH）。 */
typedef struct lv_store_registry lv_store_registry;

lv_store_registry *lv_store_registry_create(lv_arena *a, uint32_t capacity);
/* 校验：id 1..63、type_id != 0、snapshot_hash 恰为 16 位小写 hex。
 * 重复 id -> E_TYPE_MISMATCH；容量满 -> E_ARENA_FULL。 */
lv_err lv_store_registry_add(lv_store_registry *r, const lv_store_instance *inst);
lv_err lv_store_registry_find(const lv_store_registry *r, const char *id,
                              lv_store_instance *out);
uint32_t lv_store_registry_count(const lv_store_registry *r);
const lv_store_instance *lv_store_registry_at(const lv_store_registry *r, uint32_t i);

/* 实例注册表持久化：对象名 "instances/<id>"；put 校验并整体覆盖（注册表是运行时
 * 状态的下沉，不是版本库历史；其真相由 §9 恢复流程保证）。 */
lv_err lv_store_instance_put(lv_store *s, const lv_store_instance *inst);
lv_err lv_store_instance_get(lv_store *s, const char *id, lv_store_instance *out);
/* 从 instances/ 平面枚举并填充注册表（按对象名升序，结果确定） */
lv_err lv_store_registry_load(lv_store *s, lv_store_registry *out);

/* ---------------------------------------------------------------- 缓存平面 */

/* 缓存文件头（版本绑定，§6.8 的五个字段 + created_by）+ 规范约束集正文。 */
typedef struct {
    uint64_t type_id;
    uint32_t type_version;
    uint64_t content_hash;    /* 指向 types-snapshot/<hash> 的内容地址 */
    uint64_t cache_digest;    /* 正文的 FNV-1a64 */
    char     created_by[32];  /* 生成者标识（版本绑定的一部分） */
    uint32_t body_len;
} lv_store_cache_meta;

/* 解析缓存字节的头部（不改写任何东西）；畸形 -> E_INTERNAL */
lv_err lv_store_cache_inspect(const uint8_t *bytes, size_t len,
                              lv_store_cache_meta *out);

/* 重建：吃「类型快照 + 实例注册表」，产出规范缓存字节。
 *
 * 输入：store（只读 types-snapshot 平面）+ scratch（临时 arena，可 reset）+
 *       registry（实例注册表）+ instance_id。
 * 输出：buf（cap 不足 -> E_ARENA_FULL，*out_len 给所需长度；buf==NULL 只回长度）。
 * 重建**不读 cache/<id>**：缓存不是它的输入。这是一条结构性质，单测以
 * 「重建前后 write_calls 不变 + 故意写入不一致缓存后重建字节仍相同」断言。
 * 失败：实例不在注册表 -> E_STALE_HANDLE；快照缺失或内容哈希不符 ->
 *       E_STALE_HANDLE / E_INTERNAL（content_hash 链断）；快照编码畸形 -> E_INTERNAL。 */
lv_err lv_store_cache_rebuild(lv_store *s, lv_arena *scratch,
                              const lv_store_registry *registry,
                              const char *instance_id,
                              uint8_t *buf, size_t cap, size_t *out_len);

/* 建缓存：重建 + 写 cache/<instance_id>。写失败 != 成功（IO 半途失败必须上抛）。 */
lv_err lv_store_cache_build(lv_store *s, lv_arena *scratch,
                            const lv_store_registry *registry,
                            const char *instance_id);

/* 缓存校验结果：differences 可定位（I-S4「差异可定位」的载体）。
 * first_diff == SIZE_MAX 表示逐字节相同且长度相同。 */
typedef struct {
    size_t first_diff;    /* 首个差异偏移；短的那份先结束时取 min(len) */
    size_t cache_len;     /* 磁盘缓存长度 */
    size_t rebuilt_len;   /* 重建结果长度 */
} lv_store_cache_diff;

/* 校验（§6.8 判据的字面执行顺序）：
 *   1. 读 cache/<instance_id>（不存在 -> E_STALE_HANDLE）；
 *   2. 重建（其中 lv_store_snapshot_get 先校验 content_hash 链）；
 *   3. 逐字节比对；不等 -> E_INTERNAL，diff->first_diff 给出首个差异偏移。
 * 校验是只读的：不写 cache/、不修复、不静默接受「摘要自洽」的缓存。
 * 实例不在注册表 -> E_STALE_HANDLE（缓存是实例的一部分，实例不在则缓存不得被采信）。 */
lv_err lv_store_cache_verify(lv_store *s, lv_arena *scratch,
                             const lv_store_registry *registry,
                             const char *instance_id, lv_store_cache_diff *diff);

/* Rebuild the local enforcement view from the authoritative snapshot only.
 * The returned constraint set is owned by scratch and invalid after reset. */
lv_err lv_store_constraints(lv_store *s,lv_arena *scratch,const char *hash,lv_cs **out);
#endif /* LV_MPS_KERNEL_STORE_INTERNAL_H */
