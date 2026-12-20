/* WP-05 runner-classification child fixture. Emits synthetic envelopes only;
 * it never links/reads implementation state. Used to prove that the runner
 * separates pass / business_reject / assertion_failure / crash_signal /
 * timeout / cannot_start / malformed_envelope / environment_error. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void case_line(const char *status, const char *reason) {
    printf("{\"probe\":\"wp05-child\",\"case\":\"child.case\",\"status\":\"%s\","
           "\"object\":\"wp05.child\",\"version\":\"wp05.v1\",\"domain\":\"runner\","
           "\"expected\":1,\"expected_source\":\"T5:MPS-16:process-classification\","
           "\"checked\":1,\"warnings\":[],\"reason\":\"%s\",\"disposition\":\"record\","
           "\"op\":\"op:child:1\",\"target\":\"local:child\",\"detail\":\"synthetic\"}\n",
           status, reason);
}

static void summary(int expected, int checked, int passes, int failures,
                    int unknowns, int blocked, const char *verdict, int exit_code,
                    int formula_ok) {
    printf("{\"probe\":\"wp05-child\",\"summary\":true,\"kind\":\"probe\","
           "\"expected\":%d,\"checked\":%d,\"passes\":%d,\"failures\":%d,"
           "\"unknowns\":%d,\"blocked\":%d,\"warnings\":[],"
           "\"count_formula_ok\":%s,\"overflow\":false,\"verdict\":\"%s\","
           "\"exit_code\":%d}\n",
           expected, checked, passes, failures, unknowns, blocked,
           formula_ok ? "true" : "false", verdict, exit_code);
    fflush(stdout);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "pass";
    if (strcmp(mode, "pass") == 0) {
        case_line("pass", "ok");
        summary(1, 1, 1, 0, 0, 0, "pass", 0, 1);
        return 0;
    }
    if (strcmp(mode, "reject") == 0) {
        printf("{\"probe\":\"wp05-child\",\"kind\":\"business_reject\","
               "\"reason\":\"policy.denied\",\"zero_side_effect\":true,"
               "\"target\":\"local:child\",\"op\":\"op:child:reject\"}\n");
        fflush(stdout);
        return 1;
    }
    if (strcmp(mode, "crash") == 0) {
        raise(SIGSEGV);
        return 0;
    }
    if (strcmp(mode, "timeout") == 0) {
        sleep(30);
        return 0;
    }
    if (strcmp(mode, "assert_fail") == 0) {
        case_line("fail", "check_failed");
        summary(1, 1, 0, 1, 0, 0, "fail", 1, 1);
        return 1;
    }
    if (strcmp(mode, "zero_checked") == 0) {
        summary(5, 0, 0, 0, 0, 5, "pass", 0, 1);
        return 0;
    }
    if (strcmp(mode, "forged") == 0) {
        case_line("pass", "ok");
        summary(5, 5, 5, 0, 0, 0, "pass", 0, 1);
        return 0;
    }
    if (strcmp(mode, "missing_case") == 0) {
        case_line("pass", "ok");
        summary(2, 2, 2, 0, 0, 0, "pass", 0, 1);
        return 0;
    }
    if (strcmp(mode, "malformed") == 0) {
        printf("this is not a json envelope\n");
        fflush(stdout);
        return 0;
    }
    if (strcmp(mode, "env_error") == 0) {
        fprintf(stderr, "environment failure simulation\n");
        return 3;
    }
    if (strcmp(mode, "unknown") == 0) {
        case_line("unknown", "budget_exhausted");
        summary(1, 1, 0, 0, 1, 0, "blocked", 2, 1);
        return 2;
    }
    if (strcmp(mode, "empty_pass") == 0) {
        summary(0, 0, 0, 0, 0, 0, "pass", 0, 1);
        return 0;
    }
    fprintf(stderr, "unknown mode\n");
    return 3;
}
