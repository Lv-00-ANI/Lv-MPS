/* neg_store_io_partial_write.c -- 必须失败的违规样例（规格 §9.3 / §10.7 / I-S1）
 *
 * 被禁止的行为：**IO 写入半途失败后仍报成功**。
 * §9.3：非原子文件写入可能写一半 —— 因此写入失败时调用方必须看到错误，
 *       而不是被告知成功；§10.7：不完整条目整体丢弃。
 * 本层 IO 契约：write 失败时对象内容只能是 buf 的前缀；store 不得谎报成功、
 * 不得把撕裂对象计为已提交历史。
 *
 * 违规主张（任一成立即违规）：
 *   1. 半途失败（0 / 1 / 12 / len-1 字节）时 append 返回 LV_OK；
 *   2. 返回成功或失败后，内存视图把未落盘的提交算作已提交；
 *   3. 归档半途失败却返回 LV_OK / 段数增加；
 *   4. 缓存构建半途失败却返回 LV_OK；
 *   5. 失败后已提交历史被破坏（旧提交不可读 / 之前的可读序列变化）。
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

/* 半途失败后重开：可读提交数必须仍是失败前的数量（旧历史不被破坏） */
static void check_prefix_survived(lv_arena *a, lv_store_mem_io *m,
                                  uint32_t expect_commits, const char *tag)
{
    lv_store *s = NULL;
    lv_err    e = lv_store_open(a, lv_store_io_mem_face(m), &s);

    if (e != LV_OK || s == NULL) {
        (void)printf("  [%s] reopen failed: %s\n", tag, lv_err_name(e));
        note("IO 失败后库不可恢复（旧历史丢失）");
        return;
    }
    if (lv_store_segment_commits(s, 0u) != expect_commits) {
        note("IO 失败后旧段可读提交数变化（历史被破坏）");
    }
    if (lv_store_segment_anchor(s, 0u) != NULL) {
        note("IO 失败后根段出现锚点（段链被破坏）");
    }
}

int main(void)
{
    lv_arena        *a = lv_arena_create(16u * 1024u * 1024u);
    lv_store_mem_io *m;
    lv_store        *s;
    lv_store_commit  c0;
    lv_store_commit  c1;
    lv_store_commit  tmp;
    static const size_t prefixes[] = {0u, 1u, 12u, 24u};
    uint32_t         i;

    if (a == NULL) {
        return 1;
    }

    /* 1/2/5：append 半途失败 */
    for (i = 0u; i < (uint32_t)(sizeof prefixes / sizeof prefixes[0]); ++i) {
        uint32_t writes;
        lv_err   e;

        m = lv_store_io_mem_create(a, 1024u * 1024u);
        if (m == NULL) {
            return 1;
        }
        s = NULL;
        if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
            note("健康的新库打不开");
            return 1;
        }
        if (lv_store_append(s, (const uint8_t *)"one", 3u, &c0) != LV_OK
            || lv_store_append(s, (const uint8_t *)"two", 3u, &c1) != LV_OK) {
            note("负例构造失败：初始 append 失败");
            return 1;
        }
        writes = lv_store_io_mem_write_calls(m);
        lv_store_io_mem_fail_write_at(m, writes + 1u, prefixes[i]);
        e = lv_store_append(s, (const uint8_t *)"newcomer", 8u, &tmp);
        if (e == LV_OK) {
            note("半途写入失败仍返回 LV_OK（对调用方谎报成功）");
        }
        if (lv_store_segment_commits(s, 0u) != 2u) {
            note("半途失败后内存视图把未落盘提交算作已提交");
        }
        lv_store_io_mem_clear_faults(m);
        check_prefix_survived(a, m, 2u, "append-partial");

        /* 旧提交仍逐字节/逐 id 可读 */
        {
            lv_store_commit t;

            if (lv_store_segment_commit(s, 0u, 0u, &t) != LV_OK
                || t.id != c0.id) {
                note("半途失败破坏了已提交历史（提交 0 变化）");
            }
            if (lv_store_segment_commit(s, 0u, 1u, &t) != LV_OK
                || t.id != c1.id) {
                note("半途失败破坏了已提交历史（提交 1 变化）");
            }
        }

        /* 撕裂尾部允许原地重试：重试成功后必须可读 */
        if (lv_store_append(s, (const uint8_t *)"newcomer", 8u, &tmp) != LV_OK) {
            note("同一 seq 重试仍失败（失败不可恢复）");
        } else if (lv_store_segment_commits(s, 0u) != 3u) {
            note("重试成功后提交数未推进");
        }
    }

    /* 「整段已落盘后才报错」：错误码必须照常上抛（结果未知不等于成功） */
    m = lv_store_io_mem_create(a, 1024u * 1024u);
    if (m != NULL) {
        uint32_t writes;

        s = NULL;
        if (lv_store_open(a, lv_store_io_mem_face(m), &s) == LV_OK && s != NULL) {
            (void)lv_store_append(s, (const uint8_t *)"one", 3u, &c0);
            writes = lv_store_io_mem_write_calls(m);
            lv_store_io_mem_fail_write_at(m, writes + 1u, 1024u);
            if (lv_store_append(s, (const uint8_t *)"late", 4u, &tmp) == LV_OK) {
                note("整段落盘后报错的写入被报告为成功（隐瞒 IO 错误）");
            }
            lv_store_io_mem_clear_faults(m);
        }
    }

    /* 3：archive 半途失败 */
    {
        uint32_t writes;

        m = lv_store_io_mem_create(a, 1024u * 1024u);
        if (m == NULL) {
            return 1;
        }
        s = NULL;
        if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
            note("健康的新库打不开");
            return 1;
        }
        (void)lv_store_append(s, (const uint8_t *)"r0", 2u, &c0);
        (void)lv_store_append(s, (const uint8_t *)"r1", 2u, &c1);
        writes = lv_store_io_mem_write_calls(m);
        lv_store_io_mem_fail_write_at(m, writes + 1u, 10u);
        if (lv_store_archive(s, "s1") == LV_OK) {
            note("归档半途失败仍返回 LV_OK（对调用方谎报成功）");
        }
        if (lv_store_segment_count(s) != 1u) {
            note("归档半途失败后内存视图把新段算作已归档");
        }
        lv_store_io_mem_clear_faults(m);
        check_prefix_survived(a, m, 2u, "archive-partial");
    }

    /* 4：cache build 半途失败 */
    {
        lv_arena           *scratch = lv_arena_create(4u * 1024u * 1024u);
        lv_store_registry  *reg;
        lv_store_instance   inst;
        lv_store_cache_diff diff;
        const char         *keys[] = {"fs.read"};
        uint64_t            masks[] = {0x1u};
        lv_store_snap_layer layer;
        char                hash[LV_STORE_HASH_CHARS];
        uint32_t            writes;

        m = lv_store_io_mem_create(a, 1024u * 1024u);
        if (m == NULL || scratch == NULL) {
            return 1;
        }
        s = NULL;
        if (lv_store_open(a, lv_store_io_mem_face(m), &s) != LV_OK || s == NULL) {
            note("健康的新库打不开");
            return 1;
        }
        layer.name = "base";
        layer.keys = keys;
        layer.masks = masks;
        layer.n_entries = 1u;
        if (lv_store_snapshot_put_layers(s, scratch, &layer, 1u, hash) != LV_OK) {
            note("负例构造失败：写快照失败");
            return 1;
        }
        (void)memset(&inst, 0, sizeof inst);
        (void)snprintf(inst.id, sizeof inst.id, "plugin.alpha");
        inst.type_id = 0x10u;
        inst.type_version = 1u;
        (void)memcpy(inst.snapshot_hash, hash, sizeof hash);
        reg = lv_store_registry_create(a, 4u);
        if (reg == NULL || lv_store_registry_add(reg, &inst) != LV_OK) {
            note("负例构造失败：注册失败");
            return 1;
        }
        (void)lv_arena_reset(scratch);
        writes = lv_store_io_mem_write_calls(m);
        lv_store_io_mem_fail_write_at(m, writes + 1u, 20u);
        if (lv_store_cache_build(s, scratch, reg, "plugin.alpha") == LV_OK) {
            note("缓存构建半途失败仍返回 LV_OK（对调用方谎报成功）");
        }
        lv_store_io_mem_clear_faults(m);
        (void)lv_arena_reset(scratch);
        (void)memset(&diff, 0, sizeof diff);
        if (lv_store_cache_verify(s, scratch, reg, "plugin.alpha", &diff) == LV_OK) {
            note("半途写入的缓存被校验通过（不完整缓存被采信）");
        }
        lv_arena_destroy(scratch);
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_io_partial_write: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: partial IO failures never reported as success; sample fails as expected.\n");
    return 1;
}
