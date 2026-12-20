# WP-10 run 20261220-wp10-preflight-01 summary

- mode: **preflight**
- overall: **fail**
- totals: {'cases': 232, 'passes': 230, 'failures': 2, 'blocked': 0}
- notes: preflight mode: working tree may be dirty; NOT a signoff

| probe | exit | cases | pass | fail | blocked | counts_consistent |
|---|---:|---:|---:|---:|---:|---|
| M10-WP10-P01 | 0 | 73 | 73 | 0 | 0 | True |
| M10-WP10-P02 | 1 | 84 | 82 | 2 | 0 | True |
| M10-WP10-P03 | 0 | 31 | 31 | 0 | 0 | True |
| M10-WP10-P04 | 0 | 13 | 13 | 0 | 0 | True |
| M10-WP10-P05 | 0 | 31 | 31 | 0 | 0 | True |

## M10-WP10-P02 failures/blocked

- FAIL `ob.handover_to_same_responsible_rejected_new_owner_required`: rc=0 detail=NULL (expected rejection: HANDOVER requires a new responsible owner)
- FAIL `ob.self_handover_must_not_bypass_release_drain`: after self-handover END RELEASE rc=0 state=4 (contract: RELEASE requires obligations settled/handed to a new responsible)
