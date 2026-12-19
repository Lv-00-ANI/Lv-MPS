#include "probe_common.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static void json_escape(FILE *f, const char *s) {
  if (!s) { fputs("null", f); return; }
  fputc('"', f);
  for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
    switch (*p) {
      case '"': fputs("\\\"", f); break;
      case '\\': fputs("\\\\", f); break;
      case '\n': fputs("\\n", f); break;
      case '\r': fputs("\\r", f); break;
      case '\t': fputs("\\t", f); break;
      default:
        if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
  }
  fputc('"', f);
}

const char *probe_rc_str(probe_rc rc) {
  switch (rc) {
    case PROBE_OK: return "OK";
    case PROBE_EINVAL: return "EINVAL";
    case PROBE_ECAPACITY: return "ECAPACITY";
    case PROBE_ESTALE: return "ESTALE";
    case PROBE_EMODE: return "EMODE";
    case PROBE_ETYPE: return "ETYPE";
    case PROBE_EDENIED: return "EDENIED";
    case PROBE_EUNJUDGED: return "EUNJUDGED";
    case PROBE_EFULL: return "EFULL";
    case PROBE_EBUSY: return "EBUSY";
    case PROBE_ENOTFOUND: return "ENOTFOUND";
    case PROBE_EABI: return "EABI";
    case PROBE_EIO: return "EIO";
    case PROBE_EINTERNAL: return "EINTERNAL";
    case PROBE_ENOTSUP: return "ENOTSUP";
    case PROBE_EFAULT: return "EFAULT";
    case PROBE_EINIT: return "EINIT";
  }
  return "EUNKNOWN";
}

int probe_rc_is_failure_class(probe_rc rc, probe_rc want) {
  if (rc == want) return 1;
  /* Accept documented equivalent failure classes, never OK. */
  if (rc == PROBE_OK) return 0;
  if (want == PROBE_ECAPACITY && (rc == PROBE_EBUSY || rc == PROBE_EFULL)) return 1;
  if (want == PROBE_ESTALE && (rc == PROBE_EINVAL || rc == PROBE_ENOTFOUND)) return 1;
  if (want == PROBE_EUNJUDGED && rc == PROBE_EDENIED) return 0; /* must be distinct */
  if (want == PROBE_EABI && (rc == PROBE_EINVAL || rc == PROBE_EINIT)) return 1;
  return 0;
}

int probe_streq(const char *a, const char *b) {
  if (!a || !b) return a == b;
  return strcmp(a, b) == 0;
}

void probe_run_init(probe_run *r, const char *probe_id, int argc, char **argv) {
  memset(r, 0, sizeof(*r));
  r->probe_id = probe_id;
  const probe_api *api = probe_api_get();
  r->backend = api->backend ? api->backend : "unknown";
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--mutation") == 0 && i + 1 < argc) {
      r->mutation = argv[++i];
    } else if (strcmp(argv[i], "--verbose") == 0) {
      r->verbose = 1;
    }
  }
  if (r->mutation) {
    if (!api->set_mutation || api->set_mutation(r->mutation) != PROBE_OK) {
      fprintf(stderr, "probe: unknown/unavailable mutation '%s' for backend %s\n",
              r->mutation, r->backend);
      exit(3);
    }
  }
}

static void emit_case(probe_run *r, const char *case_id, const char *status,
                      int expected, int checked, const char *detail) {
  printf("{\"probe\":");
  json_escape(stdout, r->probe_id);
  printf(",\"case\":");
  json_escape(stdout, case_id);
  printf(",\"status\":");
  json_escape(stdout, status);
  printf(",\"expected\":%d,\"checked\":%d,\"mutation\":", expected, checked);
  json_escape(stdout, r->mutation);
  printf(",\"detail\":");
  json_escape(stdout, detail);
  printf("}\n");
  fflush(stdout);
}

static void vformat(char *buf, size_t n, const char *fmt, va_list ap) {
  vsnprintf(buf, n, fmt, ap);
}

void probe_check(probe_run *r, const char *case_id, int ok, const char *fmt, ...) {
  char detail[1024];
  va_list ap;
  va_start(ap, fmt);
  vformat(detail, sizeof(detail), fmt, ap);
  va_end(ap);
  r->expected++;
  r->checked++;
  if (ok) { r->passes++; emit_case(r, case_id, "pass", 1, 1, detail); }
  else { r->failures++; emit_case(r, case_id, "fail", 1, 1, detail); }
  if (r->verbose) fprintf(stderr, "[%s] %s: %s\n", r->probe_id, case_id, detail);
}

void probe_blocked_case(probe_run *r, const char *case_id, const char *fmt, ...) {
  char detail[1024];
  va_list ap;
  va_start(ap, fmt);
  vformat(detail, sizeof(detail), fmt, ap);
  va_end(ap);
  r->expected++;
  r->blocked++;
  emit_case(r, case_id, "blocked", 1, 0, detail);
}

void probe_error(probe_run *r, const char *case_id, const char *fmt, ...) {
  char detail[1024];
  va_list ap;
  va_start(ap, fmt);
  vformat(detail, sizeof(detail), fmt, ap);
  va_end(ap);
  r->expected++;
  r->checked++;
  r->failures++;
  r->harness_errors++;
  emit_case(r, case_id, "harness-error", 1, 1, detail);
}

int probe_run_finish(probe_run *r) {
  int verdict_fail = r->failures > 0 || r->harness_errors > 0;
  int verdict_blocked = !verdict_fail && r->blocked > 0;
  if (!verdict_fail && r->expected == 0) verdict_fail = 1;
  if (!verdict_fail && r->checked == 0 && r->blocked == 0) verdict_fail = 1;
  int ok_formula = (r->checked == r->passes + r->failures) &&
                   (r->expected == r->checked + r->blocked);
  if (!ok_formula && !verdict_fail) verdict_fail = 1;
  const char *verdict = verdict_fail ? "fail" : (verdict_blocked ? "blocked" : "pass");
  printf("{\"probe\":");
  json_escape(stdout, r->probe_id);
  printf(",\"summary\":true,\"backend\":");
  json_escape(stdout, r->backend);
  printf(",\"mutation\":");
  json_escape(stdout, r->mutation);
  printf(",\"expected\":%d,\"checked\":%d,\"passes\":%d,\"failures\":%d,"
         "\"blocked\":%d,\"harness_errors\":%d,\"count_formula_ok\":%s,"
         "\"verdict\":",
         r->expected, r->checked, r->passes, r->failures, r->blocked,
         r->harness_errors, ok_formula ? "true" : "false");
  json_escape(stdout, verdict);
  printf("}\n");
  fflush(stdout);
  if (verdict_fail) return 1;
  if (verdict_blocked) return 2;
  return 0;
}
