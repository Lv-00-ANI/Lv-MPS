#!/usr/bin/env bash
# Summarize a direct probe log (/var/tmp/m6b_all.log): probe headers, fails, summaries.
set -u
LOG="${1:-/var/tmp/m6b_all.log}"
grep -a -E "=====|summary|fail|blocked|rc=" "$LOG"
