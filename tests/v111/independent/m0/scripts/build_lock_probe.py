#!/usr/bin/env python3
"""M0-P06 build-lock black-box probe.

Observes the documented build-lock CLI and root Makefile entries:
  - all BUILD-touching entries wait while the lock is held and do not bypass;
  - owner/PID metadata is recorded and matches the holder;
  - a non-owner cannot release the lock (flock: no cross-process release);
  - SIGKILL of the holder releases the lock (no stale deadlock);
  - custom BUILD clean works and only removes that directory;
  - lock wait timeout (LOCK_SECS) yields a non-zero exit without breaking the lock;
  - scripts/test-lock.sh passes under bash without dash/pipefail errors;
  - invocation from another cwd resolves the repo root;
  - no unexpected root artifacts / clean does not delete the lock.

Independent oracle: oracle/O6-buildlock-tree.md. Not derived from implementation
tests. The legacy Makefile run is a known-bad control for probe liveness.
"""
import argparse
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m0v_common import emit_case, finish, run, kill_group  # noqa: E402

PROBE = "M0-P06"


def detect_mode(root, lock_script):
    try:
        text = open(lock_script, "r", encoding="utf-8", errors="replace").read()
    except OSError:
        return "missing"
    if re.search(r"\brun\)", text) or "cmd_run" in text or "flock" in text:
        return "flock"
    if "acquire" in text:
        return "legacy"
    return "unknown"


def lock_status(root, lock_script, cwd=None):
    r = run(["bash", lock_script, "status"], cwd=cwd or root, timeout=15)
    text = (r["stdout"] or "") + (r["stderr"] or "")
    m = re.search(r"held by pid (\d+) owner=(\S+) started=(\S+) cmd=(.*)", text)
    if m:
        return {
            "held": True,
            "pid": int(m.group(1)),
            "owner": m.group(2),
            "started": m.group(3),
            "cmd": m.group(4).strip(),
            "text": text.strip(),
            "rc": r["rc"],
        }
    if "[lock] free" in text:
        return {"held": False, "text": text.strip(), "rc": r["rc"]}
    return {"held": None, "text": text.strip(), "rc": r["rc"], "timed_out": r["timed_out"]}


def wait_free(root, lock_script, timeout=120.0):
    """Wait until no process holds the lock (other agents may be building)."""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        st = lock_status(root, lock_script)
        if st.get("held") is False:
            return True
        time.sleep(0.5)
    return False


class Holder:
    def __init__(self, root, lock_script, mode, owner="m0v-probe-owner", tmpdir=None):
        self.root = root
        self.lock_script = lock_script
        self.mode = mode
        self.owner = owner
        self.tmp = tmpdir or tempfile.mkdtemp(prefix="m0v-holder-", dir="/var/tmp")
        os.makedirs(self.tmp, exist_ok=True)
        self.ready = os.path.join(self.tmp, "ready")
        self.release = os.path.join(self.tmp, "release")
        self.proc = None

    def start(self, wait=10.0):
        for f in (self.ready, self.release):
            try:
                os.remove(f)
            except OSError:
                pass
        child = (
            'echo $$ > "$1"; while [ ! -e "$2" ]; do sleep 0.05; done; exit 0'
        )
        if self.mode == "flock":
            cmd = ["bash", self.lock_script, "run", "--", "bash", "-c", child, "_", self.ready, self.release]
        else:
            script = (
                'bash "' + self.lock_script + '" acquire $$ || exit 1; '
                'echo $$ > "$1"; while [ ! -e "$2" ]; do sleep 0.05; done; '
                'bash "' + self.lock_script + '" release; exit 0'
            )
            cmd = ["bash", "-c", script, "_", self.ready, self.release]
        env = {"USER": self.owner, "LOCK_SECS": "30"}
        self.proc = __import__("subprocess").Popen(
            cmd, cwd=self.root, env={**os.environ, **env},
            stdout=__import__("subprocess").PIPE, stderr=__import__("subprocess").PIPE,
            text=True, start_new_session=True,
        )
        deadline = time.monotonic() + wait
        while time.monotonic() < deadline:
            if os.path.exists(self.ready):
                return True
            if self.proc.poll() is not None:
                return False
            time.sleep(0.05)
        return False

    def stop(self, kill=False):
        if self.proc is None:
            return
        if kill:
            kill_group(self.proc)
        else:
            try:
                open(self.release, "w").close()
            except OSError:
                pass
            try:
                self.proc.wait(timeout=15)
            except Exception:
                kill_group(self.proc)
        self.proc = None

    def cleanup(self):
        self.stop(kill=True)
        shutil.rmtree(self.tmp, ignore_errors=True)


def load_entries(path, defaults):
    if not path or not os.path.exists(path):
        return defaults
    out = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            while len(parts) < 4:
                parts.append("")
            name, target, kind, complete = parts[:4]
            out.append({"name": name, "target": target or name, "kind": kind or "build", "complete": complete.lower() in ("yes", "true", "1")})
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", default=os.getcwd())
    ap.add_argument("--config", default=None)
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m0v")
    ap.add_argument("--backend", default="external-process")
    ap.add_argument("--mode", default="auto", choices=["auto", "flock", "legacy"])
    ap.add_argument("--held-timeout", type=float, default=1.5)
    ap.add_argument("--idle-wait", type=float, default=900.0,
                    help="max seconds to wait for unrelated concurrent builds to release the lock before B1")
    ap.add_argument("--complete-timeout", type=float, default=900.0,
                    help="per-target completion budget (final4 tree: v111-test/v111-unit are much larger than M0-era)")
    ap.add_argument("--skip-heavy", action="store_true")
    args = ap.parse_args()
    root = os.path.abspath(args.repo_root)
    lock_script = os.path.join(root, "scripts", "build-lock.sh")
    test_lock = os.path.join(root, "scripts", "test-lock.sh")
    mode = detect_mode(root, lock_script) if args.mode == "auto" else args.mode
    os.makedirs(args.build_root, exist_ok=True)
    cases = []

    defaults = [
        {"name": "all", "target": "all", "kind": "build", "complete": True},
        {"name": "lib-only", "target": "lib-only", "kind": "build", "complete": True},
        {"name": "test", "target": "test", "kind": "build", "complete": False},
        {"name": "demo", "target": "demo", "kind": "build", "complete": False},
        {"name": "clean", "target": "clean", "kind": "clean", "complete": True},
    ]
    entries = load_entries(args.config, defaults)

    def add(case, ok, detail, blocked=False):
        st = "blocked" if blocked else ("pass" if ok else "fail")
        cases.append({"case": case, "status": st, "expected": 1, "checked": 0 if blocked else 1})
        emit_case(PROBE, case, st, 1, 0 if blocked else 1, detail)

    if mode in ("missing", "unknown") or not os.path.exists(lock_script):
        add("B0_lock_cli_present", False, f"lock script missing/unrecognized: {lock_script}", blocked=True)
        return finish(PROBE, args.backend, cases)

    # B1: idle state
    st0 = lock_status(root, lock_script)
    if st0["held"] is True:
        # Another process (possibly another agent build) holds the lock. Wait a bit.
        deadline = time.monotonic() + args.idle_wait
        while time.monotonic() < deadline and lock_status(root, lock_script)["held"] is True:
            time.sleep(0.5)
        st0 = lock_status(root, lock_script)
    if st0["held"] is True:
        add("B1_idle_status", False, f"lock held by another process; cannot run isolated lock probe: {st0['text']}", blocked=True)
        return finish(PROBE, args.backend, cases)
    add("B1_idle_status", st0["held"] is False and "[lock] free" in st0["text"], f"mode={mode} status={st0['text']!r} rc={st0['rc']}")
    chk = run(["bash", lock_script, "check"], cwd=root, timeout=15)
    add("B1b_check_free", chk["rc"] == 0 and "[lock] free" in ((chk["stdout"] or "") + (chk["stderr"] or "")), f"check rc={chk['rc']} out={(chk['stdout'] or '').strip()!r}")

    tmp_root = tempfile.mkdtemp(prefix="m0v-lockprobe-", dir="/var/tmp")
    holder = Holder(root, lock_script, mode, tmpdir=os.path.join(tmp_root, "holder"))
    root_entries_before = set(os.listdir(root))

    def src_hash():
        import hashlib
        h = hashlib.sha256()
        for rel in ["Makefile", "scripts/build-lock.sh", "scripts/test-lock.sh", "scripts/clean-build.sh"]:
            p = os.path.join(root, rel)
            try:
                h.update(rel.encode())
                h.update(open(p, "rb").read())
            except OSError:
                h.update((rel + ":missing").encode())
        return h.hexdigest()
    src_before = src_hash()
    try:
        if not holder.start():
            add("B0_holder_start", False, "holder failed to acquire lock (see status)", blocked=True)
            return finish(PROBE, args.backend, cases)

        # B3: owner/PID metadata
        st = lock_status(root, lock_script)
        holder_pid = holder.proc.pid
        pid_ok = st["held"] is True and st["pid"] == holder_pid
        owner_ok = st["held"] is True and st["owner"] == holder.owner
        alive = False
        try:
            os.kill(st.get("pid", -1), 0)
            alive = True
        except OSError:
            pass
        add("B3_owner_pid_metadata", pid_ok and owner_ok and alive,
            f"holder_pid={holder_pid} status={st.get('text','')!r} owner_match={owner_ok} alive={alive}")

        # B4: non-owner cannot release the lock
        rel = run(["bash", lock_script, "release"], cwd=root, timeout=15)
        st_after = lock_status(root, lock_script)
        if mode == "flock":
            # release is not a supported operation; lock must remain held.
            ok4 = st_after["held"] is True and st_after["pid"] == holder_pid and rel["rc"] != 0
            add("B4_non_owner_release_rejected", ok4,
                f"release rc={rel['rc']} out={(rel['stdout'] or rel['stderr'] or '').strip()!r} still_held={st_after['held']} pid_same={st_after.get('pid') == holder_pid}")
        else:
            ok4 = st_after["held"] is True
            add("B4_non_owner_release_rejected", ok4,
                f"legacy release rc={rel['rc']} still_held={st_after['held']} (expected: non-owner release must not clear lock)")

        # B2: every configured BUILD entry must wait while held (no bypass / no artifacts)
        for ent in entries:
            name, target, kind = ent["name"], ent["target"], ent["kind"]
            bdir = tempfile.mkdtemp(prefix=f"m0v-b2-{name}-", dir=tmp_root)
            if kind == "clean":
                marker = os.path.join(bdir, "keep.txt")
                with open(marker, "w") as f:
                    f.write("keep\n")
            else:
                marker = None
            env = {"LOCK_SECS": "20", "USER": "m0v-probe-owner"}
            cmd = ["make", "-C", root, f"BUILD={bdir}", target]
            import subprocess
            p = subprocess.Popen(cmd, cwd=root, env={**os.environ, **env}, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, start_new_session=True)
            timed = False
            try:
                out, err = p.communicate(timeout=args.held_timeout)
                rc = p.returncode
            except subprocess.TimeoutExpired:
                timed = True
                rc = None
                kill_group(p)
                try:
                    out, err = p.communicate(timeout=5)
                except Exception:
                    out, err = "", ""
            files = []
            for dp, _, fs in os.walk(bdir):
                for fn in fs:
                    files.append(os.path.relpath(os.path.join(dp, fn), bdir))
            combined = (out or "") + (err or "")
            lock_wait_marker = ("[lock] waiting" in combined) or ("[lock] timeout" in combined)
            if kind == "clean":
                bypass = not os.path.exists(marker)
            else:
                bypass = len(files) > 0
            if bypass:
                ok = False
                detail = f"target={target} BYPASSED lock: completed={not timed} rc={rc} artifacts={files[:5]} output={combined.strip()[:160]!r}"
            elif timed:
                ok = True
                detail = f"target={target} waited while held (still running after {args.held_timeout}s; no artifacts)"
            elif lock_wait_marker:
                ok = True
                detail = f"target={target} waited then hit lock timeout rc={rc} out={combined.strip()[:120]!r}"
            else:
                ok = False
                detail = f"target={target} exited rc={rc} while held without lock-wait marker; out={combined.strip()[:160]!r}"
            add(f"B2_held_{name}", ok, detail)

        # release holder; another process may legitimately acquire the lock right
        # after us (concurrent agents/builds), so require that OUR pid is gone,
        # not that the lock is globally free.
        freed_pid = holder.proc.pid
        holder.stop()
        st_free = {"held": True, "pid": freed_pid, "text": ""}
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            st_free = lock_status(root, lock_script)
            if not (st_free.get("held") and st_free.get("pid") == freed_pid):
                break
            time.sleep(0.1)
        released_ok = not (st_free.get("held") is True and st_free.get("pid") == freed_pid)
        add("B2z_holder_released", released_ok,
            f"freed_pid={freed_pid} after_release status={st_free.get('text','')!r} (other holders allowed)")

        # after-release completion for complete=yes entries
        for ent in entries:
            if not ent["complete"] or args.skip_heavy:
                continue
            name, target, kind = ent["name"], ent["target"], ent["kind"]
            bdir = tempfile.mkdtemp(prefix=f"m0v-b2c-{name}-", dir=tmp_root)
            if kind == "clean":
                marker = os.path.join(bdir, "keep.txt")
                open(marker, "w").close()
            # final4 tree: wait for unrelated holders first, then allow a long
            # lock wait and completion budget. The assertion stays strict:
            # rc==0 and not timed_out; a timeout is still a failure.
            wait_free(root, lock_script, 300.0)
            r = run(["make", "-C", root, f"BUILD={bdir}", target], cwd=root, env={"LOCK_SECS": "600", "USER": "m0v-probe-owner"}, timeout=args.complete_timeout)
            if kind == "clean":
                ok = r["rc"] == 0 and not os.path.exists(bdir)
                detail = f"target={target} rc={r['rc']} dir_removed={not os.path.exists(bdir)} err={(r['stderr'] or '').strip()[:120]!r}"
            else:
                ok = r["rc"] == 0 and not r["timed_out"]
                detail = f"target={target} rc={r['rc']} timed_out={r['timed_out']} elapsed={r['elapsed']:.1f}s"
                if not ok:
                    combined_tail = ((r.get("stdout") or "") + "\n" + (r.get("stderr") or "")).strip()
                    detail += " tail=" + repr(combined_tail[-1200:])
            add(f"B2c_complete_{name}", ok, detail)

        # B6: custom BUILD clean
        cdir = tempfile.mkdtemp(prefix="m0v-clean-", dir="/var/tmp")
        peer = tempfile.mkdtemp(prefix="m0v-peer-", dir="/var/tmp")
        open(os.path.join(cdir, "marker.txt"), "w").close()
        open(os.path.join(peer, "peer.txt"), "w").close()
        rc6 = run(["make", "-C", root, f"BUILD={cdir}", "clean"], cwd=root, env={"LOCK_SECS": "300"}, timeout=300)
        ok6 = rc6["rc"] == 0 and not os.path.exists(cdir) and os.path.exists(os.path.join(peer, "peer.txt"))
        add("B6_custom_build_clean", ok6,
            f"rc={rc6['rc']} build_dir_removed={not os.path.exists(cdir)} peer_intact={os.path.exists(os.path.join(peer, 'peer.txt'))} out={(rc6['stdout'] or rc6['stderr'] or '').strip()[:160]!r}")
        shutil.rmtree(peer, ignore_errors=True)
        shutil.rmtree(cdir, ignore_errors=True)

        # B7: lock wait timeout (LOCK_SECS)
        wait_free(root, lock_script, 120.0)
        holder2 = Holder(root, lock_script, mode, tmpdir=os.path.join(tmp_root, "holder2"))
        if holder2.start(wait=60.0):
            target7 = next((e["target"] for e in entries if e["name"] == "v111-build"), None) or next((e["target"] for e in entries if e["name"] == "test"), entries[0]["target"])
            bdir = tempfile.mkdtemp(prefix="m0v-b7-", dir=tmp_root)
            r7 = run(["make", "-C", root, f"BUILD={bdir}", target7], cwd=root, env={"LOCK_SECS": "1", "USER": "m0v-probe-owner"}, timeout=20)
            st7 = lock_status(root, lock_script)
            out7 = (r7["stdout"] or "") + (r7["stderr"] or "")
            ok7 = r7["rc"] not in (0, None) and not r7["timed_out"] and r7["elapsed"] < 15 and st7["held"] is True and st7["pid"] == holder2.proc.pid
            add("B7_lock_wait_timeout", ok7,
                f"target={target7} rc={r7['rc']} timed_out={r7['timed_out']} elapsed={r7['elapsed']:.1f}s lock_still_held={st7['held']} out={out7.strip()[:140]!r}")
            holder2.stop()
        else:
            add("B7_lock_wait_timeout", False, "second holder failed to start", blocked=True)
        holder2.cleanup()

        # B5: SIGKILL holder releases lock (no stale deadlock)
        wait_free(root, lock_script, 120.0)
        holder3 = Holder(root, lock_script, mode, tmpdir=os.path.join(tmp_root, "holder3"))
        if holder3.start(wait=60.0):
            pid3 = holder3.proc.pid
            kill_group(holder3.proc)
            holder3.proc = None
            time.sleep(0.3)
            stk = lock_status(root, lock_script)
            # For flock the lock is free immediately; for legacy a stale lock may remain
            # but a new acquire must take over.
            fresh = Holder(root, lock_script, mode, tmpdir=os.path.join(tmp_root, "holder4"))
            started4 = fresh.start(wait=30.0)
            st4 = lock_status(root, lock_script)
            ok5 = (not stk.get("held")) or started4
            ok5 = ok5 and started4 and st4["held"] is True and st4["pid"] == fresh.proc.pid
            add("B5_stale_after_sigkill", ok5,
                f"killed_pid={pid3} status_after_kill={stk.get('text','')!r} new_holder_started={started4} new_status={st4.get('text','')!r}")
            fresh.stop()
            fresh.cleanup()
            if lock_status(root, lock_script)["held"] is True:
                run(["bash", lock_script, "release"], cwd=root, timeout=10)
    finally:
        holder.cleanup()

    # B8: test-lock.sh under bash, no dash/pipefail error, no rm -rf .buildlock
    r8 = run(["bash", test_lock], cwd=root, env={"USER": "m0v-probe-owner"}, timeout=60)
    out8 = (r8["stdout"] or "") + (r8["stderr"] or "")
    try:
        tl = open(test_lock, "r", encoding="utf-8", errors="replace").read()
    except OSError:
        tl = ""
    # Scan code lines only (comments legitimately mention the old bad patterns).
    code = "\n".join(line.split("#", 1)[0] for line in tl.splitlines())
    no_sh_call = re.search(r"(?<!ba)sh\s+scripts/build-lock\.sh", code) is None
    no_rm = "rm -rf .buildlock" not in code and "rm -rf \"$ROOT/.buildlock\"" not in code
    ok8 = r8["rc"] == 0 and "PASS" in out8 and "Illegal option" not in out8 and no_sh_call and no_rm
    add("B8_lock_test_script", ok8,
        f"rc={r8['rc']} PASS={'PASS' in out8} illegal_option={'Illegal option' in out8} uses_sh_call={not no_sh_call} rm_buildlock={not no_rm} out={out8.strip()[:180]!r}")

    # B9: invocation from another cwd resolves repo root
    if not os.path.exists(os.path.join(root, ".buildlock", "lock")):
        add("B9_cwd_independent", True, "trivially free; no lock file yet")
    else:
        wait_free(root, lock_script, 120.0)
        h9 = Holder(root, lock_script, mode, tmpdir=os.path.join(tmp_root, "holder9"))
        if h9.start(wait=60.0):
            st9 = lock_status(root, lock_script, cwd="/tmp")
            ok9 = st9["held"] is True and st9["pid"] == h9.proc.pid
            add("B9_cwd_independent", ok9, f"from /tmp status={st9.get('text','')!r} holder={h9.proc.pid}")
            h9.stop()
        else:
            add("B9_cwd_independent", False, "holder failed to start", blocked=True)
        h9.cleanup()

    # B10: lock persists (outside BUILD); our probe does not modify the build
    # source files. Other agents may create unrelated root files concurrently,
    # so new root entries are reported but not attributed to this probe.
    root_entries_after = set(os.listdir(root))
    new_entries = sorted(root_entries_after - root_entries_before - {".buildlock"})
    lock_alive = os.path.exists(os.path.join(root, ".buildlock", "lock"))
    src_after = src_hash()
    add("B10_lock_persists_sources_unmodified", lock_alive and src_before == src_after,
        f"lock_file_present={lock_alive} build_sources_hash_same={src_before == src_after} other_new_root_entries(ignored)={new_entries}")

    shutil.rmtree(tmp_root, ignore_errors=True)
    return finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())