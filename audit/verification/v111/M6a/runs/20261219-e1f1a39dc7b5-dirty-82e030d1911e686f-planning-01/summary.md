# M6a run summary: 20261219-e1f1a39dc7b5-dirty-82e030d1911e686f-planning-01

- backend: planning; tree_hash: 82e030d1911e686f; commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- exit_criteria.pass: **False**

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6a-P01 effect template/domain/begin/shadow/apply/dispose/independence | blocked | 1 | 0 | 0 | 0 | 1 |
| M6a-P02 effect lifecycle resolve/transfer/close/pending export | blocked | 1 | 0 | 0 | 0 | 1 |
| M6a-P03 disposal host bindings/provider/retry/deadline/fallback/audit | blocked | 1 | 0 | 0 | 0 | 1 |
| M6a-P04 outbox nine states/blocked/unknown/retry/query/backfill/handover | blocked | 1 | 0 | 0 | 0 | 1 |
| M6a-P05 fault v2 fields/default table/append-only/report/flush/minimal ingest | blocked | 1 | 0 | 0 | 0 | 1 |
| M6a-P06 static public surface/independence/scope honesty | fail | 20 | 20 | 19 | 1 | 0 |
| M6a-P07 runner and diagnostic honesty self-test | pass | 13 | 13 | 13 | 0 | 0 |

Totals: {"expected": 38, "checked": 33, "passes": 32, "failures": 1, "blocked": 5}

Reasons:
- M6a-P01 verdict=blocked
- M6a-P02 verdict=blocked
- M6a-P03 verdict=blocked
- M6a-P04 verdict=blocked
- M6a-P05 verdict=blocked
- M6a-P06 verdict=fail
- blocked probes present (blocked is never pass)
