/* lv-MPS v1.11: kplug.decider_cic kernel C plugin entry symbols (module header).
 *
 * Not a public include/lvmps ABI. The kernel loader resolves
 * lvmps_kernel_plugin_v1 from the kernel-material .so; startup/open services
 * and independent observers may call lvmps_decider_cic_v1 to obtain the
 * lv_decider view after the plugin is loaded/initialized.
 */
#ifndef LVMPS_CIC_PLUGIN_H
#define LVMPS_CIC_PLUGIN_H

#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CIC_PLUGIN_ID "kplug.decider_cic"
#define LVMPS_CIC_PLUGIN_ID_HASH UINT64_C(0x8494e549f1a772ac)
#define LVMPS_CIC_DEP_TYPE_SYSTEM "kplug.type_system"

/* Plugin descriptor version (loader/initial-plan compatibility identity).
 * M2 lead ruling A: the descriptor version stays 1 while the decider/evidence
 * version (LVCIC_DECIDER_VERSION / LVMPS_CIC_EVIDENCE_VERSION) is 2. The
 * loader compares the descriptor version with the initial plan's
 * expected_version (1); evidence/decider version identifies judgement
 * semantics and drives cache/type-view revalidation. */
#define LVCIC_PLUGIN_VERSION 1u

/* Kernel plugin entry: returns the static descriptor. init binds the CIC
 * decider to env->judge for LV_JUDGE_TYPE; it fails closed when the judge is
 * absent or binding fails. fini unbinds and releases the decider. */
const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);

/* Borrowed decider view (same instance bound by init); NULL before init or
 * after fini. Exported for startup type_decider wiring and observation. */
const lv_decider *lvmps_decider_cic_v1(void);

/* M2 runtime observation/configuration ops for the same plugin instance (pool,
 * cache, config identity). NULL before init or after fini. Exported as
 * LVMPS_DECIDER_CIC_OPS_SYMBOL; an M1 plugin simply does not export it. */
const lv_cic_decider_ops *lvmps_decider_cic_ops_v1(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_CIC_PLUGIN_H */
