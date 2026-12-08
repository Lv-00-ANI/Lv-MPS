/* lv-MPS 约束集层 —— Cp 交 Ct / 逐键合并与来源追踪 / 子集判定 / 租约
 *
 * 规格依据（LV-MPS-ENG-SPEC-001@v1.2）：
 *   §3.7.4  约束集 = 插件部分 Cp 交 任务部分 Ct（有效范围 = Cp 交 Ct）
 *   §3.8    唯一偏序 = 子集
 *   §6.1    两阶段检查：注册时预计算约束集（低频），运行时只查约束集（高频常数时间）
 *   §6.2    逐键整格替换、后者赢、来源追踪；M1 / M2 / M3 三条不变式
 *   §6.3    子集判定：Ct 属于 Cp <=> 每个键在 Cp 中且值按位与等于自身
 *   §6.4    约束集实时生效（本层只提供不可变对象；传播见「未完成」）
 *   §6.5    未覆盖不等于拒绝：E_UNJUDGED 与 E_OUT_OF_SCOPE 必须分开发射
 *   §6.7    租约 = 时间边界不变量：有效约束 = Ct for [now, expires)；
 *           到期即失效（无需内核探测）；续约只推进 expires，不重新协商约束集
 *   §13.0   三态；无法判定不得降格
 *   §14.4   I-C1 任务授权 属于 插件能力；I-C3 到期后不变量自动失效
 *   §14.7   错误码闭集（本层不新增码）
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 *
 * 本包（B4-a）实现了 src/kernel/constraint.h 声明的全部 13 个函数：
 *   lv_cs_create / lv_cs_set / lv_cs_merge / lv_cs_subset /
 *   lv_cs_provenance / lv_cs_count / lv_cs_key_at / lv_cs_mask / lv_cs_judge /
 *   lv_lease_issue / lv_lease_active / lv_lease_renew / lv_on_expiry_name
 *
 * 三条不变式（§6.2）与实现手段：
 *   M1 后者赢      —— merge 在一次规范化扫描里对每个键取「最高层号」的提供者；
 *                     层号 = layers 数组下标（i 越大优先级越高）。
 *   M2 喂入序无关  —— merge 的结果是「键 -> (mask, layer)」映射的纯函数：
 *                     两趟扫描（先数并集、再落盘）只做 min-key 归并，不依赖任何内部
 *                     遍历顺序；输出按键字典序规范化，故同一组段无论以何种数组排列
 *                     喂入，结果都等于「按位置语义」的参考模型（见单测 M2 四组用例）。
 *                     注：段位置本身是语义（后者赢），置换段位置属于 M1 的正常行为，
 *                     不是 M2 的违反（规格 §6.2 的 M2 精确说明）。
 *   M3 再合并不变  —— 输出是规范形态（键序 + 每键最终 mask + 最终提供层名），
 *                     再合并不会产生新信息：嵌套合并与一次合并逐字段相同。
 *
 * 实现形态（§6.1「运行时只查约束集，常数时间」）：
 *   - 键 -> (mask, layer) 用开放寻址哈希表存（32 位 FNV-1a + 线性探测），
 *     judge / subset / provenance / mask 的查找是 O(1) 期望、不分配、不系统调用。
 *   - 另存一份按键字典序的索引数组 order[]（只影响枚举顺序，不影响查找），
 *     使 lv_cs_key_at 给出规范顺序 —— M2/M3 的「规范化结果集合」因此可以直接比较对象。
 *   - 字符串（键、层名）由对象从创建时传入的 arena 复制持有（§6.2「对值做拷贝」），
 *     调用方可以释放原串；arena 生命周期由调用方管理（与 A2/A3 同口径）。
 *
 * 内存（§7.7 热路径零 malloc）：
 *   create 一次性从传入 arena 取控制块 + 槽数组 + 顺序索引 + 哈希桶；之后
 *   set / merge 还可能向 arena 追加字符串与（merge 的）结果对象，
 *   judge / subset / provenance / count / key_at / mask / 租约 全部不再分配。
 *   arena 不归对象所有；create/set/merge 失败时已取走的 arena 字节不回滚
 *   （arena 语义：调用方整块 reset/destroy）。
 *
 * 线程假设：与 A1–A3 一致，按「单次调用作用域串行」实现（线程模型是
 *   collab-ledger 待 Owner 裁决项 3）。不引入原子操作，避免制造「库已线程安全」的错觉。
 */
#include "kernel/constraint.h"

#include <stdint.h>
#include <string.h>

/* 容量上限：与 A2 句柄表 / A3 登记表同口径（0xFFFFF）。
 * 超过上限显式拒绝（返回 NULL），绝不静默截断 —— 截断会让两个键共享同一槽。
 * 上限保证：
 *   capacity * 2 <= 0x1FFFFE，桶数 <= 0x200000，桶数组 <= 8 MiB，均不溢出 uint32。 */
#define LV_CS_MAX_CAPACITY 0xFFFFFu

/* 查找未命中的哨兵。合法槽位索引 <= 0xFFFFE，UINT32_MAX 不会与真实索引撞车。 */
#define LV_CS_NIL UINT32_MAX

/* 一个键条目。槽数组按「对象内出现序」排列以保证索引稳定（哈希桶与顺序索引都引用它），
 * 规范顺序由 order[] 单独维护。 */
typedef struct {
    const char *key;   /* arena 内副本，NUL 结尾 */
    const char *layer; /* arena 内副本：本键的最终提供段名（来源追踪） */
    uint64_t    mask;  /* 位图授权值（论域内表示，本层不解释位语义） */
} lv_cs_entry;

struct lv_cs {
    lv_arena    *arena;        /* 字符串副本的归属 arena（调用方给，调用方管生命周期） */
    lv_cs_entry *entries;      /* 槽数组，长度 capacity；只有 [0, count) 有意义 */
    uint32_t    *order;        /* 按键字典序的槽索引数组，长度 capacity */
    uint32_t    *buckets;      /* 开放寻址哈希桶：存 1-based 槽索引，0 = 空 */
    uint32_t     capacity;     /* 最大键数 1..LV_CS_MAX_CAPACITY */
    uint32_t     bucket_count; /* 桶数 = 不小于 2*capacity 的最小 2 的幂 */
    uint32_t     count;        /* 当前键数 */
};

/* ---------- 哈希与查找 ---------- */

/* FNV-1a 32 位。哈希只用于定位，正确性由 strcmp 复核：
 * 碰撞不会让两个不同键互相冒充（与「哈希不承担正确性」一致）。 */
static uint32_t lv_cs_hash(const char *key)
{
    uint32_t h = 2166136261u;

    while (*key != '\0') {
        h ^= (uint32_t)(unsigned char)(*key);
        h *= 16777619u;
        key += 1;
    }
    return h;
}

/* 在哈希桶上按 key 精确查找；命中返回槽索引，未命中返回 LV_CS_NIL。
 * 负载（count <= capacity，桶数 >= 2*capacity）恒小于 1，探测必有空位；
 * 循环上界只是防御内部状态损坏，不承担终止性论证。 */
static uint32_t lv_cs_find(const lv_cs *cs, const char *key)
{
    uint32_t mask = cs->bucket_count - 1u;
    uint32_t b = lv_cs_hash(key) & mask;
    uint32_t n;

    for (n = 0u; n < cs->bucket_count; ++n) {
        uint32_t slot = cs->buckets[b];

        if (slot == 0u) {
            return LV_CS_NIL;
        }
        if (strcmp(cs->entries[slot - 1u].key, key) == 0) {
            return slot - 1u;
        }
        b = (b + 1u) & mask;
    }
    return LV_CS_NIL;
}

/* 把一个已写入槽数组的条目挂进哈希桶。调用方保证槽位内容已初始化。 */
static void lv_cs_bucket_put(lv_cs *cs, uint32_t idx)
{
    uint32_t mask = cs->bucket_count - 1u;
    uint32_t b = lv_cs_hash(cs->entries[idx].key) & mask;

    while (cs->buckets[b] != 0u) {
        b = (b + 1u) & mask;
    }
    cs->buckets[b] = idx + 1u;
}

/* 把字符串对（键 + 层名）一次复制进 arena。一次分配保证「要么全有要么全无」，
 * 避免键复制成功而层名失败留下半条目（arena 无法回滚）。 */
static lv_err lv_cs_dup_key_layer(lv_cs *cs, const char *key, const char *layer,
                                  const char **key_out, const char **layer_out)
{
    size_t klen = strlen(key) + 1u;
    size_t llen = strlen(layer) + 1u;
    char *mem;

    if (klen > SIZE_MAX - llen) {
        return E_ARENA_FULL; /* 理论不可能（两个 NUL 结尾串）；显式拒绝而非回绕 */
    }
    mem = (char *)lv_arena_alloc(cs->arena, klen + llen, 1u);
    if (mem == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(mem, key, klen);
    (void)memcpy(mem + klen, layer, llen);
    *key_out = mem;
    *layer_out = mem + klen;
    return LV_OK;
}

/* ---------- 创建 / 设置 ---------- */

lv_cs *lv_cs_create(lv_arena *a, uint32_t capacity)
{
    lv_cs *cs;
    lv_cs_entry *entries;
    uint32_t *order;
    uint32_t *buckets;
    uint32_t bucket_count = 1u;

    if (a == NULL) {
        return NULL;
    }
    /* 容量 0 的约束集无法设置任何键；空集用 create(a, 1) 不设键或 merge(0 段) 得到。
     * 与 A2 句柄表 / A3 登记表的 create 边界同口径（D-3）。 */
    if (capacity == 0u || capacity > LV_CS_MAX_CAPACITY) {
        return NULL;
    }

    cs = (lv_cs *)lv_arena_alloc(a, sizeof(*cs), _Alignof(lv_cs));
    if (cs == NULL) {
        return NULL;
    }
    entries = (lv_cs_entry *)lv_arena_alloc(
        a, (size_t)capacity * sizeof(lv_cs_entry), _Alignof(lv_cs_entry));
    if (entries == NULL) {
        return NULL; /* arena 不可回滚；调用方整块 reset/destroy */
    }
    order = (uint32_t *)lv_arena_alloc(a, (size_t)capacity * sizeof(uint32_t),
                                       _Alignof(uint32_t));
    if (order == NULL) {
        return NULL;
    }
    while (bucket_count < capacity * 2u) {
        bucket_count <<= 1u;
    }
    buckets = (uint32_t *)lv_arena_alloc(a, (size_t)bucket_count * sizeof(uint32_t),
                                         _Alignof(uint32_t));
    if (buckets == NULL) {
        return NULL;
    }
    (void)memset(buckets, 0, (size_t)bucket_count * sizeof(uint32_t));
    /* 槽数组与顺序索引不做 memset：只有 [0, count) 会被读，每个槽在写入时整条初始化。 */

    cs->arena = a;
    cs->entries = entries;
    cs->order = order;
    cs->buckets = buckets;
    cs->capacity = capacity;
    cs->bucket_count = bucket_count;
    cs->count = 0u;
    return cs;
}

lv_err lv_cs_set(lv_cs *cs, const char *key, uint64_t mask, const char *layer)
{
    const char *kcopy = NULL;
    const char *lcopy = NULL;
    uint32_t lo;
    uint32_t hi;
    uint32_t pos;
    lv_err e;

    if (cs == NULL || key == NULL || layer == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留半条目 */
    }
    /* 同对象内重复键：键在同一约束集里只有一格（§6.2「逐键整格替换」的前提），
     * 重复设置显式拒绝，不静默覆盖（覆盖会让来源追踪说两个提供者）。 */
    if (lv_cs_find(cs, key) != LV_CS_NIL) {
        return E_TYPE_MISMATCH;
    }
    if (cs->count >= cs->capacity) {
        return E_ARENA_FULL; /* 键容量用尽：显式拒绝，绝不静默丢弃 */
    }
    e = lv_cs_dup_key_layer(cs, key, layer, &kcopy, &lcopy);
    if (e != LV_OK) {
        return e;
    }
    /* 规范顺序：在 order[] 里按键字典序找插入点（构造期 O(n)，低频率）。
     * 槽索引用新条目的稳定索引 count，故哈希桶无需因插入而重建。 */
    lo = 0u;
    hi = cs->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;

        if (strcmp(cs->entries[cs->order[mid]].key, kcopy) < 0) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    pos = lo;
    (void)memmove(&cs->order[pos + 1u], &cs->order[pos],
                  (size_t)(cs->count - pos) * sizeof(uint32_t));
    cs->order[pos] = cs->count;

    cs->entries[cs->count].key = kcopy;
    cs->entries[cs->count].layer = lcopy;
    cs->entries[cs->count].mask = mask;
    lv_cs_bucket_put(cs, cs->count);
    cs->count += 1u;
    return LV_OK;
}

/* ---------- 合并：逐键整格替换，后者赢（§6.2） ---------- */

lv_err lv_cs_merge(lv_arena *a, const lv_cs *const *layers, uint32_t n_layers, lv_cs **out)
{
    uint32_t *cur = NULL;   /* 每层在「键字典序归并」里的游标 */
    uint32_t *cur_p;        /* 第一趟用完后的指针（第二趟重置用） */
    size_t cur_bytes = 0u;
    uint32_t union_count = 0u;
    uint32_t i;
    uint32_t pos;
    lv_cs *res;

    if (a == NULL || out == NULL) {
        return E_INTERNAL;
    }
    if (n_layers > 0u && layers == NULL) {
        return E_INTERNAL;
    }
    for (i = 0u; i < n_layers; ++i) {
        if (layers[i] == NULL) {
            return E_INTERNAL; /* 半个段不是段：不猜、不跳过、不降格成「空段」 */
        }
    }
    if (n_layers > 0u) {
        cur_bytes = (size_t)n_layers * sizeof(uint32_t);
        if (cur_bytes / sizeof(uint32_t) != (size_t)n_layers) {
            return E_ARENA_FULL; /* n_layers 大到游标表装不下：显式拒绝 */
        }
        cur = (uint32_t *)lv_arena_alloc(a, cur_bytes, _Alignof(uint32_t));
        if (cur == NULL) {
            return E_ARENA_FULL;
        }
        cur_p = cur;
        (void)memset(cur, 0, cur_bytes);
    } else {
        cur_p = NULL;
    }

    /* 第一趟：数并集基数。
     * 归并只做「取各层当前游标里的最小键、推进所有该键的游标」——
     * 与层数组的喂入次序无关，与每层内部槽序无关（层内按键序由 order[] 提供）。
     * 并集超过容量上限时在分配结果对象之前拒绝。 */
    for (;;) {
        const char *min_key = NULL;

        for (i = 0u; i < n_layers; ++i) {
            const lv_cs *l = layers[i];

            if (cur[i] >= l->count) {
                continue;
            }
            {
                const char *k = l->entries[l->order[cur[i]]].key;

                if (min_key == NULL || strcmp(k, min_key) < 0) {
                    min_key = k;
                }
            }
        }
        if (min_key == NULL) {
            break;
        }
        union_count += 1u;
        if (union_count > LV_CS_MAX_CAPACITY) {
            return E_ARENA_FULL; /* 并集超出本层容量上限：显式拒绝 */
        }
        for (i = 0u; i < n_layers; ++i) {
            const lv_cs *l = layers[i];

            while (cur[i] < l->count &&
                   strcmp(l->entries[l->order[cur[i]]].key, min_key) == 0) {
                cur[i] += 1u;
            }
        }
    }

    res = lv_cs_create(a, union_count == 0u ? 1u : union_count);
    if (res == NULL) {
        return E_ARENA_FULL; /* arena 不足（容量已由上面的检查保证合法） */
    }
    if (cur_p != NULL) {
        (void)memset(cur_p, 0, cur_bytes);
    }

    /* 第二趟：按键字典序落盘；每个键取最高层号（数组下标最大）的提供者 = M1。
     * 由于按字典序产出，结果 entries[] 天然是规范顺序（order[i] == i）。 */
    pos = 0u;
    for (;;) {
        const char *min_key = NULL;
        uint32_t winner = LV_CS_NIL;

        for (i = 0u; i < n_layers; ++i) {
            const lv_cs *l = layers[i];

            if (cur[i] >= l->count) {
                continue;
            }
            {
                const char *k = l->entries[l->order[cur[i]]].key;

                if (min_key == NULL || strcmp(k, min_key) < 0) {
                    min_key = k;
                }
            }
        }
        if (min_key == NULL) {
            break;
        }
        for (i = 0u; i < n_layers; ++i) {
            const lv_cs *l = layers[i];

            if (cur[i] < l->count &&
                strcmp(l->entries[l->order[cur[i]]].key, min_key) == 0) {
                winner = i; /* 层号递增：最后命中者即最高优先级段 */
                cur[i] += 1u;
            }
        }
        if (winner == LV_CS_NIL) {
            return E_INTERNAL; /* min_key 必来自某一层；走到这里说明内部状态损坏 */
        }
        {
            const lv_cs_entry *src = &layers[winner]->entries[
                layers[winner]->order[cur[winner] - 1u]];
            const char *kcopy = NULL;
            const char *lcopy = NULL;
            lv_err e;

            if (src->key == NULL || src->layer == NULL) {
                return E_INTERNAL; /* 内部不变量：约束集内每个键都有来源段名 */
            }
            e = lv_cs_dup_key_layer(res, src->key, src->layer, &kcopy, &lcopy);
            if (e != LV_OK) {
                return e;
            }
            res->entries[pos].key = kcopy;
            res->entries[pos].layer = lcopy;
            res->entries[pos].mask = src->mask;
            res->order[pos] = pos; /* 规范顺序：字典序即槽序 */
            pos += 1u;
        }
    }
    res->count = pos;
    for (i = 0u; i < pos; ++i) {
        lv_cs_bucket_put(res, i);
    }
    *out = res;
    return LV_OK;
}

/* ---------- 子集判定（§6.3 / I-C1） ---------- */

lv_tri lv_cs_subset(const lv_cs *a, const lv_cs *b)
{
    uint32_t i;
    bool uncovered = false;

    /* 输入缺失：无从判定（§13.0「输入缺失」），不得降格为 PROBLEM。 */
    if (a == NULL || b == NULL) {
        return TRI_UNDECIDABLE;
    }
    /* 空集不做判定：两集皆空时「属于」关系没有可检查的键，
     * 判 LEGAL 会让「什么都没声明」冒充「全部通过」（§13.1 零判据不得返回通过）。 */
    if (a->count == 0u && b->count == 0u) {
        return TRI_UNDECIDABLE;
    }
    for (i = 0u; i < a->count; ++i) {
        const lv_cs_entry *e = &a->entries[i];
        uint32_t j = lv_cs_find(b, e->key);

        /* 键不在 b 中 = b 没有覆盖 a 声明的这个键：未覆盖 -> 待定（§6.3 字面 /
         * 协调者裁定 D-012）。注册期还不知道是不是违规，人还能补规则，
         * 所以这里不是拒绝（拒绝是运行时 lv_cs_judge 的 E_UNJUDGED —— 同一件事
         * 在两个阶段的两种表达）。
         * 不立即返回：其余键里可能有「有规则且明确违反」的键，那会让
         * 「A 属于 B」确定地假（Kleene 三值逻辑：false 支配 unknown）。 */
        if (j == LV_CS_NIL) {
            uncovered = true;
            continue;
        }
        /* 位图子集：A[k] 的每个位都必须在 B[k] 里，即 A[k] & ~B[k] == 0。
         * 有规则且值不满足 = 明确违反 -> 确定地不成立，优先于「未覆盖」。 */
        if ((e->mask & ~b->entries[j].mask) != 0u) {
            return TRI_PROBLEM;
        }
    }
    return uncovered ? TRI_UNDECIDABLE : TRI_LEGAL;
}

/* ---------- 查询：来源 / 枚举 / 取值 ---------- */

const char *lv_cs_provenance(const lv_cs *cs, const char *key)
{
    uint32_t idx;

    if (cs == NULL || key == NULL) {
        return NULL;
    }
    idx = lv_cs_find(cs, key);
    if (idx == LV_CS_NIL) {
        return NULL; /* 键不存在：没有来源可溯 */
    }
    return cs->entries[idx].layer;
}

uint32_t lv_cs_count(const lv_cs *cs)
{
    return cs == NULL ? 0u : cs->count;
}

const char *lv_cs_key_at(const lv_cs *cs, uint32_t i)
{
    if (cs == NULL || i >= cs->count) {
        return NULL;
    }
    return cs->entries[cs->order[i]].key; /* 规范顺序：按键字典序 */
}

uint64_t lv_cs_mask(const lv_cs *cs, const char *key, bool *exists)
{
    uint32_t idx;

    if (exists != NULL) {
        *exists = false; /* 先写「不存在」，命中后再改，保证失败路径不产出半成品 */
    }
    if (cs == NULL || key == NULL) {
        return 0u;
    }
    idx = lv_cs_find(cs, key);
    if (idx == LV_CS_NIL) {
        return 0u;
    }
    if (exists != NULL) {
        *exists = true;
    }
    return cs->entries[idx].mask;
}

/* ---------- 判定一个操作是否在授权范围内（§6.5） ---------- */

lv_err lv_cs_judge(const lv_cs *cs, const char *key, uint64_t req)
{
    uint32_t idx;

    if (cs == NULL || key == NULL) {
        return E_INTERNAL; /* 没有约束集可查是调用方错误，不是「没有规则覆盖」 */
    }
    idx = lv_cs_find(cs, key);
    if (idx == LV_CS_NIL) {
        /* 没有规则覆盖这个键：空洞，不是越界。处置可以同为拒绝，但码必须不同，
         * 否则「规则写漏了」与「明确禁止」在账本上无法分辨（§6.5）。 */
        return E_UNJUDGED;
    }
    if ((cs->entries[idx].mask & req) == req) {
        return LV_OK; /* req 的每个位都被覆盖（req == 0 是平凡授权） */
    }
    return E_OUT_OF_SCOPE; /* 键存在但授权位不足：明确越界 */
}

/* ---------- 租约：时间边界不变量（§6.7） ---------- */

lv_err lv_lease_issue(lv_lease *l, uint64_t now_ns, uint64_t expires_ns, lv_on_expiry oe)
{
    if (l == NULL) {
        return E_INTERNAL;
    }
    /* on_expiry 是闭集二值：闭集外造型不猜意图（§13.2 形态闭集）。 */
    if (oe != LEASE_RECLAIM && oe != LEASE_ESCALATE) {
        return E_INTERNAL;
    }
    /* 租约区间是 [now, expires)：expires == now 的空区间没有可承诺的时刻，
     * 与「过去时间」同判 —— 不允许签发已过期/零长租约。失败不写任何字段。 */
    if (expires_ns <= now_ns) {
        return E_LEASE_EXPIRED;
    }
    l->expires_ns = expires_ns;
    l->on_expiry = oe;
    l->issued = true;
    return LV_OK;
}

lv_tri lv_lease_active(const lv_lease *l, uint64_t now_ns)
{
    /* 没有租约可判：三态的第三值，不是 LEGAL（未签发 ≠ 授权有效），
     * 也不是 PROBLEM（未签发 ≠ 明确违规）。 */
    if (l == NULL || !l->issued) {
        return TRI_UNDECIDABLE;
    }
    /* 有效约束 = Ct for [now, expires)：now < expires 成立 -> 不变量成立；
     * now >= expires（含 now == expires 的边界）-> 到期即不变量失效。 */
    if (now_ns < l->expires_ns) {
        return TRI_LEGAL;
    }
    return TRI_PROBLEM;
}

lv_err lv_lease_renew(lv_lease *l, uint64_t now_ns, uint64_t new_expires_ns)
{
    if (l == NULL) {
        return E_INTERNAL;
    }
    /* 未签发：没有可续的租约（调用方前置条件），失败不改状态。 */
    if (!l->issued) {
        return E_INTERNAL;
    }
    /* 到期后不变量已经失效，续约不能追溯恢复 [expires, now) 这段承诺：
     * 拒绝（E_LEASE_EXPIRED），租约保持到期状态。 */
    if (now_ns >= l->expires_ns) {
        return E_LEASE_EXPIRED;
    }
    /* 新期限必须落在未来：否则「续约」结果仍是一条已过期的租约。 */
    if (new_expires_ns <= now_ns) {
        return E_LEASE_EXPIRED;
    }
    /* 续约只能前进：新的下界必须严格大于当前下界。
     * 倒退/原地续约是「有规则说不行」的明确越界（§6.5 对 E_OUT_OF_SCOPE 的释义），
     * 不是时间已经过期；失败不改状态（见报告 D-7）。 */
    if (new_expires_ns <= l->expires_ns) {
        return E_OUT_OF_SCOPE;
    }
    l->expires_ns = new_expires_ns;
    return LV_OK;
}

const char *lv_on_expiry_name(lv_on_expiry e)
{
    switch (e) {
    case LEASE_RECLAIM:  return "LEASE_RECLAIM";
    case LEASE_ESCALATE: return "LEASE_ESCALATE";
    case LEASE__COUNT:   break; /* 计数哨兵不是处置方式：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名两值之一。 */
    return "INVALID_ON_EXPIRY";
}
