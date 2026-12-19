# M5 run summary: 20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-01

- backend: real-abi; tree_hash: 4b411115892d1382; commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- exit_criteria.pass: **False**

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M5-P01 deps catalog, domain isolation, publication and resolution states | pass | 56 | 56 | 56 | 0 | 0 |
| M5-P02 views/epoch/committed freeze/retiring/refresh/proxy/cycle | pass | 50 | 50 | 50 | 0 | 0 |
| M5-P03 plugin/dependencies extension host boundary | pass | 33 | 33 | 33 | 0 | 0 |
| M5-P04 revocation scope/unique right/freeze barrier/independence/shared write | pass | 69 | 69 | 69 | 0 | 0 |
| M5-P05 revocation ordering/compensation/report/unknown/export-resume | pass | 58 | 58 | 58 | 0 | 0 |
| M5-P06 static surface independence and scope honesty | fail | 22 | 22 | 21 | 1 | 0 |
| M5-P07 runner and diagnostic honesty self-test | pass | 13 | 13 | 13 | 0 | 0 |
| M5-P08 revocation without compensate hook fails closed (compensation_unavailable) | pass | 5 | 5 | 5 | 0 | 0 |
| M5-P09 revocation without isolate hook fails closed (isolate_unavailable) | pass | 5 | 5 | 5 | 0 | 0 |

Totals: {"expected": 311, "checked": 311, "passes": 310, "failures": 1, "blocked": 0}

Reasons:
- M5-P06 verdict=fail
