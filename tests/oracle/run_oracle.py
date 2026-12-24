#!/usr/bin/env python3
"""The Phase-0 conformance oracle (build 207).

For every case in tests/oracle/cases/: run the SAME script through
(a) real dash with the tests/fakebin recording stubs, and
(b) the scale harness's mini-shell (qemu-mipsel, `conformance` mode),
then compare:

  - the cmd channel: which commands ran, in order (fakebin log vs the
    mini-shell's TRACE records; shell quoting is normalized away)
  - the node channel: the echo-to-$T write sequence (FIFO capture vs the
    mini-shell's `node` records)
  - the script's exit status (dash's rc vs the waitpid-seam rc)

The check is GREEN iff the set of failing cases EQUALS the ledger
(tests/oracle/EXPECTED_FAILURES).  The ledger entries are the KNOWN
mini-shell modeling defects (the three known fake-shell defects): `||` runs both
sides, status is per-script not per-command, `set -e` never aborts.
Fixing one (Phase 1's §6.1 work) flips its case green — the check then
fails until the ledger entry is consciously removed in the fixing commit.

Channel limitation (documented, by design for Phase 0): the two channels
are compared per-channel, not interleaved — dash's echo builtin cannot
be interposed, so the exact interleave of node writes and commands is not
observable on the dash side.  The controlled-flow divergences the oracle
exists to catch (missing/extra commands, wrong status) are all
per-channel visible.

usage (the nix check wires this):
  run_oracle.py --harness BIN --qemu BIN --dash BIN
                --cases DIR --fakebin DIR --ledger FILE [--work DIR]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

NODE_PATH = "/tmp/dps-harness-mod/es9038_test"   # the scripts' T= literal

# (case, dash_fail_at, dash_fail_rc, mini_fail_sub, mini_fail_rc)
# The production-line shapes (fir_prelude, saved_nos_close, standard_close,
# readback_chain, sh_subscript) mirror the mod's ACTUAL sh() vocabulary
# (libdpsmod_trace.c: fir_write_script + the readback one-liners) - the
# first three live in the ledger: their `||` lines are the known both-sides
# defect on REAL emitted lines.
CASES = [
    ("plain_seq",   None, 0, None, 0),
    ("set_e_clean", None, 0, None, 0),
    ("dmesg_pipe",  None, 0, None, 0),
    ("or_success",  None, 0, None, 0),          # EXPECTED FAIL: || both-sides
    ("or_fail",     "amixer:1", 1, "amixer", 1),   # EXPECTED FAIL: per-script status
    ("set_e_abort", "amixer:1", 1, "amixer", 1),   # EXPECTED FAIL: no set -e abort
    ("fir_prelude",   None, 0, None, 0),        # EXPECTED FAIL: || both-sides (usleep||sleep)
    ("saved_nos_close", None, 0, None, 0),      # EXPECTED FAIL: || both-sides (cset 8 || cset cave)
    ("standard_close", None, 0, None, 0),
    ("readback_chain", None, 0, None, 0),
    ("sh_subscript",  None, 0, None, 0),
]


def norm(s):
    return re.sub(r"\s+", " ", s.strip())


def run_dash(dash, case_path, fakebin, work, fail_at, fail_rc):
    """Real dash + fakebin.  Returns (cmd_channel, node_channel, rc)."""
    stubs = os.path.join(work, "fakebin")
    log = os.path.join(work, "cmd.log")
    cap = os.path.join(work, "node.cap")
    state = os.path.join(work, "state")
    os.makedirs(stubs, exist_ok=True)
    os.makedirs(state, exist_ok=True)
    for f in os.listdir(fakebin):
        shutil.copy(os.path.join(fakebin, f), stubs)
        os.chmod(os.path.join(stubs, f), 0o755)
    for f in (log, cap):
        if os.path.exists(f):
            os.unlink(f)
    # the FIFO replaces the sysfs node: it accumulates every open/write/close
    # cycle like the store handler would (same trick as fir_shell_check.py)
    if os.path.exists(NODE_PATH):
        os.unlink(NODE_PATH)
    os.mkfifo(NODE_PATH)
    capf = open(cap, "wb")
    cat = subprocess.Popen([dash, "-c", f"cat {NODE_PATH}"], stdout=capf)
    dummy = os.open(NODE_PATH, os.O_WRONLY)
    env = dict(os.environ)
    env["PATH"] = stubs + os.pathsep + env.get("PATH", "")
    env["FAKEBIN_LOG"] = log
    env["FAKEBIN_STATE"] = state
    env["FAKEBIN_FAIL_AT"] = fail_at or ""
    env["FAKEBIN_FAIL_RC"] = str(fail_rc)
    rc = subprocess.run([dash, case_path], env=env,
                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE).returncode
    os.close(dummy)
    cat.wait()
    capf.close()
    cmd = [norm(l) for l in open(log).read().splitlines()] if os.path.exists(log) else []
    node = []
    for l in open(cap, "rb").read().decode(errors="replace").splitlines():
        l = l.strip()
        m = re.fullmatch(r"(\d+) 0x([0-9A-Fa-f]{2})", l)
        if m:
            node.append(f"node {m.group(1)} 0x{m.group(2).lower()}")
            continue
        # the read-trigger shape: `echo 7 > $T` writes the bare register
        # number (no value) - the mini-shell records `noderead 7`
        m = re.fullmatch(r"(\d+)", l)
        if m:
            node.append(f"noderead {m.group(1)}")
        else:
            node.append(f"BAD {l}")
    return cmd, node, rc


def run_mini(qemu, harness, case_path, fail_sub, fail_rc):
    """The mini-shell via the harness's conformance mode.  Returns the same."""
    argv = [qemu, harness, "conformance", case_path]
    if fail_sub:
        argv += [fail_sub, str(fail_rc)]
    r = subprocess.run(argv, capture_output=True, text=True, timeout=120)
    if "CONFORMANCE DONE" not in r.stdout:
        print(f"    mini side did not complete: {r.stdout[-300:]!r} {r.stderr[-300:]!r}")
        return None
    cmd, node, rc = [], [], None
    for line in r.stdout.splitlines():
        if line.startswith("TRACE "):
            rec = norm(line[6:])
            (node if rec.startswith(("node ", "noderead ")) else cmd).append(rec)
        elif line.startswith("RC "):
            rc = int(line[3:])
    return cmd, node, rc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--harness", required=True)
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--dash", required=True)
    ap.add_argument("--cases", required=True)
    ap.add_argument("--fakebin", required=True)
    ap.add_argument("--ledger", required=True)
    ap.add_argument("--work", default=None)
    args = ap.parse_args()

    os.makedirs(os.path.dirname(NODE_PATH), exist_ok=True)
    # the sh_subscript case runs `sh <path>` on an inner emitted-script
    # shape; --cases is a read-only store path under nix, so stage the
    # fixtures into the shared writable mod dir both sides read from
    fixdir = os.path.join(args.cases, "fixtures")
    if os.path.isdir(fixdir):
        for f in os.listdir(fixdir):
            shutil.copy(os.path.join(fixdir, f), os.path.join(os.path.dirname(NODE_PATH), f))
    ledger = []
    for line in open(args.ledger):
        line = line.split("#")[0].strip()
        if line:
            ledger.append(line)

    root = args.work or tempfile.mkdtemp(prefix="oracle-")
    failures = []
    for name, fail_at, fail_rc, fail_sub, _ in CASES:
        case = os.path.join(args.cases, f"{name}.sh")
        work = os.path.join(root, name)
        os.makedirs(work, exist_ok=True)
        d = run_dash(args.dash, case, args.fakebin, work, fail_at, fail_rc)
        m = run_mini(args.qemu, args.harness, case, fail_sub, fail_rc)
        bad = []
        if m is None:
            bad.append("mini side crashed")
        else:
            if d[0] != m[0]:
                bad.append(f"cmd channel: dash={d[0]} mini={m[0]}")
            if d[1] != m[1]:
                bad.append(f"node channel: dash={d[1]} mini={m[1]}")
            if d[2] != m[2]:
                bad.append(f"rc: dash={d[2]} mini={m[2]}")
        if bad:
            failures.append(name)
            print(f"FAIL   {name}")
            for b in bad:
                print(f"       {b}")
        else:
            print(f"  ok   {name}")

    print("== the ledger comparison ==")
    unexpected = [f for f in failures if f not in ledger]
    fixed = [e for e in ledger if e not in failures]
    for u in unexpected:
        print(f"UNEXPECTED FAILURE: {u} (a NEW divergence - fix it or the ledger is wrong)")
    for f in fixed:
        print(f"FIXED BUT LEDGERED: {f} (remove its ledger entry in the fixing commit)")
    if not unexpected and not fixed and sorted(failures) == sorted(ledger):
        print("ORACLE SET MATCHES LEDGER")
        return 0
    print("== the conformance oracle does not match its ledger ==")
    return 1


if __name__ == "__main__":
    sys.exit(main())
