# M6a run summary: 20261219-e1f1a39dc7b5-dirty-7497e53d204b7619-real-abi-01

- backend: real-abi; tree_hash: 7497e53d204b7619; commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- exit_criteria.pass: **True**

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6a-P01 effect template/domain/begin/shadow/apply/dispose/independence | pass | 50 | 50 | 50 | 0 | 0 |
| M6a-P02 effect lifecycle resolve/transfer/close/pending export | pass | 32 | 32 | 32 | 0 | 0 |
| M6a-P03 disposal host bindings/provider/retry/deadline/fallback/audit | pass | 31 | 31 | 31 | 0 | 0 |
| M6a-P04 outbox nine states/blocked/unknown/retry/query/backfill/handover | pass | 57 | 57 | 57 | 0 | 0 |
| M6a-P05 fault v2 fields/default table/append-only/report/flush/minimal ingest | pass | 39 | 39 | 39 | 0 | 0 |
| M6a-P06 static public surface/independence/scope honesty | pass | 20 | 20 | 20 | 0 | 0 |
| M6a-P07 runner and diagnostic honesty self-test | pass | 13 | 13 | 13 | 0 | 0 |

Totals: {"expected": 242, "checked": 242, "passes": 242, "failures": 0, "blocked": 0}

