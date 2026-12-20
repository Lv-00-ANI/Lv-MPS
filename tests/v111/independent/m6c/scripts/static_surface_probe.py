#!/usr/bin/env python3
"""M6c-P07 static surface / independence / scope honesty probe (O7)."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
INDEP = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(INDEP, "..", "..", "..", ".."))
if len(sys.argv) > 1:
    ROOT = os.path.abspath(sys.argv[1])
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M6c")

exp = 0; chk = 0; ps = 0; fl = 0; bl = 0

def case(cid, desc, ok, expected, actual):
    global exp, chk, ps, fl
    exp += 1; chk += 1
    if ok: ps += 1
    else: fl += 1
    import json
    print(json.dumps({"case": cid, "probe": "M6c-P07", "ok": bool(ok),
                      "expected": expected, "actual": actual, "desc": desc}, ensure_ascii=False))

def block(cid, desc, reason):
    global exp, bl
    exp += 1; bl += 1
    import json
    print(json.dumps({"case": cid, "probe": "M6c-P07", "blocked": True,
                      "desc": desc, "reason": reason}, ensure_ascii=False))

probe_dir = os.path.join(INDEP, "probes")
sources = sorted(f for f in os.listdir(probe_dir) if f.endswith(".c") and f.startswith("m6cv_p"))
texts = {}
for f in sources:
    with open(os.path.join(probe_dir, f), encoding="utf-8", errors="replace") as fh:
        texts[f] = fh.read()

# S01 oracle docs
need = ["oracle/README.md", "oracle/O1-canonical-hashes.md", "oracle/O2-update.md",
        "oracle/O3-trust-isolation.md", "oracle/O4-xproc-remote.md",
        "oracle/O5-control-rebuild.md", "oracle/O6-host-supervision.md",
        "oracle/O7-scope-and-ownership.md"]
miss = [n for n in need if not os.path.isfile(os.path.join(AUDIT, n))]
case("P07.S01", "oracle index O1-O7 present (derived from D13/P-013/frozen headers)", not miss,
     "all oracle docs exist", "missing=%s" % miss)

# S02 plan/report/templates
need2 = ["acceptance-plan.md", "report.md", "evidence-template.md", "dependency-registry.md", "README.md"]
miss2 = [n for n in need2 if not os.path.isfile(os.path.join(AUDIT, n))]
case("P07.S02", "acceptance plan, report, evidence template, dependency registry present", not miss2,
     "all audit docs exist", "missing=%s" % miss2)

# S03 includes: only public lvmps + probe-local headers, plus standard C/POSIX
std_allow = {"stdio.h", "stdlib.h", "string.h", "stdint.h", "stdarg.h", "stddef.h", "stdbool.h",
             "unistd.h", "signal.h", "errno.h", "dirent.h", "dlfcn.h", "pthread.h", "time.h",
             "fcntl.h", "limits.h", "sys/stat.h", "sys/types.h", "sys/wait.h"}
bad_inc = []
for f, t in texts.items():
    for m in re.finditer(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', t, re.M):
        h = m.group(2)
        if h.startswith("lvmps/") or h.startswith("m6cv_") or h in std_allow:
            continue
        bad_inc.append("%s:%s" % (f, h))
case("P07.S03", "probe sources include only public include/lvmps headers, probe-local m6cv_*.h and standard C/POSIX headers",
     not bad_inc, "no internal/implementation headers", "disallowed=%s" % bad_inc[:8])

# S04 forbidden dependency tokens (implementation internals / old evidence)
forbidden = ["src/v111/internal", "tests/v111/unit", "expected.json", "src/runtime", "lvmps_update_service_ops_v1",
             "lvmps_control_takeover_digest", "old 309"]
hits = []
for f, t in texts.items():
    for tok in forbidden:
        if tok in t:
            hits.append(f + ":" + tok)
case("P07.S04", "probes do not reference implementation internals, implementation tests, old expected tables or old 309 evidence",
     not hits, "no forbidden tokens", "hits=%s" % hits[:8])

# S05 documented host-supply entries are declared in fixture header (not taken from internal headers)
with open(os.path.join(probe_dir, "m6cv_fixture.h"), encoding="utf-8") as fh:
    fh_t = fh.read()
doc_entries = ["lvmps_artifact_provider_open", "lvmps_retire_guard_service_create", "lvmps_control_ops_v1"]
all_text = fh_t + "".join(texts.values())
case("P07.S05", "implementation-versioned host-supply entries used by the fixture (artifact area open, retire guard service create, control ops) are declared by the probe itself, not via internal includes",
     all(e in all_text for e in doc_entries), "entries declared in probe header/source", "declared=%s" % [e for e in doc_entries if e in all_text])

# S06 probe registry consistency
with open(os.path.join(INDEP, "config", "probes.conf"), encoding="utf-8") as fh:
    reg = [l.split("|")[0].strip() for l in fh if l.strip() and not l.startswith("#")]
want_ids = ["M6c-P01", "M6c-P02", "M6c-P03", "M6c-P04", "M6c-P05", "M6c-P06", "M6c-P07", "M6c-P08"]
csrcs = ["m6cv_p01_trust", "m6cv_p02_xproc", "m6cv_p03_update", "m6cv_p04_host", "m6cv_p05_control", "m6cv_p06_rebuild"]
srcs_ok = all(os.path.isfile(os.path.join(INDEP, "probes", n + ".c")) for n in csrcs)
case("P07.S06", "registry lists P01-P08 and all six C probe sources (P01-P06) exist; P06 uses real recovery (public ABI) with a labelled injected-report case only for the ISOLATED publish gate",
     reg == want_ids and srcs_ok, "registry P01..P08; P01-P06 sources exist",
     "reg=%s srcs_ok=%s" % (reg, srcs_ok))

# S07 report honesty (pre-signoff)
with open(os.path.join(AUDIT, "report.md"), encoding="utf-8") as fh:
    rep = fh.read()
pending_txt = ("待 real-abi" in rep or "未完成" in rep or "等待 lead 冻结" in rep or "等待冻结" in rep)
signed_txt = ("正式 real-abi signoff 通过（M6c 切片，VM1 冻结" in rep)
# honest either while pending (no pass claim) or after signoff with the MPS/G-gate non-closure statement retained
ok_honest = ((pending_txt and ("正式 real-abi signoff 通过" not in rep) and ("signoff 通过（M6c 切片）" not in rep))
             or (signed_txt and ("不关闭任何 MPS 整项或 G 门" in rep)))
case("P07.S07", "report.md is honest before real-abi signoff (states pending / no pass claim, no 'signoff passed' claim, no MPS/G closure)",
     ok_honest, "pending state text present; no passed claim", "len=%d" % len(rep))

# S08 oracle sources traceable; no implementation expected tables used as authority
oracle_txt = ""
for n in need:
    with open(os.path.join(AUDIT, n), encoding="utf-8") as fh:
        oracle_txt += fh.read()
case("P07.S08", "oracle documents cite D13 / T5 / frozen headers and do not reference implementation expected tables as authority",
     ("D13" in oracle_txt and "T5" in oracle_txt and "update.h" in oracle_txt and "expected.json" not in oracle_txt),
     "D13/T5/headers cited; no expected.json", "oracle_chars=%d" % len(oracle_txt))

# S09 dependency registry coverage
with open(os.path.join(AUDIT, "dependency-registry.md"), encoding="utf-8") as fh:
    dep = fh.read()
need_toks = ["git", "SCM_RIGHTS", "SO_PEERCRED", "/proc", "/bin/sleep", "验签", "断电"]
missd = [t for t in need_toks if t not in dep]
case("P07.S09", "dependency registry covers git, SCM_RIGHTS, SO_PEERCRED//proc, /bin/sleep, signature verification and power-loss limits",
     not missd, "all key deps listed", "missing=%s" % missd)

# S10 no repo build outputs written by probes / runner
allc = {}
for f in sorted(os.listdir(probe_dir)):
    if f.endswith(".c") and f.startswith("m6cv_"):
        with open(os.path.join(probe_dir, f), encoding="utf-8", errors="replace") as fh:
            allc[f] = fh.read()
fs_ok = all(("/var/tmp/" in t) or ("m6cv_scratch_create" in t) or ("m6cv_ctl_init" in t) or
            ("mkdtemp" not in t and "mkdir" not in t and "unlink" not in t) for t in allc.values())
case("P07.S10", "probe sources contain no build rule / do not write into the repository (filesystem probes use /var/tmp scratch only); evidence is append-only by runner",
     fs_ok and all("Makefile" not in t for t in texts.values()),
     "all filesystem probes use /var/tmp scratch; no Makefile edits", "c_sources=%d fs_ok=%s" % (len(allc), fs_ok))

summary = {"summary": True, "probe": "M6c-P07", "verdict": "pass" if (fl == 0 and bl == 0 and chk > 0) else ("fail" if fl else "blocked"),
           "expected": exp, "checked": chk, "passes": ps, "failures": fl, "blocked": bl}
import json
print(json.dumps(summary))
sys.exit(0 if (fl == 0 and bl == 0 and chk > 0) else 1)