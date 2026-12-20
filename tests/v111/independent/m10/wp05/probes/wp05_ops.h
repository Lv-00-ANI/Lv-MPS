/* Documented public ops entry symbols (zero-argument) used by WP-05 probes. */
#ifndef WP05_OPS_H
#define WP05_OPS_H

#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/effect.h>

const lv_faults_ops *lvmps_faults_ops_v1(void);
const lv_effect_ops *lvmps_effect_ops_v1(void);
const lv_store_ops *lvmps_store_ops_v1(void);

#endif
