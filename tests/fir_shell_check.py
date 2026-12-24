#!/usr/bin/env python3
"""Real-shell execution of the emitted fir.sh (nix check `checks.fir-shell`).

The scale harness executes the mod's `sh()` vocabulary through a
mini-interpreter; this check runs the ACTUAL fir_write_script output
through a real dash, with $T pointed at a FIFO node, and asserts:

  - every `echo "R 0xVV" > $T` line survives real-shell quoting and
    $T expansion: the captured node stream is exactly the expected
    (register, value) upload sequence, per personality and Standard
    (mutes: ALL EIGHT volume regs 16-23 (§29.13), reg 32 address + regs
    33-36 LSB-first data + reg 37 prog_we pulses, the 0x04/0x04/0x05
    endings, the Standard 0x00)
  - the production-shape T= line carries the real /sys node path
    (second dump built without the TESTNODE seam: the scripts differ
    ONLY in that line)
  - the closing volume restore arrives at the amixer stub exactly as
    `cset name='ES9038_PRO Digital Filter' 10` for personalities, and for
    Standard (VER 52) as the SAVED-shape cset then the IIR cave cset
    (the dump stub reports data 33 = 4: `... 4` then `... 10`)
  - the script header carries the build marker

The expected stream is computed from the tables embedded in
libdpsmod_trace.c (the same regex the golden check uses), NOT from the
emitter - so the shell layer and the byte layer are gated independently.

usage (the nix check builds both dumps first):
  fir_shell_check.py --dump-test D1 --dump-prod D2 --work DIR
                    [--trace PATH] [--dash PATH]
"""
import os
import re
import subprocess
import sys
import argparse

HERE = os.path.dirname(os.path.abspath(__file__))
TRACE = os.path.join(HERE, "..", "dps-l2", "mod", "libdpsmod", "libdpsmod_trace.c")
PROD_NODE = "/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test"
NAMES = ["Standard", "nos_pulse", "nos_mild", "nos_soft", "zoh", "deep_soft", "hiby_ref"]

ap = argparse.ArgumentParser()
ap.add_argument("--dump-test", required=True, help="dump built with MODDIR+TESTNODE seams")
ap.add_argument("--dump-prod", required=True, help="dump built with MODDIR only (production TESTNODE)")
ap.add_argument("--work", required=True)
ap.add_argument("--trace", default=TRACE)
ap.add_argument("--inc", default=os.path.join(os.path.dirname(TRACE), "fir_tables.inc"),
                help="the GENERATED stage-1 tables include (207 §10.2; nix passes it explicitly - the trace file is a bare store path there)")
ap.add_argument("--dash", default="dash")
args = ap.parse_args()

fails = 0
def ok(msg): print(f"  ok   {msg}")
def fail(msg):
    global fails
    fails += 1
    print(f"FAIL   {msg}")


def c_tables(path):
    """The .so's embedded FIR tables (same parse as fir_gen_check.py)."""
    text = open(path).read()
    out = {}
    for m in re.finditer(r"static const unsigned int (fir_\w+)\[(?:128|16)\] = \{(.*?)\};",
                         text, re.S):
        out[m.group(1)] = [int(w, 16) for w in re.findall(r"0x([0-9A-Fa-f]{8})", m.group(2))]
    return out


def expected_stream(tables, which):
    """The (reg, val) node-write sequence fir_write_script(which) must produce.
    206r4 (§29.13): the mute set is ALL EIGHT volume regs (16-23) - the
    round-7 device probe + the completed setter decode."""
    seq = [(r, 0xFF) for r in range(16, 24)]
    if which == 0:
        seq.append((37, 0x00))
        return seq
    def word(idx, w):
        s = [(32, idx)]
        s += [(33 + j, (w >> (8 * j)) & 0xFF) for j in range(4)]
        s.append((37, 0x02))
        return s
    tab = tables["fir_" + NAMES[which]]
    for i in range(128):
        seq += word(i, tab[i] & 0xFFFFFFFF)
    seq.append((37, 0x04))
    for i in range(16):
        seq += word(0x80 | i, tables["fir_stage2"][i] & 0xFFFFFFFF)
    seq.append((37, 0x04))
    seq.append((37, 0x05))
    return seq


def run_dash_script(scratch, script, node, amixer_log):
    """Execute one fir.sh under dash; returns the (reg,val) stream from $T.

    `node` must be the TESTNODE path the dump baked into the script's T=
    line - the FIFO replaces it for the run (a regular file would be
    truncated by every `>`; the FIFO accumulates all open/write/close
    cycles like the sysfs store handler would)."""
    stubs = os.path.join(scratch, "stubs")
    os.makedirs(stubs, exist_ok=True)
    us = os.path.join(stubs, "usleep")
    open(us, "w").write("#!/bin/sh\nexit 0\n")
    os.chmod(us, 0o755)
    am = os.path.join(stubs, "amixer")
    open(am, "w").write('#!/bin/sh\nprintf \'%s\\n\' "$*" >> "$AMIXER_LOG"\nexit 0\n')
    os.chmod(am, 0o755)
    if os.path.exists(node):
        os.unlink(node)
    os.mkfifo(node)
    cap = os.path.join(scratch, "cap.txt")
    capf = open(cap, "wb")
    # reader first (cat blocks in open until a writer appears), then a
    # dummy writer keeps the pipe from EOF-ing between the script's
    # per-echo open/write/close cycles, exactly like the sysfs node would
    cat = subprocess.Popen([args.dash, "-c", f"cat {node}"], stdout=capf)
    dummy = os.open(node, os.O_WRONLY)
    env = dict(os.environ)
    env["PATH"] = stubs + os.pathsep + env.get("PATH", "")
    env["AMIXER_LOG"] = amixer_log
    rc = subprocess.run([args.dash, script], env=env,
                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE).returncode
    os.close(dummy)
    cat.wait()
    capf.close()
    if rc != 0:
        return None, rc
    seq = []
    for line in open(cap, "rb").read().decode().splitlines():
        m = re.fullmatch(r"(\d+) 0x([0-9A-Fa-f]{2})", line)
        if not m:
            return [("PARSE", line)], 0
        seq.append((int(m.group(1)), int(m.group(2), 16)))
    return seq, 0


# 207 (§10.2, emit -> include): the six stage-1 tables live in the GENERATED
# include next to the TU - parse BOTH (the TU keeps fir_stage2).
tables = c_tables(args.trace)
tables.update(c_tables(args.inc))
work = os.path.abspath(args.work)
mod1, mod2 = os.path.join(work, "firmod_test"), os.path.join(work, "firmod_prod")

print("== the emitted scripts (fir_write_script via the dump TUs) ==")
for dump, mod in [(args.dump_test, mod1), (args.dump_prod, mod2)]:
    r = subprocess.run([dump], capture_output=True, text=True, cwd=work)
    if r.returncode != 0 or len(r.stdout.strip().splitlines()) != 7:
        fail(f"{os.path.basename(dump)} did not emit 7 scripts: rc={r.returncode} {r.stderr[:200]}")
        print(f"== {fails} FIR SHELL CHECK(S) FAILED ==")
        sys.exit(1)
ok("both dumps emit all 7 scripts (Standard + 6 personalities)")

print("== the script text ==")
for i in range(7):
    st = open(os.path.join(mod1, f"fir_{i}.sh")).read()
    sp = open(os.path.join(mod2, f"fir_{i}.sh")).read()
    if st.startswith("#!/bin/sh\n# libdpsmod build 207: FIR personality apply"):
        ok(f"{NAMES[i]}: the script header carries the build marker") if i == 0 else None
    else:
        fail(f"{NAMES[i]}: script header wrong")
    # production shape: the T= line must be the real /sys node
    tl = [l for l in sp.splitlines() if l.startswith("T=")]
    if tl == [f"T={PROD_NODE}"]:
        pass
    else:
        fail(f"{NAMES[i]}: production T= line wrong: {tl}")
    # test seam: only the T= line may differ
    d1 = [l for l in st.splitlines() if not l.startswith("T=")]
    d2 = [l for l in sp.splitlines() if not l.startswith("T=")]
    if d1 != d2:
        fail(f"{NAMES[i]}: seam build differs from production beyond the T= line")
ok("all 7 scripts: production T= line == the real es9038_test node path")
ok("all 7 scripts: the seam build differs only in the T= line")

print("== the real dash execution (FIFO node, stub usleep/amixer) ==")
node_path = os.path.join(mod1, "node")       # the TESTNODE the dump baked in
for i in range(7):
    scratch = os.path.join(work, f"run_{i}")
    os.makedirs(scratch, exist_ok=True)
    amixer_log = os.path.join(scratch, "amixer.log")
    seq, rc = run_dash_script(scratch, os.path.join(mod1, f"fir_{i}.sh"), node_path, amixer_log)
    want = expected_stream(tables, i)
    if rc != 0:
        fail(f"{NAMES[i]}: dash exited {rc}")
        continue
    if seq == want:
        ok(f"{NAMES[i]}: the node stream == the expected upload sequence "
           f"({len(want)} writes)")
    else:
        bad = next(((a, b) for a, b in zip(seq, want) if a != b), ("len", (len(seq), len(want))))
        fail(f"{NAMES[i]}: stream mismatch at {bad}")
    # dash word-splits the cset line: the quotes in name='ES9038_PRO Digital
    # Filter' are SHELL syntax - the stub receives the name as ONE argv
    # word, which is exactly what the real amixer cset parses
    lines = open(amixer_log).read().splitlines()
    # VER 52 (report §29.13): the dump stub reports the
    # saved DF shape = 4 (Apodizing -> mixer 4), so STANDARD closes with
    # the saved shape cset and THEN the IIR cave (9 + the stock-default
    # IIR 50 kHz = 10); a PERSONALITY keeps the single IIR-cave close
    # (volume restore only - the raw route never cleared the shape bits).
    if i == 0:
        if lines == ["-q cset name=ES9038_PRO Digital Filter 4",
                     "-q cset name=ES9038_PRO Digital Filter 10"]:
            ok(f"{NAMES[i]}: Standard closes with the SAVED shape (4), then the IIR cave (10) - the reconciliation")
        else:
            fail(f"{NAMES[i]}: amixer invocation wrong (want shape 4 + cave 10): {lines!r}")
    elif lines == ["-q cset name=ES9038_PRO Digital Filter 10"]:
        ok(f"{NAMES[i]}: the closing cset reaches amixer as one name word + value 10 (the 206r3 stock-default IIR)")
    else:
        fail(f"{NAMES[i]}: amixer invocation wrong: {lines!r}")

print("== the verdict ==")
if fails:
    print(f"== {fails} FIR SHELL CHECK(S) FAILED ==")
    sys.exit(1)
print("ALL FIR SHELL CHECKS PASSED")
