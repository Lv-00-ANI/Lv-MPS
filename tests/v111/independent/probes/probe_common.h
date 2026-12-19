#ifndef LVMPS_PROBE_COMMON_H
#define LVMPS_PROBE_COMMON_H

#include <stdint.h>
#include <stdio.h>

#include "lvmps_probe_port.h"

typedef struct {
  const char *probe_id;
  const char *backend;
  const char *mutation;
  int expected;
  int checked;
  int passes;
  int failures;
  int blocked;
  int harness_errors;
  int verbose;
} probe_run;

void probe_run_init(probe_run *r, const char *probe_id, int argc, char **argv);
/* Records one expected, checked check. ok != 0 => pass, else fail. */
void probe_check(probe_run *r, const char *case_id, int ok, const char *fmt, ...);
/* Records an expected check that could not be exercised (contract gap). */
void probe_blocked_case(probe_run *r, const char *case_id, const char *fmt, ...);
/* Records a probe-harness error (counts as failure + harness error). */
void probe_error(probe_run *r, const char *case_id, const char *fmt, ...);
/* Emits JSONL summary and returns process exit code: 0 pass, 1 fail, 2 blocked. */
int probe_run_finish(probe_run *r);

/* Formats a probe_rc into buf: "OK" or "E_..." (port enum name). */
const char *probe_rc_str(probe_rc rc);
int probe_rc_is_failure_class(probe_rc rc, probe_rc want);
int probe_streq(const char *a, const char *b);

#endif
