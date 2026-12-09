/* 头文件冒烟测试：每个公共头都能被单独包含并编译。
 *
 * 为什么需要：基线 make test 全绿，只说明「被 include 的头」是对的。
 * 一个从未被任何 .c 包含的头可以带硬错误（例如两个枚举同名 HO__COUNT，
 * C 的枚举符在同一命名空间，重复即编译错误），而全量测试完全看不出来。
 *
 * 本文件的作用就是让每个头至少被包含一次，把这类缺陷暴露在基线里。
 */

#include "lv_mps.h"
#include "manifest.h"
#include "kernel/internal.h"
#include "kernel/registry.h"
#include "kernel/constraint.h"
#include "kernel/pool.h"
#include "manifest/schema.h"
#include "meta/blocks.h"
#include "meta/handover.h"
#include "meta/boot.h"
#include "plugin/plugin.h"
#include "kernel/sync.h"
#include "bridge/bridge.h"

#include <stdio.h>

static int failures;

static void ok(const char *what) { printf("  ok: %s\n", what); }

int main(void)
{
    /* 只验证「能编译、能取到类型」，不做语义断言 */
    lv_ho_class      c = HO_STATELESS;
    lv_ho_phase      p = HO_PHASE_INIT;
    lv_boot_step     s = BOOT_STEP_LOAD;
    lv_end_kind      e = END_RELEASE;
    lv_on_expiry     o = LEASE_RECLAIM;
    lv_tri           t = TRI_LEGAL;
    lv_err           r = LV_OK;
    lv_handle        h = {0, 0, 0, 0};
    lv_kind          k = KIND_READ;
    lv_state         st = ST_CREATED;
    lv_node_kind     nk = NODE_MAP;
    lv_plugin_state  ps = PLUGIN_REGISTERED;

    (void)c; (void)p; (void)s; (void)e; (void)o; (void)t;
    (void)r; (void)h; (void)k; (void)st; (void)nk; (void)ps;

    ok("all headers includable and types visible");

    /* 枚举上界必须互不相同且可用于计数（本测试存在的原因） */
    if (HO_CLASS__COUNT != 3) { printf("FAIL: HO_CLASS__COUNT\n"); failures++; }
    if (HO_PHASE__COUNT != 6) { printf("FAIL: HO_PHASE__COUNT\n"); failures++; }
    if (BOOT__COUNT != 5)     { printf("FAIL: BOOT__COUNT\n"); failures++; }
    if (END__COUNT != 3)      { printf("FAIL: END__COUNT\n"); failures++; }
    if (LEASE__COUNT != 2)    { printf("FAIL: LEASE__COUNT\n"); failures++; }
    if (KIND__COUNT != 6)     { printf("FAIL: KIND__COUNT\n"); failures++; }
    if (PLUGIN__COUNT != 3)   { printf("FAIL: PLUGIN__COUNT\n"); failures++; }
    if (ST__COUNT != 8)       { printf("FAIL: ST__COUNT\n"); failures++; }

    printf("test_headers: %d failures\n", failures);
    return failures ? 1 : 0;
}
