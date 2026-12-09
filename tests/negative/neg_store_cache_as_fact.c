/* neg_store_cache_as_fact.c -- 必须失败的违规样例（规格 §10.1 三平面 / §6.8）
 *
 * 被禁止的行为：**把缓存当作事实来源**（不校验 content_hash 链、不重算就采信）。
 * §10.1：缓存 | 约束集 | 可重算 | 直接删 / 重建 —— 缓存是唯一可随时丢掉重建的平面。
 * §6.8 判据：缓存的加载路径必须先校验 content_hash 链，再与重建结果比对摘要；
 *            不等则拒绝加载并要求重建。
 * §6.8 违规样例原文：直接信任磁盘上的缓存而不校验来源。
 *
 * 违规主张（任一成立即违规）：
 *   1. 快照对象被改写（content_hash 链断）后，缓存仍被当作可用结果返回；
 *   2. 实例已不在注册表，缓存仍被采信（缓存是实例的一部分）；
 *   3. 注册表指向不存在的快照（内容地址悬空），缓存/重建仍成功；
 *   4. 校验路径会写 cache/ 平面（把缓存当成可修复的事实来源）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"

#include <stdio.h>
#include <string.h>

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static bool object_bytes(lv_store_mem_io *m, const char *name, uint8_t *buf,
                         size_t cap, size_t *out_len)
{
    const uint8_t *p = lv_store_io_mem_peek(m, name, out_len);

    if (p == NULL || *out_len > cap) {
        return false;
    }
    (void)memcpy(buf, p, *out_len);
    return true;
}

int main(void)
{
    lv_arena           *a = lv_arena_create(16u * 1024u * 1024u);
    lv_arena           *scratch;
    lv_store_mem_io    *m;
    lv_store           *s;
    lv_store_registry  *reg;
    lv_store_registry  *empty;
    lv_store_registry  *dangling;
    lv_store_instance   inst;
    lv_store_cache_diff diff;
    lv_store_cache_meta meta;
    const char         *k1[] = {"fs.read"};
    uint64_t            v1[] = {0x2u};
    lv_store_snap_layer one[1];
    uint8_t             cache[1024];
    uint8_t             snap[1024];
    uint8_t             snap_copy[1024];
    size_t              cache_len = 0u;
    size_t              snap_len = 0u;
    char                snap_name[64];
    char                hash[LV_STORE_HASH_CHARS];
    uint32_t            writes;
    lv_err              e;

    if (a == NULL) {
        return 1;
    }
    scratch = lv_arena_create(4u * 1024u * 1024u);
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    if (scratch == NULL || m == NULL) {
        return 1;
    }
    s = NULL;
    if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
        note("健康的新库打不开");
        return 1;
    }
    one[0].name = "base";
    one[0].keys = k1;
    one[0].masks = v1;
    one[0].n_entries = 1u;

    /* 负例夹具：快照 S、注册表记录、按合法路径构建的缓存 C */
    if (lv_store_snapshot_put_layers(s, scratch, one, 1u, hash) != LV_OK) {
        note("负例构造失败：写快照失败");
        return 1;
    }
    (void)memset(&inst, 0, sizeof inst);
    (void)snprintf(inst.id, sizeof inst.id, "plugin.alpha");
    inst.type_id = 0x1234u;
    inst.type_version = 3u;
    (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
    reg = lv_store_registry_create(a, 4u);
    if (reg == NULL || lv_store_registry_add(reg, &inst) != LV_OK) {
        note("负例构造失败：注册表构造失败");
        return 1;
    }
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_build(s, scratch, reg, "plugin.alpha") != LV_OK) {
        note("负例构造失败：构建缓存失败");
        return 1;
    }
    if (!object_bytes(m, "cache/plugin.alpha", cache, sizeof cache, &cache_len)) {
        note("负例构造失败：取不到缓存");
        return 1;
    }

    /* 违规主张 4（先测）：校验是只读的，不得写 cache/ 平面 */
    writes = lv_store_io_mem_write_calls(m);
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0, sizeof diff);
    if (lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff) != LV_OK) {
        note("健康缓存校验失败");
    }
    if (lv_store_io_mem_write_calls(m) != writes) {
        note("校验路径写入了 cache/ 平面（缓存被当成可修复的事实来源）");
    }

    /* 违规主张 1：快照对象被改写（同名字下换内容）——content_hash 链断。
     * 此时磁盘缓存本身仍然自洽（摘要自洽、结构合法）：一个直接信任缓存的实现
     * 会接受它。本层必须拒绝。 */
    (void)snprintf(snap_name, sizeof snap_name, "types-snapshot/%s", hash);
    if (!object_bytes(m, snap_name, snap, sizeof snap, &snap_len)) {
        note("负例构造失败：取不到快照对象");
        return 1;
    }
    (void)memcpy(snap_copy, snap, snap_len);
    snap[5] = (uint8_t)(snap[5] ^ 0xFFu);
    if (lv_store_io_mem_seed(m, snap_name, snap, snap_len) != LV_OK) {
        note("负例构造失败：改写快照失败");
    }
    if (lv_store_cache_inspect(cache, cache_len, &meta) != LV_OK) {
        note("负例构造失败：缓存自身应仍自洽");
    }
    e = lv_store_snapshot_get(s, hash, NULL, 0u, NULL);
    if (e != E_INTERNAL) {
        note("快照内容哈希链断仍能读取（content_hash 链未校验）");
    }
    (void)lv_arena_reset(scratch);
    e = lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff);
    if (e != E_INTERNAL) {
        note("快照被改写后缓存仍被采信（缓存成为事实来源）");
    }
    /* 恢复快照：健康路径必须重新通过（拒绝不是恒失败） */
    if (lv_store_io_mem_seed(m, snap_name, snap_copy, snap_len) != LV_OK) {
        note("负例构造失败：恢复快照失败");
    }
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff) != LV_OK) {
        note("恢复快照后健康缓存校验失败（过拒）");
    }

    /* 违规主张 2：实例不在注册表 -> 缓存不得被采信（§6.8 生命周期跟实例绑定） */
    empty = lv_store_registry_create(a, 2u);
    if (empty == NULL) {
        note("负例构造失败：空注册表建不出");
    } else {
        (void)lv_arena_reset(scratch);
        if (lv_store_cache_verify(s, scratch, empty, "plugin.alpha", &diff)
            != E_STALE_HANDLE) {
            note("实例不在注册表，缓存仍被采信（缓存脱离实例成为事实来源）");
        }
    }

    /* 违规主张 3：注册表指向不存在的快照（内容地址悬空）-> 不得成功 */
    dangling = lv_store_registry_create(a, 2u);
    if (dangling == NULL) {
        note("负例构造失败：注册表建不出");
    } else {
        lv_store_instance bad = inst;

        (void)snprintf(bad.snapshot_hash, sizeof bad.snapshot_hash,
                       "0000000000000000");
        if (lv_store_registry_add(dangling, &bad) != LV_OK) {
            note("负例构造失败：悬空记录加不进注册表");
        } else {
            (void)lv_arena_reset(scratch);
            if (lv_store_cache_verify(s, scratch, dangling, "plugin.alpha",
                                      &diff) != E_STALE_HANDLE) {
                note("快照缺失（内容地址悬空）时缓存仍被采信");
            }
            (void)lv_arena_reset(scratch);
            if (lv_store_cache_build(s, scratch, dangling, "plugin.alpha")
                != E_STALE_HANDLE) {
                note("快照缺失时重建/建缓存仍成功");
            }
        }
    }

    /* 违规主张（补）：版本绑定不符（注册表 v4、缓存 v3）-> 不得成功 */
    {
        lv_store_instance v4 = inst;

        v4.type_version = 4u;
        {
            lv_store_registry *reg_v4 = lv_store_registry_create(a, 2u);

            if (reg_v4 == NULL || lv_store_registry_add(reg_v4, &v4) != LV_OK) {
                note("负例构造失败：v4 注册表建不出");
            } else {
                (void)lv_arena_reset(scratch);
                if (lv_store_cache_verify(s, scratch, reg_v4, "plugin.alpha",
                                          &diff) != E_INTERNAL) {
                    note("版本绑定不符时缓存仍被采信");
                }
            }
        }
    }

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_cache_as_fact: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: cache never trusted without snapshot chain + rebuild; sample fails as expected.\n");
    return 1;
}
