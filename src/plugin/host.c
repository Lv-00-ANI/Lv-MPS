/* lv-MPS C 插件宿主 —— ABI 门 / 生命周期逆 / 三态一致性（B8-a）
 *
 * 为什么 C 插件不需要桥（写进报告的第一句）：
 *   桥负责跨语言资源所有权转移，而 C 插件与内核同语言同 ABI，转移本身就是
 *   ABI 的一部分。所以这条路径验证的是内核本身，不是抽象 —— 这是它与 Python
 *   路径的根本区别（PROJECT.md 10.3；规格 S4.4 只定义「桥」，未定义 C 宿主）。
 *
 * 规格依据与边界（逐条核对见 audit/report-B8a.md 的 C-1..C-11）：
 *   4.1 D 块      卸载必须是加载的逆 -> 本层落成「fini 成功 = 槽位回到 init 前状态」；
 *   1.5.2 R-2     处置登记在内核 -> 本层只有 vtable 级粗粒度逆，无逐效果登记表（缺口）；
 *   7.6          生命周期由内核强制、终止态不可复活 -> 本层三态与八态的映射规格未写，
 *                 本层不发明映射（缺口，见报告 C-7）；
 *   14.2 I2       失效只返回码、绝不崩溃 -> 未登记 id 一律 E_STALE_HANDLE；
 *   14.7          错误码闭集 -> 外部代码回调的返回值是外部输入，闭集外值归一化为 E_INTERNAL。
 * 论域版本：DOMAIN-1（audit/domain-registry.md）。
 *
 * 本包（B8-a）判据（派单表逐条 + B8v 裁定）：
 *   1. ABI 主版本不符 -> E_TYPE_MISMATCH，不提供兼容层（lv_host_check_abi）；
 *   2. vtable 三成员 init/fini/call 任一 NULL -> 拒绝注册（E_TYPE_MISMATCH）；
 *   3. fini 是 init 的逆：REGISTERED 不能 fini；READY / FAILED 成功 fini 后都回到
 *      注册态；重复 fini 被拒（B8v U-1 / G75：FAILED 也必须能 fini）；
 *   4. 未 fini 不能 unregister（READY 与 FAILED 都 -> E_NOT_READY）；
 *   5. 不存在半初始化中间态：回调执行期间状态仍是注册态，回调返回后才迁移；
 *      consistency 把闭集外状态判 PROBLEM；
 *   6. 窄签名：ctx 只有 arena 与不透明 host；宿主不向插件暴露结构布局；
 *   7. register 用插件自报的 abi_major / abi_minor 校验（B8v U-2 / G76）：
 *      主版本不符或次版本高于宿主 -> E_TYPE_MISMATCH，不提供兼容层。
 *
 * 状态机（表驱动；4 操作 x 3 态 = 12 格，单元测试逐格穷尽）：
 *
 *   REGISTERED --init(OK)--> READY --fini(OK)--> REGISTERED --unregister--> 移除
 *       |                      |
 *       | init(ERR)            | fini(ERR)
 *       v                      v
 *     FAILED --fini(OK)--> REGISTERED
 *            --fini(ERR)-->  FAILED（可重试 fini）
 *
 *   fini 的合法前置是 {READY, FAILED}（B8v U-1 / G75）：若 FAILED 不能 fini，
 *   插件可用「init 取资源后返回错误」把状态推进 FAILED，使逆不可达再直接注销 ——
 *   partial effect 被静默丢弃，与 R-1「无处置不效果」冲突。
 *   unregister 只在 REGISTERED 合法：未 fini 的 READY / FAILED 一律 E_NOT_READY，
 *   FAILED 必须先走完一次成功的 fini 才能注销。
 *
 * 回调期间的重入：宿主在调用插件代码时置 depth>0；depth>0 时
 *   register / init / fini / unregister 一律 E_NOT_READY（只读查询不拦）。
 *   理由：外部代码在 init 中注销自己，会把「半初始化槽位」暴露成可观测状态，
 *   并让宿主在回调返回后写已移除的槽位 —— 这是行为时序不变量的载体。
 *   嵌套 call 允许（不改变宿主状态），见 report-B8a 降级 D-4。
 *
 * 内存（7.7）：create 一次性从传入 arena 取控制块 + 槽数组 + 桶数组；
 *   register / init / call / fini / unregister / state / count 热路径零分配
 *   （id 内联在槽里，最长 63 字符 + NUL）。arena 不归宿主所有（调用方给，
 *   调用方管生命周期）；plugin.h 无 host 销毁入口，宿主随 arena 整块释放。
 *   槽大小 80 B：capacity 上限 0xFFFFF 时槽数组约 80 MiB，create 一次付清。
 *
 * 线程假设：与内核其余层一致，单次调用作用域串行（线程模型未定，
 *   collab-ledger 待 Owner 裁决 3）。不引入原子操作，避免制造「宿主已线程安全」
 *   的错觉。
 *
 * 测试专用内部符号 lv_host__inject_state 在文件末：不进公共头、不是 ABI 面
 * （与 B1 的 lv_ht_next_epoch_from 同法，协调者已裁定接受）。
 */
#include "plugin/plugin.h"

#include <stdint.h>
#include <string.h>

/* 容量上限：与登记表 / 句柄表同一常量族（0xFFFFF），超限返回 NULL，不静默截断。 */
#define LV_HOST_MAX_CAPACITY 0xFFFFFu

/* id 承载上限：63 字符 + NUL（与 lv_mps.h 的 G21 口径一致；超长显式拒绝）。 */
#define LV_HOST_MAX_ID_LEN 63u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，因此 UINT32_MAX 不会与真实索引撞车。 */
#define LV_HOST_NIL UINT32_MAX

typedef struct {
    char     id[LV_HOST_MAX_ID_LEN + 1u]; /* id 副本（NUL 结尾）；空闲槽内容无意义 */
    const lv_plugin_vtable *vt;           /* 注册时保存的 vtable 指针（唯一翻译层） */
    uint32_t next;                        /* live 时 = 同桶链下一槽（1-based），0 = 链尾；
                                           * 空闲时 = 空闲链下一槽 */
    uint8_t  state;                       /* lv_plugin_state 三态 */
    uint8_t  live;                        /* 1 = 已登记；0 = 空闲 */
} lv_host_slot;

struct lv_host {
    lv_arena     *arena;        /* 创建时传入的 arena（回调 ctx 原样交付） */
    lv_host_slot *slots;        /* arena 内槽数组，长度 capacity */
    uint32_t     *buckets;      /* 哈希桶：存 1-based 槽索引，0 = 空桶 */
    uint32_t      capacity;     /* 槽位总数 1..LV_HOST_MAX_CAPACITY */
    uint32_t      bucket_count; /* 桶数 = 不小于 capacity 的最小 2 的幂 */
    uint32_t      count;        /* 当前已登记插件数 */
    uint32_t      used;         /* 曾被使用过的槽位数（含已注销）；首次分配游标 */
    uint32_t      free_head;    /* 空闲链头，LV_HOST_NIL 表示空 */
    uint32_t      depth;        /* 正在执行的插件回调用深层数（0 = 宿主自持控制权） */
};

/* ---------- 哈希与查找 ---------- */

/* FNV-1a 32 位。顺带输出长度：register/init 只需扫描一次 id。 */
static uint32_t lv_host_id_hash(const char *id, size_t *len_out)
{
    uint32_t h = 2166136261u;
    size_t n = 0u;

    while (id[n] != '\0') {
        h ^= (uint32_t)(unsigned char)id[n];
        h *= 16777619u;
        n += 1u;
    }
    if (len_out != NULL) {
        *len_out = n;
    }
    return h;
}

/* 在桶链上按 id 精确查找；找到返回槽指针，未找到返回 NULL。
 * 调用方保证 id 已通过长度检查（<= 63），且槽内 id 以 NUL 结尾。 */
static lv_host_slot *lv_host_find(const lv_host *h, const char *id, uint32_t hash)
{
    uint32_t i = h->buckets[hash & (h->bucket_count - 1u)];

    while (i != 0u) {
        lv_host_slot *s = &h->slots[i - 1u];

        if (strcmp(s->id, id) == 0) {
            return s;
        }
        i = s->next;
    }
    return NULL;
}

/* 取一个槽位：优先复用空闲链，否则推进首次分配游标。
 * 调用方已保证 count < capacity，故必有一个可用槽位。 */
static uint32_t lv_host_take_slot(lv_host *h)
{
    uint32_t idx;

    if (h->free_head != LV_HOST_NIL) {
        idx = h->free_head;
        h->free_head = h->slots[idx].next;
        return idx;
    }
    idx = h->used;
    h->used += 1u;
    return idx;
}

/* 把槽位从桶链摘下并归还空闲链。返回 false 表示链上找不到该槽（内部状态损坏），
 * 此时不改任何状态 —— 不猜测修复。 */
static bool lv_host_detach(lv_host *h, lv_host_slot *s)
{
    uint32_t hash = lv_host_id_hash(s->id, NULL);
    uint32_t target = (uint32_t)(s - h->slots) + 1u;
    uint32_t b = hash & (h->bucket_count - 1u);
    uint32_t *link = &h->buckets[b];

    while (*link != 0u) {
        uint32_t cur = *link;
        lv_host_slot *cs = &h->slots[cur - 1u];

        if (cur == target) {
            *link = cs->next;
            cs->live = 0u;
            cs->next = h->free_head;
            h->free_head = cur - 1u;
            h->count -= 1u;
            return true;
        }
        link = &cs->next;
    }
    return false;
}

/* ---------- 状态机：4 操作 x 3 态，格内 = 是否允许 ---------- */

typedef enum {
    LV_HOST_OP_INIT = 0,
    LV_HOST_OP_FINI = 1,
    LV_HOST_OP_CALL = 2,
    LV_HOST_OP_UNREGISTER = 3,
    LV_HOST_OP__COUNT = 4
} lv_host_op;

/* 行 = 操作，列 = 当前态（REGISTERED, READY, FAILED）。
 * 格内 true 才执行；false 一律 E_NOT_READY（不是静默忽略，也不崩溃）。
 *
 * B8v U-1 / G75 后：FINI 行 READY 与 FAILED 都放行；UNREGISTER 行只放行 REGISTERED。
 * 变更前 FAILED 可直接注销 —— 那让「init 返回错误」成为规避逆义务的通道。 */
static const bool k_lv_host_op_allowed[LV_HOST_OP__COUNT][PLUGIN__COUNT] = {
    /* INIT       */ { true,  false, false },
    /* FINI       */ { false, true,  true  },
    /* CALL       */ { false, true,  false },
    /* UNREGISTER */ { true,  false, false }
};

static bool lv_host_state_in_closed_set(uint8_t state)
{
    return (unsigned)state < (unsigned)PLUGIN__COUNT;
}

/* ---------- 错误码归一化（外部代码返回值是外部输入） ---------- */

/* 14.7 错误码闭集。外部代码返回闭集外的值不得穿透给调用方：
 * 穿透会让调用方的 switch 出现未定义分支，并把「插件违约」伪装成一个码。 */
static bool lv_host_err_is_closed(lv_err e)
{
    switch (e) {
    case LV_OK:
    case E_STALE_HANDLE:
    case E_TYPE_MISMATCH:
    case E_OWNER_MISMATCH:
    case E_OUT_OF_SCOPE:
    case E_UNJUDGED:
    case E_CONSTRAINT_CHANGED:
    case E_LEASE_EXPIRED:
    case E_NOT_READY:
    case E_DRAINING:
    case E_DESTROYED:
    case E_POOL_GONE:
    case E_POOL_EPOCH:
    case E_POOL_FULL:
    case E_NOT_POOLABLE:
    case E_DEPTH_EXCEEDED:
    case E_ARENA_FULL:
    case E_INTERNAL:
        return true;
    }
    return false;
}

static lv_err lv_host_normalize_plugin_rc(lv_err rc)
{
    return lv_host_err_is_closed(rc) ? rc : E_INTERNAL;
}

/* ---------- ctx 构造 ---------- */

/* ctx 的生命周期 = 单次回调（14.2 I1 的精神：交付给插件的缓冲区生命周期
 * 不超出单次调用）。插件不得在回调返回后持有 ctx 指针。 */
static void lv_host_make_ctx(const lv_host *h, lv_plugin_ctx *ctx)
{
    ctx->abi_major = LV_PLUGIN_ABI_MAJOR;
    ctx->abi_minor = LV_PLUGIN_ABI_MINOR;
    ctx->arena = h->arena;
    ctx->host = (void *)(uintptr_t)h; /* 不透明：仅允许交还给 lv_host_* 入口 */
}

/* ---------- 创建 ---------- */

lv_host *lv_host_create(lv_arena *a, uint32_t capacity)
{
    lv_host *h;
    lv_host_slot *slots;
    uint32_t *buckets;
    uint32_t bucket_count = 1u;

    if (a == NULL) {
        return NULL;
    }
    /* 容量 0 的宿主无法登记任何插件，不是有用对象；超上限显式拒绝，不截断。
     * （与 registry 对 capacity==0 / >0xFFFFF 的处理一致。） */
    if (capacity == 0u || capacity > LV_HOST_MAX_CAPACITY) {
        return NULL;
    }

    h = (lv_host *)lv_arena_alloc(a, sizeof(*h), _Alignof(lv_host));
    if (h == NULL) {
        return NULL;
    }
    slots = (lv_host_slot *)lv_arena_alloc(a, (size_t)capacity * sizeof(lv_host_slot),
                                           _Alignof(lv_host_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回滚；调用方整块 reset/destroy */
    }
    /* 桶数取不小于 capacity 的最小 2 的幂：capacity <= 0xFFFFF => bucket_count <= 0x100000，
     * bucket_count*4 不会溢出。 */
    while (bucket_count < capacity) {
        bucket_count <<= 1u;
    }
    buckets = (uint32_t *)lv_arena_alloc(a, (size_t)bucket_count * sizeof(uint32_t),
                                         _Alignof(uint32_t));
    if (buckets == NULL) {
        return NULL;
    }
    (void)memset(buckets, 0, (size_t)bucket_count * sizeof(uint32_t));
    /* 槽数组不做 memset：只有 [0, used) 会被读到，每个槽在首次分配时整块初始化。 */

    h->arena = a;
    h->slots = slots;
    h->buckets = buckets;
    h->capacity = capacity;
    h->bucket_count = bucket_count;
    h->count = 0u;
    h->used = 0u;
    h->free_head = LV_HOST_NIL;
    h->depth = 0u;
    return h;
}

/* ---------- ABI 门 ---------- */

lv_err lv_host_check_abi(uint32_t major, uint32_t minor)
{
    /* 主版本号 = 「接口不再兼容」的编码（11.5 的同一原则用于 C ABI）。
     * 主版本不同即不兼容：没有兼容层、没有降级路径。 */
    if (major != LV_PLUGIN_ABI_MAJOR) {
        return E_TYPE_MISMATCH;
    }
    /* 次版本：插件要求的次版本高于宿主 -> 宿主没有它需要的接口，拒绝；
     * 插件更旧（minor <= 宿主）-> 向后兼容（6.6「增加可选方法不会让旧插件失效」）。 */
    if (minor > LV_PLUGIN_ABI_MINOR) {
        return E_TYPE_MISMATCH;
    }
    return LV_OK;
}

/* ---------- 注册 ---------- */

lv_err lv_host_register(lv_host *h, const lv_plugin_vtable *vt)
{
    size_t len = 0u;
    uint32_t hash;
    uint32_t idx;
    uint32_t b;
    lv_host_slot *s;

    if (h == NULL || vt == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留下半登记 */
    }
    /* 回调期间不可重入登记：否则外部代码能把「half-initialized」槽位塞进桶链，
     * 破坏 depth 保护要保的时序不变量。 */
    if (h->depth != 0u) {
        return E_NOT_READY;
    }
    /* ABI 注册门（B8v U-2 / G76）：输入是**插件自报的版本**，不是调用方传的版本 ——
     * 调用方可以传任意值，而插件本身必须声明自己是哪个 ABI。主版本不符或次版本
     * 高于宿主 -> E_TYPE_MISMATCH；没有兼容层、没有降级路径。 */
    if (lv_host_check_abi(vt->abi_major, vt->abi_minor) != LV_OK) {
        return E_TYPE_MISMATCH;
    }
    if (vt->id == NULL) {
        return E_INTERNAL;
    }
    hash = lv_host_id_hash(vt->id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        /* 空 id 不是身份；超长 id 无法内联承载。显式拒绝，绝不截断。 */
        return E_INTERNAL;
    }
    /* 三成员是 ABI 契约的一部分（5.1「类型是行为契约」）：缺一即不是本 ABI 的
     * vtable，返回 E_TYPE_MISMATCH（与主版本不符同族），不是 E_INTERNAL。 */
    if (vt->init == NULL || vt->fini == NULL || vt->call == NULL) {
        return E_TYPE_MISMATCH;
    }
    if (lv_host_find(h, vt->id, hash) != NULL) {
        /* id 是身份，不是可覆盖的标签：重复注册显式拒绝，绝不静默覆盖状态。 */
        return E_TYPE_MISMATCH;
    }
    if (h->count >= h->capacity) {
        return E_ARENA_FULL; /* 槽位用尽：显式拒绝，绝不静默丢弃登记项 */
    }

    idx = lv_host_take_slot(h);
    s = &h->slots[idx];
    (void)memcpy(s->id, vt->id, len + 1u);
    s->vt = vt;
    s->state = (uint8_t)PLUGIN_REGISTERED; /* 注册后初始状态：注册态（未初始化） */
    s->live = 1u;
    b = hash & (h->bucket_count - 1u);
    s->next = h->buckets[b];
    h->buckets[b] = idx + 1u; /* 桶存 1-based 索引，0 = 空桶 */
    h->count += 1u;
    return LV_OK;
}

/* ---------- 查找 + 公共前置 ---------- */

/* 返回槽位；调用方需要 err 出口。语义：
 *   - 入参非法（NULL / 超长 id）-> E_INTERNAL
 *   - 未登记 -> E_STALE_HANDLE（14.2 I2：失效只返回码，绝不崩溃）
 *   - 槽位状态闭集外 -> E_INTERNAL（内部状态损坏，不吞不猜）
 * out_slot 仅在 LV_OK 时写。 */
static lv_err lv_host_lookup(const lv_host *h, const char *id, lv_host_slot **out_slot)
{
    size_t len = 0u;
    uint32_t hash;
    lv_host_slot *s;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        return E_STALE_HANDLE;
    }
    if (!lv_host_state_in_closed_set(s->state)) {
        return E_INTERNAL;
    }
    *out_slot = s;
    return LV_OK;
}

/* ---------- 生命周期操作 ---------- */

lv_err lv_host_init(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    if (h->depth != 0u) {
        return E_NOT_READY; /* 回调期间不可重入初始化 */
    }
    rc = lv_host_lookup(h, id, &s);
    if (rc != LV_OK) {
        return rc;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_INIT][s->state]) {
        return E_NOT_READY; /* 已初始化 / 初始化失败：不是可 init 的态 */
    }

    /* 状态迁移放在回调返回之后：回调期间查询到的仍是 REGISTERED ——
     * 这就是「不存在半初始化中间态」的可观测证据（插件可自证）。 */
    lv_host_make_ctx(h, &ctx);
    h->depth += 1u;
    rc = s->vt->init(&ctx);
    h->depth -= 1u;

    if (rc == LV_OK) {
        s->state = (uint8_t)PLUGIN_READY;
        return LV_OK;
    }
    s->state = (uint8_t)PLUGIN_FAILED;
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_call(lv_host *h, const char *id, uint64_t op, uint64_t arg)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    /* call 不拦 depth：一个插件的 call 回调里嵌套调用另一个插件是合法组合，
     * 且 call 不改变宿主登记状态。嵌套的 register/init/fini/unregister 仍被拦。 */
    rc = lv_host_lookup(h, id, &s);
    if (rc != LV_OK) {
        return rc;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_CALL][s->state]) {
        return E_NOT_READY; /* init 之前 / fini 之后：时序不允许 */
    }

    lv_host_make_ctx(h, &ctx);
    h->depth += 1u;
    rc = s->vt->call(&ctx, op, arg);
    h->depth -= 1u;

    /* call 失败不改变生命周期态：状态迁移只由 init/fini 驱动（7.6「状态转移由
     * 内核强制」，但内核不把「一次调用报错」当生命周期事件）。 */
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_fini(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    if (h->depth != 0u) {
        return E_NOT_READY; /* 回调期间不可重入反初始化 */
    }
    rc = lv_host_lookup(h, id, &s);
    if (rc != LV_OK) {
        return rc;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_FINI][s->state]) {
        return E_NOT_READY; /* 未 init / 已 fini / init 失败：无可逆对象 */
    }

    /* 回调期间状态仍是迁移前态（READY 或 FAILED，fini 尚未完成）；成功后回到
     * 注册态。fini 是 init 的逆：成功的 fini 把槽位恢复到 init 之前的状态，
     * 因而可再次 init；FAILED 上的成功 fini 是 partial effect 的清理出口。 */
    lv_host_make_ctx(h, &ctx);
    h->depth += 1u;
    rc = s->vt->fini(&ctx);
    h->depth -= 1u;

    if (rc == LV_OK) {
        /* 成功的 fini 把槽位恢复到 init 之前的状态 —— READY 与 FAILED 同一出口：
         * FAILED 上的成功 fini 表示 partial effect 已被插件清理，注册可重新使用
         * （G75：义务必须留一条即使在失败态也能走的路径）。 */
        s->state = (uint8_t)PLUGIN_REGISTERED;
        return LV_OK;
    }
    /* 逆未完成：不能假装回到注册态（否则可静默丢掉未撤销的效果）。
     * FAILED 保留并允许重试 fini（表 FINI 行）；unregister 仍被拒。 */
    s->state = (uint8_t)PLUGIN_FAILED;
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_unregister(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    if (h->depth != 0u) {
        return E_NOT_READY; /* 回调期间不可重入注销（包括插件注销自己） */
    }
    rc = lv_host_lookup(h, id, &s);
    if (rc != LV_OK) {
        return rc;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_UNREGISTER][s->state]) {
        /* 未 fini 就注销：READY（有未撤销的服务效果）与 FAILED（有未完成的逆）
         * 都必须被拒（B8v U-1 / G75）。FAILED 的清理出口是「fini 成功 -> REGISTERED
         * -> 注销」，不是绕过 fini。 */
        return E_NOT_READY;
    }
    if (!lv_host_detach(h, s)) {
        return E_INTERNAL; /* 桶链损坏：不吞、不猜，返回内部错误 */
    }
    /* 仅 REGISTERED 可达：从未 init（无逆可做）或 fini 已成功（逆已完成）。 */
    return LV_OK;
}

/* ---------- 查询 ---------- */

lv_plugin_state lv_host_state(const lv_host *h, const char *id, bool *found)
{
    size_t len = 0u;
    uint32_t hash;
    const lv_host_slot *s;

    if (found != NULL) {
        *found = false;
    }
    if (h == NULL || id == NULL || found == NULL) {
        return PLUGIN__COUNT; /* 闭集哨兵：没有可报告的态 */
    }
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return PLUGIN__COUNT;
    }
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        return PLUGIN__COUNT;
    }
    *found = true;
    /* 正常路径只可能返回三态之一；损坏槽位原样返回，由 consistency 检出 ——
     * 查询不替损坏状态选一个「看起来合法」的值（那会制造假绿）。 */
    return (lv_plugin_state)s->state;
}

uint32_t lv_host_count(const lv_host *h)
{
    return h == NULL ? 0u : h->count;
}

lv_tri lv_host_consistency(const lv_host *h)
{
    uint32_t i;

    if (h == NULL) {
        return TRI_UNDECIDABLE; /* 没有对象可判：输入缺失，不降格为 LEGAL */
    }
    for (i = 0u; i < h->used; ++i) {
        const lv_host_slot *s = &h->slots[i];

        if (s->live == 0u) {
            continue;
        }
        /* 半初始化中间态 = 不在三态闭集里的槽位值。不是「看起来像哪个」再猜。 */
        if (s->vt == NULL) {
            return TRI_PROBLEM;
        }
        if (!lv_host_state_in_closed_set(s->state)) {
            return TRI_PROBLEM;
        }
    }
    /* 空宿主：全称命题在空集上为真（没有插件 = 没有半初始化插件）。
     * 这不是「没验就通过」：判据是「所有已登记槽位都在闭集内」，空集可判。 */
    return TRI_LEGAL;
}

/* ---------- 名称表 ---------- */

const char *lv_plugin_state_name(lv_plugin_state s)
{
    switch (s) {
    case PLUGIN_REGISTERED: return "REGISTERED";
    case PLUGIN_READY:      return "READY";
    case PLUGIN_FAILED:     return "FAILED";
    case PLUGIN__COUNT:     break; /* 计数哨兵不是状态：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型或损坏状态到达）：稳定哨兵串，非 NULL、不冒名三态。 */
    return "INVALID_PLUGIN_STATE";
}

/* ---------- 测试专用内部符号（不进公共头；不是 ABI 面） ---------- */

/* 把已登记槽位的状态改成任意字节值，用于构造「半初始化中间态」证据：
 * consistency 必须判 PROBLEM。非 static 是因为测试需要它；它不是公共接口，
 * 可随时重命名/删除（B1 对 lv_ht_next_epoch_from 的同一裁定）。 */
bool lv_host__inject_state(lv_host *h, const char *id, unsigned raw)
{
    size_t len = 0u;
    uint32_t hash;
    lv_host_slot *s;

    if (h == NULL || id == NULL || raw > 255u) {
        return false;
    }
    /* 故意绕过 lv_host_lookup 的状态闭集检查：本函数要能构造损坏态并修复它，
     * 否则注入一次之后就无法再注入（无法验证「恢复后回到 LEGAL」）。 */
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return false;
    }
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        return false;
    }
    s->state = (uint8_t)raw;
    return true;
}
