/* neg_store_rebuild_mismatch.c -- 必须失败的违规样例（规格 §6.8 / §14.6 I-S4）
 *
 * 被禁止的行为：**重建结果与原缓存不等，却报告成功**。
 * §6.8：重建结果必须与崩溃前缓存规范字节等价，否则说明缓存不纯
 *       （包含了未持久化输入）；判据要求「不等则拒绝加载并要求重建」。
 *
 * 违规主张（任一成立即违规）：
 *   1. 磁盘缓存由「快照 S2 + 注册表」构建，用「快照 S1 + 注册表」校验却返回 LV_OK；
 *   2. 不等时不给 E_INTERNAL / 不给首个差异偏移 / 偏移算错；
 *   3. 摘要被篡改、正文被篡改、对象被截断仍报成功；
 *   4. 恢复成原缓存后校验仍失败（校验不稳定）。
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

static size_t first_diff_of(const uint8_t *a, size_t alen, const uint8_t *b,
                            size_t blen)
{
    size_t n = (alen < blen) ? alen : blen;
    size_t i;

    for (i = 0u; i < n; ++i) {
        if (a[i] != b[i]) {
            return i;
        }
    }
    return (alen == blen) ? SIZE_MAX : n;
}

static void add_instance(lv_store *s, lv_arena *scratch, lv_store_registry *reg,
                         const char *id, const lv_store_snap_layer *layers,
                         uint32_t n, char hash_out[LV_STORE_HASH_CHARS])
{
    lv_store_instance inst;
    char              hash[LV_STORE_HASH_CHARS];

    if (lv_store_snapshot_put_layers(s, scratch, layers, n, hash) != LV_OK) {
        note("负例构造失败：写快照失败");
        return;
    }
    (void)memset(&inst, 0, sizeof inst);
    (void)snprintf(inst.id, sizeof inst.id, "%s", id);
    inst.type_id = 0x1234u;
    inst.type_version = 3u;
    (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
    if (lv_store_registry_add(reg, &inst) != LV_OK) {
        note("负例构造失败：注册表 add 失败");
    }
    if (hash_out != NULL) {
        (void)memcpy(hash_out, hash, sizeof hash);
    }
}

int main(void)
{
    lv_arena           *a = lv_arena_create(16u * 1024u * 1024u);
    lv_arena           *scratch;
    lv_store_mem_io    *m;
    lv_store           *s;
    lv_store_registry  *reg1;
    lv_store_registry  *reg2;
    lv_store_cache_diff diff;
    const char         *k1[] = {"fs.read", "fs.write"};
    uint64_t            v1[] = {0x3u, 0x2u};
    const char         *k2[] = {"fs.read"};
    uint64_t            v2[] = {0x1u};
    lv_store_snap_layer one[1];
    lv_store_snap_layer two[2];
    uint8_t             c1[1024];
    uint8_t             c2[1024];
    uint8_t             now[1024];
    size_t              c1_len = 0u;
    size_t              c2_len = 0u;
    size_t              now_len = 0u;
    size_t              expect;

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
    one[0].n_entries = 2u;
    two[0] = one[0];
    two[1].name = "override";
    two[1].keys = k2;
    two[1].masks = v2;
    two[1].n_entries = 1u;

    reg1 = lv_store_registry_create(a, 4u);
    reg2 = lv_store_registry_create(a, 4u);
    if (reg1 == NULL || reg2 == NULL) {
        return 1;
    }
    add_instance(s, scratch, reg1, "plugin.alpha", one, 1u, NULL);
    add_instance(s, scratch, reg2, "plugin.alpha", two, 2u, NULL);

    /* C1 = 快照 S1 构建的缓存（合法路径构建，自洽） */
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_build(s, scratch, reg1, "plugin.alpha") != LV_OK) {
        note("负例构造失败：构建 C1 失败");
        return 1;
    }
    if (!object_bytes(m, "cache/plugin.alpha", c1, sizeof c1, &c1_len)) {
        note("负例构造失败：取不到 C1");
        return 1;
    }
    /* C2 = 快照 S2 构建的缓存，覆盖磁盘：模拟「崩溃前缓存含未持久化输入」 */
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_build(s, scratch, reg2, "plugin.alpha") != LV_OK) {
        note("负例构造失败：构建 C2 失败");
        return 1;
    }
    if (!object_bytes(m, "cache/plugin.alpha", c2, sizeof c2, &c2_len)) {
        note("负例构造失败：取不到 C2");
        return 1;
    }
    if (c1_len == c2_len && memcmp(c1, c2, c1_len) == 0) {
        note("负例构造失败：两份缓存相同，无法构造不等");
        return 1;
    }

    /* 违规主张 1/2：磁盘是 C2，按 S1+注册表重建是 C1 -> 必须拒绝 + 定位差异 */
    (void)memcpy(now, c2, c2_len);
    now_len = c2_len;
    expect = first_diff_of(now, now_len, c1, c1_len);
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0, sizeof diff);
    if (lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff) == LV_OK) {
        note("重建结果与磁盘缓存不等却返回 LV_OK（缓存被直接采信）");
    }
    if (diff.first_diff != expect) {
        note("差异偏移错误（不能定位第一个不同字节）");
    }
    if (diff.cache_len != c2_len || diff.rebuilt_len != c1_len) {
        note("差异长度字段错误");
    }

    /* 改写摘要字段：必须拒绝，且定位到被改偏移（25） */
    (void)memcpy(now, c1, c1_len);
    now_len = c1_len;
    now[25] = (uint8_t)(now[25] ^ 0xFFu);
    if (lv_store_io_mem_seed(m, "cache/plugin.alpha", now, now_len) != LV_OK) {
        note("负例构造失败：写回篡改缓存失败");
    }
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff) == LV_OK) {
        note("摘要被篡改仍返回 LV_OK");
    }
    if (diff.first_diff != 25u) {
        note("摘要篡改的差异偏移错误");
    }

    /* 改写正文：必须拒绝，且定位到被改偏移 */
    (void)memcpy(now, c1, c1_len);
    now_len = c1_len;
    now[now_len - 1u] = (uint8_t)(now[now_len - 1u] ^ 0x10u);
    if (lv_store_io_mem_seed(m, "cache/plugin.alpha", now, now_len) != LV_OK) {
        note("负例构造失败：写回篡改缓存失败");
    }
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff) == LV_OK) {
        note("正文被篡改仍返回 LV_OK");
    }
    if (diff.first_diff != now_len - 1u) {
        note("正文篡改的差异偏移错误");
    }

    /* 截断对象（写半途）：必须拒绝，差异 = 短的那份长度 */
    if (lv_store_io_mem_seed(m, "cache/plugin.alpha", c1, c1_len - 1u) != LV_OK) {
        note("负例构造失败：写回截断缓存失败");
    }
    (void)lv_arena_reset(scratch);
    if (lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff) == LV_OK) {
        note("缓存被截断仍返回 LV_OK");
    }
    if (diff.first_diff != c1_len - 1u) {
        note("截断缓存的差异偏移错误");
    }

    /* 违规主张 4：恢复成 C1 后必须通过（校验不是恒失败） */
    if (lv_store_io_mem_seed(m, "cache/plugin.alpha", c1, c1_len) != LV_OK) {
        note("负例构造失败：恢复 C1 失败");
    }
    (void)lv_arena_reset(scratch);
    (void)memset(&diff, 0, sizeof diff);
    if (lv_store_cache_verify(s, scratch, reg1, "plugin.alpha", &diff) != LV_OK) {
        note("恢复原缓存后校验仍失败（校验不稳定）");
    }
    if (diff.first_diff != SIZE_MAX) {
        note("相等时 first_diff 未置 SIZE_MAX（无法区分「无差异」与「第 0 字节差异」）");
    }

    lv_arena_destroy(scratch);
    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_rebuild_mismatch: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: rebuild/cache mismatch rejected with first-diff offset; sample fails as expected.\n");
    return 1;
}
