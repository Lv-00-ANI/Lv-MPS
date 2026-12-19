#!/usr/bin/env python3
"""M8.B static hot-path reachability audit (implementation-side evidence).

Reads a built liblvmps_v111.a, disassembles every member with objdump -dr and
builds a direct call graph from the declared hot-path entry roots. Indirect
call sites (gate hook->evaluate, target callback, checker ops->check) cannot be
resolved statically and are reported as unknown per D13 14.1; dynamic
observation in the perf harness / independent oracle covers the actual run.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys
import tempfile

ROOTS = [
    "lvmps_gate_invoke",
    "lvmps_gate_admit",
    "lvmps_gate_finish",
    "ts_type_check_evaluate",
    "auth_hook_evaluate",
    "lvmps_auth_model_hook_eval_locked",
]

BANNED = collections.OrderedDict([
    ("heap_alloc", [r"^(malloc|calloc|realloc|free|aligned_alloc|posix_memalign|memalign|valloc|pvalloc|strdup|strndup)$"]),
    ("blocking", [r"^(nanosleep|usleep|sleep|sched_yield|pause|pthread_cond_wait|pthread_cond_timedwait|sem_wait|futex)$"]),
    ("lock", [r"^(pthread_mutex_lock|pthread_mutex_unlock|pthread_mutex_trylock|pthread_rwlock_rdlock|pthread_rwlock_wrlock|pthread_spin_lock)$"]),
    ("syscall_or_io", [r"^(syscall|open|openat|close|read|write|pread64|pwrite64|mmap|munmap|mprotect|brk|ioctl|socket|connect|accept|pipe|eventfd|epoll_wait)$"]),
    ("clock", [r"^(clock_gettime|gettimeofday|time|times|getrusage)$"]),
    ("arena_or_queue", [r"^(lvmps_arena_alloc|lvmps_arena_reset|lvmps_channel_)"]),
    ("fault_or_meta", [r"^(lvmps_fault_emit|lvmps_meta_|lvmps_outbox_)"]),
])

FUNC_HDR = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
CALL_RE = re.compile(r"\bcallq?\b")
JMP_RE = re.compile(r"\bjmpq?\b")
INDIRECT_RE = re.compile(r"\bcallq?\s+\*")
RELOC_RE = re.compile(r"R_X86_64_(?:PLT32|PC32|GOTPCREL\w*)\s+([^\s]+)")
SYM_RE = re.compile(r"<([^>+]+)")


def list_members(archive):
    out = subprocess.check_output(["ar", "t", archive], text=True)
    return [x.strip() for x in out.splitlines() if x.strip()]


def extract_member(archive, member, tmpdir):
    path = os.path.join(tmpdir, member)
    with open(path, "wb") as fh:
        fh.write(subprocess.check_output(["ar", "p", archive, member]))
    return path


def parse_object(path):
    out = subprocess.check_output(
        ["objdump", "-dr", "--no-show-raw-insn", path], text=True,
        errors="replace")
    funcs = collections.OrderedDict()
    cur = None
    lines = out.splitlines()
    for i, line in enumerate(lines):
        m = FUNC_HDR.match(line)
        if m:
            cur = m.group(2)
            funcs.setdefault(cur, {"calls": set(), "indirect": 0,
                                   "tail": set()})
            continue
        if cur is None:
            continue
        if INDIRECT_RE.search(line):
            funcs[cur]["indirect"] += 1
            continue
        is_call = bool(CALL_RE.search(line))
        is_jmp = bool(JMP_RE.search(line))
        if not (is_call or is_jmp):
            continue
        nxt = lines[i + 1] if i + 1 < len(lines) else ""
        rm = RELOC_RE.search(nxt)
        target = None
        if rm:
            target = rm.group(1)
            target = re.sub(r"[-+]0x[0-9a-fA-F]+$", "", target)
        elif is_call:
            sm = SYM_RE.search(line)
            if sm:
                target = sm.group(1)
        if target is None or target.startswith("."):
            continue
        if target == cur:
            continue
        funcs[cur]["calls" if is_call else "tail"].add(target)
    return funcs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("archive")
    ap.add_argument("--json", default=None)
    ap.add_argument("--summary", action="store_true")
    args = ap.parse_args()

    members = list_members(args.archive)
    objects = {}
    with tempfile.TemporaryDirectory(prefix="m8-static-") as tmp:
        for mem in members:
            if not mem.endswith(".o"):
                continue
            p = extract_member(args.archive, mem, tmp)
            objects[mem] = parse_object(p)

    by_name = collections.defaultdict(list)
    for obj, funcs in objects.items():
        for name in funcs:
            by_name[name].append((obj, name))

    def resolve(obj, name):
        if name in objects.get(obj, {}):
            return (obj, name)
        cand = by_name.get(name, [])
        if len(cand) == 1:
            return cand[0]
        if len(cand) > 1:
            same = [c for c in cand if c[0] == obj]
            if len(same) == 1:
                return same[0]
        return None

    def category(sym):
        for cat, pats in BANNED.items():
            for pat in pats:
                if re.search(pat, sym):
                    return cat
        return None

    report = {"archive": args.archive, "roots": [], "aggregate": {}}
    aggregate_external = set()
    aggregate_indirect = 0
    aggregate_banned = collections.defaultdict(set)
    for root in ROOTS:
        locs = by_name.get(root, [])
        if not locs:
            report["roots"].append({"root": root, "present": False})
            continue
        for obj, func in locs:
            seen = {(obj, func)}
            queue = collections.deque([(obj, func)])
            external = set()
            indirect = 0
            banned = collections.defaultdict(set)
            banned_callers = collections.defaultdict(set)
            while queue:
                o, f = queue.popleft()
                info = objects[o][f]
                indirect += info["indirect"]
                if info["indirect"]:
                    # record callers of unresolved indirect targets
                    pass
                for target in sorted(info["calls"] | info["tail"]):
                    cat = category(target)
                    if cat:
                        banned[cat].add(target)
                        banned_callers[cat].add(f + " -> " + target)
                    nxt = resolve(o, target)
                    if nxt is None:
                        external.add(target)
                    elif nxt not in seen:
                        seen.add(nxt)
                        queue.append(nxt)
            entry = {
                "root": root,
                "object": obj,
                "present": True,
                "reachable_function_count": len(seen),
                "reachable_functions": sorted(f for _, f in seen),
                "external_symbols": sorted(external),
                "banned": {k: sorted(v) for k, v in banned.items()},
                "banned_edges": {k: sorted(v) for k, v in banned_callers.items()},
                "indirect_call_sites": indirect,
                "indirect_note": ("unresolved indirect call sites exist; static "
                                  "judgement is UNKNOWN for those targets"),
            }
            report["roots"].append(entry)
            aggregate_external |= external
            aggregate_indirect += indirect
            for k, v in banned.items():
                aggregate_banned[k] |= v

    report["aggregate"] = {
        "external_symbols": sorted(aggregate_external),
        "banned": {k: sorted(v) for k, v in aggregate_banned.items()},
        "indirect_call_sites": aggregate_indirect,
        "verdict": ("NOT strict-hot by static criterion: banned direct-call "
                    "symbols are reachable (see banned) and indirect call "
                    "targets are statically unresolved"
                    if aggregate_banned or aggregate_indirect else
                    "no banned direct symbols or indirect calls reachable"),
    }
    if args.summary:
        for r in report["roots"]:
            if not r.get("present"):
                print("ROOT %s MISSING" % r["root"])
                continue
            print("ROOT %s (%s) reachable=%d indirect=%d" % (
                r["root"], r["object"], r["reachable_function_count"],
                r["indirect_call_sites"]))
            for cat, syms in sorted(r["banned"].items()):
                print("  banned[%s]=%s" % (cat, ",".join(syms)))
            ext = [s for s in r["external_symbols"]
                   if s not in sum(r["banned"].values(), [])]
            print("  other_external=%s" % ",".join(ext))
        print("AGGREGATE banned=%s indirect=%d" % (
            {k: len(v) for k, v in report["aggregate"]["banned"].items()},
            report["aggregate"]["indirect_call_sites"]))
        return
    text = json.dumps(report, indent=2, ensure_ascii=True) + "\n"
    if args.json:
        with open(args.json, "w") as fh:
            fh.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
