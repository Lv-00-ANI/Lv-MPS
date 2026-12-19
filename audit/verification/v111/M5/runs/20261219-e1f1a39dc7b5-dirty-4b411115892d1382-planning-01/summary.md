# M5 run summary: 20261219-e1f1a39dc7b5-dirty-4b411115892d1382-planning-01

- backend: planning; tree_hash: 4b411115892d1382; commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- exit_criteria.pass: **False**

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M5-P01 deps catalog, domain isolation, publication and resolution states | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P02 views/epoch/committed freeze/retiring/refresh/proxy/cycle | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P03 plugin/dependencies extension host boundary | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P04 revocation scope/unique right/freeze barrier/independence/shared write | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P05 revocation ordering/compensation/report/unknown/export-resume | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P06 static surface independence and scope honesty | pass | 22 | 22 | 22 | 0 | 0 |
| M5-P07 runner and diagnostic honesty self-test | pass | 13 | 13 | 13 | 0 | 0 |
| M5-P08 revocation without compensate hook fails closed (compensation_unavailable) | blocked | 1 | 0 | 0 | 0 | 1 |
| M5-P09 revocation without isolate hook fails closed (isolate_unavailable) | blocked | 1 | 0 | 0 | 0 | 1 |

Totals: {"expected": 42, "checked": 35, "passes": 35, "failures": 0, "blocked": 7}

Reasons:
- M5-P01 verdict=blocked
- M5-P02 verdict=blocked
- M5-P03 verdict=blocked
- M5-P04 verdict=blocked
- M5-P05 verdict=blocked
- M5-P08 verdict=blocked
- M5-P09 verdict=blocked
- blocked probes present (blocked is never pass)
