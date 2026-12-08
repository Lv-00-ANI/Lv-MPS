/* lv-MPS 跨进程句柄表 —— 规格 §7.3 [融合-5]
 *
 * 规格判据（§7.3 / §14.2 I2）：
 *   - 句柄形态固定为 {pool_epoch, resource_id, gen, type}；
 *   - 校验：存在 且 epoch 匹配 且 gen 匹配 -> 有效；否则返回 E_STALE_HANDLE，绝不崩溃（I2）；
 *   - remove 后代际递增，旧句柄失效（防 ABA）：同一槽位复用时旧句柄必然失效；
 *   - bump_epoch 使全部已有句柄失效（池重启语义，§7.4）；
 *   - 代际级联：父句柄代际递增时，所有派生句柄的代际检查自然失败。
 *     派生句柄与父句柄共享 (resource_id, gen)，只收窄 type —— 这正是规格
 *     “无需新增数据结构”的落地方式；本表不需要父子链接即可让派生的
 *     gen 校验随父槽位的代际递增一起失败。
 *
 * 容量上限（D03 §4.2：LZ2_OBJ_MAX_CAP = 0xFFFFF，20 位索引；OBJ-CAP-CEILING / R264 教训）：
 *   resource_id 为 1-based（0 是哨兵），最多 0xFFFFF 个槽位。
 *   超过上限一律显式拒绝：create 返回 NULL、insert 返回 E_ARENA_FULL；
 *   绝不静默截断 —— 截断会让两个活对象共享句柄，过期 unref 会杀错对象。
 *
 * 内存（规格 §7.7）：
 *   槽位数组在创建时一次性从 per-call arena 取得；insert/get/remove/bump_epoch
 *   热路径上零 malloc/free。arena 不归句柄表所有（调用方给，调用方管生命周期）。
 */
#include "lv_mps.h"

#include <stdint.h>
#include <string.h>

/* 20 位索引上限：resource_id 最大 0xFFFFF（1-based） */
#define LV_HT_MAX_CAPACITY 0xFFFFFu

/* 新槽位初始代际：0 保留给“从未分配/伪造”的槽位，便于诊断 */
#define LV_HT_GEN_INIT 1u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，因此 UINT32_MAX 不会与真实索引撞车。 */
#define LV_HT_NIL UINT32_MAX

/* 初始池代际：0 保留给“未初始化”的伪造句柄 */
#define LV_HT_EPOCH_INIT 1u

typedef struct {
    uint32_t gen;       /* 当前代际；remove/bump_epoch 后递增，防 ABA */
    uint32_t type;      /* 资源类型标签（闭集六值之一，见 lv_kind） */
    uint32_t next_free; /* 空闲链：下一个空闲槽索引；live 时无意义 */
    uint8_t  live;      /* 1 = 槽位在表；0 = 空闲 */
    uint8_t  retired;   /* 1 = 代际耗尽，永久退役，绝不复用（防 gen 回绕 ABA） */
} lv_ht_slot;

struct lv_handletab {
    lv_ht_slot *slots;    /* arena 内的槽位数组，长度 capacity */
    uint32_t    capacity; /* 槽位总数，1..LV_HT_MAX_CAPACITY */
    uint32_t    live;     /* 在表资源数（诊断/断言用途） */
    uint32_t    used;     /* 曾被分配过的槽位数（含退役）；首次分配游标 */
    uint32_t    free_head;/* 空闲链头，LV_HT_NIL 表示空 */
    uint64_t    pool_epoch; /* 池的启动代际；bump_epoch 换新值 */
};

/* 三重校验的唯一实现点：存在 且 epoch 匹配 且 gen 匹配。
 * 任一不满足返回 NULL，调用方一律映射为 E_STALE_HANDLE。
 * 对空指针、0 号句柄、越界 resource_id 一概不崩溃（I2）。
 * 注意 resource_id 是 uint64_t，先以 64 位无符号比较判界，再转 32 位索引，
 * 绝不做隐式截断（否则 0x1_0000_0001 会截成 1 而误中真实槽位）。 */
static lv_ht_slot *lv_ht_lookup(lv_handletab *ht, const lv_handle *h)
{
    uint32_t idx;
    lv_ht_slot *s;

    if (ht == NULL || h == NULL) {
        return NULL;
    }
    /* resource_id 0 是哨兵；> capacity 越界（含 64 位超大值） */
    if (h->resource_id == 0u || h->resource_id > (uint64_t)ht->capacity) {
        return NULL;
    }
    idx = (uint32_t)(h->resource_id - 1u);
    s = &ht->slots[idx];
    if (s->live == 0u) {
        return NULL; /* 槽位空闲/退役：对象不存在 */
    }
    if (h->pool_epoch != ht->pool_epoch) {
        return NULL; /* 池已重启：旧池代际的句柄全部失效 */
    }
    if (h->gen != s->gen) {
        return NULL; /* 代际不符：ABA 旧句柄 / 父句柄已失效（代际级联） */
    }
    return s;
}

lv_handletab *lv_ht_create(lv_arena *a, uint32_t capacity)
{
    lv_handletab *ht;
    lv_ht_slot *slots;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 显式拒绝超限容量，绝不静默截断为更小容量（OBJ-CAP-CEILING 反例） */
    if (capacity == 0u || capacity > LV_HT_MAX_CAPACITY) {
        return NULL;
    }

    ht = (lv_handletab *)lv_arena_alloc(a, sizeof(*ht), _Alignof(lv_handletab));
    if (ht == NULL) {
        return NULL;
    }
    slot_bytes = (size_t)capacity * sizeof(*slots);
    slots = (lv_ht_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_ht_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回收已分配的 ht，由调用方整块 reset/destroy */
    }

    memset(ht, 0, sizeof(*ht));
    memset(slots, 0, slot_bytes);
    ht->slots = slots;
    ht->capacity = capacity;
    ht->live = 0u;
    ht->used = 0u;
    ht->free_head = LV_HT_NIL;
    ht->pool_epoch = LV_HT_EPOCH_INIT;
    return ht;
}

lv_err lv_ht_insert(lv_handletab *ht, uint32_t type, lv_handle *out)
{
    uint32_t idx;
    lv_ht_slot *s;

    if (ht == NULL || out == NULL) {
        return E_INTERNAL; /* 调用方编程错误；不崩溃、不产出半成品句柄 */
    }

    if (ht->free_head != LV_HT_NIL) {
        /* 复用空闲槽：代际已在 remove/bump_epoch 时递增，旧句柄必然失效 */
        idx = ht->free_head;
        s = &ht->slots[idx];
        ht->free_head = s->next_free;
        s->next_free = LV_HT_NIL;
    } else if (ht->used < ht->capacity) {
        /* 首次使用该槽位 */
        idx = ht->used;
        ht->used += 1u;
        s = &ht->slots[idx];
        s->gen = LV_HT_GEN_INIT;
    } else {
        /* 槽位用尽（含全部退役的情形）：显式拒绝，绝不静默截断索引 */
        return E_ARENA_FULL;
    }

    s->type = type;
    s->live = 1u;
    ht->live += 1u;

    out->pool_epoch = ht->pool_epoch;
    out->resource_id = (uint64_t)idx + 1u; /* 1-based；0 是哨兵 */
    out->gen = s->gen;
    out->type = type;
    return LV_OK;
}

lv_err lv_ht_get(lv_handletab *ht, const lv_handle *h, uint32_t *type_out)
{
    lv_ht_slot *s = lv_ht_lookup(ht, h);

    if (s == NULL) {
        return E_STALE_HANDLE; /* I2：句柄失效只返回错误码，绝不崩溃 */
    }
    if (type_out != NULL) {
        *type_out = s->type; /* 类型以表内记录为准；句柄里的 type 只是标签 */
    }
    return LV_OK;
}

lv_err lv_ht_remove(lv_handletab *ht, const lv_handle *h)
{
    lv_ht_slot *s = lv_ht_lookup(ht, h);

    if (s == NULL) {
        /* 旧句柄不得移除新资源：先做三重校验，再动状态（防 ABA 杀错对象） */
        return E_STALE_HANDLE;
    }

    s->live = 0u;
    ht->live -= 1u;

    if (s->gen == UINT32_MAX) {
        /* 32 位代际已耗尽：再复用就回绕到 0，使 2^32 代之前的旧句柄重新有效（ABA）。
         * 因此该槽位永久退役，绝不归还空闲链。实际不可达（需 2^32 次复用）。 */
        s->retired = 1u;
        return LV_OK;
    }
    s->gen += 1u; /* 规格 §7.3：remove 后代际递增；派生句柄随此检查自然失败 */
    s->next_free = ht->free_head;
    ht->free_head = (uint32_t)(s - ht->slots);
    return LV_OK;
}

lv_err lv_ht_bump_epoch(lv_handletab *ht, uint64_t new_epoch)
{
    uint32_t i;

    if (ht == NULL) {
        return E_INTERNAL;
    }
    if (new_epoch == ht->pool_epoch) {
        /* 同值无法让任何旧句柄失效；显式拒绝，绝不制造“已作废”的假象 */
        return E_INTERNAL;
    }

    /* 池重启语义（§7.4）：非元资源全部消失，句柄表按整池清空重新申请。
     * 每个在表槽位：代际递增 + 归还空闲链，保证即使未来 epoch 数值回绕，
     * 旧句柄也不会因 epoch 数值相同而复活（代际级联的第二道闸）。 */
    for (i = 0u; i < ht->used; ++i) {
        lv_ht_slot *s = &ht->slots[i];

        if (s->live == 0u) {
            continue;
        }
        s->live = 0u;
        ht->live -= 1u;
        if (s->gen == UINT32_MAX) {
            s->retired = 1u;
            continue;
        }
        s->gen += 1u;
        s->next_free = ht->free_head;
        ht->free_head = i;
    }

    ht->pool_epoch = new_epoch;
    return LV_OK;
}
