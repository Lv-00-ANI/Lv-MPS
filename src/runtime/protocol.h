/* D13 local protocol subsystem. Owner serializes control operations. A service
 * returned by attach is borrowed until detach; its task faces may run on other
 * threads. Stop workers before detach. No protocol registry in the call path.
 * First control generation is one. All updates name the expected generation.
 * Realm and controller identity must be authenticated by the owner. */
#ifndef LV_PROTOCOL_H
#define LV_PROTOCOL_H
#include "runtime/runtime.h"
typedef struct lv_protocols lv_protocols;
typedef struct {
  uint64_t realm, controller, generation;
} lv_control;
typedef struct {
  uint64_t key, generation, dependency, mask;
  bool active;
} lv_protocol_info;
/* Both policy roles are regular value plugins, receiving operation zero,
 * empty state and a canonical message:
 * byte action, LE64 realm,key,dependency,artifact,semantics; LE32 major,minor,
 * codec,count; length-prefixed (one byte) id; then each method's name,target,
 * LE32 max_in,max_out and byte mutates. An oversize contract is rejected.
 * Meta returns exactly byte1 (allow) or0 (deny). Protocol returns LE64
 * method mask (may narrow but never expand). artifact is an identity assigned
 * by the trusted loader, not a path or an executable policy supplied by data.
 */
enum lv_policy_action {
  LV_INSTALL = 1,
  LV_WITHDRAW,
  LV_CLASSIFY,
  LV_SUCCESSOR
};
extern const lv_definition lv_meta_policy, lv_protocol_policy;
/* Initial root is trusted bootstrap material. Components get dedicated cells
 * and grants, not borrowed business authority. Bounded arrays never grow. */
lv_err lv_protocols_open(lv_control root, const lv_source *manager,
                         uint32_t capacity, lv_protocols **out);
lv_err lv_protocols_close(lv_protocols **system);
lv_err lv_protocols_succeed(lv_protocols *s, lv_control token, uint64_t next,
                            const lv_source *candidate);
lv_err lv_protocols_publish(lv_protocols *s, lv_control token, uint64_t key,
                            uint64_t expected, uint64_t dependency,
                            uint64_t artifact, const lv_definition *d,
                            const lv_source *policy);
lv_err lv_protocols_withdraw(lv_protocols *s, lv_control token, uint64_t key,
                             uint64_t expected);
lv_err lv_protocols_info(lv_protocols *s, uint64_t key, lv_protocol_info *out);
lv_err lv_protocols_attach(lv_protocols *s, lv_control token, uint64_t key,
                           uint64_t artifact, const lv_cell_spec *spec,
                           lv_cell **borrowed);
lv_err lv_protocols_detach(lv_protocols *s, lv_control token,
                           lv_cell **borrowed);
/* Old instance cleanup is separate from publication. Failed cleanup blocks
 * further changes until this call succeeds; a publication is not repeated. */
lv_err lv_protocols_reap(lv_protocols *s);
/* Confirm the current signed-in controller before control-side writes. */
lv_err lv_protocols_authority(lv_protocols *system, lv_control token);
/* Synchronous switch at an idle point. E_DRAINING means retry after the
 * current callback settles. On successful fence, commit increments generation
 * once, abort twice. Always retire the losing module via lv_cell_retire. */
lv_err lv_protocols_switch(lv_protocols *system, lv_control token,
                           lv_cell *service, uint64_t generation,
                           uint64_t artifact, const lv_source *source,
                           bool commit);
#endif
